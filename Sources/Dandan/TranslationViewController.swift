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
    var hotKeyWarning: String? {
        didSet {
            hotKeyWarningLabel.stringValue = hotKeyWarning ?? ""
            hotKeyWarningLabel.isHidden = hotKeyWarning == nil || hotKeyWarning?.isEmpty == true
        }
    }

    let sourceTextView: NSTextView = TranslationTextView(placeholder: "输入中文或英文，自动识别互译")
    private(set) var requestTask: Task<Void, Never>?
    var alibabaResultText: String { alibabaPane.textView.string }
    var qwenResultText: String { qwenPane.textView.string }
    var alibabaErrorText: String { alibabaPane.errorLabel.stringValue }
    var qwenErrorText: String { qwenPane.errorLabel.stringValue }
    var alibabaSourceText: String { alibabaPane.sourceLabel.stringValue }
    var qwenSourceText: String { qwenPane.sourceLabel.stringValue }
    var settingsEnabled: Bool { settingsButton.isEnabled }
    var statusText: String { statusLabel.stringValue }

    private enum Service {
        case alibaba, qwen
    }

    private let client: TranslationClient
    private var credentials: APICredentials
    private var credentialsReady: Bool
    private var credentialsLoading = false
    private var isBusy = false
    private var activeService: Service?
    private let alibabaPane = TranslationResultPane(source: "阿里云机器翻译", placeholder: "机器翻译结果", identifier: "alibabaResult")
    private let qwenPane = TranslationResultPane(source: "Qwen-MT-Flash", placeholder: "AI 翻译结果 · 仅点击调用", identifier: "qwenResult")
    private let alibabaButton = NSButton(title: "机器翻译", target: nil, action: nil)
    private let qwenButton = NSButton(title: "AI 翻译", target: nil, action: nil)
    private let settingsButton = NSButton(title: "设置", target: nil, action: nil)
    private let quitButton = NSButton(title: "退出", target: nil, action: nil)
    private let statusLabel = NSTextField(labelWithString: "")
    private let hotKeyWarningLabel = NSTextField(wrappingLabelWithString: "")

    init(client: TranslationClient = TranslationClient(), credentials: APICredentials = APICredentials(), credentialsReady: Bool = false) {
        self.client = client
        self.credentials = credentials
        self.credentialsReady = credentialsReady
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("蛋蛋翻译使用代码创建界面")
    }

    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
        preferredContentSize = NSSize(width: 420, height: 480)
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 0
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: view.topAnchor, constant: 14),
            stack.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -10)
        ])

        let title = label("蛋蛋翻译", size: 12, color: .secondaryLabelColor)
        title.font = .systemFont(ofSize: 12, weight: .medium)
        configure(settingsButton, identifier: "settings", action: #selector(showSettings(_:)))
        let header = row([title, NSView(), settingsButton])
        append(header, to: stack)
        header.heightAnchor.constraint(equalToConstant: 24).isActive = true
        stack.setCustomSpacing(8, after: header)

        configureTextView(sourceTextView, editable: true)
        sourceTextView.delegate = self
        sourceTextView.setAccessibilityIdentifier("sourceText")
        sourceTextView.setAccessibilityLabel("原文")
        sourceTextView.minSize = NSSize(width: 0, height: 92)
        sourceTextView.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        sourceTextView.isVerticallyResizable = true
        sourceTextView.autoresizingMask = [.width]
        let source = sourceTextView as! TranslationTextView
        source.onCommandReturn = { [weak self] in self?.translateWithAlibaba(nil) }
        source.onClose = { [weak self] in self?.onClose?() }
        let sourceScroll = scrollView(document: sourceTextView)
        append(sourceScroll, to: stack)
        sourceScroll.heightAnchor.constraint(equalToConstant: 92).isActive = true
        let inputSeparator = separator()
        append(inputSeparator, to: stack)
        stack.setCustomSpacing(10, after: inputSeparator)

        configure(alibabaButton, identifier: "alibabaTranslate", action: #selector(translateWithAlibaba(_:)))
        alibabaButton.font = .systemFont(ofSize: 13, weight: .semibold)
        alibabaButton.contentTintColor = .controlAccentColor
        alibabaButton.toolTip = "阿里云机器翻译 · ⌘↩"
        configure(qwenButton, identifier: "qwenTranslate", action: #selector(translateWithQwen(_:)))
        qwenButton.toolTip = "Qwen-MT-Flash · 仅点击调用"
        let actions = row([alibabaButton, label("⌘↩", size: 11, color: .tertiaryLabelColor), qwenButton, NSView()])
        actions.spacing = 10
        append(actions, to: stack)
        actions.heightAnchor.constraint(equalToConstant: 28).isActive = true
        statusLabel.font = .systemFont(ofSize: 11)
        statusLabel.textColor = .secondaryLabelColor
        append(statusLabel, to: stack)
        statusLabel.heightAnchor.constraint(equalToConstant: 18).isActive = true
        stack.setCustomSpacing(6, after: statusLabel)

        hotKeyWarningLabel.font = .systemFont(ofSize: 11)
        hotKeyWarningLabel.textColor = .systemRed
        hotKeyWarningLabel.maximumNumberOfLines = 0
        hotKeyWarningLabel.lineBreakMode = .byWordWrapping
        hotKeyWarningLabel.isHidden = hotKeyWarning == nil || hotKeyWarning?.isEmpty == true
        hotKeyWarningLabel.stringValue = hotKeyWarning ?? ""
        append(hotKeyWarningLabel, to: stack)
        stack.setCustomSpacing(6, after: hotKeyWarningLabel)

        let results = NSStackView()
        results.orientation = .vertical
        results.alignment = .leading
        results.spacing = 8
        append(alibabaPane, to: results)
        append(separator(), to: results)
        append(qwenPane, to: results)
        alibabaPane.heightAnchor.constraint(equalTo: qwenPane.heightAnchor).isActive = true
        alibabaPane.heightAnchor.constraint(greaterThanOrEqualToConstant: 44).isActive = true
        results.setContentHuggingPriority(.defaultLow, for: .vertical)
        results.setContentCompressionResistancePriority(.defaultLow, for: .vertical)
        append(results, to: stack)
        stack.setCustomSpacing(8, after: results)
        for pane in [alibabaPane, qwenPane] {
            pane.textView.onClose = { [weak self] in self?.onClose?() }
        }

        append(separator(), to: stack)
        configure(quitButton, identifier: "quit", action: #selector(quit(_:)))
        quitButton.font = .systemFont(ofSize: 12)
        let footer = row([label("⌃⌥⌘T 打开", size: 11, color: .tertiaryLabelColor), NSView(), quitButton])
        append(footer, to: stack)
        footer.heightAnchor.constraint(equalToConstant: 28).isActive = true
        refreshControls()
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
    }

    func cancelTranslation() {
        requestTask?.cancel()
    }

    func textDidChange(_ notification: Notification) {
        sourceTextDidChange()
    }

    func sourceTextDidChange() {
        guard !isBusy else { return }
        alibabaPane.clear()
        qwenPane.clear()
        sourceTextView.needsDisplay = true
        refreshControls()
    }

    override func cancelOperation(_ sender: Any?) {
        onClose?()
    }

    @objc func translateWithAlibaba(_ sender: Any?) {
        translate(using: .alibaba)
    }

    @objc func translateWithQwen(_ sender: Any?) {
        translate(using: .qwen)
    }

    @objc private func showSettings(_ sender: Any?) {
        guard !isBusy, !credentialsLoading else { return }
        onSettings?()
    }

    @objc private func quit(_ sender: Any?) {
        onQuit?()
    }

    private func translate(using service: Service) {
        _ = view
        guard !isBusy, credentialsReady, !credentialsLoading else { return }
        let pane = service == .alibaba ? alibabaPane : qwenPane
        let text = sourceTextView.string
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            pane.setError("请输入需要翻译的原文")
            return
        }
        let requiredCredentials = service == .alibaba
            ? [credentials.alibabaAccessKeyID, credentials.alibabaAccessKeySecret] : [credentials.qwenAPIKey]
        guard requiredCredentials.allSatisfy({ !$0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }) else {
            pane.setError("缺少本服务凭据，请在设置中配置后再翻译")
            return
        }
        let target = translationTarget(for: text)
        let credentials = credentials
        // 在创建 Task 前锁定，阻止同一轮事件中的重复付费提交。
        isBusy = true
        activeService = service
        pane.setError(nil)
        refreshControls()
        requestTask = Task { [weak self, client] in
            guard let self else { return }
            defer {
                self.isBusy = false
                self.activeService = nil
                self.requestTask = nil
                self.refreshControls()
            }
            do {
                let result: TranslationResult
                switch service {
                case .alibaba:
                    result = try await client.translateWithAlibaba(text, to: target,
                        accessKeyID: credentials.alibabaAccessKeyID, accessKeySecret: credentials.alibabaAccessKeySecret)
                case .qwen:
                    result = try await client.translateWithQwen(text, to: target, apiKey: credentials.qwenAPIKey)
                }
                try Task.checkCancellation()
                pane.setResult(result.text)
            } catch {
                if !Task.isCancelled { pane.setError(error.localizedDescription) }
            }
        }
    }

    private func refreshControls() {
        sourceTextView.isEditable = !isBusy
        alibabaButton.isEnabled = !isBusy && credentialsReady && !credentialsLoading
        qwenButton.isEnabled = alibabaButton.isEnabled
        settingsButton.isEnabled = !isBusy && !credentialsLoading
        let direction = translationTarget(for: sourceTextView.string) == .english ? "中文 → 英文" : "英文 → 中文"
        let state: String
        if let activeService {
            state = activeService == .alibaba ? "阿里云机器翻译中…" : "AI 翻译中…"
        } else if credentialsLoading {
            state = "正在读取凭据…"
        } else if !credentialsReady {
            state = "凭据未就绪，请打开设置"
        } else {
            state = "按原文自动判定"
        }
        statusLabel.stringValue = "\(direction) · \(state)"
    }

    private func configure(_ button: NSButton, identifier: String, action: Selector) {
        button.isBordered = false
        button.font = .systemFont(ofSize: 13)
        button.contentTintColor = .secondaryLabelColor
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
            (placeholder as NSString).draw(in: rect, withAttributes: [
                .font: NSFont.systemFont(ofSize: 14), .foregroundColor: NSColor.tertiaryLabelColor
            ])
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

@MainActor
private final class TranslationResultPane: NSView {
    let sourceLabel: NSTextField
    let errorLabel = NSTextField(wrappingLabelWithString: "")
    let textView: TranslationTextView
    private let scroll: NSScrollView
    private let document = NSStackView()
    private var textHeight: NSLayoutConstraint!
    private var layoutWidth: CGFloat = 0

    init(source: String, placeholder: String, identifier: String) {
        sourceLabel = label(source, size: 10, color: .tertiaryLabelColor)
        textView = TranslationTextView(placeholder: placeholder)
        scroll = scrollView(document: document)
        super.init(frame: .zero)
        configureTextView(textView, editable: false)
        textView.setAccessibilityIdentifier(identifier)
        textView.setAccessibilityLabel(source + "译文")
        textView.isVerticallyResizable = false
        textView.translatesAutoresizingMaskIntoConstraints = false
        errorLabel.font = .systemFont(ofSize: 12)
        errorLabel.textColor = .systemRed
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
        sourceLabel.translatesAutoresizingMaskIntoConstraints = false
        scroll.translatesAutoresizingMaskIntoConstraints = false
        addSubview(sourceLabel)
        addSubview(scroll)
        NSLayoutConstraint.activate([
            sourceLabel.topAnchor.constraint(equalTo: topAnchor),
            sourceLabel.leadingAnchor.constraint(equalTo: leadingAnchor),
            sourceLabel.trailingAnchor.constraint(equalTo: trailingAnchor),
            scroll.topAnchor.constraint(equalTo: sourceLabel.bottomAnchor, constant: 4),
            scroll.leadingAnchor.constraint(equalTo: leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: bottomAnchor),
            document.leadingAnchor.constraint(equalTo: scroll.contentView.leadingAnchor),
            document.topAnchor.constraint(equalTo: scroll.contentView.topAnchor),
            document.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor)
        ])
    }

    required init?(coder: NSCoder) {
        fatalError("蛋蛋翻译使用代码创建结果区")
    }

    override func layout() {
        super.layout()
        let width = scroll.contentSize.width
        if width > 0, width != layoutWidth { updateTextHeight(width: width) }
    }

    func setResult(_ text: String) {
        textView.string = text
        textView.needsDisplay = true
        setError(nil)
        updateTextHeight(width: scroll.contentSize.width)
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
    }

    func setError(_ error: String?) {
        errorLabel.stringValue = error ?? ""
        errorLabel.isHidden = error == nil
    }

    func clear() {
        textView.string = ""
        textView.needsDisplay = true
        setError(nil)
        updateTextHeight(width: scroll.contentSize.width)
    }

    private func updateTextHeight(width: CGFloat) {
        let width = width > 0 ? width : 388
        layoutWidth = width
        errorLabel.preferredMaxLayoutWidth = width
        guard let container = textView.textContainer, let manager = textView.layoutManager else { return }
        container.containerSize = NSSize(width: width, height: .greatestFiniteMagnitude)
        manager.ensureLayout(for: container)
        textHeight.constant = max(24, ceil(manager.usedRect(for: container).height) + 2 * textView.textContainerInset.height)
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
    textView.textColor = .labelColor
    textView.insertionPointColor = .labelColor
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
