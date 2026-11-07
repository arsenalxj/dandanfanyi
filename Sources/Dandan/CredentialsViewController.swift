import AppKit

@MainActor
final class CredentialsViewController: NSViewController {
    var onSaved: ((APICredentials) -> Void)?
    var onBack: (() -> Void)?
    var onRetryLoad: (() -> Void)?

    private let store: CredentialStore
    private let idField = NSSecureTextField()
    private let secretField = NSSecureTextField()
    private let qwenField = NSSecureTextField()
    private let serviceControl = NSSegmentedControl(labels: ["机器翻译", "AI 翻译"], trackingMode: .selectOne, target: nil, action: nil)
    private let serviceLabel = NSTextField(wrappingLabelWithString: "")
    private let messageLabel = NSTextField(wrappingLabelWithString: "")
    private let saveButton = NSButton(title: "保存", target: nil, action: nil)
    private let removeButton = NSButton(title: "移除配置", target: nil, action: nil)
    private let backButton = NSButton(title: "‹ 返回翻译", target: nil, action: nil)
    private var machineFields: NSStackView?
    private var aiFields: NSStackView?
    private var credentials = APICredentials()
    private var ready = false
    private var loading = true
    private var saving = false
    private var messageIsError = false
    private var message = "正在读取钥匙串…"
    private var saveTask: Task<Void, Never>?

    private var isMachine: Bool { serviceControl.selectedSegment == 0 }
    private var hasSelectedCredentials: Bool {
        isMachine
            ? !credentials.alibabaAccessKeyID.isEmpty || !credentials.alibabaAccessKeySecret.isEmpty
            : !credentials.qwenAPIKey.isEmpty
    }

