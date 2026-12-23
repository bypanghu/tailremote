import AppKit
import XCTest
@testable import TailRemote

/// Local security UI: Settings › Security tab, the Allow / Reject approval prompt,
/// the active-sessions panel, and the localized strings they rely on.
@MainActor
final class SessionSecurityUITests: XCTestCase {
    private static var didFinishLaunching = false
    private var initialWindowIDs: Set<ObjectIdentifier> = []
    private var savedLanguage: String?
    private var savedSecurity: [String: Any?] = [:]

    override func setUp() async throws {
        try await super.setUp()
        let app = NSApplication.shared
        if !Self.didFinishLaunching {
            app.setActivationPolicy(.accessory)
            app.finishLaunching()
            Self.didFinishLaunching = true
        }
        initialWindowIDs = Set(NSApp.windows.map { ObjectIdentifier($0) })
        savedLanguage = AppLanguage.shared.overrideCode
        AppLanguage.shared.overrideCode = "en"
        for key in ["SessionRequireApproval", "SessionLockOnDisconnect", SessionPanelController.collapsedDefaultsKey] {
            savedSecurity[key] = UserDefaults.standard.object(forKey: key)
        }
        UserDefaults.standard.set(false, forKey: SessionPanelController.collapsedDefaultsKey)
    }

    override func tearDown() async throws {
        for window in NSApp.windows where !initialWindowIDs.contains(ObjectIdentifier(window)) {
            window.orderOut(nil)
        }
        for (key, value) in savedSecurity {
            if let value { UserDefaults.standard.set(value, forKey: key) } else { UserDefaults.standard.removeObject(forKey: key) }
        }
        AppLanguage.shared.overrideCode = savedLanguage
        try await super.tearDown()
    }

    // MARK: Helpers

    private func keyEvent(_ characters: String, keyCode: UInt16, window: NSWindow) -> NSEvent {
        NSEvent.keyEvent(
            with: .keyDown, location: .zero, modifierFlags: [], timestamp: ProcessInfo.processInfo.systemUptime,
            windowNumber: window.windowNumber, context: nil, characters: characters,
            charactersIgnoringModifiers: characters, isARepeat: false, keyCode: keyCode
        )!
    }

    private func spinRunloop(_ seconds: TimeInterval) {
        RunLoop.main.run(until: Date(timeIntervalSinceNow: seconds))
    }

    private func textFields(in view: NSView) -> [NSTextField] {
        var result: [NSTextField] = []
        if let field = view as? NSTextField { result.append(field) }
        for sub in view.subviews { result.append(contentsOf: textFields(in: sub)) }
        return result
    }

    /// Text of the fields that are actually on screen (skips hidden subtrees such as collapsed session rows).
    private func visibleStrings(in view: NSView) -> [String] {
        guard !view.isHidden else { return [] }
        var result: [String] = []
        if let field = view as? NSTextField { result.append(field.stringValue) }
        for sub in view.subviews { result.append(contentsOf: visibleStrings(in: sub)) }
        return result
    }

    private func strings(in view: NSView) -> [String] {
        textFields(in: view).map(\.stringValue)
    }

    private func makeModel() -> HubViewModel {
        HubViewModel(
            host: HostController(),
            onSyncTailnet: { _ in },
            onOpenPeer: { _ in },
            onPeersUpdated: { _ in },
            readRecent: { [:] }
        )
    }

    // MARK: Strings

