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

/// Click target of the sessions panel (the collapse chevron and the collapsed pill). Hover tracking
/// is `.activeAlways` because the panel never becomes key, and a press acts on mouse-down so the
/// toggle happens even when the pointer (and the release) ends up outside the shrunken or grown panel.
@MainActor
final class SessionPanelControl: NSControl {
    var onClick: (() -> Void)?
    /// Tooltip and accessibility label.
    var accessibilityText = "" {
        didSet { toolTip = accessibilityText }
    }
    private(set) var isHovering = false {
        didSet { if isHovering != oldValue { refreshAppearance() } }
    }
    private var hoverArea: NSTrackingArea?
    private let iconView = NSImageView()

    init(size: CGFloat? = nil, cornerRadius: CGFloat, symbol: String, symbolSize: CGFloat,
         weight: NSFont.Weight = .semibold) {
        super.init(frame: .zero)
        translatesAutoresizingMaskIntoConstraints = false
        wantsLayer = true
        layer?.cornerRadius = cornerRadius
        layer?.cornerCurve = .continuous
        if let size { pinSize(width: size, height: size) }
        iconView.translatesAutoresizingMaskIntoConstraints = false
        iconView.imageScaling = .scaleProportionallyDown
        iconView.image = HubTheme.symbolImage(symbol, size: symbolSize, weight: weight)
        iconView.contentTintColor = .secondaryLabelColor
        addSubview(iconView)
        iconView.pinCenter(in: self)
        setAccessibilityElement(true)
        setAccessibilityRole(.button)
    }

    required convenience init?(coder: NSCoder) { fatalError() }

    func setSymbol(_ name: String, size: CGFloat, weight: NSFont.Weight = .semibold) {
        iconView.image = HubTheme.symbolImage(name, size: size, weight: weight)
    }

    func resetHover() { isHovering = false }

    override var acceptsFirstResponder: Bool { false }
    override var canBecomeKeyView: Bool { false }
    /// Sized by its owner (fixed square or pinned to the card); never imposes a minimum window size.
    override var intrinsicContentSize: NSSize {
        NSSize(width: NSView.noIntrinsicMetric, height: NSView.noIntrinsicMetric)
    }

    override func accessibilityPerformPress() -> Bool {
        onClick?()
        return true
    }

    override func updateTrackingAreas() {
        super.updateTrackingAreas()
        if let hoverArea { removeTrackingArea(hoverArea) }
        let area = NSTrackingArea(
            rect: .zero, options: [.mouseEnteredAndExited, .activeAlways, .inVisibleRect], owner: self, userInfo: nil
        )
        addTrackingArea(area)
        hoverArea = area
    }

    override func mouseEntered(with event: NSEvent) { isHovering = true }
    override func mouseExited(with event: NSEvent) { isHovering = false }

    override func mouseDown(with event: NSEvent) {
        onClick?()
    }

    override func resetCursorRects() {
        addCursorRect(bounds, cursor: .pointingHand)
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        refreshAppearance()
    }

    private func refreshAppearance() {
        let dark = HubTheme.isDark(effectiveAppearance)
        effectiveAppearance.performAsCurrentDrawingAppearance {
            let alpha: CGFloat = isHovering ? (dark ? 0.14 : 0.08) : 0
            layer?.backgroundColor = (alpha > 0 ? NSColor.labelColor.withAlphaComponent(alpha) : .clear).cgColor
        }
    }
}

/// Floating, non-activating HUD pinned to the bottom-right corner of the screen that lists
/// every active incoming remote session (address, start time, duration, view/control mode).
/// It is informational only (no actions). Mouse clicks pass through to the app below unless
/// the list overflows, in which case the panel accepts scroll events so every row is reachable.
///
/// Collapse: the chevron in the header shrinks the card to a tiny pill (icon + session count) in the
/// same corner; clicking the pill expands the card again. The choice persists across sessions and
/// launches. Only the header strip (expanded) or the pill (collapsed) accept clicks; everything else
/// stays click-through so remote input and local work under the card are never blocked.
@MainActor
final class SessionPanelController: NSObject {
    static let panelWidth: CGFloat = 300
    static let edgeMargin: CGFloat = 12
    static let rowHeight: CGFloat = 42
    /// Rows shown before the list scrolls.
    static let maxVisibleRows = 6
    static let collapseControlSize: CGFloat = 22
    static let collapsedIconSize: CGFloat = 20
    /// Padding around the icon + count inside the collapsed pill.
    static let collapsedInsets = NSSize(width: 8, height: 7)
    static let collapsedSpacing: CGFloat = 6
    static let collapsedDefaultsKey = "SessionPanelCollapsed"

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
    private var mouseMonitor: Any?
    /// Pointer position used to decide whether the panel accepts clicks; tests pin it away from the panel.
    var mouseLocation: () -> NSPoint = { NSEvent.mouseLocation }

