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
    private let machine = ServiceSection()
    private let ai = ServiceSection()
    private let loadMessage = NSTextField(wrappingLabelWithString: "正在读取钥匙串…")
    private let retryButton = ActionButton(title: "重新读取")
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
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 360))
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.drawsBackground = false
        scroll.borderType = .noBorder
        scroll.setAccessibilityIdentifier("credentialServicesScroll")
        scroll.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(scroll)
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: view.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])

        for (field, identifier, placeholder) in [
            (idField, "alibabaAccessKeyID", "AccessKey ID"),
            (secretField, "alibabaAccessKeySecret", "AccessKey Secret"),
            (qwenField, "qwenAPIKey", "API Key（北京）")
        ] {
            field.font = .systemFont(ofSize: 12)
            field.textColor = AppColors.text
            field.backgroundColor = AppColors.background
            field.placeholderAttributedString = NSAttributedString(
                string: placeholder,
                attributes: [.foregroundColor: AppColors.secondaryText]
            )
            field.setAccessibilityLabel(placeholder)
            field.setAccessibilityIdentifier(identifier)
            field.heightAnchor.constraint(greaterThanOrEqualToConstant: 26).isActive = true
        }

        let machineSection = makeSection(machine, service: .machine, title: "阿里云机翻", fields: [idField, secretField])
        let aiSection = makeSection(ai, service: .ai, title: "Qwen-MT-Flash", fields: [qwenField])

        loadMessage.font = .systemFont(ofSize: 11)
        if loading { loadMessage.textColor = AppColors.secondaryText }
        loadMessage.setAccessibilityIdentifier("credentialLoadStatus")

        Style.button(retryButton)
        retryButton.target = self
        retryButton.action = #selector(retryLoad)
        retryButton.setAccessibilityIdentifier("retryLoadCredentials")

        let note = NSTextField(wrappingLabelWithString: "仅存本机钥匙串，AI 需手动触发")
        note.font = .systemFont(ofSize: 11)
        note.textColor = AppColors.secondaryText

        let stack = NSStackView(views: [loadMessage, retryButton, machineSection, Style.separator(), aiSection, note])
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        for child in stack.arrangedSubviews where child !== retryButton {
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

    private func makeSection(_ section: ServiceSection, service: Service, title: String, fields: [NSSecureTextField]) -> NSView {
        let prefix = service == .machine ? "machine" : "ai"
        let heading = NSTextField(labelWithString: title)
        heading.font = .systemFont(ofSize: 12, weight: .semibold)
        heading.textColor = AppColors.text

        section.status.wantsLayer = true
        section.status.font = .systemFont(ofSize: 11)
        section.status.setAccessibilityIdentifier("\(prefix)CredentialStatus")
        section.message.wantsLayer = true
        section.message.font = .systemFont(ofSize: 11)
        section.message.setAccessibilityIdentifier("\(prefix)CredentialMessage")

        for (button, action, identifier) in [
            (section.save, #selector(save(_:)), "\(prefix)SaveCredentials"),
            (section.remove, #selector(requestRemoval(_:)), "\(prefix)RemoveCredentials"),
            (section.confirm, #selector(confirmRemoval(_:)), "\(prefix)ConfirmRemoval"),
            (section.cancel, #selector(cancelRemoval(_:)), "\(prefix)CancelRemoval")
        ] {
            if button === section.save || button === section.confirm || button === section.cancel {
                Style.button(button, primary: button === section.save)
            } else {
                button.isBordered = false
                button.font = .systemFont(ofSize: 11.5)
                button.contentTintColor = AppColors.error
            }
            button.tag = service.rawValue
            button.target = self
            button.action = action
            button.setAccessibilityIdentifier(identifier)
        }

        let headingRow = NSStackView(views: [heading, NSView(), section.status])
        headingRow.orientation = .horizontal
        headingRow.alignment = .centerY

        let buttons = NSStackView(views: [section.save, NSView(), section.remove])
        buttons.orientation = .horizontal
        buttons.alignment = .centerY
        buttons.spacing = 8

        let confirmButtons = NSStackView(views: [section.confirm, section.cancel, NSView()])
        confirmButtons.orientation = .horizontal
        confirmButtons.spacing = 8

        let warning = NSTextField(wrappingLabelWithString: "确认移除该服务配置？")
        warning.font = .systemFont(ofSize: 11)
        warning.textColor = AppColors.warning

        section.confirmation.wantsLayer = true
        section.confirmation.orientation = .vertical
        section.confirmation.alignment = .leading
        section.confirmation.spacing = 6
        section.confirmation.addArrangedSubview(warning)
        section.confirmation.addArrangedSubview(confirmButtons)
        warning.widthAnchor.constraint(equalTo: section.confirmation.widthAnchor).isActive = true

        let form = NSStackView(views: [headingRow] + fields + [buttons, section.confirmation, section.message])
        form.orientation = .vertical
        form.alignment = .leading
        form.spacing = 8
        for child in form.arrangedSubviews {
            child.widthAnchor.constraint(equalTo: form.widthAnchor).isActive = true
        }
        form.setAccessibilityIdentifier("\(prefix)CredentialCard")
        return form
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
        saveTask?.cancel()
    }

    private func section(for service: Service) -> ServiceSection { service == .machine ? machine : ai }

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
            let section = section(for: service)
            let complete = service == .machine
                ? !credentials.alibabaAccessKeyID.isEmpty && !credentials.alibabaAccessKeySecret.isEmpty
                : !credentials.qwenAPIKey.isEmpty
            section.status.stringValue = !ready ? "未读取" : complete ? "已配置" : hasCredentials(for: service) ? "不完整" : "未配置"
            section.status.textColor = complete && ready ? AppColors.success : AppColors.warning
            section.save.isEnabled = ready && !saving && !section.confirmingRemoval
            section.remove.isEnabled = ready && !saving && hasCredentials(for: service) && !section.confirmingRemoval
            let wasConfirmHidden = section.confirmation.isHidden
            section.confirmation.isHidden = !section.confirmingRemoval
            if wasConfirmHidden && section.confirmingRemoval && view.window?.isVisible == true {
                Motion.animateReveal(layer: section.confirmation.layer, dx: 0, dy: -4, duration: 0.14)
            }
            section.confirm.isEnabled = ready && !saving
            section.cancel.isEnabled = !saving
            section.message.isHidden = section.message.stringValue.isEmpty
        }
    }

    @objc private func retryLoad(_ sender: Any?) {
        guard !loading, !saving else { return }
        setLoading()
        onRetryLoad?()
    }

    @objc private func save(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag) else { return }
        let section = section(for: service)
        guard !section.confirmingRemoval else { return }
        var value = credentials
        if service == .machine {
            let id = idField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            let secret = secretField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !id.isEmpty, !secret.isEmpty else {
                section.setMessage("请填完整", error: true)
                refreshState()
                return
            }
            value.alibabaAccessKeyID = id
            value.alibabaAccessKeySecret = secret
        } else {
            let key = qwenField.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
            guard !key.isEmpty else {
                section.setMessage("请填写 API Key", error: true)
                refreshState()
                return
            }
            value.qwenAPIKey = key
        }
        persist(value, service: service, removing: false)
    }

    @objc private func requestRemoval(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag), hasCredentials(for: service) else { return }
        section(for: service).confirmingRemoval = true
        refreshState()
    }

    @objc private func cancelRemoval(_ sender: NSButton) {
        guard !saving, let service = Service(rawValue: sender.tag) else { return }
        section(for: service).confirmingRemoval = false
        refreshState()
    }

    @objc private func confirmRemoval(_ sender: NSButton) {
        guard ready, !loading, !saving, let service = Service(rawValue: sender.tag),
              section(for: service).confirmingRemoval, hasCredentials(for: service) else { return }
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
        let section = section(for: service)
        section.confirmingRemoval = false
        section.setMessage(removing ? "正在移除…" : "正在保存…")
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
                section.setMessage(removing ? "已移除" : "已保存")
                self.saving = false
                self.saveTask = nil
                self.refreshState()
                self.onSaved?(value)
            } catch {
                guard let self else { return }
                section.setMessage(error is CancellationError ? "已取消" : error.localizedDescription,
                                   error: !(error is CancellationError))
                self.saving = false
                self.saveTask = nil
                self.refreshState()
            }
        }
    }
}

@MainActor
private final class ServiceSection {
    let status = NSTextField(labelWithString: "")
    let message = NSTextField(wrappingLabelWithString: "")
    let save = ActionButton(title: "保存")
    let remove = NSButton(title: "移除", target: nil, action: nil)
    let confirm = ActionButton(title: "确认移除")
    let cancel = ActionButton(title: "取消")
    let confirmation = NSStackView()
    var confirmingRemoval = false

    func setMessage(_ text: String, error: Bool = false) {
        if message.stringValue != text, message.window?.isVisible == true {
            Motion.crossfade(layer: message.layer, duration: 0.12)
        }
        message.stringValue = text
        message.textColor = error ? AppColors.error : AppColors.secondaryText
    }
}

@MainActor
private final class CredentialDocumentView: NSView {
    override var isFlipped: Bool { true }
}