    func testEveryLanguageProvidesAllSessionAndSecurityStrings() {
        let rejectTranslations: [String: String] = [
            "en": "Reject", "zh-Hans": "拒绝", "zh-Hant": "拒絕", "ja": "拒否", "ko": "거부",
            "de": "Ablehnen", "fr": "Refuser", "es": "Rechazar", "pt": "Recusar",
        ]
        let expiredTranslations: [String: String] = [
            "en": "Request expired", "zh-Hans": "请求已超时", "zh-Hant": "請求已逾時", "ja": "リクエストは期限切れになりました",
            "ko": "요청이 만료되었습니다", "de": "Anfrage abgelaufen", "fr": "Demande expirée",
            "es": "Solicitud expirada", "pt": "Solicitação expirada",
        ]
        XCTAssertEqual(Set(AppLanguage.strings.keys), Set(rejectTranslations.keys))
        XCTAssertEqual(AppLanguage.sessionTextCount, AppLanguage.SessionText.sessionsExpand.rawValue + 1)
        XCTAssertNil(AppLanguage.SessionText(rawValue: AppLanguage.sessionTextCount), "sessionTextCount must match the enum")
        XCTAssertNil(AppLanguage.SettingsText(rawValue: AppLanguage.SettingsText.securityGrantAccess.rawValue + 1))

        for (code, reject) in rejectTranslations {
            AppLanguage.shared.overrideCode = code
            // Probing the last entries proves each parallel table has the full length.
            XCTAssertEqual(AppLanguage.shared.sessionText(.approvalReject), reject, code)
            XCTAssertEqual(AppLanguage.shared.sessionText(.approvalExpired), expiredTranslations[code]!, code)
            XCTAssertTrue(AppLanguage.shared.sessionText(.approvalTimeout, ["n": "9"]).contains("9"), code)
            let more = AppLanguage.shared.sessionText(.sessionsMore, ["count": "2"])
            XCTAssertTrue(more.contains("2") && !more.contains("{count}"), "\(code): \(more)")
            for raw in 0...AppLanguage.SettingsText.securityGrantAccess.rawValue {
                XCTAssertFalse(AppLanguage.shared.settingsText(AppLanguage.SettingsText(rawValue: raw)!).isEmpty, "\(code) settings[\(raw)]")
            }
            let filled: [AppLanguage.SessionText: [String: String]] = [
                .approvalTimeout: ["n": "9"], .sessionsCountOne: ["count": "1"], .sessionsCountMany: ["count": "2"],
                .sessionsSince: ["time": "10:00"], .sessionsDuration: ["duration": "1:00"], .sessionsMore: ["count": "1"],
            ]
            for raw in 0..<AppLanguage.sessionTextCount {
                let key = AppLanguage.SessionText(rawValue: raw)!
                let text = AppLanguage.shared.sessionText(key, filled[key] ?? [:])
                XCTAssertFalse(text.isEmpty, "\(code) session[\(raw)]")
                XCTAssertFalse(text.contains("{"), "unfilled placeholder in \(code) session[\(raw)]: \(text)")
            }
        }
    }

    func testSettingsSecurityCopyMentionsAccessibilityAndAfterLastViewer() {
        let help = AppLanguage.shared.settingsText(.securityLockHelp)
        XCTAssertTrue(help.contains("Accessibility"), help)
        XCTAssertTrue(help.contains("last remote viewer"), help)
        XCTAssertTrue(AppLanguage.shared.settingsText(.securityLockNeedsAccess).contains("Accessibility"))
    }

    // MARK: Settings › Security tab

    func testSecurityTabTogglesHostSettingsAndWarnsWithoutAccessibility() {
        let host = HostController()
        let model = makeModel()
        let vc = SettingsViewController(model: model)
        _ = vc.view
        let tabs = vc.tabControl
        XCTAssertEqual(tabs.selectedSegment, SettingsViewController.Tab.general.rawValue)
        XCTAssertTrue(vc.securityPane.view.isHidden)
        XCTAssertFalse(vc.generalPane.isHidden)
        XCTAssertEqual(tabs.label(forSegment: 1), "Security")

        tabs.selectedSegment = SettingsViewController.Tab.security.rawValue
        XCTAssertTrue(tabs.sendAction(tabs.action, to: tabs.target))
        XCTAssertFalse(vc.securityPane.view.isHidden)
        XCTAssertTrue(vc.generalPane.isHidden)
        vc.view.layoutSubtreeIfNeeded()
        XCTAssertGreaterThan(vc.preferredContentSize.width, 300)

        let approval = vc.securityPane.requireApprovalCheckbox
        let lock = vc.securityPane.lockOnDisconnectCheckbox
        XCTAssertEqual(approval.state, .off)
        approval.state = .on
        XCTAssertTrue(approval.sendAction(approval.action, to: approval.target))
        XCTAssertTrue(model.requireApproval)
        lock.state = .on
        XCTAssertTrue(lock.sendAction(lock.action, to: lock.target))
        XCTAssertTrue(model.lockOnDisconnect)

        // Persistence is owned by HostController.sessionSecurity's didSet.
        XCTAssertTrue(UserDefaults.standard.bool(forKey: "SessionRequireApproval"))
        XCTAssertTrue(UserDefaults.standard.bool(forKey: "SessionLockOnDisconnect"))

        // Locking relies on the Accessibility permission; say so when it is missing.
        model.accessibility = false
        tabs.selectedSegment = SettingsViewController.Tab.general.rawValue
        XCTAssertTrue(tabs.sendAction(tabs.action, to: tabs.target))
        tabs.selectedSegment = SettingsViewController.Tab.security.rawValue
        XCTAssertTrue(tabs.sendAction(tabs.action, to: tabs.target))
        XCTAssertFalse(vc.securityPane.lockWarning.isHidden)
        XCTAssertFalse(vc.securityPane.grantButton.isHidden)
        model.accessibility = true
        tabs.selectedSegment = SettingsViewController.Tab.general.rawValue
        XCTAssertTrue(tabs.sendAction(tabs.action, to: tabs.target))
        tabs.selectedSegment = SettingsViewController.Tab.security.rawValue
        XCTAssertTrue(tabs.sendAction(tabs.action, to: tabs.target))
        XCTAssertTrue(vc.securityPane.lockWarning.isHidden)
        XCTAssertTrue(vc.securityPane.grantButton.isHidden)

        approval.state = .off
        XCTAssertTrue(approval.sendAction(approval.action, to: approval.target))
        lock.state = .off
        XCTAssertTrue(lock.sendAction(lock.action, to: lock.target))
        XCTAssertFalse(host.sessionSecurity.requireApproval)
        XCTAssertFalse(host.sessionSecurity.lockOnDisconnect)
    }

