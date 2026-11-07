import AppKit
import TranslationCore

internal func translationTarget(for text: String) -> TargetLanguage {
    let containsHan = text.unicodeScalars.contains { scalar in
        switch scalar.value {
        case 0x3400...0x4DBF, 0x4E00...0x9FFF, 0xF900...0xFAFF,
             0x20000...0x2A6DF, 0x2A700...0x2B73F, 0x2B740...0x2B81F,
             0x2B820...0x2CEAF, 0x2CEB0...0x2EBEF, 0x2EBF0...0x2EE5F,
             0x2F800...0x2FA1F, 0x30000...0x3134F, 0x31350...0x323AF,
             0x323B0...0x3347F:
            return true
        default:
            return false
        }
    }
    return containsHan ? .english : .chinese
}

@MainActor
final class TranslationViewController: NSViewController, NSTextViewDelegate {
    var onSettings: (() -> Void)?
    var onQuit: (() -> Void)?
    var onClose: (() -> Void)?
    var onShortcutSettings: (() -> Void)?

    func updateShortcut(_ name: String, warning: String?) {
        shortcutButton.title = "\(name)\(warning == nil ? " 打开" : " · 不可用，点击查看")"
        if warning?.contains("占用") == true { shortcutButton.title = "\(name) · 已被占用，点击修改" }
        shortcutButton.contentTintColor = warning == nil ? AppColors.secondaryText : AppColors.warning
        shortcutButton.toolTip = warning ?? "修改全局快捷键"
    }

    let sourceTextView: NSTextView = TranslationTextView(placeholder: "输入中文或英文，自动识别互译")
    private(set) var requestTask: Task<Void, Never>?
    var primaryResultText: String { primaryPane.textView.string }
    var qwenResultText: String { qwenPane.textView.string }
    var primaryErrorText: String { primaryPane.errorLabel.stringValue }
    var qwenErrorText: String { qwenPane.errorLabel.stringValue }
    var primarySourceText: String { primaryPane.sourceLabel.stringValue }
    var qwenSourceText: String { qwenPane.sourceLabel.stringValue }
    var settingsEnabled: Bool { settingsButton.isEnabled }
    var statusText: String { statusLabel.stringValue }

    private enum Service {
        case alibaba, qwen
    }

    private let client: TranslationClient
    private let dictionaryLookup: @Sendable (String) async -> DictionaryLookupResult
    private var isLookingUp = false
    private var dictionaryUnavailable = false
    private var credentials: APICredentials
    private var credentialsReady: Bool
    private var credentialsLoading = false
    private var isBusy = false
    private var activeService: Service?
    /// 内容高度变化时回调，参数为翻译页完整内容高度，由 AppDelegate 调整弹窗尺寸。
    var onPreferredHeightChange: ((CGFloat) -> Void)?
    private var resultsStack: NSStackView!
    private var qwenSeparator: NSBox!
    private let primaryPane = TranslationResultPane(source: "翻译结果", placeholder: "短词查释义，长句看译文", identifier: "primaryResult")
    private let qwenPane = TranslationResultPane(source: "Qwen-MT-Flash", placeholder: "AI 翻译结果 · 仅点击调用", identifier: "qwenResult")
    private let primaryButton = NSButton(title: "翻译", target: nil, action: nil)
    private let qwenButton = NSButton(title: "AI 翻译", target: nil, action: nil)
    private let machineOnlyButton = NSButton(title: "使用机器翻译", target: nil, action: nil)
    private var dictionaryRecoveryRow: NSStackView!
    private let settingsButton = NSButton(title: "设置", target: nil, action: nil)
    private let quitButton = NSButton(title: "退出", target: nil, action: nil)
    private let cancelButton = NSButton(title: "取消", target: nil, action: nil)
    private let statusLabel = NSTextField(labelWithString: "")
    private let shortcutButton = NSButton(title: "快捷键", target: nil, action: nil)