    // Collapse / expand
    private(set) var collapsed: Bool
    let header = HubTheme.makeStack([], orientation: .horizontal, alignment: .centerY, spacing: 8)
    let collapseControl = SessionPanelControl(
        size: collapseControlSize, cornerRadius: 6.5, symbol: "chevron.down", symbolSize: 10, weight: .bold
    )
    private let collapsedIcon = IconBadge(
        size: collapsedIconSize, cornerRadius: 6, symbol: "shield.lefthalf.filled",
        symbolSize: 10, symbolWeight: .semibold, tone: .accent
    )
    private let collapsedLabel = HubTheme.makeLabel("", size: 12, weight: .semibold, color: .secondaryLabelColor)
    private lazy var collapsedRow = HubTheme.makeStack(
        [collapsedIcon.view, collapsedLabel], orientation: .horizontal, alignment: .centerY, spacing: Self.collapsedSpacing
    )
    /// Invisible full-card button shown only while collapsed; clicking it expands the card.
    let pillControl = SessionPanelControl(cornerRadius: 12, symbol: "", symbolSize: 0)
    /// Edge constraints of the expanded stack / collapsed row; only the visible half is active.
    private var expandedConstraints: [NSLayoutConstraint] = []
    private var collapsedConstraints: [NSLayoutConstraint] = []

    init(host: HostController) {
        let engine = host.media
        media = engine
        viewers = { engine.connectedViewers() }
        collapsed = UserDefaults.standard.bool(forKey: Self.collapsedDefaultsKey)
        super.init()
        buildPanel()
    }