    // MARK: Approval prompt

    func testApprovalPromptDefaultsToRejectAndNeverApprovesOnReturn() throws {
        let controller = SessionApprovalPromptController(timeout: 60, allowArmDelay: 0, expiryGrace: 60)
        var answers: [Bool] = []
        let request = SessionApprovalRequest(id: UUID(), address: "100.64.12.34")
        controller.present(request) { answers.append($0) }

        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        let window = prompt.window
        XCTAssertEqual(controller.pendingIDs, [request.id])
        XCTAssertTrue(window.isVisible)
        XCTAssertEqual(window.level, .floating)
        XCTAssertEqual(window.sharingType, .none, "consent UI must stay out of screen capture")
        XCTAssertTrue(window.styleMask.contains(.nonactivatingPanel))
        XCTAssertNil(window.defaultButtonCell, "no default button: Return must not approve")
        XCTAssertEqual(window.frame.width, SessionApprovalPrompt.width + 2, accuracy: 1)
        XCTAssertGreaterThan(window.frame.height, 140, "prompt content must fit its window")
        XCTAssertEqual(prompt.addressText, "100.64.12.34")
        XCTAssertTrue(prompt.timeoutText.hasSuffix("60s") || prompt.timeoutText.hasSuffix("59s"), prompt.timeoutText)
        XCTAssertTrue(window.firstResponder === prompt.rejectButton, "Reject is the focused default")
        XCTAssertTrue(prompt.allowButton.isEnabled)
        XCTAssertTrue(prompt.rejectButton.isEnabled)

        let returned = keyEvent("\r", keyCode: 36, window: window)
        let enter = keyEvent("\u{0003}", keyCode: 76, window: window)
        // Return at the window level (default-button path and responder chain) is swallowed.
        XCTAssertTrue(window.performKeyEquivalent(with: returned))
        window.keyDown(with: returned)
        window.keyDown(with: enter)
        // Return/Enter on either focused button is swallowed too.
        prompt.rejectButton.keyDown(with: returned)
        prompt.allowButton.keyDown(with: returned)
        prompt.allowButton.keyDown(with: enter)
        XCTAssertTrue(answers.isEmpty, "Return/Enter must never answer the prompt")
        XCTAssertFalse(prompt.isFinished)

        // Escape is an explicit, safe rejection.
        window.keyDown(with: keyEvent("\u{1b}", keyCode: 53, window: window))
        XCTAssertEqual(answers, [false])
        XCTAssertTrue(prompt.isFinished)
        XCTAssertFalse(window.isVisible)
        XCTAssertTrue(controller.pendingIDs.isEmpty)
    }

