import AppKit

@MainActor
final class TranslationTextView: NSTextView {
    var placeholder: String {
        didSet {
            if placeholder != oldValue { needsDisplay = true }
        }
    }
    var handleKey: ((NSEvent) -> Bool)?
    var onSubmit: (() -> Void)?
    var onComposition: ((Bool) -> Void)?

    init(placeholder: String, editable: Bool) {
        self.placeholder = placeholder
        let storage = NSTextStorage()
        let manager = NSLayoutManager()
        let container = NSTextContainer(containerSize: NSSize(width: 388, height: CGFloat.greatestFiniteMagnitude))
        storage.addLayoutManager(manager)
        manager.addTextContainer(container)
        super.init(frame: NSRect(x: 0, y: 0, width: 388, height: 24), textContainer: container)
        isEditable = editable
        isSelectable = true
        isRichText = false
        importsGraphics = false
        allowsUndo = editable
        drawsBackground = false
        font = .systemFont(ofSize: editable ? 15 : 13.5)
        textColor = AppColors.text
        insertionPointColor = AppColors.accent
        selectedTextAttributes = [.backgroundColor: AppColors.accent, .foregroundColor: AppColors.onAccent]
        textContainerInset = .zero
        minSize = .zero
        maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        isVerticallyResizable = editable
        isHorizontallyResizable = false
        autoresizingMask = [.width]
        container.widthTracksTextView = true
        container.lineFragmentPadding = 0
        isAutomaticQuoteSubstitutionEnabled = false
        isAutomaticDashSubstitutionEnabled = false
        isAutomaticTextReplacementEnabled = false
        isAutomaticSpellingCorrectionEnabled = false
        isAutomaticTextCompletionEnabled = false
        let paragraph = NSMutableParagraphStyle()
        paragraph.lineSpacing = 4
        defaultParagraphStyle = paragraph
        typingAttributes[.paragraphStyle] = paragraph
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func makeScroll() -> NSScrollView {
        let scroll = NSScrollView(frame: frame)
        scroll.borderType = .noBorder
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.hasHorizontalScroller = false
        scroll.autohidesScrollers = true
        scroll.documentView = self
        return scroll
    }

    func measure(width: CGFloat) -> CGFloat {
        guard let container = textContainer, let manager = layoutManager else { return 24 }
        if frame.width != width { setFrameSize(NSSize(width: width, height: frame.height)) }
        manager.ensureLayout(for: container)
        return max(24, ceil(max(manager.usedRect(for: container).maxY, manager.extraLineFragmentRect.maxY)))
    }

    override func draw(_ dirtyRect: NSRect) {
        super.draw(dirtyRect)
        if string.isEmpty {
            (placeholder as NSString).draw(at: textContainerOrigin, withAttributes: [
                .font: NSFont.systemFont(ofSize: isEditable ? 15 : 12.5), .foregroundColor: AppColors.secondaryText
            ])
        }
    }

    override func setMarkedText(_ string: Any, selectedRange: NSRange, replacementRange: NSRange) {
        onComposition?(true)
        super.setMarkedText(string, selectedRange: selectedRange, replacementRange: replacementRange)
    }

    override func unmarkText() {
        super.unmarkText()
        onComposition?(false)
    }

    override func insertText(_ string: Any, replacementRange: NSRange) {
        let composing = hasMarkedText()
        super.insertText(string, replacementRange: replacementRange)
        if composing { onComposition?(false) }
    }

    override func keyDown(with event: NSEvent) {
        if isEditable, !hasMarkedText(), (event.keyCode == 36 || event.keyCode == 76) {
            let mods = event.modifierFlags.intersection([.command, .control, .option, .shift])
            if mods.isEmpty {
                onSubmit?()
                return
            }
            if mods == .shift || mods == .option {
                insertNewline(nil)
                return
            }
        }
        super.keyDown(with: event)
    }

    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        if !hasMarkedText(), handleKey?(event) == true { return true }
        return super.performKeyEquivalent(with: event)
    }
}

@MainActor
final class TranslationResultPane: NSView {
    override var isFlipped: Bool { true }
    let textView: TranslationTextView
    private let source = NSTextField(labelWithString: "")
    private let stale = NSTextField(labelWithString: "待更新")
    private let copyButton = NSButton(title: "复制", target: nil, action: nil)
    private let scroll: NSScrollView
    private var feedback: Task<Void, Never>?
    private var output: TranslationSession.Output?
    private var documentHeight: CGFloat = 24
    private var header: CGFloat { output == nil ? 0 : 26 }
    var desiredHeight: CGFloat { header + 22 + min(documentHeight, 240) }
    var canCopy: Bool { copyButton.isEnabled }

    private let pasteboard: NSPasteboard

