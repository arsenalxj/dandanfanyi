import AppKit

@MainActor
final class CredentialsViewController: NSViewController {
    var onSaved: ((APICredentials) -> Void)?
    var onRetryLoad: (() -> Void)?

    private enum Service: Int { case machine, ai }

    private let saveCredentials: @MainActor (APICredentials) async throws -> Void
    private let idField = NSSecureTextField()
    private let secretField = NSSecureTextField()
    private let qwenField = NSSecureTextField()
    private let machine = ServiceCard()
    private let ai = ServiceCard()
    private let loadMessage = NSTextField(wrappingLabelWithString: "正在读取钥匙串…")
    private let retryButton = NSButton(title: "重新读取", target: nil, action: nil)
    private var credentials = APICredentials()
    private var ready = false
    private var loading = true
    private var saving = false
    private(set) var saveTask: Task<Void, Never>?

    convenience init(store: CredentialStore) {
        self.init(saveCredentials: { value in try await store.save(value) })
    }

    init(saveCredentials: @escaping @MainActor (APICredentials) async throws -> Void) {
        self.saveCredentials = saveCredentials
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        scroll.setAccessibilityIdentifier("credentialServicesScroll")
        scroll.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(scroll)
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: view.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])

        for (field, identifier) in [(idField, "alibabaAccessKeyID"), (secretField, "alibabaAccessKeySecret"), (qwenField, "qwenAPIKey")] {
            field.font = .systemFont(ofSize: 13)
            field.textColor = AppColors.text
            field.backgroundColor = AppColors.surface
            field.placeholderAttributedString = NSAttributedString(string: "输入新凭据，已保存内容不会显示", attributes: [.foregroundColor: AppColors.secondaryText])
            field.setAccessibilityIdentifier(identifier)
            field.heightAnchor.constraint(greaterThanOrEqualToConstant: 28).isActive = true
        }
        let machineCard = makeCard(machine, service: .machine, title: "机器翻译",
                                   provider: "阿里云 · TranslateGeneral",
                                   fields: [fieldGroup("AccessKey ID", field: idField),
                                            fieldGroup("AccessKey Secret", field: secretField)])
        let aiCard = makeCard(ai, service: .ai, title: "AI 翻译",
                              provider: "阿里云百炼 · Qwen-MT-Flash",
                              fields: [fieldGroup("API Key（北京地域）", field: qwenField)])
        loadMessage.font = .systemFont(ofSize: 11)
        if loading { loadMessage.textColor = AppColors.secondaryText }
        loadMessage.setAccessibilityIdentifier("credentialLoadStatus")
        GlassStyle.button(retryButton)
        retryButton.target = self
        retryButton.action = #selector(retryLoad)
        retryButton.setAccessibilityIdentifier("retryLoadCredentials")
        let note = NSTextField(wrappingLabelWithString:
            "凭据仅保存在本机钥匙串。两项服务独立配置；AI 仅在点击时调用，不会自动调用。")
        note.font = .systemFont(ofSize: 11)
        note.textColor = AppColors.secondaryText
        let stack = NSStackView(views: [loadMessage, retryButton, machineCard, aiCard, note])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 14
        stack.translatesAutoresizingMaskIntoConstraints = false
        for child in [loadMessage, machineCard, aiCard, note] {
            child.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        }
        let document = CredentialDocumentView()
        document.translatesAutoresizingMaskIntoConstraints = false
        document.addSubview(stack)
        scroll.documentView = document
        NSLayoutConstraint.activate([
            document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor),
            stack.leadingAnchor.constraint(equalTo: document.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: document.trailingAnchor),
            stack.topAnchor.constraint(equalTo: document.topAnchor, constant: 4),
            stack.bottomAnchor.constraint(equalTo: document.bottomAnchor, constant: -14)
        ])
        refreshState()
    }

    private func makeCard(_ card: ServiceCard, service: Service, title: String,
                          provider: String, fields: [NSStackView]) -> NSView {
        let prefix = service == .machine ? "machine" : "ai"
        let heading = NSTextField(labelWithString: title)
        heading.font = .systemFont(ofSize: 13, weight: .semibold)
        heading.textColor = AppColors.text
        let supplier = NSTextField(labelWithString: provider)
        supplier.font = .systemFont(ofSize: 11)
        supplier.textColor = AppColors.secondaryText
        card.status.font = .systemFont(ofSize: 11)
        card.status.setAccessibilityIdentifier("\(prefix)CredentialStatus")
        card.message.font = .systemFont(ofSize: 11)
        card.message.setAccessibilityIdentifier("\(prefix)CredentialMessage")
        for (button, action, identifier) in [
            (card.save, #selector(save(_:)), "\(prefix)SaveCredentials"),
            (card.remove, #selector(requestRemoval(_:)), "\(prefix)RemoveCredentials"),
            (card.confirm, #selector(confirmRemoval(_:)), "\(prefix)ConfirmRemoval"),
            (card.cancel, #selector(cancelRemoval(_:)), "\(prefix)CancelRemoval")
        ] {
            GlassStyle.button(button, primary: button === card.save)
            button.tag = service.rawValue
            button.target = self
            button.action = action
            button.setAccessibilityIdentifier(identifier)
        }
        let buttons = NSStackView(views: [card.save, NSView(), card.remove])
        buttons.orientation = .horizontal
        buttons.spacing = 8
        let warning = NSTextField(wrappingLabelWithString: "确定移除此服务的本机凭据？另一项服务不受影响。")
        warning.font = .systemFont(ofSize: 11)
        warning.textColor = AppColors.warning
        let confirmButtons = NSStackView(views: [card.confirm, card.cancel, NSView()])
        confirmButtons.orientation = .horizontal
        confirmButtons.spacing = 8
        card.confirmation.orientation = .vertical
        card.confirmation.alignment = .leading
        card.confirmation.spacing = 8
        card.confirmation.addArrangedSubview(warning)
        card.confirmation.addArrangedSubview(confirmButtons)
        warning.widthAnchor.constraint(equalTo: card.confirmation.widthAnchor).isActive = true
        let headingRow = NSStackView(views: [heading, NSView(), card.status])
        headingRow.orientation = .horizontal
        headingRow.alignment = .centerY
        let form = NSStackView(views: [headingRow, supplier] + fields + [buttons, card.confirmation, card.message])
        form.orientation = .vertical
        form.alignment = .leading
        form.spacing = 10
        for child in form.arrangedSubviews {
            child.widthAnchor.constraint(equalTo: form.widthAnchor).isActive = true
        }
        let container = GlassStyle.card(containing: form, inset: 14)
        container.setAccessibilityIdentifier("\(prefix)CredentialCard")
        return container
    }

    private func fieldGroup(_ title: String, field: NSSecureTextField) -> NSStackView {
        let label = NSTextField(labelWithString: title)
        label.font = .systemFont(ofSize: 12)
        label.textColor = AppColors.text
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
        if isViewLoaded { refreshState() }
    }

    func showLoadError(_ error: String) {
        ready = false
        loading = false
        loadMessage.stringValue = error
        loadMessage.textColor = AppColors.error
        if isViewLoaded { refreshState() }
    }

    func setLoading() {
        ready = false
        loading = true
        loadMessage.stringValue = "正在读取钥匙串…"
        loadMessage.textColor = AppColors.secondaryText
        machine.confirmingRemoval = false
        ai.confirmingRemoval = false
        if isViewLoaded { refreshState() }
    }

    func focusFirstField() {
        if isViewLoaded, ready, !saving { view.window?.makeFirstResponder(idField) }
    }

    func cancelSave() {
        // 钥匙串写入不可撤回；任务仍需收尾同步结果，之后才允许下一次整份写入。
        saveTask?.cancel()
    }

    private func card(for service: Service) -> ServiceCard { service == .machine ? machine : ai }

    private func hasCredentials(for service: Service) -> Bool {
        service == .machine
            ? !credentials.alibabaAccessKeyID.isEmpty || !credentials.alibabaAccessKeySecret.isEmpty
            : !credentials.qwenAPIKey.isEmpty
    }

    private func refreshState() {
        for field in [idField, secretField, qwenField] { field.isEnabled = ready && !saving }
        loadMessage.isHidden = ready
        retryButton.isHidden = ready || loading
        retryButton.isEnabled = !saving && !loading
        for service in [Service.machine, .ai] {
            let card = card(for: service)
            let complete = service == .machine
                ? !credentials.alibabaAccessKeyID.isEmpty && !credentials.alibabaAccessKeySecret.isEmpty
                : !credentials.qwenAPIKey.isEmpty
            card.status.stringValue = !ready ? "配置未读取" : complete ? "已配置" : hasCredentials(for: service) ? "配置不完整" : "未配置"
            card.status.textColor = complete && ready ? AppColors.success : AppColors.secondaryText
            card.save.isEnabled = ready && !saving && !card.confirmingRemoval
            card.remove.isEnabled = ready && !saving && hasCredentials(for: service) && !card.confirmingRemoval
            card.confirmation.isHidden = !card.confirmingRemoval
            card.confirm.isEnabled = ready && !saving
            card.cancel.isEnabled = !saving
            card.message.isHidden = card.message.stringValue.isEmpty
        }
    }

    @objc private func retryLoad(_ sender: Any?) {
        guard !loading, !saving else { return }
        setLoading()
        onRetryLoad?()
    }

    @objc private func save(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag) else { return }
        let card = card(for: service)
        guard !card.confirmingRemoval else { return }
        var value = credentials
        if service == .machine {
            let id = idField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            let secret = secretField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !id.isEmpty, !secret.isEmpty else {
                card.setMessage("请完整填写 AccessKey ID 和 AccessKey Secret。", error: true)
                refreshState()
                return
            }
            value.alibabaAccessKeyID = id
            value.alibabaAccessKeySecret = secret
        } else {
            let key = qwenField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !key.isEmpty else {
                card.setMessage("请填写 API Key。", error: true)
                refreshState()
                return
            }
            value.qwenAPIKey = key
        }
        persist(value, service: service, removing: false)
    }

    @objc private func requestRemoval(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag), hasCredentials(for: service) else { return }
        card(for: service).confirmingRemoval = true
        refreshState()
    }

    @objc private func cancelRemoval(_ sender: NSButton) {
        guard !saving, let service = Service(rawValue: sender.tag) else { return }
        card(for: service).confirmingRemoval = false
        refreshState()
    }

    @objc private func confirmRemoval(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag),
              card(for: service).confirmingRemoval, hasCredentials(for: service) else { return }
        var value = credentials
        if service == .machine {
            value.alibabaAccessKeyID = ""
            value.alibabaAccessKeySecret = ""
        } else {
            value.qwenAPIKey = ""
        }
        persist(value, service: service, removing: true)
    }

    private func persist(_ value: APICredentials, service: Service, removing: Bool) {
        saving = true
        let card = card(for: service)
        card.confirmingRemoval = false
        card.setMessage(removing ? "正在移除…" : "正在保存…")
        refreshState()
        saveTask = Task { [weak self, saveCredentials] in
            do {
                try Task.checkCancellation()
                try await saveCredentials(value)
                guard let self else { return }
                self.credentials = value
                if service == .machine {
                    self.idField.stringValue = ""
                    self.secretField.stringValue = ""
                } else {
                    self.qwenField.stringValue = ""
                }
                card.setMessage(removing ? "已移除该服务的配置。" : "已保存该服务的配置。")
                self.saving = false
                self.saveTask = nil
                self.refreshState()
                self.onSaved?(value)
            } catch {
                guard let self else { return }
                card.setMessage(error is CancellationError ? "已取消操作，输入已保留。" : error.localizedDescription,
                                error: !(error is CancellationError))
                self.saving = false
                self.saveTask = nil
                self.refreshState()
            }
        }
    }
}

@MainActor
private final class ServiceCard {
    let status = NSTextField(labelWithString: "")
    let message = NSTextField(wrappingLabelWithString: "")
    let save = NSButton(title: "保存", target: nil, action: nil)
    let remove = NSButton(title: "移除配置", target: nil, action: nil)
    let confirm = NSButton(title: "确认移除", target: nil, action: nil)
    let cancel = NSButton(title: "取消", target: nil, action: nil)
    let confirmation = NSStackView()
    var confirmingRemoval = false

    func setMessage(_ text: String, error: Bool = false) {
        message.stringValue = text
        message.textColor = error ? AppColors.error : AppColors.secondaryText
    }
}

@MainActor
private final class CredentialDocumentView: NSView {
    override var isFlipped: Bool { true }
}