    func testApprovalPromptAllowRequiresExplicitSpaceOrClick() throws {
        let controller = SessionApprovalPromptController(timeout: 60, allowArmDelay: 0, expiryGrace: 60)
        var answers: [Bool?] = []
        let request = SessionApprovalRequest(id: UUID(), address: "fd7a:115c:a1e0::1")
        controller.present(request) { answers.append($0) }
        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        XCTAssertEqual(prompt.addressText, "fd7a:115c:a1e0::1")

        prompt.allowButton.keyDown(with: keyEvent(" ", keyCode: 49, window: prompt.window))
        XCTAssertEqual(answers, [true])

        // Clicking the Reject button rejects.
        let second = SessionApprovalRequest(id: UUID(), address: "10.1.2.3")
        controller.present(second) { answers.append($0) }
        let reject = try XCTUnwrap(controller.prompt(for: second.id))
        XCTAssertTrue(reject.rejectButton.accessibilityPerformPress())
        XCTAssertEqual(answers, [true, false])
    }

    func testApprovalPromptAllowIsArmedAfterADelay() throws {
        let controller = SessionApprovalPromptController(timeout: 60, allowArmDelay: 0.4, expiryGrace: 60)
        var answers: [Bool?] = []
        let request = SessionApprovalRequest(id: UUID(), address: "1.2.3.4")
        controller.present(request) { answers.append($0) }
        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        XCTAssertFalse(prompt.allowButton.isEnabled, "Allow must not accept an immediate click-through")
        XCTAssertTrue(prompt.rejectButton.isEnabled)
        XCTAssertFalse(prompt.allowButton.accessibilityPerformPress(), "a disabled Allow ignores presses")
        prompt.allowButton.keyDown(with: keyEvent(" ", keyCode: 49, window: prompt.window))
        XCTAssertTrue(answers.isEmpty)
        spinRunloop(0.6)
        XCTAssertTrue(prompt.allowButton.isEnabled)
        XCTAssertTrue(prompt.allowButton.accessibilityPerformPress())
        XCTAssertEqual(answers, [true])
    }

    func testApprovalPromptExpiryLeavesTheOutcomeToTheHostTimer() throws {
        let controller = SessionApprovalPromptController(timeout: 1, allowArmDelay: 0, expiryGrace: 60)
        var answers: [Bool?] = []
        let request = SessionApprovalRequest(id: UUID(), address: "5.6.7.8")
        controller.present(request) { answers.append($0) }
        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        spinRunloop(1.6)
        XCTAssertTrue(prompt.isExpired)
        XCTAssertTrue(answers.isEmpty, "expiry must not answer; the host timer decides (timeout, not denied)")
        XCTAssertFalse(prompt.allowButton.isEnabled)
        XCTAssertFalse(prompt.rejectButton.isEnabled)
        XCTAssertEqual(prompt.timeoutText, "Request expired")
        XCTAssertTrue(prompt.window.isVisible)
        XCTAssertFalse(prompt.allowButton.accessibilityPerformPress())
        XCTAssertFalse(prompt.rejectButton.accessibilityPerformPress())
        prompt.window.keyDown(with: keyEvent("\u{1b}", keyCode: 53, window: prompt.window))
        XCTAssertTrue(answers.isEmpty)

        // The host ends the request: the prompt goes away without an answer.
        controller.end(id: request.id)
        XCTAssertTrue(prompt.isFinished)
        XCTAssertFalse(prompt.window.isVisible)
        XCTAssertTrue(answers.isEmpty)
        XCTAssertTrue(controller.pendingIDs.isEmpty)
    }

    func testExpiredPromptDismissesItselfAfterGracePeriod() throws {
        let controller = SessionApprovalPromptController(timeout: 0.2, allowArmDelay: 0, expiryGrace: 0.3)
        var answers: [Bool?] = []
        let request = SessionApprovalRequest(id: UUID(), address: "9.9.9.9")
        controller.present(request) { answers.append($0) }
        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        spinRunloop(1.2)
        XCTAssertTrue(prompt.isFinished)
        XCTAssertFalse(prompt.window.isVisible)
        XCTAssertTrue(answers.isEmpty)
    }