    init(ai: Bool, pasteboard: NSPasteboard) {
        self.pasteboard = pasteboard
        textView = TranslationTextView(placeholder: ai ? "" : "↩ 翻译", editable: false)
        scroll = textView.makeScroll()
        super.init(frame: .zero)
        wantsLayer = true
        let identifier = ai ? "qwenResult" : "primaryResult"
        setAccessibilityIdentifier(identifier + "Pane")
        textView.setAccessibilityIdentifier(identifier)
        source.wantsLayer = true
        source.font = .systemFont(ofSize: 11)
        stale.wantsLayer = true
        stale.font = .systemFont(ofSize: 11)
        stale.textColor = AppColors.warning
        copyButton.wantsLayer = true
        copyButton.isBordered = false
        copyButton.font = .systemFont(ofSize: 11)
        copyButton.target = self
        copyButton.action = #selector(copyResult)
        copyButton.toolTip = ai ? "复制 AI 译文 ⌘⌥C" : "复制主译文 ⌘⇧C"
        copyButton.setAccessibilityIdentifier(ai ? "copyQwenResult" : "copyPrimaryResult")
        scroll.wantsLayer = true
        for child in [source, stale, copyButton, scroll] { addSubview(child) }
        display(nil, current: false)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    func display(_ result: TranslationSession.Output?, current: Bool, slideDX: CGFloat = 0) {
        let changed = result?.publication != output?.publication
        let isStale = result != nil && !current
        let staleChanged = stale.isHidden == isStale
        if changed || staleChanged {
            resetFeedback(animated: false)
            if staleChanged, window != nil {
                Motion.crossfade(layer: stale.layer, duration: 0.12)
            }
            stale.isHidden = !isStale
            textView.textColor = isStale ? AppColors.secondaryText : AppColors.text
        }
        copyButton.isEnabled = result != nil && current
        copyButton.isHidden = result == nil || isStale
        source.isHidden = result == nil
        guard changed else { return }
        output = result
        let offline = result?.source == .dictionary
        let title = result?.source.rawValue ?? ""
        let heading = NSMutableAttributedString(string: title, attributes: [.font: NSFont.systemFont(ofSize: 11), .foregroundColor: AppColors.secondaryText])
        if let prefix = title.split(separator: " ").first {
            heading.addAttributes([.foregroundColor: offline ? AppColors.success : AppColors.text,
                                   .font: NSFont.systemFont(ofSize: 11, weight: .semibold)], range: NSRange(location: 0, length: prefix.utf16.count))
        }
        source.attributedStringValue = heading
        textView.setAccessibilityLabel(title)
        let text = result?.text ?? ""
        let value = NSMutableAttributedString(string: text, attributes: [
            .font: NSFont.systemFont(ofSize: 13.5), .foregroundColor: isStale ? AppColors.secondaryText : AppColors.text,
            .paragraphStyle: textView.defaultParagraphStyle ?? NSParagraphStyle.default
        ])
        if offline, let line = text.split(separator: "\n").first {
            let parts = String(line).components(separatedBy: "  /")
            value.addAttribute(.font, value: NSFont.systemFont(ofSize: 16, weight: .semibold), range: NSRange(location: 0, length: parts[0].utf16.count))
            if parts.count > 1 {
                let offset = parts[0].utf16.count
                value.addAttributes(
                    [.font: NSFont.systemFont(ofSize: 12.5), .foregroundColor: AppColors.secondaryText],
                    range: NSRange(location: offset, length: line.utf16.count - offset)
                )
            }
        }
        if offline {
            let lemmaRange = (text as NSString).range(of: "\n\n原形释义")
            if lemmaRange.location != NSNotFound {
                let rest = NSRange(location: lemmaRange.location, length: value.length - lemmaRange.location)
                value.addAttributes(
                    [.font: NSFont.systemFont(ofSize: 12), .foregroundColor: AppColors.secondaryText],
                    range: rest
                )
            }
        }
        textView.textStorage?.setAttributedString(value)
        textView.needsDisplay = true
        documentHeight = textView.measure(width: 388)
        scroll.contentView.scroll(to: .zero)
        scroll.reflectScrolledClipView(scroll.contentView)
        needsLayout = true
        needsDisplay = true
        if result != nil, window?.isVisible == true {
            let dy: CGFloat = slideDX == 0 ? 4 : 0
            Motion.animateReveal(layer: source.layer, dx: slideDX, dy: dy)
            Motion.animateReveal(layer: scroll.layer, dx: slideDX, dy: dy)
        }
    }

    override func layout() {
        super.layout()
        source.sizeToFit()
        source.frame.origin = NSPoint(x: 16, y: 13)
        stale.frame = NSRect(x: source.frame.maxX + 8, y: 13, width: 54, height: 16)
        copyButton.frame = NSRect(x: bounds.width - 91, y: 9, width: 80, height: 22)
        copyButton.alignment = .right
        let width = max(1, bounds.width - 32)
        let height = max(0, min(documentHeight, bounds.height - header - 22))
        scroll.frame = NSRect(x: 16, y: 11 + header, width: width, height: height)
        let contentWidth = max(1, scroll.contentSize.width)
        if contentWidth != textView.frame.width || contentWidth != 388 {
            documentHeight = textView.measure(width: contentWidth)
        }
        textView.setFrameSize(NSSize(width: contentWidth, height: documentHeight))
    }

    override func draw(_ dirtyRect: NSRect) {
        guard let output else { return }
        (output.source == .dictionary ? AppColors.success : AppColors.text).setFill()
        NSRect(x: 0, y: 13, width: 2.5, height: max(0, bounds.height - 26)).fill()
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }

    func resetFeedback(animated: Bool = false) {
        feedback?.cancel()
        feedback = nil
        if animated, copyButton.title != "复制", window?.isVisible == true {
            Motion.crossfade(layer: copyButton.layer, duration: 0.14)
        }
        copyButton.title = "复制"
        copyButton.contentTintColor = AppColors.secondaryText
    }

    @objc func copyResult() {
        guard canCopy, let output else { return }
        resetFeedback(animated: false)
        let count = pasteboard.clearContents()
        let copied = pasteboard.setString(output.text, forType: .string) && pasteboard.changeCount == count
        if window?.isVisible == true {
            Motion.crossfade(layer: copyButton.layer, duration: 0.12)
        }
        copyButton.title = copied ? "已复制" : "请手动复制"
        copyButton.contentTintColor = copied ? AppColors.success : AppColors.error
        if copied, window?.isVisible == true {
            Motion.animatePop(layer: copyButton.layer, bounds: copyButton.bounds, fromScale: 0.90)
        }
        feedback = Task { [weak self] in
            try? await Task.sleep(for: .milliseconds(1500))
            if !Task.isCancelled { self?.resetFeedback(animated: true) }
        }
    }
}
