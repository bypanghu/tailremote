import AppKit

/// Passive status panel: never takes key or main status, so it cannot interrupt the local
/// user or an active remote control session. It only accepts scroll-wheel events (forwarded
/// to the controller) so an overflowing session list can be scrolled without activating the app.
final class SessionPanel: NSPanel {
    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }
    var onScroll: ((CGFloat) -> Void)?

    override func scrollWheel(with event: NSEvent) {
        guard onScroll != nil else {
            super.scrollWheel(with: event)
            return
        }
        MainActor.assumeIsolated { onScroll?(event.scrollingDeltaY) }
    }
}

/// Floating, non-activating HUD pinned to the bottom-right corner of the screen that lists
/// every active incoming remote session (address, start time, duration, view/control mode).
/// It is informational only (no actions). Mouse clicks pass through to the app below unless
/// the list overflows, in which case the panel accepts scroll events so every row is reachable.
@MainActor
final class SessionPanelController: NSObject {
    static let panelWidth: CGFloat = 300
    static let edgeMargin: CGFloat = 12
    static let rowHeight: CGFloat = 42
    /// Rows shown before the list scrolls.
    static let maxVisibleRows = 6

    private let viewers: @MainActor () -> [ConnectedViewer]
    private weak var media: MediaEngine?
    private var wiredChangeCallback = false
    private(set) var panel: SessionPanel!
    private let card = ThemedView(style: .panelSurface)
    private let headerIcon = IconBadge(
        size: 22, cornerRadius: 6.5, symbol: "shield.lefthalf.filled",
        symbolSize: 11, symbolWeight: .semibold, tone: .accent
    )
    private let headerLabel = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    private let rowsContainer = ThemedView(flipped: true)
    private var rowsHeight: NSLayoutConstraint!
    /// "+N more" hint; visible while rows remain below the scrolled window.
    let moreLabel = HubTheme.makeLabel("", size: 11, color: .secondaryLabelColor)
    private var rowsByID: [String: SessionPanelRow] = [:]
    private var renderedIDs: [String] = []
    private(set) var current: [ConnectedViewer] = []
    /// Vertical scroll of the row list in points; 0 shows the oldest sessions.
    private(set) var scrollOffset: CGFloat = 0
    private var timer: Timer?
    private var started = false
    private var screenObserver: NSObjectProtocol?

    init(host: HostController) {
        let engine = host.media
        media = engine
        viewers = { engine.connectedViewers() }
        super.init()
        buildPanel()
    }

    /// Designated initializer for previews and tests.
    init(viewers: @escaping @MainActor () -> [ConnectedViewer]) {
        self.viewers = viewers
        super.init()
        buildPanel()
    }

    deinit {
        timer?.invalidate()
    }

    private func buildPanel() {
        let panel = SessionPanel(
            contentRect: NSRect(x: 0, y: 0, width: Self.panelWidth, height: 80),
            styleMask: [.nonactivatingPanel, .borderless, .fullSizeContentView],
            backing: .buffered,
            defer: false
        )
        panel.isFloatingPanel = true
        panel.level = .floating
        panel.hidesOnDeactivate = false
        panel.becomesKeyOnlyIfNeeded = true
        panel.isMovable = false
        panel.isMovableByWindowBackground = false
        panel.isReleasedWhenClosed = false
        panel.isRestorable = false
        panel.hasShadow = true
        panel.backgroundColor = .clear
        panel.isOpaque = false
        panel.ignoresMouseEvents = true
        panel.animationBehavior = .none
        panel.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        // Local-only status: keep session details out of remote screen capture.
        panel.sharingType = .none
        panel.title = AppLanguage.shared.sessionText(.sessionsTitle)

        card.layer?.cornerRadius = 12
        card.layer?.cornerCurve = .continuous
        card.layer?.borderWidth = 1
        card.layer?.masksToBounds = true
        rowsHeight = rowsContainer.heightAnchor.constraint(equalToConstant: 0)
        rowsHeight.isActive = true
        rowsContainer.layer?.masksToBounds = true
        panel.onScroll = { [weak self] delta in self?.scroll(by: delta) }
        moreLabel.isHidden = true

        let header = HubTheme.makeStack(
            [headerIcon.view, headerLabel, HubTheme.makeSpacer(priority: .init(1))],
            orientation: .horizontal, alignment: .centerY, spacing: 8
        )
        let content = HubTheme.makeStack(
            [header, rowsContainer, moreLabel], orientation: .vertical, alignment: .width, spacing: 6
        )
        card.addSubview(content)
        content.pinEdges(to: card, inset: 12)

        let root = ThemedView(translatesMask: true)
        panel.contentView = root
        root.addSubview(card)
        card.pinEdges(to: root, inset: 1)
        self.panel = panel
    }