    func testEndingAPendingRequestDismissesWithoutAnswering() throws {
        let controller = SessionApprovalPromptController(timeout: 60, allowArmDelay: 0, expiryGrace: 60)
        var answers: [Bool?] = []
        let request = SessionApprovalRequest(id: UUID(), address: "8.8.8.8")
        controller.present(request) { answers.append($0) }
        let prompt = try XCTUnwrap(controller.prompt(for: request.id))
        XCTAssertTrue(prompt.window.isVisible)
        controller.end(id: request.id)
        XCTAssertTrue(prompt.isFinished)
        XCTAssertFalse(prompt.window.isVisible)
        XCTAssertTrue(answers.isEmpty, "end(id:) must not resume the host continuation")
        controller.end(id: request.id)
    }

    func testDuplicateAndSimultaneousPrompts() throws {
        let controller = SessionApprovalPromptController(timeout: 60, allowArmDelay: 0, expiryGrace: 60)
        var answers: [Bool?] = []
        let first = SessionApprovalRequest(id: UUID(), address: "1.1.1.1")
        controller.present(first) { answers.append($0) }
        controller.present(first) { answers.append($0) }
        XCTAssertEqual(controller.pendingIDs.count, 1)
        let second = SessionApprovalRequest(id: UUID(), address: "2.2.2.2")
        controller.present(second) { answers.append($0) }
        XCTAssertEqual(controller.pendingIDs.count, 2)
        let frames = controller.visibleWindows.map(\.frame)
        XCTAssertEqual(frames.count, 2)
        XCTAssertNotEqual(frames[0].minY, frames[1].minY, "simultaneous prompts stack without overlapping")
        XCTAssertEqual(frames[0].midX, frames[1].midX, accuracy: 1)
        controller.endAll()
        XCTAssertTrue(controller.pendingIDs.isEmpty)
        XCTAssertTrue(answers.isEmpty)
    }

    // MARK: Sessions panel

    func testSessionsPanelListsEveryViewerAndAnchorsBottomRight() throws {
        var fixtures: [ConnectedViewer] = []
        let panelController = SessionPanelController(viewers: { fixtures })
        panelController.mouseLocation = { NSPoint(x: -10_000, y: -10_000) }
        let window = try XCTUnwrap(panelController.panel)
        XCTAssertTrue(window.styleMask.contains(.nonactivatingPanel))
        XCTAssertFalse(window.canBecomeKey)
        XCTAssertFalse(window.canBecomeMain)
        XCTAssertEqual(window.level, .floating)
        XCTAssertEqual(window.sharingType, .none, "session details must stay out of screen capture")
        XCTAssertEqual(window.collectionBehavior.intersection([.canJoinAllSpaces, .fullScreenAuxiliary]), [.canJoinAllSpaces, .fullScreenAuxiliary])

        panelController.refresh()
        XCTAssertFalse(window.isVisible)

        let older = Date().addingTimeInterval(-75)
        fixtures = [
            ConnectedViewer(id: "a", address: "100.64.12.34", connectedAt: older, mode: .control),
            ConnectedViewer(id: "b", address: "192.168.1.20", connectedAt: Date(), mode: .view),
        ]
        panelController.refresh()
        XCTAssertTrue(window.isVisible)
        XCTAssertEqual(panelController.current.map(\.id), ["a", "b"])
        XCTAssertTrue(window.ignoresMouseEvents, "short lists stay click-through")
        XCTAssertEqual(window.frame.width, SessionPanelController.panelWidth, accuracy: 1)

        let screen = try XCTUnwrap(NSScreen.screens.first { $0.frame.contains(window.frame) } ?? NSScreen.main)
        let visible = screen.visibleFrame
        XCTAssertEqual(window.frame.maxX, visible.maxX - SessionPanelController.edgeMargin, accuracy: 1)
        XCTAssertEqual(window.frame.minY, visible.minY + SessionPanelController.edgeMargin, accuracy: 1)

        window.contentView?.layoutSubtreeIfNeeded()
        let texts = strings(in: window.contentView!)
        XCTAssertTrue(texts.contains("100.64.12.34"))
        XCTAssertTrue(texts.contains("192.168.1.20"))
        XCTAssertTrue(texts.contains("Controlling"))
        XCTAssertTrue(texts.contains("Viewing"))
        XCTAssertTrue(texts.contains("2 active sessions"), texts.description)
        XCTAssertTrue(texts.contains { $0.contains("Since ") && $0.contains("Connected for 1:1") }, texts.description)

        fixtures = [fixtures[0]]
        panelController.refresh()
        XCTAssertEqual(strings(in: window.contentView!).filter { $0.contains("active session") }, ["1 active session"])
        XCTAssertFalse(strings(in: window.contentView!).contains("192.168.1.20"))

        fixtures = []
        panelController.refresh()
        XCTAssertFalse(window.isVisible)
    }