    init(client: TranslationClient = TranslationClient(), credentials: APICredentials = APICredentials(),
         credentialsReady: Bool = false,
         dictionaryLookup: @escaping @Sendable (String) async -> DictionaryLookupResult = LocalDictionary.lookup) {
        self.client = client
        self.credentials = credentials
        self.credentialsReady = credentialsReady
        self.dictionaryLookup = dictionaryLookup
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("蛋蛋翻译使用代码创建界面")
    }

    override func loadView() {
        view = GlassStyle.background()
        preferredContentSize = NSSize(width: 420, height: 480)
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 0
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 14),
            stack.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -14),
            stack.topAnchor.constraint(equalTo: view.topAnchor, constant: 12),
            stack.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -10)
        ])

        let icon = NSImageView()
        if let url = AppResources.bundle?.url(forResource: "BrandIcon", withExtension: "png") {
            icon.image = NSImage(contentsOf: url)
        }
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.wantsLayer = true
        icon.layer?.cornerRadius = 6
        icon.layer?.masksToBounds = true
        icon.setAccessibilityElement(false)
        icon.widthAnchor.constraint(equalToConstant: 26).isActive = true
        icon.heightAnchor.constraint(equalToConstant: 26).isActive = true
        let title = label("蛋蛋翻译", size: 13, color: AppColors.text)
        title.font = .systemFont(ofSize: 13, weight: .semibold)
        configure(settingsButton, identifier: "settings", action: #selector(showSettings(_:)))
        let header = row([icon, title, NSView(), settingsButton])
        append(header, to: stack)
        header.heightAnchor.constraint(equalToConstant: 30).isActive = true
        stack.setCustomSpacing(10, after: header)

        configureTextView(sourceTextView, editable: true)
        sourceTextView.delegate = self
        sourceTextView.setAccessibilityIdentifier("sourceText")
        sourceTextView.setAccessibilityLabel("原文")
        sourceTextView.minSize = NSSize(width: 0, height: 76)
        sourceTextView.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        sourceTextView.isVerticallyResizable = true
        sourceTextView.autoresizingMask = [.width]
        let source = sourceTextView as! TranslationTextView
        source.onCommandReturn = { [weak self] in self?.translatePrimary(nil) }
        source.onClose = { [weak self] in self?.escape() }
        let sourceScroll = scrollView(document: sourceTextView)
        let sourceCard = GlassStyle.card(containing: sourceScroll, inset: 10)
        append(sourceCard, to: stack)
        sourceCard.heightAnchor.constraint(equalToConstant: 96).isActive = true
        stack.setCustomSpacing(10, after: sourceCard)

        configure(primaryButton, identifier: "primaryTranslate", action: #selector(translatePrimary(_:)))
        primaryButton.title = "翻译  ⌘↩"
        GlassStyle.button(primaryButton, primary: true)
        primaryButton.toolTip = "英文短词优先查 ECDICT 离线词库，未收录时机翻；中文和句子直接机翻 · ⌘↩"
        configure(qwenButton, identifier: "qwenTranslate", action: #selector(translateWithQwen(_:)))
        GlassStyle.button(qwenButton)
        qwenButton.toolTip = "Qwen-MT-Flash · 仅点击调用"
        let actions = row([primaryButton, qwenButton, NSView()])
        actions.spacing = 8
        append(actions, to: stack)
        actions.heightAnchor.constraint(equalToConstant: 30).isActive = true
        statusLabel.font = .systemFont(ofSize: 11)
        statusLabel.textColor = AppColors.secondaryText
        configure(cancelButton, identifier: "cancelTranslation", action: #selector(cancelRequest(_:)))
        let statusRow = row([statusLabel, NSView(), cancelButton])
        append(statusRow, to: stack)
        statusRow.heightAnchor.constraint(equalToConstant: 24).isActive = true
        stack.setCustomSpacing(6, after: statusRow)

        configure(machineOnlyButton, identifier: "machineOnly", action: #selector(translateMachineOnly(_:)))
        dictionaryRecoveryRow = row([machineOnlyButton, NSView()])
        dictionaryRecoveryRow.isHidden = true
        append(dictionaryRecoveryRow, to: stack)
        stack.setCustomSpacing(6, after: dictionaryRecoveryRow)


        let results = NSStackView()
        results.orientation = .vertical
        results.alignment = .leading
        results.spacing = 8
        append(primaryPane, to: results)
        qwenSeparator = separator()
        append(qwenSeparator, to: results)
        append(qwenPane, to: results)
        // 面板高度由内容决定，剩余空间由吸底占位视图吸收。
        let resultsSpacer = NSView()
        resultsSpacer.setContentHuggingPriority(NSLayoutConstraint.Priority(1), for: .vertical)
        append(resultsSpacer, to: results)
        results.setContentHuggingPriority(.defaultLow, for: .vertical)
        results.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        resultsStack = results
        let resultsCard = GlassStyle.card(containing: results)
        append(resultsCard, to: stack)
        stack.setCustomSpacing(8, after: resultsCard)
        for pane in [primaryPane, qwenPane] {
            pane.textView.onClose = { [weak self] in self?.escape() }
        }
        primaryPane.onContentHeightChange = { [weak self] in self?.updatePreferredHeight() }
        qwenPane.onContentHeightChange = { [weak self] in
            self?.refreshQwenVisibility()
            self?.updatePreferredHeight()
        }
        refreshQwenVisibility()

        configure(quitButton, identifier: "quit", action: #selector(quit(_:)))
        quitButton.font = .systemFont(ofSize: 12)
        shortcutButton.target = self
        shortcutButton.action = #selector(openShortcutSettings)
        shortcutButton.isBordered = false
        shortcutButton.font = .systemFont(ofSize: 10)
        shortcutButton.setAccessibilityIdentifier("shortcutHint")
        let footer = row([shortcutButton, label("Enter 换行", size: 10, color: AppColors.secondaryText), NSView(), quitButton])
        append(footer, to: stack)
        footer.heightAnchor.constraint(equalToConstant: 28).isActive = true
        refreshControls()
    }

    @objc private func openShortcutSettings(_ sender: Any?) {
        guard !isBusy, !credentialsLoading else { return }
        onShortcutSettings?()
    }

    func updateCredentials(_ credentials: APICredentials) {
        self.credentials = credentials
        credentialsReady = true
        credentialsLoading = false
        refreshControls()
    }

    func setCredentialsLoading(_ loading: Bool) {
        credentialsLoading = loading
        refreshControls()
    }

    func focusInput() {
        _ = view
        view.window?.makeFirstResponder(sourceTextView)
        sourceTextView.selectAll(nil)
    }

    func cancelTranslation() {
        requestTask?.cancel()
        if isViewLoaded { refreshControls() }
    }

    private func escape() {
        if isBusy { cancelTranslation() }
        else { onClose?() }
    }

    @objc private func cancelRequest(_ sender: Any?) { cancelTranslation() }

    /// AI 结果区只在本次原文下有译文或错误时出现，未调用 AI 时不占空间。
    private func refreshQwenVisibility() {
        let visible = !qwenPane.textView.string.isEmpty || !qwenPane.errorLabel.stringValue.isEmpty
        qwenPane.isHidden = !visible
        qwenSeparator.isHidden = !visible
    }

    /// 结果区高度随内容变化后，计算翻译页的完整目标高度并通知弹窗调整。
    private func updatePreferredHeight() {
        _ = view
        let fitting = resultsStack.fittingSize.height
        guard fitting > 0, abs(resultsStack.frame.height - fitting) > 0.5 else { return }
        onPreferredHeightChange?(view.frame.height - resultsStack.frame.height + fitting)
    }

    func textDidChange(_ notification: Notification) {
        sourceTextDidChange()
    }

    func sourceTextDidChange() {
        guard !isBusy else { return }
        primaryPane.clear()
        primaryPane.setSource("翻译结果")
        dictionaryUnavailable = false
        qwenPane.clear()
        sourceTextView.needsDisplay = true
        refreshControls()
    }

    override func cancelOperation(_ sender: Any?) {
        escape()
    }

    @objc func translatePrimary(_ sender: Any?) {
        translate(using: .alibaba, lookupFirst: true)
    }

    @objc func translateWithQwen(_ sender: Any?) {
        translate(using: .qwen)
    }

    @objc func translateMachineOnly(_ sender: Any?) {
        guard dictionaryUnavailable else { return }
        translate(using: .alibaba)
    }


    @objc private func showSettings(_ sender: Any?) {
        guard !isBusy, !credentialsLoading else { return }
        onSettings?()
    }

    @objc private func quit(_ sender: Any?) {
        onQuit?()
    }

    private func translate(using service: Service, lookupFirst: Bool = false) {
        _ = view
        guard !isBusy, !credentialsLoading else { return }
        let pane = service == .alibaba ? primaryPane : qwenPane
        let text = sourceTextView.string
        let term = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !term.isEmpty else {
            pane.setError("请输入需要翻译的原文")
            return
        }
        let shouldLookup = lookupFirst && LocalDictionary.isCandidate(text)
        let target = translationTarget(for: text)
        let credentials = credentials
        // 在创建 Task 前锁定，词典查询和后续机翻共享同一次提交。
        isBusy = true
        isLookingUp = shouldLookup
        activeService = service
        pane.setError(nil)
        refreshControls()
        requestTask = Task { [weak self, client, dictionaryLookup] in
            guard let self else { return }
            defer {
                self.isBusy = false
                self.isLookingUp = false
                self.activeService = nil
                self.requestTask = nil
                self.refreshControls()
            }
            do {
                try Task.checkCancellation()
                if shouldLookup {
                    let lookup = await dictionaryLookup(term)
                    try Task.checkCancellation()
                    self.isLookingUp = false
                    switch lookup {
                    case .definition(let definition):
                        self.dictionaryUnavailable = false
                        pane.setSource("词典释义 · ECDICT 离线词库")
                        pane.setResult(definition)
                        return
                    case .notFound:
                        self.dictionaryUnavailable = false
                        self.refreshControls()
                    case .unavailable:
                        self.dictionaryUnavailable = true
                        if pane.textView.string.isEmpty { pane.setSource("ECDICT 词库不可用") }
                        pane.setError("离线词库缺失或无法读取，请重新打包或安装蛋蛋翻译。也可以点击“使用机器翻译”。")
                        return
                    }
                }
                let requiredCredentials = service == .alibaba
                    ? [credentials.alibabaAccessKeyID, credentials.alibabaAccessKeySecret] : [credentials.qwenAPIKey]
                guard self.credentialsReady,
                      requiredCredentials.allSatisfy({ !$0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }) else {
                    pane.setError("缺少本服务凭据，请在设置中配置后再翻译")
                    return
                }
                let result: TranslationResult
                switch service {
                case .alibaba:
                    result = try await client.translateWithAlibaba(text, to: target,
                        accessKeyID: credentials.alibabaAccessKeyID, accessKeySecret: credentials.alibabaAccessKeySecret)
                case .qwen:
                    result = try await client.translateWithQwen(text, to: target, apiKey: credentials.qwenAPIKey)
                }
                try Task.checkCancellation()
                if service == .alibaba {
                    self.dictionaryUnavailable = false
                    pane.setSource("机器翻译 · 阿里云")
                }
                pane.setResult(result.text)
            } catch {
                if !Task.isCancelled { pane.setError(error.localizedDescription) }
            }
        }
    }

    private func refreshControls() {
        sourceTextView.isEditable = !isBusy
        primaryButton.isEnabled = !isBusy && !credentialsLoading
        qwenButton.isEnabled = !isBusy && credentialsReady && !credentialsLoading
        machineOnlyButton.isEnabled = !isBusy && credentialsReady && !credentialsLoading
        if let dictionaryRecoveryRow {
            let hidden = !dictionaryUnavailable
            if dictionaryRecoveryRow.isHidden != hidden {
                dictionaryRecoveryRow.isHidden = hidden
                updatePreferredHeight()
            }
        }
        settingsButton.isEnabled = !isBusy && !credentialsLoading
        shortcutButton.isEnabled = !isBusy && !credentialsLoading
        cancelButton.isHidden = !isBusy
        cancelButton.isEnabled = isBusy && requestTask?.isCancelled != true
        let direction = translationTarget(for: sourceTextView.string) == .english ? "中文 → 英文" : "英文 → 中文"
        let state: String
        if isBusy, requestTask?.isCancelled == true {
            state = "正在取消…"
        } else if isLookingUp {
            state = "查询 ECDICT 离线词库中…"
        } else if let activeService {
            state = activeService == .alibaba ? "阿里云机器翻译中…" : "AI 翻译中…"
        } else if credentialsLoading {
            state = "正在读取凭据…"
        } else if !credentialsReady {
            state = "本地查词无需凭据；联网翻译请配置"
        } else {
            state = LocalDictionary.isCandidate(sourceTextView.string) ? "优先离线查词 · 未收录时机翻" : "按原文自动判定"
        }
        statusLabel.stringValue = "\(direction) · \(state)"
    }

    private func configure(_ button: NSButton, identifier: String, action: Selector) {
        button.isBordered = false
        button.font = .systemFont(ofSize: 13)
        button.contentTintColor = AppColors.secondaryText
        button.target = self
        button.action = action
        button.setAccessibilityIdentifier(identifier)
    }
}

@MainActor
private final class TranslationTextView: NSTextView {
    let placeholder: String
    var onCommandReturn: (() -> Void)?
    var onClose: (() -> Void)?

    init(placeholder: String) {
        self.placeholder = placeholder
        let storage = NSTextStorage()
        let manager = NSLayoutManager()
        let container = NSTextContainer(containerSize: NSSize(width: 388, height: CGFloat.greatestFiniteMagnitude))
        storage.addLayoutManager(manager)
        manager.addTextContainer(container)
        super.init(frame: NSRect(x: 0, y: 0, width: 388, height: 24), textContainer: container)
    }

    required init?(coder: NSCoder) {
        fatalError("蛋蛋翻译使用代码创建文本区")
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        if string.isEmpty {
            let rect = NSRect(x: textContainerOrigin.x, y: textContainerOrigin.y,
                              width: bounds.width - textContainerOrigin.x, height: bounds.height)
            effectiveAppearance.performAsCurrentDrawingAppearance {
                (placeholder as NSString).draw(in: rect, withAttributes: [
                    .font: NSFont.systemFont(ofSize: 14), .foregroundColor: AppColors.secondaryText
                ])
            }
        }
    }

    private func handleCommandReturn(_ event: NSEvent) -> Bool {
        let modifiers = event.modifierFlags.intersection([.command, .control, .option, .shift])
        guard (event.keyCode == 36 || event.keyCode == 76), modifiers == .command,
              !hasMarkedText(), let onCommandReturn else { return false }
        onCommandReturn()
        return true
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if handleCommandReturn(event) { return true }
        return super.performKeyEquivalent(with: event)
    }

    override func keyDown(with event: NSEvent) {
        if handleCommandReturn(event) { return }
        if event.keyCode == 53, !hasMarkedText(), let onClose {
            onClose()
            return
        }
        super.keyDown(with: event)
    }

    override func cancelOperation(_ sender: Any?) {
        if hasMarkedText() {
            super.cancelOperation(sender)
        } else {
            onClose?()
        }
    }
}

/// 翻转坐标系的容器：保证滚动原点恒为顶部，矮内容顶部对齐，避免非翻转坐标下锚定位置随历史漂移。
@MainActor
private final class FlippedStackView: NSStackView {
    override var isFlipped: Bool { true }
}

@MainActor
private final class TranslationResultPane: NSView {
    /// 译文区最大高度，超出后滚动查看。
    private static let maxTextHeight: CGFloat = 240
    let sourceLabel: NSTextField
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    let textView: TranslationTextView
    private let badge = NSTextField(labelWithString: "")
    private let copyButton = NSButton(title: "复制", target: nil, action: nil)
    private let scroll: NSScrollView
    private let document = FlippedStackView()
    private var textHeight: NSLayoutConstraint!
    private var scrollHeight: NSLayoutConstraint!
    private var layoutWidth: CGFloat = 0
    var onContentHeightChange: (() -> Void)?

    init(source: String, placeholder: String, identifier: String) {
        sourceLabel = label(source, size: 11, color: AppColors.secondaryText)
        textView = TranslationTextView(placeholder: placeholder)
        scroll = scrollView(document: document)
        super.init(frame: .zero)
        configureTextView(textView, editable: false)
        textView.setAccessibilityIdentifier(identifier)
        textView.setAccessibilityLabel(source + "译文")
        textView.isVerticallyResizable = false
        textView.translatesAutoresizingMaskIntoConstraints = false
        errorLabel.font = .systemFont(ofSize: 12)
        errorLabel.textColor = AppColors.error
        errorLabel.maximumNumberOfLines = 0
        errorLabel.lineBreakMode = .byWordWrapping
        errorLabel.isSelectable = true
        errorLabel.isHidden = true
        document.orientation = .vertical
        document.alignment = .leading
        document.spacing = 4
        document.translatesAutoresizingMaskIntoConstraints = false
        append(textView, to: document)
        append(errorLabel, to: document)
        textHeight = textView.heightAnchor.constraint(equalToConstant: 24)
        textHeight.isActive = true
        scrollHeight = scroll.heightAnchor.constraint(equalToConstant: 24)
        scrollHeight.isActive = true
        badge.font = .systemFont(ofSize: 10, weight: .medium)
        badge.setContentHuggingPriority(.required, for: .horizontal)
        copyButton.isBordered = false
        copyButton.font = .systemFont(ofSize: 11)
        copyButton.contentTintColor = AppColors.secondaryText
        copyButton.target = self
        copyButton.action = #selector(copyResult(_:))
        copyButton.isEnabled = false
        copyButton.setAccessibilityIdentifier(identifier == "primaryResult" ? "copyPrimaryResult" : "copyQwenResult")
        copyButton.setAccessibilityLabel(source + "复制")
        let header = row([badge, sourceLabel, NSView(), copyButton])
        header.translatesAutoresizingMaskIntoConstraints = false
        scroll.translatesAutoresizingMaskIntoConstraints = false
        addSubview(header)
        addSubview(scroll)
        NSLayoutConstraint.activate([
            header.topAnchor.constraint(equalTo: topAnchor),
            header.leadingAnchor.constraint(equalTo: leadingAnchor),
            header.trailingAnchor.constraint(equalTo: trailingAnchor),
            header.heightAnchor.constraint(equalToConstant: 24),
            scroll.topAnchor.constraint(equalTo: header.bottomAnchor, constant: 4),
            scroll.leadingAnchor.constraint(equalTo: leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: bottomAnchor),
            document.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor),
            document.topAnchor.constraint(equalTo: scroll.contentView.topAnchor),
            document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor)
        ])
        setSource(source)
    }

    required init?(coder: NSCoder) {
        fatalError("蛋蛋翻译使用代码创建结果区")
    }

    override func layout() {
        super.layout()
        let width = scroll.contentSize.width
        // 布局中重算只更新高度，不回调外层：避免在布局过程里改窗口尺寸造成重入。
        if width > 0, width != layoutWidth { updateTextHeight(width: width, notify: false) }
    }

    func setSource(_ source: String) {
        sourceLabel.stringValue = source
        textView.setAccessibilityLabel(source)
        let offline = source.hasPrefix("词典")
        badge.stringValue = offline ? "离线" : source.hasPrefix("机器") ? "机翻" : source.contains("Qwen") ? "AI" : "译文"
        badge.textColor = offline ? AppColors.success : AppColors.accent
        copyButton.setAccessibilityLabel(source + "复制")
    }

    func setResult(_ text: String) {
        textView.string = text
        textView.needsDisplay = true
        copyButton.isEnabled = !text.isEmpty
        copyButton.title = "复制"
        setError(nil)
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    func setError(_ error: String?) {
        errorLabel.stringValue = error ?? ""
        errorLabel.isHidden = error == nil
        updateTextHeight(width: layoutWidth > 0 ? layoutWidth : scroll.contentSize.width, notify: true)
    }

    func clear() {
        textView.string = ""
        textView.needsDisplay = true
        copyButton.isEnabled = false
        copyButton.title = "复制"
        setError(nil)
    }

    @objc private func copyResult(_ sender: Any?) {
        guard !textView.string.isEmpty else { return }
        NSPasteboard.general.clearContents()
        if NSPasteboard.general.setString(textView.string, forType: .string) {
            copyButton.title = "已复制"
        } else {
            setError("无法写入剪贴板，请选中译文手动复制。")
        }
    }

    private func updateTextHeight(width: CGFloat, notify: Bool) {
        let width = width > 0 ? width : 388
        layoutWidth = width
        errorLabel.preferredMaxLayoutWidth = width
        guard let container = textView.textContainer, let manager = textView.layoutManager else { return }
        container.containerSize = NSSize(width: width, height: .greatestFiniteMagnitude)
        manager.ensureLayout(for: container)
        textHeight.constant = max(24, ceil(manager.usedRect(for: container).height) + 2 * textView.textContainerInset.height)
        let errorHeight = errorLabel.isHidden ? 0 : ceil(errorLabel.fittingSize.height) + document.spacing
        scrollHeight.constant = min(textHeight.constant + errorHeight, Self.maxTextHeight)
        if notify { onContentHeightChange?() }
    }
}

@MainActor
private func configureTextView(_ textView: NSTextView, editable: Bool) {
    textView.isEditable = editable
    textView.isSelectable = true
    textView.isRichText = false
    textView.importsGraphics = false
    textView.allowsUndo = editable
    textView.drawsBackground = false
    textView.font = .systemFont(ofSize: 14)
    textView.textColor = AppColors.text
    textView.insertionPointColor = AppColors.accent
    textView.selectedTextAttributes = [.backgroundColor: AppColors.accent, .foregroundColor: AppColors.onAccent]
    textView.textContainerInset = NSSize(width: 0, height: 4)
    textView.isHorizontallyResizable = false
    textView.textContainer?.widthTracksTextView = true
    textView.textContainer?.lineFragmentPadding = 0
    textView.isAutomaticQuoteSubstitutionEnabled = false
    textView.isAutomaticDashSubstitutionEnabled = false
    textView.isAutomaticTextReplacementEnabled = false
    textView.isAutomaticSpellingCorrectionEnabled = false
    let paragraph = NSMutableParagraphStyle()
    paragraph.lineSpacing = 4
    textView.defaultParagraphStyle = paragraph
}

@MainActor
private func scrollView(document: NSView) -> NSScrollView {
    let scroll = NSScrollView()
    scroll.borderType = .noBorder
    scroll.drawsBackground = false
    scroll.hasVerticalScroller = true
    scroll.hasHorizontalScroller = false
    scroll.autohidesScrollers = true
    scroll.documentView = document
    return scroll
}

@MainActor
private func label(_ text: String, size: CGFloat, color: NSColor) -> NSTextField {
    let label = NSTextField(labelWithString: text)
    label.font = .systemFont(ofSize: size)
    label.textColor = color
    return label
}

@MainActor
private func row(_ views: [NSView]) -> NSStackView {
    let stack = NSStackView(views: views)
    stack.orientation = .horizontal
    stack.alignment = .centerY
    stack.spacing = 8
    return stack
}

@MainActor
private func append(_ view: NSView, to stack: NSStackView) {
    view.translatesAutoresizingMaskIntoConstraints = false
    stack.addArrangedSubview(view)
    view.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
}

@MainActor
private func separator() -> NSBox {
    let line = NSBox()
    line.boxType = .separator
    line.heightAnchor.constraint(equalToConstant: 1).isActive = true
    return line
}
