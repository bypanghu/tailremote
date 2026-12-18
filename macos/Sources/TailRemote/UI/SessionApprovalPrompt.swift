import AppKit

/// Floating panel for a session approval request. It can take keyboard focus without
/// activating the app, and never answers itself: Return/Enter is swallowed (there is no
/// default button) and Escape counts as Reject.
final class ApprovalPromptPanel: NSPanel {
    override var canBecomeKey: Bool { true }
    override var canBecomeMain: Bool { false }
    var onCancel: (() -> Void)?

    private static func isReturn(_ event: NSEvent) -> Bool {
        switch event.charactersIgnoringModifiers {
        case "\r", "\n", "\u{0003}": true
        default: false
        }
    }

    override func keyDown(with event: NSEvent) {
        if Self.isReturn(event) { return }
        if event.charactersIgnoringModifiers == "\u{1b}" {
            onCancel?()
            return
        }
        super.keyDown(with: event)
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if Self.isReturn(event) { return true }
        return super.performKeyEquivalent(with: event)
    }
}

/// One pending approval request shown to the local user.
@MainActor
final class SessionApprovalPrompt {
    let id: UUID
    let window: ApprovalPromptPanel
    let rejectButton = ModernButton(variant: .primary, compact: false)
    let allowButton = ModernButton(variant: .secondary, compact: false)
    private let addressLabel = HubTheme.makeLabel("", size: 14, weight: .medium, monospaced: true)
    private let timeoutLabel = HubTheme.makeLabel("", size: 11.5, color: .secondaryLabelColor)
    private let armDelay: TimeInterval
    private let expiryGrace: TimeInterval
    private let deadline: Date
    private var timer: Timer?
    private var finished = false
    private var expired = false
    private var closeObserver: NSObjectProtocol?
    /// Called exactly once: `true`/`false` when answered, `nil` when dismissed without an answer.
    private let onFinish: ((Bool?) -> Void)

    static let width: CGFloat = 380
    static let spacing: CGFloat = 16

    init(
        request: SessionApprovalRequest,
        timeout: TimeInterval,
        armDelay: TimeInterval,
        expiryGrace: TimeInterval,
        onFinish: @escaping (Bool?) -> Void
    ) {
        self.id = request.id
        self.armDelay = armDelay
        self.expiryGrace = expiryGrace
        self.deadline = Date().addingTimeInterval(timeout)
        self.onFinish = onFinish
        self.window = ApprovalPromptPanel(
            contentRect: .zero,
            styleMask: [.nonactivatingPanel, .borderless, .fullSizeContentView],
            backing: .buffered,
            defer: false
        )
        buildContent(address: request.address)
        configureWindow()
    }

    var addressText: String { addressLabel.stringValue }
    var timeoutText: String { timeoutLabel.stringValue }
    var isFinished: Bool { finished }
    /// True once the countdown reached zero; the host's timer is the authority from then on.
    var isExpired: Bool { expired }