    func testSessionsPanelScrollsToOverflowRowsWithoutActivating() throws {
        let many = (0..<8).map { index in
            ConnectedViewer(id: "s\(index)", address: "10.0.0.\(index + 1)", connectedAt: Date().addingTimeInterval(Double(-index)), mode: index % 2 == 0 ? .control : .view)
        }
        let panelController = SessionPanelController(viewers: { many })
        let window = try XCTUnwrap(panelController.panel)
        panelController.refresh()
        XCTAssertTrue(window.isVisible)
        XCTAssertFalse(window.ignoresMouseEvents, "an overflowing list must accept scroll events")
        XCTAssertEqual(panelController.scrollOffset, 0)
        window.contentView?.layoutSubtreeIfNeeded()
        XCTAssertEqual(panelController.moreLabel.stringValue, "+2 more")
        XCTAssertFalse(panelController.moreLabel.isHidden)
        XCTAssertEqual(strings(in: window.contentView!).filter { $0.hasPrefix("10.0.0.") }.count, 8, "every session has a row")

        // Scrolling "down" (negative delta) reveals the newest sessions and runs the hint down.
        let down = scrollEvent(deltaY: -500)
        window.scrollWheel(with: down)
        XCTAssertEqual(panelController.scrollOffset, 2 * SessionPanelController.rowHeight, accuracy: 0.5)
        XCTAssertTrue(panelController.moreLabel.isHidden, "hint disappears once the last row is reachable")
        XCTAssertFalse(window.canBecomeKey)
        XCTAssertFalse(window.isKeyWindow || window.isMainWindow, "scrolling must not focus the panel")

        // Clamped at the top when scrolling back.
        window.scrollWheel(with: scrollEvent(deltaY: 10_000))
        XCTAssertEqual(panelController.scrollOffset, 0)
        XCTAssertFalse(panelController.moreLabel.isHidden)
    }

    // MARK: Sessions panel collapse

    private func screenRect(_ view: NSView) -> NSRect {
        view.window?.convertToScreen(view.convert(view.bounds, to: nil)) ?? .zero
    }

    func testCollapsedSizeKeepsThePillTiny() {
        let size = SessionPanelController.collapsedSize(labelWidth: 10)
        XCTAssertEqual(size.width, 2 + 2 * SessionPanelController.collapsedInsets.width + SessionPanelController.collapsedIconSize + SessionPanelController.collapsedSpacing + 10, accuracy: 0.001)
        XCTAssertEqual(size.height, 2 + 2 * SessionPanelController.collapsedInsets.height + SessionPanelController.collapsedIconSize, accuracy: 0.001)
        XCTAssertLessThan(size.width, SessionPanelController.panelWidth / 3)
        XCTAssertLessThan(size.height, 44)
    }

