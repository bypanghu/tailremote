import AppKit

@MainActor
final class SettingsViewController: NSViewController, NSTextFieldDelegate {
    enum Tab: Int {
        case general, security

        var title: AppLanguage.SettingsText {
            switch self {
            case .general: .tabGeneral
            case .security: .tabSecurity
            }
        }
    }

    private let model: HubViewModel
    private let titleLabel = HubTheme.makeLabel("", size: 18, weight: .semibold)
    private let languageLabel = HubTheme.makeLabel("", size: 13, weight: .medium)
    private let keyLabel = HubTheme.makeLabel("", size: 13, weight: .medium)
    private let keyStatus = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor, singleLine: false)
    private let hint = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor, singleLine: false)
    private let feedback = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor, singleLine: false)
    let languagePicker = NSPopUpButton()
    private let keyField = NSSecureTextField()
    private let saveButton = NSButton()
    let fixedKeySwitch = NSSwitch()
    let tabControl = NSSegmentedControl()
    private(set) var keyEditor: NSStackView!
    let generalPane = NSView()
    let securityPane = SecuritySettingsPane()
    private var tab: Tab = .general
    private var showsFixedKey: Bool
    private var busy = false
    private var message: String?

    init(model: HubViewModel) {
        self.model = model
        self.showsFixedKey = model.directFixedKey
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError() }

    override func loadView() {
        view = ThemedView(translatesMask: true, style: .windowBackground)
        for label in [keyStatus, hint, feedback] {
            label.preferredMaxLayoutWidth = 324
            label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        }
        languagePicker.target = self
        languagePicker.action = #selector(changeLanguage)
        keyField.delegate = self
        keyField.target = self
        keyField.action = #selector(saveKey)
        saveButton.bezelStyle = .rounded
        saveButton.target = self
        saveButton.action = #selector(saveKey)
        saveButton.setContentHuggingPriority(.required, for: .horizontal)
        fixedKeySwitch.target = self
        fixedKeySwitch.action = #selector(changeKeyMode)

        tabControl.segmentCount = 2
        tabControl.segmentStyle = .roundRect
        tabControl.segmentDistribution = .fillEqually
        tabControl.trackingMode = .selectOne
        tabControl.translatesAutoresizingMaskIntoConstraints = false
        tabControl.target = self
        tabControl.action = #selector(changeTab)
        securityPane.onToggleRequireApproval = { [weak self] on in
            self?.model.setRequireApproval(on)
            self?.render()
        }
        securityPane.onToggleLockOnDisconnect = { [weak self] on in
            self?.model.setLockOnDisconnect(on)
            self?.render()
            // The Accessibility warning row may appear or disappear, changing the pane height.
            self?.sizeToFit()
        }
        securityPane.onRequestAccessibility = { [weak self] in
            self?.model.requestPermission("control")
            self?.render()
        }

        let language = HubTheme.makeStack([languageLabel, languagePicker], orientation: .vertical, alignment: .width, spacing: 6)
        let mode = HubTheme.makeStack([keyLabel, HubTheme.makeSpacer(), fixedKeySwitch], orientation: .horizontal, alignment: .centerY, spacing: 8)
        let actions = HubTheme.makeStack([HubTheme.makeSpacer(), saveButton], orientation: .horizontal, alignment: .centerY, spacing: 6)
        keyEditor = HubTheme.makeStack([keyField, hint, actions], orientation: .vertical, alignment: .width, spacing: 8)
        let access = HubTheme.makeStack([mode, keyStatus, keyEditor, feedback], orientation: .vertical, alignment: .width, spacing: 8)
        let general = HubTheme.makeStack([language, HubTheme.makeDivider(alpha: 0.5), access], orientation: .vertical, alignment: .width, spacing: 12)
        generalPane.translatesAutoresizingMaskIntoConstraints = false
        generalPane.addSubview(general)
        general.pinEdges(to: generalPane)

        let stack = HubTheme.makeStack(
            [titleLabel, tabControl, generalPane, securityPane.view],
            orientation: .vertical, alignment: .width, spacing: 12
        )
        view.addSubview(stack)
        stack.pinEdges(to: view, inset: 18)
        view.widthAnchor.constraint(equalToConstant: 360).isActive = true
        render()
    }

    override func viewWillAppear() {
        super.viewWillAppear()
        sizeToFit()
    }

    private func sizeToFit() {
        view.layoutSubtreeIfNeeded()
        preferredContentSize = view.fittingSize
    }

    private func render() {
        let lang = AppLanguage.shared
        titleLabel.stringValue = lang.settingsText(.title)
        tabControl.setLabel(lang.settingsText(Tab.general.title), forSegment: Tab.general.rawValue)
        tabControl.setLabel(lang.settingsText(Tab.security.title), forSegment: Tab.security.rawValue)
        tabControl.selectedSegment = tab.rawValue
        tabControl.isEnabled = !busy
        generalPane.isHidden = tab != .general
        securityPane.view.isHidden = tab != .security
        securityPane.update(
            requireApproval: model.requireApproval,
            lockOnDisconnect: model.lockOnDisconnect,
            accessibility: model.accessibility,
            lang: lang
        )
        languageLabel.stringValue = lang.settingsText(.language)
        keyLabel.stringValue = lang.settingsText(.key)
        keyStatus.stringValue = lang.settingsText(model.directFixedKey ? .fixed : (showsFixedKey ? .pending : .generated))
        hint.stringValue = lang.settingsText(.hint)
        feedback.stringValue = message ?? ""
        feedback.isHidden = message == nil
        languagePicker.removeAllItems()
        for choice in AppLanguage.choices {
            languagePicker.addItem(withTitle: choice.code == nil ? lang.settingsText(.system) : choice.name)
        }
        languagePicker.selectItem(at: AppLanguage.choices.firstIndex { $0.code == lang.overrideCode } ?? 0)
        languagePicker.setAccessibilityLabel(languageLabel.stringValue)
        keyField.setAccessibilityLabel(keyLabel.stringValue)
        saveButton.title = lang.settingsText(.save)
        fixedKeySwitch.setAccessibilityLabel(keyLabel.stringValue)
        fixedKeySwitch.state = showsFixedKey ? .on : .off
        fixedKeySwitch.isEnabled = !busy
        keyEditor.isHidden = !showsFixedKey
        languagePicker.isEnabled = !busy
        keyField.isEnabled = !busy
        updateSaveButton()
    }

    private func updateSaveButton() {
        saveButton.isEnabled = !busy && showsFixedKey && DirectNetworkConfig.isValidFixedKey(keyField.stringValue)
    }

    func controlTextDidChange(_ notification: Notification) {
        updateSaveButton()
    }

    @objc private func changeLanguage() {
        let index = languagePicker.indexOfSelectedItem
        guard AppLanguage.choices.indices.contains(index) else { return }
        AppLanguage.shared.select(AppLanguage.choices[index].code)
        message = nil
        render()
        sizeToFit()
    }

    @objc private func changeTab() {
        guard !busy else {
            tabControl.selectedSegment = tab.rawValue
            return
        }
        tab = Tab(rawValue: tabControl.selectedSegment) ?? .general
        if tab == .general { view.window?.makeFirstResponder(nil) }
        message = nil
        render()
        sizeToFit()
    }

    @objc private func saveKey() {
        let key = keyField.stringValue
        guard showsFixedKey, DirectNetworkConfig.isValidFixedKey(key) else { return }
        applyKey(key)
    }

    @objc private func changeKeyMode() {
        guard !busy else { return }
        message = nil
        showsFixedKey = fixedKeySwitch.state == .on
        if !showsFixedKey {
            view.window?.makeFirstResponder(fixedKeySwitch)
            keyField.stringValue = ""
            if model.directFixedKey {
                applyKey(nil)
                return
            }
        }
        render()
        sizeToFit()
        if showsFixedKey { view.window?.makeFirstResponder(keyField) }
    }

    private func applyKey(_ key: String?) {
        guard !busy else { return }
        busy = true
        view.window?.makeFirstResponder(nil)
        render()
        sizeToFit()
        model.setFixedAccessKey(key) { [weak self] success in
            guard let self else { return }
            self.busy = false
            if success { self.keyField.stringValue = "" }
            if success || key == nil { self.showsFixedKey = self.model.directFixedKey }
            self.message = AppLanguage.shared.settingsText(success ? .saved : .failed)
            self.render()
            self.sizeToFit()
        }
    }
}