    init(store: CredentialStore) {
        self.store = store
        super.init(nibName: nil, bundle: nil)
        serviceControl.selectedSegment = 0
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = GlassStyle.background()
        let header = NSStackView(views: [backButton, NSView()])
        header.orientation = .horizontal
        header.alignment = .centerY

        let note = NSTextField(wrappingLabelWithString:
            "凭据仅保存在本机钥匙串。机器翻译与 AI 独立配置；AI 只在点击时调用，不会自动调用。")
        note.font = .systemFont(ofSize: 11)
        note.textColor = .secondaryLabelColor

        serviceControl.target = self
        serviceControl.action = #selector(changeService)
        serviceControl.segmentStyle = .rounded
        serviceControl.segmentDistribution = .fillEqually
        serviceControl.setAccessibilityIdentifier("credentialService")
        serviceControl.setAccessibilityLabel("配置服务")

        for (field, identifier) in [(idField, "alibabaAccessKeyID"), (secretField, "alibabaAccessKeySecret"), (qwenField, "qwenAPIKey")] {
            field.font = .systemFont(ofSize: 13)
            field.setAccessibilityIdentifier(identifier)
            field.heightAnchor.constraint(greaterThanOrEqualToConstant: 28).isActive = true
        }
        let machine = NSStackView(views: [
            fieldGroup("阿里云 AccessKey ID", field: idField),
            fieldGroup("阿里云 AccessKey Secret", field: secretField)
        ])
        machine.orientation = .vertical
        machine.alignment = .leading
        machine.spacing = 12
        for child in machine.arrangedSubviews {
            child.widthAnchor.constraint(equalTo: machine.widthAnchor).isActive = true
        }
        let ai = fieldGroup("百炼 API Key（北京）", field: qwenField)
        machineFields = machine
        aiFields = ai
        serviceLabel.font = .systemFont(ofSize: 11)
        serviceLabel.textColor = .secondaryLabelColor
        messageLabel.font = .systemFont(ofSize: 11)
        messageLabel.setAccessibilityIdentifier("credentialStatus")

        GlassStyle.button(saveButton, primary: true)
        saveButton.keyEquivalent = "\r"
        saveButton.target = self
        saveButton.action = #selector(save)
        saveButton.setAccessibilityIdentifier("saveCredentials")
        GlassStyle.button(removeButton)
        removeButton.target = self
        removeButton.action = #selector(removeCredentials)
        removeButton.setAccessibilityIdentifier("removeCredentials")
        GlassStyle.button(backButton)
        backButton.target = self
        backButton.action = #selector(back)
        backButton.setAccessibilityIdentifier("backToTranslate")

        let buttons = NSStackView(views: [saveButton, removeButton, NSView()])
        buttons.orientation = .horizontal
        buttons.spacing = 8
        buttons.alignment = .centerY
        let form = NSStackView(views: [serviceLabel, machine, ai, buttons, messageLabel])
        form.orientation = .vertical
        form.alignment = .leading
        form.spacing = 14
        for child in form.arrangedSubviews {
            child.widthAnchor.constraint(equalTo: form.widthAnchor).isActive = true
        }
        let card = GlassStyle.card(containing: form, inset: 14)
        let spacer = NSView()
        let stack = NSStackView(views: [header, note, serviceControl, card, spacer])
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
        for child in stack.arrangedSubviews {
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
        group.spacing = 6
        field.widthAnchor.constraint(equalTo: group.widthAnchor).isActive = true
        return group
    }

    func updateCredentials(_ value: APICredentials) {
        credentials = value
        ready = true
        loading = false
        message = ""
        messageIsError = false
        if isViewLoaded {
            applyFields()
            refreshState()
        }
    }

    func showLoadError(_ error: String) {
        ready = false
        loading = false
        message = error
        messageIsError = true
        if isViewLoaded { refreshState() }
    }

    func setLoading() {
        ready = false
        loading = true
        message = "正在读取钥匙串…"
        messageIsError = false
        if isViewLoaded { refreshState() }
    }

    func focusFirstField() {
        if isViewLoaded, ready, !saving {
            view.window?.makeFirstResponder(isMachine ? idField : qwenField)
        }
    }

    func cancelSave() {
        saveTask?.cancel()
        saveTask = nil
    }

    private func applyFields() {
        idField.stringValue = isMachine ? credentials.alibabaAccessKeyID : ""
        secretField.stringValue = isMachine ? credentials.alibabaAccessKeySecret : ""
        qwenField.stringValue = isMachine ? "" : credentials.qwenAPIKey
        machineFields?.isHidden = !isMachine
        aiFields?.isHidden = isMachine
    }

    private func refreshState() {
        for field in [idField, secretField, qwenField] { field.isEnabled = ready && !saving }
        serviceControl.isEnabled = !saving
        backButton.isEnabled = !saving
        removeButton.isEnabled = ready && !saving && hasSelectedCredentials
        saveButton.title = ready ? "保存" : "重新读取"
        saveButton.isEnabled = !saving && !loading
        let service = isMachine ? "阿里云 TranslateGeneral" : "百炼 Qwen-MT-Flash"
        let complete = isMachine
            ? !credentials.alibabaAccessKeyID.isEmpty && !credentials.alibabaAccessKeySecret.isEmpty
            : !credentials.qwenAPIKey.isEmpty
        let state = !ready ? "配置未读取" : complete ? "已配置" : hasSelectedCredentials ? "配置不完整" : "未配置"
        serviceLabel.stringValue = "\(service) · \(state)"
        messageLabel.stringValue = message
        messageLabel.textColor = messageIsError ? .systemRed : .secondaryLabelColor
    }

    @objc private func changeService(_ sender: Any?) {
        guard !saving else { return }
        if ready {
            message = ""
            messageIsError = false
        }
        applyFields()
        refreshState()
        focusFirstField()
    }

    @objc private func save(_ sender: Any?) {
        guard !saving, !loading else { return }
        guard ready else {
            onRetryLoad?()
            return
        }
        var value = credentials
        if isMachine {
            let id = idField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            let secret = secretField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !id.isEmpty, !secret.isEmpty else {
                message = "请完整填写 AccessKey ID 和 AccessKey Secret。移除已有配置请使用“移除配置”。"
                messageIsError = true
                refreshState()
                return
            }
            value.alibabaAccessKeyID = id
            value.alibabaAccessKeySecret = secret
        } else {
            let key = qwenField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !key.isEmpty else {
                message = "请填写 API Key。移除已有配置请使用“移除配置”。"
                messageIsError = true
                refreshState()
                return
            }
            value.qwenAPIKey = key
        }
        persist(value, removing: false)
    }

    @objc private func removeCredentials(_ sender: Any?) {
        guard ready, !saving, hasSelectedCredentials else { return }
        var value = credentials
        if isMachine {
            value.alibabaAccessKeyID = ""
            value.alibabaAccessKeySecret = ""
        } else {
            value.qwenAPIKey = ""
        }
        persist(value, removing: true)
    }

    private func persist(_ value: APICredentials, removing: Bool) {
        saving = true
        message = removing ? "正在移除…" : "正在保存…"
        messageIsError = false
        refreshState()
        saveTask = Task { [weak self, store] in
            do {
                try await store.save(value)
                guard !Task.isCancelled, let self else { return }
                self.saving = false
                self.saveTask = nil
                self.credentials = value
                self.message = removing ? "已移除该服务的配置。" : "已保存该服务的配置。"
                self.applyFields()
                self.refreshState()
                self.onSaved?(value)
            } catch {
                guard !Task.isCancelled, let self else { return }
                self.saving = false
                self.saveTask = nil
                self.message = error.localizedDescription
                self.messageIsError = true
                self.refreshState()
            }
        }
    }

    @objc private func back(_ sender: Any?) {
        guard !saving else { return }
        applyFields()
        onBack?()
    }

    override func cancelOperation(_ sender: Any?) { back(sender) }
}