    func testSessionsPanelCollapsesToPillAndExpandsOnClick() throws {
        var fixtures: [ConnectedViewer] = []
        let panelController = SessionPanelController(viewers: { fixtures })
        panelController.mouseLocation = { NSPoint(x: -10_000, y: -10_000) }
        let window = try XCTUnwrap(panelController.panel)
        XCTAssertFalse(panelController.collapsed, "expanded by default")
        panelController.refresh()
        fixtures = [
            ConnectedViewer(id: "a", address: "100.64.12.34", connectedAt: Date(), mode: .control),
            ConnectedViewer(id: "b", address: "192.168.1.20", connectedAt: Date(), mode: .view),
        ]
        panelController.refresh()
        XCTAssertTrue(window.isVisible)
        XCTAssertFalse(panelController.header.isHidden)
        XCTAssertTrue(panelController.pillControl.isHidden)
        XCTAssertEqual(panelController.collapseControl.accessibilityText, "Collapse")
        XCTAssertEqual(panelController.pillControl.accessibilityText, "Expand")
        XCTAssertEqual(window.frame.width, SessionPanelController.panelWidth, accuracy: 1)

        // The chevron shrinks the card to a tiny pill that keeps the bottom-right anchor.
        panelController.collapseControl.onClick?()
        XCTAssertTrue(panelController.collapsed)
        XCTAssertTrue(UserDefaults.standard.bool(forKey: SessionPanelController.collapsedDefaultsKey))
        let pill = window.frame
        XCTAssertEqual(pill.size, panelController.collapsedSize)
        XCTAssertLessThan(pill.width, 80)
        XCTAssertLessThan(pill.height, 44)
        let screen = try XCTUnwrap(NSScreen.screens.first { $0.frame.contains(pill) } ?? NSScreen.main)
        XCTAssertEqual(pill.maxX, screen.visibleFrame.maxX - SessionPanelController.edgeMargin, accuracy: 1)
        XCTAssertEqual(pill.minY, screen.visibleFrame.minY + SessionPanelController.edgeMargin, accuracy: 1)
        XCTAssertTrue(panelController.header.isHidden)
        XCTAssertFalse(panelController.pillControl.isHidden)
        window.contentView?.layoutSubtreeIfNeeded()
        let pillTexts = visibleStrings(in: window.contentView!)
        XCTAssertTrue(pillTexts.contains("2"), "the pill shows the session count: \(pillTexts)")
        XCTAssertFalse(pillTexts.contains { $0.hasPrefix("100.64.") || $0.hasPrefix("192.168.") }, "session rows are hidden while collapsed")
        XCTAssertEqual(pillTexts.count, 1, "the pill is just icon + count: \(pillTexts)")
        XCTAssertEqual(panelController.pillControl.accessibilityValue() as? String, "2")
        XCTAssertEqual(panelController.contentHeight, pill.height, accuracy: 0.001)

        // Away from the pill the window stays click-through; over it, the whole tiny region is a click target.
        panelController.updateMousePassthrough()
        XCTAssertTrue(window.ignoresMouseEvents)
        panelController.mouseLocation = { NSPoint(x: pill.midX, y: pill.midY) }
        panelController.updateMousePassthrough()
        XCTAssertFalse(window.ignoresMouseEvents, "the pill must accept the click that expands it")

        // Clicking (or the accessibility press) expands the card again.
        XCTAssertTrue(panelController.pillControl.accessibilityPerformPress())
        XCTAssertFalse(panelController.collapsed)
        XCTAssertFalse(UserDefaults.standard.bool(forKey: SessionPanelController.collapsedDefaultsKey))
        XCTAssertEqual(window.frame.width, SessionPanelController.panelWidth, accuracy: 1)
        XCTAssertFalse(panelController.header.isHidden)
        XCTAssertTrue(panelController.pillControl.isHidden)
        window.contentView?.layoutSubtreeIfNeeded()
        let texts = strings(in: window.contentView!)
        XCTAssertTrue(texts.contains("100.64.12.34") && texts.contains("192.168.1.20"))
        XCTAssertTrue(texts.contains("2 active sessions"))
        XCTAssertEqual(window.frame.maxX, screen.visibleFrame.maxX - SessionPanelController.edgeMargin, accuracy: 1)
        XCTAssertEqual(window.frame.minY, screen.visibleFrame.minY + SessionPanelController.edgeMargin, accuracy: 1)

        // Collapsing twice is a no-op; the pill keeps counting sessions as they come and go.
        panelController.setCollapsed(false)
        XCTAssertFalse(panelController.collapsed)
        panelController.mouseLocation = { NSPoint(x: -10_000, y: -10_000) }
        panelController.setCollapsed(true)
        fixtures = (0..<3).map { ConnectedViewer(id: "s\($0)", address: "10.0.0.\($0 + 1)", connectedAt: Date(), mode: .control) }
        panelController.refresh()
        XCTAssertEqual(panelController.pillControl.accessibilityValue() as? String, "3")
        XCTAssertEqual(window.frame.size, panelController.collapsedSize)
        panelController.refresh()
        panelController.refresh()
        XCTAssertEqual(panelController.scrollOffset, 0, "scrolling is ignored while collapsed")
        fixtures = []
        panelController.refresh()
        XCTAssertFalse(window.isVisible)
        XCTAssertTrue(panelController.collapsed, "the choice survives until there are no sessions left to show")
    }

