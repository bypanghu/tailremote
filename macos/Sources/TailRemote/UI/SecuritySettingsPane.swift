import AppKit

/// One settings row: a checkbox with a wrapping title and an indented help line.
/// Clicking the title or help text toggles the checkbox, like a native checkbox label.
@MainActor
private final class SecuritySettingRow {
    let view = NSView()
    let checkbox: NSButton
    private let titleLabel = HubTheme.makeLabel("", size: 13, weight: .medium, singleLine: false)
    private let helpLabel = HubTheme.makeLabel("", size: 12, color: .secondaryLabelColor, singleLine: false)

    /// Checkbox box width plus the gap before its label.
    static let textIndent: CGFloat = 22

    init(action: Selector) {
        checkbox = NSButton(checkboxWithTitle: "", target: nil, action: action)
        checkbox.translatesAutoresizingMaskIntoConstraints = false
        checkbox.setContentHuggingPriority(.required, for: .horizontal)
        checkbox.setContentCompressionResistancePriority(.required, for: .horizontal)

        view.translatesAutoresizingMaskIntoConstraints = false
        for label in [titleLabel, helpLabel] {
            label.preferredMaxLayoutWidth = 300 - Self.textIndent
            label.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
            label.addGestureRecognizer(NSClickGestureRecognizer(target: self, action: #selector(labelClicked)))
        }
        view.addSubview(checkbox)
        view.addSubview(titleLabel)
        view.addSubview(helpLabel)
        NSLayoutConstraint.activate([
            checkbox.topAnchor.constraint(equalTo: titleLabel.topAnchor, constant: -2),
            checkbox.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            checkbox.trailingAnchor.constraint(lessThanOrEqualTo: view.trailingAnchor),
            titleLabel.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: Self.textIndent),
            titleLabel.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            helpLabel.leadingAnchor.constraint(equalTo: titleLabel.leadingAnchor),
            helpLabel.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            helpLabel.topAnchor.constraint(equalTo: titleLabel.bottomAnchor, constant: 3),
            helpLabel.bottomAnchor.constraint(equalTo: view.bottomAnchor),
            view.topAnchor.constraint(equalTo: titleLabel.topAnchor)
        ])
    }

    func update(title: String, help: String, isOn: Bool) {
        titleLabel.stringValue = title
        helpLabel.stringValue = help
        checkbox.state = isOn ? .on : .off
        checkbox.setAccessibilityLabel(title)
        checkbox.toolTip = help
    }

    @objc private func labelClicked() {
        checkbox.performClick(nil)
    }
}

/// Security tab of the Settings popover: approval and lock-after-session options.
@MainActor
final class SecuritySettingsPane: NSObject {
    let view = NSView()
    let requireApprovalCheckbox: NSButton
    let lockOnDisconnectCheckbox: NSButton
    private let approvalRow: SecuritySettingRow
    private let lockRow: SecuritySettingRow
    let lockWarning = HubTheme.makeLabel("", size: 12, color: .systemOrange, singleLine: false)
    let grantButton = NSButton()

    var onToggleRequireApproval: ((Bool) -> Void)?
    var onToggleLockOnDisconnect: ((Bool) -> Void)?
    var onRequestAccessibility: (() -> Void)?

    override init() {
        approvalRow = SecuritySettingRow(action: #selector(toggleApproval(_:)))
        lockRow = SecuritySettingRow(action: #selector(toggleLock(_:)))
        requireApprovalCheckbox = approvalRow.checkbox
        lockOnDisconnectCheckbox = lockRow.checkbox
        super.init()

        view.translatesAutoresizingMaskIntoConstraints = false
        approvalRow.checkbox.target = self
        lockRow.checkbox.target = self

        grantButton.bezelStyle = .rounded
        grantButton.controlSize = .small
        grantButton.target = self
        grantButton.action = #selector(grantAccessibility)
        grantButton.translatesAutoresizingMaskIntoConstraints = false
        grantButton.setContentHuggingPriority(.required, for: .horizontal)
        grantButton.setContentCompressionResistancePriority(.required, for: .horizontal)
        grantButton.isHidden = true

        lockWarning.preferredMaxLayoutWidth = 300 - SecuritySettingRow.textIndent
        lockWarning.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        lockWarning.isHidden = true

        let warningRow = HubTheme.makeStack(
            [lockWarning, HubTheme.makeSpacer(minWidth: 8, priority: .init(1)), grantButton],
            orientation: .horizontal, alignment: .centerY, spacing: 8
        )
        let warningContainer = NSView()
        warningContainer.translatesAutoresizingMaskIntoConstraints = false
        warningContainer.addSubview(warningRow)
        warningRow.pinEdges(to: warningContainer, leading: SecuritySettingRow.textIndent)

        let stack = HubTheme.makeStack(
            [approvalRow.view, HubTheme.makeDivider(alpha: 0.5), lockRow.view, warningContainer],
            orientation: .vertical, alignment: .width, spacing: 12
        )
        view.addSubview(stack)
        stack.pinEdges(to: view)
    }

    func update(requireApproval: Bool, lockOnDisconnect: Bool, accessibility: Bool, lang: AppLanguage) {
        approvalRow.update(
            title: lang.settingsText(.securityApproval),
            help: lang.settingsText(.securityApprovalHelp),
            isOn: requireApproval
        )
        lockRow.update(
            title: lang.settingsText(.securityLock),
            help: lang.settingsText(.securityLockHelp),
            isOn: lockOnDisconnect
        )
        let needsAccess = lockOnDisconnect && !accessibility
        lockWarning.stringValue = lang.settingsText(.securityLockNeedsAccess)
        grantButton.title = lang.settingsText(.securityGrantAccess)
        lockWarning.isHidden = !needsAccess
        grantButton.isHidden = !needsAccess
    }

    @objc private func toggleApproval(_ sender: NSButton) {
        onToggleRequireApproval?(sender.state == .on)
    }

    @objc private func toggleLock(_ sender: NSButton) {
        onToggleLockOnDisconnect?(sender.state == .on)
    }

    @objc private func grantAccessibility() {
        onRequestAccessibility?()
    }
}
