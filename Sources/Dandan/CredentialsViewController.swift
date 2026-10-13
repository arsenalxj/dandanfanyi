import AppKit

@MainActor
final class CredentialsViewController: NSViewController {
    var onSaved: ((APICredentials) -> Void)?
    var onBack: (() -> Void)?
    var onRetryLoad: (() -> Void)?
    var onClose: (() -> Void)?

    private let store: CredentialStore
    private let idField = NSSecureTextField()
    private let secretField = NSSecureTextField()
    private let qwenField = NSSecureTextField()
    private let messageLabel = NSTextField(wrappingLabelWithString: "")
    private let saveButton = NSButton(title: "保存", target: nil, action: nil)
    private let backButton = NSButton(title: "返回", target: nil, action: nil)
    private var credentials = APICredentials()
    private var ready = false
    private var saving = false
    private var message = "正在读取钥匙串…"
    private var saveTask: Task<Void, Never>?

    init(store: CredentialStore) {
        self.store = store
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
        let title = NSTextField(labelWithString: "设置")
        title.font = .systemFont(ofSize: 12)
        title.textColor = .secondaryLabelColor

        let note = NSTextField(wrappingLabelWithString:
            "凭据保存在本机钥匙串。只有点击对应按钮时才发送原文；AI 翻译不会自动调用。可只配置一个服务，清空字段并保存即可移除旧值。")
        note.font = .systemFont(ofSize: 11)
        note.textColor = .secondaryLabelColor

        for (field, identifier) in [(idField, "alibabaAccessKeyID"), (secretField, "alibabaAccessKeySecret"), (qwenField, "qwenAPIKey")] {
            field.font = .systemFont(ofSize: 13)
            field.setAccessibilityIdentifier(identifier)
            field.heightAnchor.constraint(greaterThanOrEqualToConstant: 24).isActive = true
        }
        let idGroup = fieldGroup("阿里云 AccessKey ID", field: idField)
        let secretGroup = fieldGroup("阿里云 AccessKey Secret", field: secretField)
        let qwenGroup = fieldGroup("百炼 API Key（北京）", field: qwenField)

        messageLabel.font = .systemFont(ofSize: 11)
        messageLabel.textColor = .secondaryLabelColor
        messageLabel.setAccessibilityIdentifier("credentialStatus")

        saveButton.bezelStyle = .rounded
        saveButton.keyEquivalent = "\r"
        saveButton.target = self
        saveButton.action = #selector(save)
        saveButton.setAccessibilityIdentifier("saveCredentials")
        backButton.bezelStyle = .rounded
        backButton.target = self
        backButton.action = #selector(back)
        backButton.setAccessibilityIdentifier("backToTranslate")

        let spacer = NSView()
        let buttons = NSStackView(views: [NSView(), backButton, saveButton])
        buttons.orientation = .horizontal
        buttons.spacing = 8
        buttons.alignment = .centerY
        let stack = NSStackView(views: [title, note, idGroup, secretGroup, qwenGroup, messageLabel, spacer, buttons])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 14
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: view.topAnchor, constant: 14),
            stack.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -14)
        ])
        for child in [note, idGroup, secretGroup, qwenGroup, messageLabel, spacer, buttons] {
            child.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        }
        spacer.setContentHuggingPriority(.init(1), for: .vertical)
        spacer.setContentCompressionResistancePriority(.init(1), for: .vertical)
        applyFields()
        refreshState()
    }

    private func fieldGroup(_ title: String, field: NSSecureTextField) -> NSStackView {
        let label = NSTextField(labelWithString: title)
        label.font = .systemFont(ofSize: 12)
        field.setAccessibilityLabel(title)
        let group = NSStackView(views: [label, field])
        group.orientation = .vertical
        group.alignment = .leading
        group.spacing = 5
        field.widthAnchor.constraint(equalTo: group.widthAnchor).isActive = true
        return group
    }

    func updateCredentials(_ value: APICredentials) {
        credentials = value
        ready = true
        message = ""
        if isViewLoaded {
            applyFields()
            refreshState()
        }
    }

    func showLoadError(_ error: String) {
        ready = false
        message = error
        if isViewLoaded { refreshState() }
    }

    func setLoading() {
        ready = false
        message = "正在读取钥匙串…"
        if isViewLoaded { refreshState() }
    }

    func focusFirstField() {
        if isViewLoaded, ready { view.window?.makeFirstResponder(idField) }
    }

    func cancelSave() {
        saveTask?.cancel()
        saveTask = nil
    }

    private func applyFields() {
        idField.stringValue = credentials.alibabaAccessKeyID
        secretField.stringValue = credentials.alibabaAccessKeySecret
        qwenField.stringValue = credentials.qwenAPIKey
    }

    private func refreshState() {
        for field in [idField, secretField, qwenField] { field.isEnabled = ready && !saving }
        backButton.isEnabled = !saving
        saveButton.title = ready ? "保存" : "重新读取"
        saveButton.isEnabled = !saving && (ready || message != "正在读取钥匙串…")
        messageLabel.stringValue = message
        messageLabel.textColor = ready && !saving && !message.isEmpty ? .systemRed : .secondaryLabelColor
    }

    @objc private func save(_ sender: Any?) {
        guard !saving else { return }
        guard ready else {
            onRetryLoad?()
            return
        }
        let value = APICredentials(
            alibabaAccessKeyID: idField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines),
            alibabaAccessKeySecret: secretField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines),
            qwenAPIKey: qwenField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        )
        saving = true
        message = "正在保存…"
        refreshState()
        saveTask = Task { [weak self, store] in
            do {
                try await store.save(value)
                guard !Task.isCancelled, let self else { return }
                self.saving = false
                self.saveTask = nil
                self.credentials = value
                self.message = ""
                self.refreshState()
                self.onSaved?(value)
            } catch {
                guard !Task.isCancelled, let self else { return }
                self.saving = false
                self.saveTask = nil
                self.message = error.localizedDescription
                self.refreshState()
            }
        }
    }

    @objc private func back(_ sender: Any?) { onBack?() }

    override func cancelOperation(_ sender: Any?) { onClose?() }
}
