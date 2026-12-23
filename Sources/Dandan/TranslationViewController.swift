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
    enum PermissionKind: Equatable { case accessibility, screenRecording }

    var onSettings: (() -> Void)?
    var onShortcutSettings: (() -> Void)?
    var onServiceSettings: (() -> Void)?
    var onOpenPermission: ((PermissionKind) -> Void)?
    var onTogglePin: (() -> Void)?
    var onScreenshot: (() -> Void)?
    var onQuit: (() -> Void)?
    var onClose: (() -> Void)?
    var onPreferredHeightChange: ((CGFloat) -> Void)?
    var ensureCredentialsLoaded: (() async -> Void)?

    let sourceTextView: TranslationTextView = TranslationTextView(placeholder: "输入原文", editable: true)
    private(set) var requestTask: Task<Void, Never>?
    private(set) var instantLookupTask: Task<Void, Never>?
    private(set) var captureTask: Task<Void, Never>?
    private var captureStatus = ""
    private(set) var session = TranslationSession()
    private(set) var history = SessionHistory()
    private(set) var currentPreferredHeight: CGFloat = 268

    var primaryResultText: String { primaryPane.textView.string }
    var qwenResultText: String { qwenPane.textView.string }
    var primarySourceText: String { session.primary?.source.rawValue ?? "" }
    var qwenSourceText: String { session.ai?.source.rawValue ?? "" }
    var statusText: String { statusLabel.stringValue }
    var settingsEnabled: Bool { settingsButton.isEnabled }
    var maxPanelHeight: CGFloat = 680 {
        didSet {
            if abs(maxPanelHeight - oldValue) > 0.5, isViewLoaded { updateLayoutHeights() }
        }
    }

    var isPinned = false {
        didSet {
            pinButton?.activeState = isPinned
            pinButton?.setSymbol(isPinned ? "pin.fill" : "pin")
            pinButton?.toolTip = isPinned ? "取消置顶 ⌘P" : "置顶 ⌘P"
        }
    }

    private enum Service { case alibaba, qwen }
    private enum RecoveryAction: Equatable {
        case machineOnly(UUID)
        case openServices
        case openPermission(PermissionKind)
    }

    private let client: TranslationClient
    private let preferences: AppPreferences
    private let dictionaryLookup: @Sendable (String) async -> DictionaryLookupResult
    private let instantDelayMs: UInt64
    private var credentials: APICredentials
    private var credentialsReady: Bool
    private var credentialsLoading = false
    private var isComposing = false
    private var isMergingLines = false
    private var replacingExternalVersion: UUID?
    private var activeService: Service?
    private var activeRequestID: UUID?
    private var statusMessage = ""
    private var detailedError = ""
    private var recovery: RecoveryAction?

    private var sourceScroll: NSScrollView!
    private var sourceScrollHeight: NSLayoutConstraint!
    private var errorBannerWrap: NSView!
    private let errorText = TranslationTextView(placeholder: "", editable: false)
    private var errorScrollHeight: NSLayoutConstraint!
    private var awaitingConfirmation: Bool { session.needsExternalConfirmation && !preferences.privacyNoticeShown }
    private var primaryHeightConstraint: NSLayoutConstraint!
    private var qwenHeightConstraint: NSLayoutConstraint!
    private var qwenSeparator: NSView!

    private let primaryPane: TranslationResultPane
    private let qwenPane: TranslationResultPane
    private var histPrevButton: IconButton!
    private var histNextButton: IconButton!
    private var pinButton: IconButton!
    private var ocrButton: IconButton!
    private var settingsButton: IconButton!
    private let dirPill = PillButton(title: "英 → 中")
    private let mergeButton = MicroPillButton(title: "合行")
    private var clearButton: IconButton!
    private let primaryButton = ActionButton(title: "翻译  ↩")
    private let qwenButton = ActionButton(title: "AI  ⌘⇧↩")
    private let statusPulse = PulseDotView(diameter: 6)
    private let statusLabel = NSTextField(labelWithString: "")
    private let statusActionButton = MicroPillButton(title: "")
    private let shortcutButton = NSButton(title: "⌥⇧T", target: nil, action: nil)
    private let quitButton = NSButton(title: "退出", target: nil, action: nil)
    private var pendingHistorySlideDX: CGFloat = 0

    init(
        client: TranslationClient = TranslationClient(),
        preferences: AppPreferences = AppPreferences(),
        credentials: APICredentials = APICredentials(),
        credentialsReady: Bool = false,
        instantDelayMs: UInt64 = 180,
        pasteboard: NSPasteboard = .general,
        dictionaryLookup: @escaping @Sendable (String) async -> DictionaryLookupResult = LocalDictionary.lookup
    ) {
        primaryPane = TranslationResultPane(ai: false, pasteboard: pasteboard)
        qwenPane = TranslationResultPane(ai: true, pasteboard: pasteboard)
        self.client = client
        self.preferences = preferences
        self.credentials = credentials
        self.credentialsReady = credentialsReady
        self.instantDelayMs = instantDelayMs
        self.dictionaryLookup = dictionaryLookup
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = Style.background()
        preferredContentSize = NSSize(width: FloatingPanelLayout.panelWidth, height: 340)

        let root = NSStackView()
        root.orientation = .vertical
        root.alignment = .leading
        root.spacing = 0
        root.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(root)
        NSLayoutConstraint.activate([
            root.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            root.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            root.topAnchor.constraint(equalTo: view.topAnchor),
            root.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])

        // 1. 顶栏（34pt）
        let icon = Style.brandIcon(size: 18)
        let title = NSTextField(labelWithString: "蛋蛋翻译")
        title.font = .systemFont(ofSize: 13, weight: .semibold)
        title.textColor = AppColors.text
        title.setContentHuggingPriority(.required, for: .horizontal)
        let topbarSpacer = NSView()
        topbarSpacer.setContentHuggingPriority(.init(1), for: .horizontal)

        histPrevButton = Style.iconButton(symbol: "chevron.left", toolTip: "上一条 ⌘[", identifier: "historyPrev", target: self, action: #selector(stepBack))
        histNextButton = Style.iconButton(symbol: "chevron.right", toolTip: "下一条 ⌘]", identifier: "historyNext", target: self, action: #selector(stepForward))
        pinButton = Style.iconButton(symbol: isPinned ? "pin.fill" : "pin", toolTip: "置顶 ⌘P", identifier: "pinPanel", target: self, action: #selector(togglePin))
        pinButton.activeState = isPinned
        ocrButton = Style.iconButton(symbol: "viewfinder", toolTip: "截图", identifier: "screenshotOCR", target: self, action: #selector(triggerScreenshot))
        settingsButton = Style.iconButton(symbol: "gearshape", toolTip: "设置", identifier: "settings", target: self, action: #selector(openSettings))

        let topbar = paddedRow([icon, title, topbarSpacer, histPrevButton, histNextButton, pinButton, ocrButton, settingsButton],
                               leading: 16, trailing: 12, spacing: 4)
        topbar.heightAnchor.constraint(equalToConstant: 34).isActive = true
        append(topbar, to: root)
        append(Style.separator(), to: root)

        // 2. 输入区（无外框，默认两行 47pt，最高 124pt）
        sourceTextView.delegate = self
        sourceTextView.setAccessibilityIdentifier("sourceText")
        sourceTextView.setAccessibilityLabel("原文")
        sourceTextView.onComposition = { [weak self] composing in
            self?.handleComposition(composing)
        }
        sourceTextView.onSubmit = { [weak self] in
            self?.translatePrimary(nil)
        }
        sourceTextView.handleKey = { [weak self] event in
            self?.handlePanelKeyEquivalent(event) ?? false
        }
        sourceScroll = sourceTextView.makeScroll()
        sourceScroll.translatesAutoresizingMaskIntoConstraints = false
        sourceScrollHeight = sourceScroll.heightAnchor.constraint(equalToConstant: 47)
        sourceScrollHeight.isActive = true

        dirPill.target = self
        dirPill.action = #selector(flipDirection)
        dirPill.toolTip = "翻转方向 ⌘L"
        dirPill.setAccessibilityIdentifier("directionToggle")

        mergeButton.target = self
        mergeButton.action = #selector(mergeSourceLines)
        mergeButton.setAccessibilityIdentifier("mergeLines")
        clearButton = Style.iconButton(symbol: "xmark", toolTip: "清空", identifier: "clearSource", target: self, action: #selector(clearSource))

        let sourceTools = horizontal([dirPill, NSView(), mergeButton, clearButton], spacing: 6)
        sourceTools.heightAnchor.constraint(equalToConstant: 24).isActive = true

        let sourceContainer = NSStackView(views: [sourceScroll, sourceTools])
        sourceContainer.orientation = .vertical
        sourceContainer.alignment = .leading
        sourceContainer.spacing = 8
        sourceContainer.edgeInsets = NSEdgeInsets(top: 13, left: 16, bottom: 10, right: 16)
        sourceScroll.widthAnchor.constraint(equalTo: sourceContainer.widthAnchor, constant: -32).isActive = true
        sourceTools.widthAnchor.constraint(equalTo: sourceContainer.widthAnchor, constant: -32).isActive = true
        append(sourceContainer, to: root)
        append(Style.separator(), to: root)

        // 3. 动作条（42pt）
        primaryButton.target = self
        primaryButton.action = #selector(translatePrimary(_:))
        primaryButton.setAccessibilityIdentifier("primaryTranslate")
        Style.button(primaryButton, primary: true)

        qwenButton.target = self
        qwenButton.action = #selector(translateWithQwen(_:))
        qwenButton.setAccessibilityIdentifier("qwenTranslate")
        Style.button(qwenButton, primary: false)

        statusLabel.wantsLayer = true
        statusLabel.font = .systemFont(ofSize: 11)
        statusLabel.textColor = AppColors.secondaryText
        statusLabel.lineBreakMode = .byTruncatingTail
        statusLabel.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        statusLabel.setAccessibilityIdentifier("statusText")

        statusActionButton.target = self
        statusActionButton.action = #selector(handleStatusAction)
        statusActionButton.setAccessibilityIdentifier("statusAction")
        statusActionButton.isHidden = true

        let statusGroup = horizontal([statusPulse, statusLabel], spacing: 5)
        let actionBar = paddedRow([primaryButton, qwenButton, NSView(), statusGroup, statusActionButton],
                                  leading: 16, trailing: 16, spacing: 7)
        actionBar.heightAnchor.constraint(equalToConstant: 42).isActive = true
        append(actionBar, to: root)
        append(Style.separator(), to: root)

        errorText.font = .systemFont(ofSize: 11.5)
        errorText.setAccessibilityIdentifier("detailedErrorBanner")
        let errorScroll = errorText.makeScroll()
        errorScroll.scrollerStyle = .overlay
        errorScrollHeight = errorScroll.heightAnchor.constraint(equalToConstant: 0)
        errorScrollHeight.isActive = true
        let banner = NSStackView(views: [errorScroll])
        banner.wantsLayer = true
        banner.orientation = .vertical
        banner.alignment = .leading
        banner.edgeInsets = NSEdgeInsets(top: 8, left: 16, bottom: 8, right: 16)
        errorScroll.widthAnchor.constraint(equalTo: banner.widthAnchor, constant: -32).isActive = true
        errorBannerWrap = banner
        errorBannerWrap.isHidden = true
        append(errorBannerWrap, to: root)

        // 4. 结果区（流式无卡片，两栏独立滚动）
        primaryPane.translatesAutoresizingMaskIntoConstraints = false
        qwenPane.translatesAutoresizingMaskIntoConstraints = false
        primaryPane.textView.handleKey = { [weak self] event in self?.handlePanelKeyEquivalent(event) ?? false }
        qwenPane.textView.handleKey = { [weak self] event in self?.handlePanelKeyEquivalent(event) ?? false }

        primaryHeightConstraint = primaryPane.heightAnchor.constraint(equalToConstant: 72)
        primaryHeightConstraint.isActive = true
        qwenHeightConstraint = qwenPane.heightAnchor.constraint(equalToConstant: 0)
        qwenHeightConstraint.isActive = true

        append(primaryPane, to: root)
        qwenSeparator = Style.separator()
        append(qwenSeparator, to: root)
        append(qwenPane, to: root)

        let flexSpacer = NSView()
        flexSpacer.setContentHuggingPriority(.init(1), for: .vertical)
        flexSpacer.setContentCompressionResistancePriority(.init(1), for: .vertical)
        append(flexSpacer, to: root)

        // 5. 底栏（30pt）
        append(Style.separator(), to: root)
        shortcutButton.isBordered = false
        shortcutButton.font = .systemFont(ofSize: 11, weight: .regular)
        shortcutButton.contentTintColor = AppColors.secondaryText
        shortcutButton.target = self
        shortcutButton.action = #selector(openShortcutSettings)
        shortcutButton.setAccessibilityIdentifier("shortcutHint")
        shortcutButton.heightAnchor.constraint(greaterThanOrEqualToConstant: 18).isActive = true

        quitButton.isBordered = false
        quitButton.font = .systemFont(ofSize: 11)
        quitButton.contentTintColor = AppColors.secondaryText
        quitButton.target = self
        quitButton.action = #selector(quit(_:))
        quitButton.setAccessibilityIdentifier("quit")
        quitButton.heightAnchor.constraint(greaterThanOrEqualToConstant: 18).isActive = true

        let footer = paddedRow([shortcutButton, NSView(), quitButton], leading: 16, trailing: 16, spacing: 8)
        footer.heightAnchor.constraint(equalToConstant: 30).isActive = true
        append(footer, to: root)

        refreshUI()
    }

    // MARK: - 外部状态同步

    func updateShortcut(displayName: String, hasConflict: Bool, screenshotShortcut: String) {
        _ = view
        shortcutButton.title = hasConflict ? "快捷键冲突" : displayName
        shortcutButton.contentTintColor = hasConflict ? AppColors.warning : AppColors.secondaryText
        shortcutButton.toolTip = hasConflict ? "存在快捷键冲突，点击查看" : "修改快捷键"
        ocrButton.toolTip = "截图 \(screenshotShortcut)"
    }

    func updateCredentials(_ credentials: APICredentials) {
        self.credentials = credentials
        credentialsReady = true
        credentialsLoading = false
        if isViewLoaded { refreshUI() }
    }

    func setCredentialsLoading(_ loading: Bool) {
        credentialsLoading = loading
        if isViewLoaded { refreshUI() }
    }

    func focusInput(selectAll: Bool = true) {
        _ = view
        view.window?.makeFirstResponder(sourceTextView)
        if selectAll {
            sourceTextView.selectAll(nil)
        }
    }

    func restoreFocus() {
        _ = view
        view.window?.makeFirstResponder(sourceTextView)
        let length = (sourceTextView.string as NSString).length
        let clamped = NSRange(
            location: min(session.selection.location, length),
            length: min(session.selection.length, max(0, length - min(session.selection.location, length)))
        )
        sourceTextView.setSelectedRange(clamped)
    }

    func saveEditorSelection() {
        guard isViewLoaded else { return }
        session.selection = sourceTextView.selectedRange()
    }

    func cancelTranslation() {
        cancelPendingWork()
        if isViewLoaded { refreshUI() }
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        statusPulse.resumeAnimationIfActive()
    }

    func pauseTimersOnHide() {
        instantLookupTask?.cancel()
        instantLookupTask = nil
        statusPulse.suspendAnimation()
        primaryPane.resetFeedback(animated: false)
        qwenPane.resetFeedback(animated: false)
        if captureTask != nil { cancelTranslation() }
    }

    // 取词、框选和识别与翻译共用取消边界，保证新输入不被迟到的外部文本覆盖。
    func beginCapture(_ operation: @escaping @MainActor () async -> Void) {
        cancelPendingWork()
        saveEditorSelection()
        statusMessage = ""
        detailedError = ""
        recovery = nil
        captureTask = Task { [weak self] in
            guard !Task.isCancelled else { return }
            await operation()
            guard !Task.isCancelled, let self else { return }
            self.captureTask = nil
            self.captureStatus = ""
            self.refreshUI()
        }
        refreshUI()
    }

    func showRecognitionProgress() {
        captureStatus = "识别中…"
        refreshUI()
    }

    /// 主动划词或截图 OCR 拿到文字后直接填入并触发主翻译（永不自动调用 AI）。
    func acceptExternalText(_ text: String, explainPrivacy: Bool = false) {
        _ = view
        cancelPendingWork()
        history.beginEditing()
        session = TranslationSession(text)
        sourceTextView.string = text
        sourceTextView.setSelectedRange(NSRange(location: (text as NSString).length, length: 0))
        sourceTextView.scroll(.zero)
        session.selection = sourceTextView.selectedRange()
        session.needsExternalConfirmation = explainPrivacy
        statusMessage = ""
        detailedError = ""
        recovery = nil
        if awaitingConfirmation { refreshUI() } else { translatePrimary(nil) }
    }

    /// 展示无选区、缺权限、截图失败、空识别等轻提示，不覆盖已有草稿或置顶结果。
    func showTransientNotice(_ message: String, permission: PermissionKind? = nil) {
        _ = view
        cancelPendingWork()
        statusMessage = message
        detailedError = ""
        recovery = permission.map { .openPermission($0) }
        refreshUI()
    }

    // MARK: - 键盘闭环

    func handlePanelKeyEquivalent(_ event: NSEvent) -> Bool {
        guard !isComposing, !sourceTextView.hasMarkedText() else { return false }
        let mods = event.modifierFlags.intersection([.command, .control, .option, .shift])

        if event.keyCode == 36 || event.keyCode == 76 {
            if mods == .command {
                translatePrimary(nil)
                return true
            }
            if mods == [.command, .shift] {
                translateWithQwen(nil)
                return true
            }
        }
        switch (event.keyCode, mods) {
        case (8, .command): // ⌘C：未选中任何文本时直接复制有效主译文，减少手势记忆
            if let tv = view.window?.firstResponder as? NSTextView, tv.selectedRange().length > 0 {
                return false
            }
            if primaryPane.canCopy {
                primaryPane.copyResult()
                return true
            }
            return false
        case (8, [.command, .shift]): // ⌘⇧C
            if primaryPane.canCopy { primaryPane.copyResult() }
            return true
        case (8, [.command, .option]): // ⌘⌥C
            if qwenPane.canCopy { qwenPane.copyResult() }
            return true
        case (37, .command): // ⌘L
            flipDirection(nil)
            return true
        case (35, .command): // ⌘P
            togglePin(nil)
            return true
        case (33, .command): // ⌘[
            stepBack(nil)
            return true
        case (30, .command): // ⌘]
            stepForward(nil)
            return true
        default:
            return false
        }
    }

    func handleEscape() {
        if isComposing || sourceTextView.hasMarkedText() { return }
        if activeService != nil || requestTask != nil || captureTask != nil {
            cancelTranslation()
        } else {
            onClose?()
        }
    }

    override func cancelOperation(_ sender: Any?) {
        handleEscape()
    }

    // MARK: - 文本输入与防抖即时查词

    func textView(_ textView: NSTextView, shouldChangeTextIn affectedCharRange: NSRange,
                  replacementString: String?) -> Bool {
        // 以实际编辑范围为准；合行也是整段替换，但原文仍来自外部。
        replacingExternalVersion = nil
        if awaitingConfirmation, !isMergingLines, replacementString != nil,
           affectedCharRange == NSRange(location: 0, length: session.source.utf16.count),
           textView.undoManager?.isUndoing != true, textView.undoManager?.isRedoing != true {
            replacingExternalVersion = session.version
        }
        return true
    }

    private func setExternalConfirmation(_ required: Bool) {
        let previous = session.needsExternalConfirmation
        sourceTextView.undoManager?.registerUndo(withTarget: self) { controller in
            controller.setExternalConfirmation(previous)
        }
        session.needsExternalConfirmation = required
        refreshUI()
    }

    func textDidChange(_ notification: Notification) {
        sourceTextDidChange()
    }

    func sourceTextDidChange() {
        let text = sourceTextView.string
        cancelPendingWork()
        history.beginEditing()
        statusMessage = ""
        detailedError = ""
        recovery = nil
        let replaced = replacingExternalVersion == session.version && text != session.source
        replacingExternalVersion = nil
        if replaced { setExternalConfirmation(false) }
        session = TranslationSession(text, retaining: session)
        session.selection = sourceTextView.selectedRange()
        sourceTextView.needsDisplay = true
        scheduleInstantLookupIfEligible()
        refreshUI()
    }

    private func handleComposition(_ composing: Bool) {
        isComposing = composing
        if composing {
            cancelPendingWork()
        } else {
            scheduleInstantLookupIfEligible()
        }
    }

    private func scheduleInstantLookupIfEligible() {
        instantLookupTask?.cancel()
        instantLookupTask = nil
        guard !awaitingConfirmation, preferences.instantDict, !isComposing, !sourceTextView.hasMarkedText() else { return }
        let text = session.source
        let term = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard session.target == .chinese, term.count >= 2, LocalDictionary.isCandidate(text) else { return }
        let expectedVersion = session.version
        let delay = instantDelayMs

        instantLookupTask = Task { [weak self, dictionaryLookup] in
            if delay > 0 {
                do { try await Task.sleep(for: .milliseconds(Int(delay))) } catch { return }
            }
            guard !Task.isCancelled, let self,
                  self.session.version == expectedVersion, self.preferences.instantDict,
                  !self.isComposing, !self.sourceTextView.hasMarkedText(),
                  self.activeService == nil else { return }

            let result = await dictionaryLookup(term)
            guard !Task.isCancelled, self.preferences.instantDict,
                  self.session.version == expectedVersion,
                  self.activeService == nil else { return }

            self.instantLookupTask = nil
            switch result {
            case .definition(let definition):
                self.session.publish(definition, from: .dictionary)
                self.statusMessage = ""
                self.recovery = nil
                self.refreshUI()
            case .notFound:
                // 未收录保持本地，不把即时查词当成提交，不联网。
                break
            case .unavailable:
                self.statusMessage = "词库不可用"
                self.recovery = .machineOnly(expectedVersion)
                self.refreshUI()
            }
        }
    }

    // MARK: - 翻译路由

    @objc func translatePrimary(_ sender: Any?) {
        translate(using: .alibaba, lookupFirst: true)
    }

    @objc func translateWithQwen(_ sender: Any?) {
        translate(using: .qwen, lookupFirst: false)
    }

    @objc func translateMachineOnly(_ sender: Any?) {
        guard case let .machineOnly(version) = recovery, version == session.version else { return }
        translate(using: .alibaba, lookupFirst: false)
    }

    private func translate(using service: Service, lookupFirst: Bool) {
        _ = view
        guard !isComposing, !sourceTextView.hasMarkedText() else { return }
        let term = session.source.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !term.isEmpty else { return }
        if activeService == service { return }
        guard !awaitingConfirmation else { return }

        cancelPendingWork()
        let expectedVersion = session.version
        let text = session.source
        let target = session.target
        let shouldLookup = lookupFirst && service == .alibaba && target == .chinese && LocalDictionary.isCandidate(text)
        let reqID = UUID()

        statusMessage = ""
        detailedError = ""
        recovery = nil
        activeService = service
        activeRequestID = reqID
        refreshUI()

        requestTask = Task { [weak self, client, dictionaryLookup] in
            guard let self else { return }
            defer {
                if self.activeRequestID == reqID {
                    self.activeService = nil
                    self.activeRequestID = nil
                    self.requestTask = nil
                    self.refreshUI()
                }
            }
            do {
                try Task.checkCancellation()
                if shouldLookup {
                    let lookup = await dictionaryLookup(term)
                    try Task.checkCancellation()
                    guard self.session.version == expectedVersion, self.activeRequestID == reqID else { return }
                    switch lookup {
                    case .definition(let definition):
                        self.session.publish(definition, from: .dictionary)
                        self.history.record(self.session)
                        return
                    case .notFound:
                        break
                    case .unavailable:
                        self.statusMessage = "词库不可用"
                        self.recovery = .machineOnly(expectedVersion)
                        return
                    }
                }

                // 仅在真正需要联网且凭据尚未读取完成时等待钥匙串就绪，修复首次划词/截图必失败竞态。
                if !self.credentialsReady, let ensure = self.ensureCredentialsLoaded {
                    await ensure()
                    try Task.checkCancellation()
                    guard self.session.version == expectedVersion, self.activeRequestID == reqID else { return }
                }
                guard !self.credentialsLoading else {
                    self.statusMessage = "凭据读取中"
                    return
                }
                let creds = self.credentials
                let hasCreds = service == .alibaba
                    ? (!creds.alibabaAccessKeyID.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                        && !creds.alibabaAccessKeySecret.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty)
                    : !creds.qwenAPIKey.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty

                guard self.credentialsReady, hasCreds else {
                    self.statusMessage = service == .alibaba ? "机翻未配置" : "AI 未配置"
                    self.recovery = .openServices
                    return
                }

                let result: TranslationResult
                switch service {
                case .alibaba:
                    result = try await client.translateWithAlibaba(
                        text, to: target,
                        accessKeyID: creds.alibabaAccessKeyID,
                        accessKeySecret: creds.alibabaAccessKeySecret
                    )
                case .qwen:
                    result = try await client.translateWithQwen(
                        text, to: target, apiKey: creds.qwenAPIKey
                    )
                }
                try Task.checkCancellation()
                guard self.session.version == expectedVersion, self.activeRequestID == reqID else { return }
                self.session.publish(result.text, from: service == .alibaba ? .machine : .ai)
                self.history.record(self.session)
            } catch {
                guard !Task.isCancelled, self.session.version == expectedVersion, self.activeRequestID == reqID else { return }
                let desc = error.localizedDescription
                self.statusMessage = desc.count > 16 ? "请求失败" : desc
                self.detailedError = desc.count > 16 ? desc : ""
            }
        }
    }

    // MARK: - 工具栏与交互动作

    @objc private func flipDirection(_ sender: Any?) {
        let trimmed = session.source.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty, !isComposing else { return }
        cancelPendingWork()
        history.beginEditing()
        let nextTarget: TargetLanguage = session.target == .english ? .chinese : .english
        session = TranslationSession(session.source, lock: nextTarget, retaining: session)
        session.selection = sourceTextView.selectedRange()
        statusMessage = ""
        recovery = nil
        dirPill.pulseFlip()
        if awaitingConfirmation { refreshUI() } else { translatePrimary(nil) }
    }

    @objc private func mergeSourceLines(_ sender: Any?) {
        let merged = TextNormalizer.mergeLines(sourceTextView.string)
        guard merged != sourceTextView.string else { return }
        let fullRange = NSRange(location: 0, length: (sourceTextView.string as NSString).length)
        isMergingLines = true
        defer { isMergingLines = false }
        if sourceTextView.shouldChangeText(in: fullRange, replacementString: merged) {
            sourceTextView.replaceCharacters(in: fullRange, with: merged)
            sourceTextView.didChangeText()
            sourceTextView.setSelectedRange(NSRange(location: (merged as NSString).length, length: 0))
        }
    }

    @objc private func clearSource(_ sender: Any?) {
        cancelPendingWork()
        history.beginEditing()
        session = TranslationSession("")
        sourceTextView.string = ""
        statusMessage = ""
        detailedError = ""
        recovery = nil
        refreshUI()
        view.window?.makeFirstResponder(sourceTextView)
    }

    @objc private func stepBack(_ sender: Any?) {
        moveHistory(forward: false)
    }

    @objc private func stepForward(_ sender: Any?) {
        moveHistory(forward: true)
    }

    private func moveHistory(forward: Bool) {
        saveEditorSelection()
        guard let target = history.move(forward: forward, from: session) else { return }
        cancelPendingWork()
        session = target
        statusMessage = ""
        detailedError = ""
        recovery = nil
        sourceTextView.string = target.source
        restoreFocus()
        pendingHistorySlideDX = forward ? 8 : -8
        refreshUI()
        pendingHistorySlideDX = 0
    }

    @objc private func togglePin(_ sender: Any?) { onTogglePin?() }
    @objc private func triggerScreenshot(_ sender: Any?) { onScreenshot?() }
    @objc private func openSettings(_ sender: Any?) { saveEditorSelection(); onSettings?() }
    @objc private func openShortcutSettings(_ sender: Any?) { saveEditorSelection(); onShortcutSettings?() }
    @objc private func quit(_ sender: Any?) { onQuit?() }

    @objc private func handleStatusAction(_ sender: Any?) {
        if activeService != nil || captureTask != nil {
            cancelTranslation()
            return
        }
        if awaitingConfirmation, recovery == nil {
            guard !isComposing, !sourceTextView.hasMarkedText(),
                  !session.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return }
            session.needsExternalConfirmation = false
            preferences.privacyNoticeShown = true
            translatePrimary(nil)
            return
        }
        switch recovery {
        case .machineOnly:
            translateMachineOnly(nil)
        case .openServices:
            saveEditorSelection()
            onServiceSettings?()
        case .openPermission(let kind):
            onOpenPermission?(kind)
        case nil:
            break
        }
    }

    private func cancelPendingWork() {
        captureTask?.cancel()
        captureTask = nil
        captureStatus = ""
        instantLookupTask?.cancel()
        instantLookupTask = nil
        requestTask?.cancel()
        requestTask = nil
        activeService = nil
        activeRequestID = nil
    }

    // MARK: - 界面刷新与高度计算

    private func refreshUI() {
        let isRecognizing = !captureStatus.isEmpty
        if isRecognizing {
            if !sourceTextView.string.isEmpty { sourceTextView.string = "" }
            sourceTextView.placeholder = "正在识别截图文字…"
            primaryPane.textView.placeholder = ""
        } else {
            sourceTextView.placeholder = "输入原文"
            primaryPane.textView.placeholder = "↩ 翻译"
            if sourceTextView.string != session.source {
                sourceTextView.string = session.source
            }
        }

        let hasText = !isRecognizing && !session.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        dirPill.title = session.target == .english ? "中 → 英" : "英 → 中"
        dirPill.locked = session.locked
        dirPill.isEnabled = hasText
        dirPill.invalidateIntrinsicContentSize()
        dirPill.needsDisplay = true

        mergeButton.isHidden = isRecognizing || !session.source.contains("\n")
        clearButton.isHidden = isRecognizing || session.source.isEmpty
        let pending = !isRecognizing && awaitingConfirmation
        primaryButton.isEnabled = hasText && !pending
        qwenButton.isEnabled = hasText && !pending
        histPrevButton.isEnabled = !isRecognizing && history.canGoBack
        histNextButton.isEnabled = !isRecognizing && history.canGoForward

        // 动态状态：空闲完全留白
        let previousStatus = statusLabel.stringValue
        let wasActionHidden = statusActionButton.isHidden
        let primaryIsStale = !isRecognizing && session.primary != nil && session.primary?.version != session.version
        let isWorking = activeService != nil || isRecognizing
        statusPulse.dotColor = AppColors.secondaryText
        statusPulse.setActive(isWorking)
        if isWorking {
            statusPulse.resumeAnimationIfActive()
            statusLabel.stringValue = isRecognizing ? captureStatus : (activeService == .qwen ? "AI 翻译中…" : "翻译中…")
            statusLabel.toolTip = nil
            statusLabel.textColor = AppColors.secondaryText
            statusActionButton.title = "取消"
            statusActionButton.setAccessibilityIdentifier("cancelTranslation")
            statusActionButton.isHidden = false
        } else if pending && captureTask == nil && recovery == nil {
            statusLabel.stringValue = statusMessage.isEmpty ? "首次使用" : statusMessage
            statusLabel.textColor = AppColors.secondaryText
            statusLabel.toolTip = nil
            statusActionButton.title = "继续翻译"
            statusActionButton.setAccessibilityIdentifier("confirmExternal")
            statusActionButton.isHidden = !hasText
        } else if !statusMessage.isEmpty {
            statusLabel.stringValue = statusMessage
            statusLabel.textColor = recovery == nil ? AppColors.error : AppColors.warning
            switch recovery {
            case .machineOnly:
                statusActionButton.title = "继续机翻"
                statusActionButton.setAccessibilityIdentifier("machineOnly")
                statusActionButton.isHidden = false
            case .openServices:
                statusActionButton.title = "去配置"
                statusActionButton.setAccessibilityIdentifier("openServicesRecovery")
                statusActionButton.isHidden = false
            case .openPermission:
                statusActionButton.title = "去开启"
                statusActionButton.setAccessibilityIdentifier("openPermissionsRecovery")
                statusActionButton.isHidden = false
            case nil:
                statusActionButton.isHidden = true
            }
            statusLabel.toolTip = detailedError.isEmpty ? statusMessage : detailedError
        } else if primaryIsStale {
            statusLabel.stringValue = "按 ↩ 更新"
            statusLabel.textColor = AppColors.secondaryText
            statusLabel.toolTip = nil
            statusActionButton.isHidden = true
        } else {
            statusLabel.stringValue = ""
            statusLabel.toolTip = nil
            statusActionButton.isHidden = true
        }

        if view.window?.isVisible == true {
            if previousStatus != statusLabel.stringValue {
                Motion.crossfade(layer: statusLabel.layer, duration: 0.12)
            }
            if wasActionHidden && !statusActionButton.isHidden {
                Motion.animateReveal(layer: statusActionButton.layer, dx: 0, dy: 0, duration: 0.14)
            }
        }

        let detail = isRecognizing ? "" : (pending ? "划词和截图识别在本机完成，必要时将文字发送给阿里云机翻，不上传图片。确认后，后续划词和截图将自动翻译。" : detailedError)
        let wasErrorHidden = errorBannerWrap.isHidden
        if errorText.string != detail {
            errorText.string = detail
            errorText.textColor = pending ? AppColors.secondaryText : AppColors.error
            errorText.scroll(.zero)
        }
        errorBannerWrap.isHidden = detail.isEmpty
        if wasErrorHidden && !errorBannerWrap.isHidden && view.window?.isVisible == true {
            Motion.animateReveal(layer: errorBannerWrap.layer, dx: 0, dy: -3, duration: 0.14)
        }

        // 两栏独立归属；截图识别期间隐藏旧结果避免误导，取消或失败后自动恢复原草稿。
        let slideDX = pendingHistorySlideDX
        if isRecognizing {
            primaryPane.display(nil, current: false)
            qwenPane.display(nil, current: false)
            qwenPane.isHidden = true
            qwenSeparator.isHidden = true
        } else {
            let wasQwenHidden = qwenPane.isHidden
            let primaryCurrent = session.primary?.version == session.version
            let aiCurrent = session.ai?.version == session.version
            primaryPane.display(session.primary, current: primaryCurrent, slideDX: slideDX)
            let aiVisible = session.ai != nil || activeService == .qwen
            qwenPane.display(session.ai, current: aiCurrent, slideDX: slideDX)
            qwenPane.isHidden = !aiVisible
            qwenSeparator.isHidden = !aiVisible
            if wasQwenHidden && aiVisible && view.window?.isVisible == true {
                Motion.animateReveal(layer: qwenPane.layer, dx: slideDX, dy: slideDX == 0 ? 5 : 0)
            }
        }

        updateLayoutHeights()
    }

    private func updateLayoutHeights() {
        let measuredInput = sourceTextView.measure(width: 388)
        let resultMinimum: CGFloat = qwenPane.isHidden ? 64 : 129
        var errorHeight: CGFloat = 0
        if !errorBannerWrap.isHidden {
            let fullHeight = errorText.measure(width: 388)
            let available = maxPanelHeight - 165 - 47 - resultMinimum - 16
            let viewport = min(fullHeight, 54, max(20, available))
            errorText.setFrameSize(NSSize(width: 388, height: fullHeight))
            errorScrollHeight.constant = viewport
            errorHeight = viewport + 16
        }
        let maxInput = max(47, maxPanelHeight - 165 - errorHeight - resultMinimum)
        let inputHeight = min(max(47, measuredInput), 124, maxInput)
        sourceScrollHeight.constant = inputHeight
        sourceTextView.setFrameSize(NSSize(width: 388, height: max(inputHeight, measuredInput)))

        // 固定开销：顶栏 34 + 分割线 1 + 输入上下距 23 + 工具条 24 + 间距 8 + 分割线 1 + 动作条 42 + 分割线 1 + 分割线 1 + 底栏 30 = 165pt
        let chromeHeight: CGFloat = 165 + inputHeight + errorHeight
        let aiVisible = !qwenPane.isHidden
        let availableResults = max(0, maxPanelHeight - chromeHeight)
        let primaryDesired = (session.primary == nil || !captureStatus.isEmpty) ? 56 : max(64, primaryPane.desiredHeight)
        let aiDesired = aiVisible ? max(64, qwenPane.desiredHeight) : 0
        let allocated = FloatingPanelLayout.allocateResultHeights(
            availableForResults: availableResults,
            primaryDesired: primaryDesired,
            aiDesired: aiDesired,
            aiVisible: aiVisible
        )
        primaryHeightConstraint.constant = allocated.primary
        qwenHeightConstraint.constant = allocated.ai
        let total = chromeHeight + allocated.primary + (aiVisible ? allocated.ai + 1 : 0)
        currentPreferredHeight = total
        onPreferredHeightChange?(total)
    }

    private func horizontal(_ views: [NSView], spacing: CGFloat) -> NSStackView {
        let stack = NSStackView(views: views)
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = spacing
        return stack
    }

    private func paddedRow(_ views: [NSView], leading: CGFloat, trailing: CGFloat, spacing: CGFloat) -> NSStackView {
        let stack = horizontal(views, spacing: spacing)
        stack.edgeInsets = NSEdgeInsets(top: 0, left: leading, bottom: 0, right: trailing)
        return stack
    }

    private func append(_ subview: NSView, to stack: NSStackView) {
        subview.translatesAutoresizingMaskIntoConstraints = false
        stack.addArrangedSubview(subview)
        subview.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
    }
}