    func testSessionsPanelHeaderAcceptsClicksWhileRowsStayClickThrough() throws {
        let fixtures = [
            ConnectedViewer(id: "a", address: "100.64.12.34", connectedAt: Date(), mode: .control),
            ConnectedViewer(id: "b", address: "192.168.1.20", connectedAt: Date(), mode: .view),
        ]
        let panelController = SessionPanelController(viewers: { fixtures })
        let window = try XCTUnwrap(panelController.panel)
        panelController.refresh()
        window.contentView?.layoutSubtreeIfNeeded()
        let header = screenRect(panelController.header)
        let chevron = screenRect(panelController.collapseControl)
        XCTAssertFalse(header.isEmpty)
        XCTAssertEqual(header.midY, chevron.midY, accuracy: 1)
        XCTAssertGreaterThan(header.minY, window.frame.midY, "the header strip sits in the top half of the card")
        XCTAssertTrue(header.contains(NSPoint(x: chevron.midX, y: chevron.midY)))

        // Pointer over the chevron / header: the panel accepts the click. Over the rows: pass-through.
        panelController.mouseLocation = { NSPoint(x: chevron.midX, y: chevron.midY) }
        panelController.updateMousePassthrough()
        XCTAssertFalse(window.ignoresMouseEvents)
        panelController.mouseLocation = { NSPoint(x: header.minX + 20, y: header.midY) }
        panelController.updateMousePassthrough()
        XCTAssertFalse(window.ignoresMouseEvents, "the whole header strip toggles")
        panelController.mouseLocation = { NSPoint(x: window.frame.midX, y: window.frame.minY + 20) }
        panelController.updateMousePassthrough()
        XCTAssertTrue(window.ignoresMouseEvents, "session rows never block clicks for the app below")
        XCTAssertFalse(window.canBecomeKey)
        XCTAssertFalse(window.isKeyWindow || window.isMainWindow)

        panelController.mouseLocation = { NSPoint(x: chevron.midX, y: chevron.midY) }
        panelController.updateMousePassthrough()
        panelController.mouseLocation = { NSPoint(x: window.frame.midX, y: window.frame.minY + 20) }
        panelController.updateMousePassthrough()
        XCTAssertFalse(panelController.collapseControl.isHovering, "hover clears when the pointer leaves for a pass-through area")
    }

    func testCollapsedChoiceAppliesToNewSessionsAndControllers() throws {
        UserDefaults.standard.set(true, forKey: SessionPanelController.collapsedDefaultsKey)
        var fixtures: [ConnectedViewer] = []
        let panelController = SessionPanelController(viewers: { fixtures })
        panelController.mouseLocation = { NSPoint(x: -10_000, y: -10_000) }
        let window = try XCTUnwrap(panelController.panel)
        XCTAssertTrue(panelController.collapsed, "a remembered collapse applies to the next panel")
        panelController.refresh()
        XCTAssertFalse(window.isVisible, "nothing to show without sessions")
        fixtures = [ConnectedViewer(id: "a", address: "10.1.2.3", connectedAt: Date(), mode: .view)]
        panelController.refresh()
        XCTAssertTrue(window.isVisible, "the pill is still a visible indicator while collapsed")
        XCTAssertEqual(window.frame.size, panelController.collapsedSize)
        XCTAssertTrue(window.ignoresMouseEvents)
        panelController.mouseLocation = { NSPoint(x: window.frame.midX, y: window.frame.midY) }
        panelController.updateMousePassthrough()
        XCTAssertFalse(window.ignoresMouseEvents)
        panelController.pillControl.onClick?()
        XCTAssertFalse(panelController.collapsed)
        XCTAssertEqual(window.frame.width, SessionPanelController.panelWidth, accuracy: 1)
        XCTAssertFalse(window.frame.origin.x.isNaN)
    }

    private func scrollEvent(deltaY: Int32) -> NSEvent {
        let cg = CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: deltaY, wheel2: 0, wheel3: 0)!
        return NSEvent(cgEvent: cg)!
    }

    func testDurationFormatting() {
        XCTAssertEqual(SessionPanelController.formatDuration(0), "0:00")
        XCTAssertEqual(SessionPanelController.formatDuration(75), "1:15")
        XCTAssertEqual(SessionPanelController.formatDuration(3599), "59:59")
        XCTAssertEqual(SessionPanelController.formatDuration(3725), "1:02:05")
        XCTAssertEqual(SessionPanelController.formatDuration(-5), "0:00")
    }
}