    private func buildContent(address: String) {
        let lang = AppLanguage.shared
        let card = ThemedView(style: .panelSurface)
        card.layer?.cornerRadius = 14
        card.layer?.cornerCurve = .continuous
        card.layer?.borderWidth = 1
        card.layer?.masksToBounds = true

        let badge = IconBadge(
            size: 36, cornerRadius: 10, symbol: "shield.lefthalf.filled",
            symbolSize: 16, symbolWeight: .semibold, tone: .warningStrong
        )
        let title = HubTheme.makeLabel(lang.sessionText(.approvalTitle), size: 15, weight: .semibold)
        let message = HubTheme.makeLabel(lang.sessionText(.approvalMessage), size: 12.5, color: .secondaryLabelColor, singleLine: false)
        message.preferredMaxLayoutWidth = Self.width - Self.spacing * 2 - 36 - 12
        let heading = HubTheme.makeStack([title, message], orientation: .vertical, alignment: .leading, spacing: 3)
        let header = HubTheme.makeStack([badge.view, heading], orientation: .horizontal, alignment: .centerY, spacing: 12)

        let fromLabel = HubTheme.makeLabel(lang.sessionText(.approvalFrom), size: 11.5, weight: .semibold, color: .secondaryLabelColor)
        fromLabel.setContentCompressionResistancePriority(.required, for: .horizontal)
        addressLabel.stringValue = address
        addressLabel.lineBreakMode = .byTruncatingMiddle
        addressLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        addressLabel.toolTip = address
        let addressRow = HubTheme.makeStack([fromLabel, addressLabel], orientation: .horizontal, alignment: .centerY, spacing: 10)
        let addressBox = ThemedView(style: .fill(.labelColor, lightAlpha: 0.05, darkAlpha: 0.07))
        addressBox.layer?.cornerRadius = 8
        addressBox.layer?.cornerCurve = .continuous
        addressBox.addSubview(addressRow)
        addressRow.pinEdges(to: addressBox, horizontal: 12, vertical: 8)

        let hint = HubTheme.makeLabel(lang.sessionText(.approvalHint), size: 11.5, color: .secondaryLabelColor, singleLine: false)
        hint.preferredMaxLayoutWidth = Self.width - Self.spacing * 2

        let titles = [lang.sessionText(.approvalReject), lang.sessionText(.approvalAllow)]
        rejectButton.configure(title: titles[0])
        allowButton.configure(title: titles[1])
        let unifiedWidth = rejectButton.setStableWidth(forTitles: titles, minWidth: 96)
        allowButton.setStableWidth(forTitles: titles, minWidth: unifiedWidth)
        rejectButton.activatesOnReturn = false
        allowButton.activatesOnReturn = false
        rejectButton.onClick = { [weak self] in self?.resolve(false) }
        allowButton.onClick = { [weak self] in self?.resolve(true) }
        allowButton.isEnabled = armDelay <= 0

        let buttons = HubTheme.makeStack(
            [HubTheme.makeSpacer(minWidth: 8, priority: .init(1)), rejectButton, allowButton],
            orientation: .horizontal, alignment: .centerY, spacing: 8
        )
        let content = HubTheme.makeStack(
            [header, addressBox, hint, timeoutLabel, buttons],
            orientation: .vertical, alignment: .width, spacing: 10
        )
        card.addSubview(content)
        content.pinEdges(to: card, inset: Self.spacing)
        card.widthAnchor.constraint(equalToConstant: Self.width).isActive = true

        let root = ThemedView(translatesMask: true)
        root.addSubview(card)
        card.pinCenter(in: root)
        let size = card.fittingSize
        window.contentView = root
        window.setContentSize(NSSize(width: size.width + 2, height: size.height + 2))
    }

    private func configureWindow() {
        window.title = AppLanguage.shared.sessionText(.approvalTitle)
        window.titleVisibility = .hidden
        window.isFloatingPanel = true
        window.level = .floating
        window.hidesOnDeactivate = false
        window.becomesKeyOnlyIfNeeded = false
        window.isMovableByWindowBackground = true
        window.isReleasedWhenClosed = false
        window.isRestorable = false
        window.hasShadow = true
        window.backgroundColor = .clear
        window.isOpaque = false
        window.animationBehavior = .utilityWindow
        window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        // Local-only consent UI: never include the prompt (or the address it shows) in screen capture.
        window.sharingType = .none
        window.defaultButtonCell = nil
        window.onCancel = { [weak self] in self?.resolve(false) }
        closeObserver = NotificationCenter.default.addObserver(
            forName: NSWindow.willCloseNotification, object: window, queue: .main
        ) { [weak self] _ in
            MainActor.assumeIsolated {
                // A prompt that goes away without an answer is a rejection, never an approval.
                self?.resolve(false)
            }
        }
    }

    func show() {
        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(rejectButton)
        timer = Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        tick()
        guard armDelay > 0 else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + armDelay) { [weak self] in
            guard let self, !self.finished else { return }
            self.allowButton.isEnabled = true
        }
    }

    private func tick() {
        guard !finished, !expired else { return }
        let remaining = max(0, deadline.timeIntervalSinceNow)
        let seconds = Int(remaining.rounded(.up))
        timeoutLabel.stringValue = AppLanguage.shared.sessionText(.approvalTimeout, ["n": "\(seconds)"])
        timeoutLabel.textColor = seconds <= 10 ? .systemOrange : .secondaryLabelColor
        if remaining <= 0 { expire() }
    }

    /// The countdown ran out. The host's own timer decides the outcome (it reports a timeout
    /// rather than a rejection), so this only locks the prompt and waits for `end(id:)`.
    /// If the host never follows up, the prompt goes away silently after the grace period.
    private func expire() {
        expired = true
        timer?.invalidate()
        timer = nil
        allowButton.isEnabled = false
        rejectButton.isEnabled = false
        timeoutLabel.stringValue = AppLanguage.shared.sessionText(.approvalExpired)
        timeoutLabel.textColor = .secondaryLabelColor
        DispatchQueue.main.asyncAfter(deadline: .now() + max(0, expiryGrace)) { [weak self] in
            guard let self, self.expired, !self.finished else { return }
            self.dismiss()
        }
    }

    /// Answers the prompt. Safe to call repeatedly; only the first answer counts.
    /// After the countdown ran out the host timer owns the outcome, so this only dismisses.
    func resolve(_ allow: Bool) {
        if expired {
            dismiss()
            return
        }
        finish(allow)
    }

    /// Closes the prompt without answering (the request is no longer pending).
    func dismiss() {
        finish(nil)
    }

    private func finish(_ answer: Bool?) {
        guard !finished else { return }
        finished = true
        timer?.invalidate()
        timer = nil
        if let closeObserver {
            NotificationCenter.default.removeObserver(closeObserver)
            self.closeObserver = nil
        }
        window.onCancel = nil
        window.orderOut(nil)
        onFinish(answer)
    }
}

