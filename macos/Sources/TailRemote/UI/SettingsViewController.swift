import AppKit

@MainActor
final class SettingsViewController: NSViewController, NSTextFieldDelegate {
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
    private let resetButton = NSButton()
    private var busy = false
    private var message: String?

    init(model: HubViewModel) {
        self.model = model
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
        for (button, action) in [(saveButton, #selector(saveKey)), (resetButton, #selector(resetKey))] {
            button.bezelStyle = .rounded
            button.target = self
            button.action = action
        }
        saveButton.setContentHuggingPriority(.required, for: .horizontal)
        resetButton.setContentHuggingPriority(.required, for: .horizontal)

        let language = HubTheme.makeStack([languageLabel, languagePicker], orientation: .vertical, alignment: .width, spacing: 6)
        let actions = HubTheme.makeStack([HubTheme.makeSpacer(), resetButton, saveButton], orientation: .horizontal, alignment: .centerY, spacing: 6)
        let access = HubTheme.makeStack([keyLabel, keyStatus, keyField, hint, actions, feedback], orientation: .vertical, alignment: .width, spacing: 6)
        let stack = HubTheme.makeStack([titleLabel, language, HubTheme.makeDivider(alpha: 0.5), access], orientation: .vertical, alignment: .width, spacing: 12)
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
        languageLabel.stringValue = lang.settingsText(.language)
        keyLabel.stringValue = lang.settingsText(.key)
        keyStatus.stringValue = lang.settingsText(model.directFixedKey ? .fixed : .generated)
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
        resetButton.title = lang.settingsText(.reset)
        resetButton.isHidden = !model.directFixedKey
        languagePicker.isEnabled = !busy
        keyField.isEnabled = !busy
        resetButton.isEnabled = !busy
        updateSaveButton()
    }

    private func updateSaveButton() {
        saveButton.isEnabled = !busy && DirectNetworkConfig.isValidFixedKey(keyField.stringValue)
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

    @objc private func saveKey() {
        let key = keyField.stringValue
        guard DirectNetworkConfig.isValidFixedKey(key) else { return }
        applyKey(key)
    }

    @objc private func resetKey() { applyKey(nil) }

    private func applyKey(_ key: String?) {
        guard !busy else { return }
        busy = true
        view.window?.makeFirstResponder(nil)
        render()
        model.setFixedAccessKey(key) { [weak self] success in
            guard let self else { return }
            self.busy = false
            if success { self.keyField.stringValue = "" }
            self.message = AppLanguage.shared.settingsText(success ? .saved : .failed)
            self.render()
            self.sizeToFit()
        }
    }
}