    /// Designated initializer for previews and tests.
    init(viewers: @escaping @MainActor () -> [ConnectedViewer]) {
        self.viewers = viewers
        collapsed = UserDefaults.standard.bool(forKey: Self.collapsedDefaultsKey)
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

        for view in [headerIcon.view, headerLabel, HubTheme.makeSpacer(priority: .init(1)), collapseControl] {
            header.addArrangedSubview(view)
        }
        let content = HubTheme.makeStack(
            [header, rowsContainer, moreLabel], orientation: .vertical, alignment: .width, spacing: 6
        )
        card.addSubview(content)
        // The hidden half's edge constraints are deactivated (not just hidden) so it never raises the
        // window's Auto Layout minimum size above the tiny pill.
        expandedConstraints = [
            content.leadingAnchor.constraint(equalTo: card.leadingAnchor, constant: 12),
            content.trailingAnchor.constraint(equalTo: card.trailingAnchor, constant: -12),
            content.topAnchor.constraint(equalTo: card.topAnchor, constant: 12),
            content.bottomAnchor.constraint(equalTo: card.bottomAnchor, constant: -12)
        ]
        card.addSubview(collapsedRow)
        collapsedConstraints = [
            collapsedRow.leadingAnchor.constraint(equalTo: card.leadingAnchor, constant: Self.collapsedInsets.width),
            collapsedRow.topAnchor.constraint(equalTo: card.topAnchor, constant: Self.collapsedInsets.height),
            collapsedRow.bottomAnchor.constraint(equalTo: card.bottomAnchor, constant: -Self.collapsedInsets.height)
        ]
        // The pill button spans the whole card so a click anywhere on the tiny region expands it.
        pillControl.isHidden = true
        card.addSubview(pillControl)
        pillControl.pinEdges(to: card)

        let root = ThemedView(translatesMask: true)
        panel.contentView = root
        root.addSubview(card)
        card.pinEdges(to: root, inset: 1)
        self.panel = panel

        collapseControl.onClick = { [weak self] in self?.setCollapsed(true) }
        pillControl.onClick = { [weak self] in self?.setCollapsed(false) }
        applyCollapsedState()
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
        if mouseMonitor == nil {
            // Mouse monitors need no Accessibility permission; they only tell us where the pointer is so
            // the panel can accept clicks on its controls and pass everything else through.
            mouseMonitor = NSEvent.addGlobalMonitorForEvents(matching: [.mouseMoved, .leftMouseDragged]) { [weak self] _ in
                MainActor.assumeIsolated { self?.updateMousePassthrough() }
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
        if let mouseMonitor {
            NSEvent.removeMonitor(mouseMonitor)
            self.mouseMonitor = nil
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

    // MARK: Collapse

    func setCollapsed(_ value: Bool) {
        guard collapsed != value else { return }
        collapsed = value
        UserDefaults.standard.set(value, forKey: Self.collapsedDefaultsKey)
        applyCollapsedState()
        layoutPanel()
        updateMousePassthrough()
    }

    private func applyCollapsedState() {
        let lang = AppLanguage.shared
        for constraint in expandedConstraints { constraint.isActive = !collapsed }
        for constraint in collapsedConstraints { constraint.isActive = collapsed }
        header.isHidden = collapsed
        rowsContainer.isHidden = collapsed
        collapsedRow.isHidden = !collapsed
        pillControl.isHidden = !collapsed
        collapseControl.accessibilityText = lang.sessionText(.sessionsCollapse)
        pillControl.accessibilityText = lang.sessionText(.sessionsExpand)
        pillControl.setAccessibilityHelp(lang.sessionText(.sessionsTitle))
    }

    // MARK: Rendering

    func refresh() {
        let lang = AppLanguage.shared
        applyCollapsedState()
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
        moreLabel.isHidden = collapsed || hiddenBelow <= 0
        if hiddenBelow > 0 {
            moreLabel.stringValue = lang.sessionText(.sessionsMore, ["count": "\(hiddenBelow)"])
        }
        headerLabel.stringValue = current.count == 1
            ? lang.sessionText(.sessionsCountOne, ["count": "1"])
            : lang.sessionText(.sessionsCountMany, ["count": "\(current.count)"])
        collapsedLabel.stringValue = "\(current.count)"
        pillControl.setAccessibilityValue("\(current.count)")

        guard !current.isEmpty else {
            if panel.isVisible { panel.orderOut(nil) }
            return
        }
        // Click-through except for the header (collapse chevron) and, for an overflowing list, the wheel events.
        layoutPanel()
        if !panel.isVisible { panel.orderFrontRegardless() }
        updateMousePassthrough()
    }

    /// Positive deltas scroll toward the oldest sessions, matching AppKit's scroll-wheel convention.
    private func scroll(by delta: CGFloat) {
        guard !collapsed, current.count > Self.maxVisibleRows else { return }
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

    /// Size of the collapsed pill for a session-count label of the given rendered width.
    static func collapsedSize(labelWidth: CGFloat) -> NSSize {
        NSSize(
            width: 2 + 2 * collapsedInsets.width + collapsedIconSize + collapsedSpacing + ceil(labelWidth),
            height: 2 + 2 * collapsedInsets.height + collapsedIconSize
        )
    }

    var collapsedSize: NSSize {
        let font = collapsedLabel.font ?? NSFont.systemFont(ofSize: 12, weight: .semibold)
        let width = (collapsedLabel.stringValue as NSString).size(withAttributes: [.font: font]).width
        return Self.collapsedSize(labelWidth: max(8, width))
    }

    /// Height of the card content for the currently rendered rows.
    var contentHeight: CGFloat {
        if collapsed { return collapsedSize.height }
        let header: CGFloat = 22
        let more: CGFloat = moreLabel.isHidden ? 0 : 6 + 14
        return header + 6 + rowsHeight.constant + more + 24 + 2
    }

    private func layoutPanel() {
        let screen = currentScreen()
        let visibleFrame = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1280, height: 800)
        let size = collapsed ? collapsedSize : NSSize(width: Self.panelWidth, height: contentHeight)
        let x = visibleFrame.maxX - size.width - Self.edgeMargin
        let y = visibleFrame.minY + Self.edgeMargin
        panel.setFrame(NSRect(x: x, y: y, width: size.width, height: size.height), display: false)
    }

    // MARK: Click-through

    /// Screen rect that accepts clicks: the whole pill while collapsed, the header strip (chevron) while expanded.
    private func interactiveScreenRect() -> NSRect {
        let view = collapsed ? pillControl : header
        guard !view.isHiddenOrHasHiddenAncestor, let window = view.window else { return .zero }
        return window.convertToScreen(view.convert(view.bounds, to: nil))
    }

    func updateMousePassthrough() {
        guard !current.isEmpty, panel.isVisible else { return }
        let interactive: Bool
        if collapsed || current.count > Self.maxVisibleRows {
            // The pill is always a click target; an overflowing list needs the wheel everywhere on the card.
            interactive = collapsed ? interactiveScreenRect().insetBy(dx: -2, dy: -2).contains(mouseLocation()) : true
        } else {
            interactive = interactiveScreenRect().insetBy(dx: -4, dy: -6).contains(mouseLocation())
        }
        if panel.ignoresMouseEvents == interactive {
            panel.ignoresMouseEvents = !interactive
        }
        if !interactive {
            collapseControl.resetHover()
            pillControl.resetHover()
        }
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