    // MARK: Lifecycle

    func start() {
        guard !started else { return }
        started = true
        if let media, !wiredChangeCallback {
            wiredChangeCallback = true
            let previous = media.onConnectedViewersChanged
            media.onConnectedViewersChanged = { [weak self] in
                previous?()
                MainActor.assumeIsolated { self?.refresh() }
            }
        }
        if screenObserver == nil {
            screenObserver = NotificationCenter.default.addObserver(
                forName: NSApplication.didChangeScreenParametersNotification, object: nil, queue: .main
            ) { [weak self] _ in
                MainActor.assumeIsolated { self?.screenParametersChanged() }
            }
        }
        restartTimer()
        refresh()
    }

    func stop() {
        guard started else { return }
        started = false
        timer?.invalidate()
        timer = nil
        if let screenObserver {
            NotificationCenter.default.removeObserver(screenObserver)
            self.screenObserver = nil
        }
        panel.orderOut(nil)
    }

    private func restartTimer() {
        timer?.invalidate()
        // Duration tick; also a fallback in case a change notification is missed.
        timer = Timer.scheduledTimer(withTimeInterval: 1.0, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.refresh() }
        }
    }

    private func screenParametersChanged() {
        guard !current.isEmpty else { return }
        layoutPanel()
    }

    // MARK: Rendering

    func refresh() {
        let lang = AppLanguage.shared
        let now = Date()
        current = viewers()
        let ids = current.map(\.id)
        if ids != renderedIDs {
            let idSet = Set(ids)
            for (id, row) in rowsByID where !idSet.contains(id) {
                row.view.removeFromSuperview()
                rowsByID.removeValue(forKey: id)
            }
            for viewer in current where rowsByID[viewer.id] == nil {
                let row = SessionPanelRow()
                row.view.frame = NSRect(x: 0, y: 0, width: rowWidth, height: Self.rowHeight)
                rowsContainer.addSubview(row.view)
                rowsByID[viewer.id] = row
            }
            renderedIDs = ids
        }

        // Rows beyond the visible window stay in the (clipped) container and are reachable by scrolling.
        let maxScroll = max(0, CGFloat(current.count - Self.maxVisibleRows) * Self.rowHeight)
        scrollOffset = min(max(0, scrollOffset), maxScroll)
        for (index, viewer) in current.enumerated() {
            guard let row = rowsByID[viewer.id] else { continue }
            row.view.frame = NSRect(
                x: 0, y: CGFloat(index) * Self.rowHeight - scrollOffset,
                width: rowWidth, height: Self.rowHeight
            )
            row.update(viewer: viewer, lang: lang, now: now, showsDivider: index < current.count - 1)
        }
        let visibleRows = min(current.count, Self.maxVisibleRows)
        rowsHeight.constant = CGFloat(visibleRows) * Self.rowHeight
        let hiddenBelow = current.count - Int(floor((scrollOffset + rowsHeight.constant) / Self.rowHeight))
        moreLabel.isHidden = hiddenBelow <= 0
        if hiddenBelow > 0 {
            moreLabel.stringValue = lang.sessionText(.sessionsMore, ["count": "\(hiddenBelow)"])
        }
        headerLabel.stringValue = current.count == 1
            ? lang.sessionText(.sessionsCountOne, ["count": "1"])
            : lang.sessionText(.sessionsCountMany, ["count": "\(current.count)"])

        guard !current.isEmpty else {
            if panel.isVisible { panel.orderOut(nil) }
            return
        }
        // Click-through unless the list overflows and scrolling needs the wheel events.
        panel.ignoresMouseEvents = current.count <= Self.maxVisibleRows
        layoutPanel()
        if !panel.isVisible { panel.orderFrontRegardless() }
    }

    /// Positive deltas scroll toward the oldest sessions, matching AppKit's scroll-wheel convention.
    private func scroll(by delta: CGFloat) {
        guard current.count > Self.maxVisibleRows else { return }
        scrollOffset -= delta
        refresh()
    }

    private var rowWidth: CGFloat { Self.panelWidth - 2 - 24 }

    /// Compact elapsed time: `m:ss` under an hour, `h:mm:ss` above.
    static func formatDuration(_ interval: TimeInterval) -> String {
        let total = max(0, Int(interval))
        let hours = total / 3600
        let minutes = (total % 3600) / 60
        let seconds = total % 60
        return hours > 0
            ? String(format: "%d:%02d:%02d", hours, minutes, seconds)
            : String(format: "%d:%02d", minutes, seconds)
    }

    /// Height of the card content for the currently rendered rows.
    var contentHeight: CGFloat {
        let header: CGFloat = 22
        let more: CGFloat = moreLabel.isHidden ? 0 : 6 + 14
        return header + 6 + rowsHeight.constant + more + 24 + 2
    }

    private func layoutPanel() {
        let screen = currentScreen()
        let visibleFrame = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1280, height: 800)
        let x = visibleFrame.maxX - Self.panelWidth - Self.edgeMargin
        let y = visibleFrame.minY + Self.edgeMargin
        panel.setFrame(
            NSRect(x: x, y: y, width: Self.panelWidth, height: contentHeight),
            display: false
        )
    }

    private func currentScreen() -> NSScreen? {
        let mouse = NSEvent.mouseLocation
        return NSScreen.screens.first { $0.frame.contains(mouse) }
            ?? panel.screen
            ?? NSScreen.main
            ?? NSScreen.screens.first
    }
}