/// Shows one floating Allow / Reject prompt per pending remote session request.
///
/// Defaults to deny: Reject is the focused button, Return/Enter never approves, Allow
/// ignores input for a short arming delay, and an unanswered prompt locks at the host's
/// timeout so the host (not the UI) reports the request as timed out.
@MainActor
final class SessionApprovalPromptController {
    /// Mirrors `HostController.waitForSessionApproval` so the countdown matches the host's timer.
    nonisolated static let hostTimeout: TimeInterval = 45

    /// Seconds the prompt stays answerable; must not exceed the host's approval timeout.
    var timeout: TimeInterval
    /// Seconds before Allow accepts input, so an accidental click cannot approve a request.
    var allowArmDelay: TimeInterval
    /// Seconds an expired prompt lingers waiting for the host to end the request.
    var expiryGrace: TimeInterval

    private var prompts: [UUID: SessionApprovalPrompt] = [:]

    init(
        timeout: TimeInterval = SessionApprovalPromptController.hostTimeout,
        allowArmDelay: TimeInterval = 1.0,
        expiryGrace: TimeInterval = 5
    ) {
        self.timeout = timeout
        self.allowArmDelay = allowArmDelay
        self.expiryGrace = expiryGrace
    }

    var pendingIDs: [UUID] {
        prompts.keys.sorted { $0.uuidString < $1.uuidString }
    }

    func prompt(for id: UUID) -> SessionApprovalPrompt? {
        prompts[id]
    }

    var visibleWindows: [NSWindow] {
        prompts.values.map(\.window).sorted { $0.frame.minY > $1.frame.minY }
    }

    func present(_ request: SessionApprovalRequest, respond: @escaping @MainActor (Bool) -> Void) {
        guard prompts[request.id] == nil else { return }
        let prompt = SessionApprovalPrompt(
            request: request, timeout: timeout, armDelay: allowArmDelay, expiryGrace: expiryGrace
        ) { [weak self, id = request.id] answer in
            self?.prompts.removeValue(forKey: id)
            self?.relayout()
            if let answer { respond(answer) }
        }
        prompts[request.id] = prompt
        prompt.show()
        relayout()
    }

    /// The host no longer considers this request pending: dismiss it without answering.
    func end(id: UUID) {
        prompts.removeValue(forKey: id)?.dismiss()
        relayout()
    }

    func endAll() {
        for id in pendingIDs { end(id: id) }
    }

    /// Centers the stack of prompts horizontally and slightly above the middle of the screen with the mouse.
    private func relayout() {
        let ordered = prompts.values.sorted { $0.id.uuidString < $1.id.uuidString }
        guard let first = ordered.first else { return }
        let mouse = NSEvent.mouseLocation
        let screen = first.window.screen
            ?? NSScreen.screens.first { $0.frame.contains(mouse) }
            ?? NSScreen.main
        let visible = screen?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1280, height: 800)
        let gap: CGFloat = 16
        let total = ordered.reduce(CGFloat(0)) { $0 + $1.window.frame.height } + CGFloat(ordered.count - 1) * gap
        var top = visible.midY + total / 2 + visible.height * 0.08
        for prompt in ordered {
            let size = prompt.window.frame.size
            prompt.window.setFrameOrigin(NSPoint(x: visible.midX - size.width / 2, y: top - size.height))
            top -= size.height + gap
        }
    }
}