// MARK: - Row

@MainActor
private final class SessionPanelRow {
    let view = NSView()
    private let badge: IconBadge
    private let addressLabel = HubTheme.makeLabel("", size: 12.5, weight: .semibold, monospaced: true)
    private let detailLabel = HubTheme.makeLabel("", size: 11, color: .secondaryLabelColor)
    private let modePill = ThemedView(pill: true)
    private let modeLabel = HubTheme.makeLabel("", size: 10, weight: .semibold)
    private let divider = HubTheme.makeDivider(alpha: 0.45)
    private var clockLocale = ""

    private static let clockFormatter: DateFormatter = {
        let formatter = DateFormatter()
        formatter.dateStyle = .none
        formatter.timeStyle = .short
        return formatter
    }()

    init() {
        badge = IconBadge(size: 28, cornerRadius: 8, symbol: "eye", symbolSize: 13, symbolWeight: .medium, tone: .muted)
        view.addSubview(badge.view)
        view.addSubview(addressLabel)
        view.addSubview(detailLabel)
        view.addSubview(modePill)
        view.addSubview(divider)
        modePill.addSubview(modeLabel)
        modeLabel.pinEdges(to: modePill, horizontal: 7, vertical: 2)
        addressLabel.lineBreakMode = .byTruncatingMiddle
        addressLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        let badgeView = badge.view
        let leading = addressLabel.leadingAnchor
        let constraints: [NSLayoutConstraint] = [
            badgeView.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            badgeView.centerYAnchor.constraint(equalTo: view.centerYAnchor),
            leading.constraint(equalTo: badgeView.trailingAnchor, constant: 9),
            addressLabel.topAnchor.constraint(equalTo: view.topAnchor, constant: 8),
            addressLabel.trailingAnchor.constraint(lessThanOrEqualTo: modePill.leadingAnchor, constant: -6),
            modePill.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            modePill.centerYAnchor.constraint(equalTo: addressLabel.centerYAnchor),
            detailLabel.leadingAnchor.constraint(equalTo: leading),
            detailLabel.topAnchor.constraint(equalTo: addressLabel.bottomAnchor, constant: 1),
            detailLabel.trailingAnchor.constraint(lessThanOrEqualTo: view.trailingAnchor),
            divider.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            divider.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            divider.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ]
        NSLayoutConstraint.activate(constraints)
    }

    func update(viewer: ConnectedViewer, lang: AppLanguage, now: Date, showsDivider: Bool) {
        let controlling = viewer.mode == .control
        badge.configure(
            symbol: controlling ? "cursorarrow.click.2" : "eye",
            tone: controlling ? .warning : .muted
        )
        modeLabel.stringValue = lang.sessionText(controlling ? .sessionsModeControl : .sessionsModeView)
        modeLabel.textColor = controlling ? .systemOrange : .secondaryLabelColor
        modePill.style = .fill(
            controlling ? .systemOrange : .secondaryLabelColor,
            lightAlpha: 0.12,
            darkAlpha: 0.18
        )
        addressLabel.stringValue = viewer.address
        addressLabel.toolTip = viewer.address
        let locale = lang.resolvedCode
        if clockLocale != locale {
            clockLocale = locale
            Self.clockFormatter.locale = Locale(identifier: locale)
        }
        let since = lang.sessionText(.sessionsSince, ["time": Self.clockFormatter.string(from: viewer.connectedAt)])
        let duration = lang.sessionText(.sessionsDuration, ["duration": SessionPanelController.formatDuration(now.timeIntervalSince(viewer.connectedAt))])
        detailLabel.stringValue = since + " · " + duration
        divider.isHidden = !showsDivider
    }
}
