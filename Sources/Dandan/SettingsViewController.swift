import AppKit

/// 设置容器持有两页；录制仅在当前设置窗口内接管按键，不申请全局监听权限。
@MainActor
final class SettingsViewController: NSViewController {
    var onBack: (() -> Void)?
    var onShortcutChanged: (() -> Void)?
    let credentialsController: CredentialsViewController
    private let hotKey: GlobalHotKey
    private let tabs = NSSegmentedControl(labels: ["快捷键", "翻译服务"], trackingMode: .selectOne, target: nil, action: nil)
    private let body = NSView()
    private let shortcutPage = NSView()
    private let recorder = NSButton(title: "", target: nil, action: nil)
    private let feedback = NSTextField(wrappingLabelWithString: "")
    private let saveButton = NSButton(title: "保存快捷键", target: nil, action: nil)
    private let cancelButton = NSButton(title: "取消", target: nil, action: nil)
    private let testButton = NSButton(title: "测试快捷键", target: nil, action: nil)
    private let restoreButton = NSButton(title: "恢复默认", target: nil, action: nil)
    private let testMessage = NSTextField(wrappingLabelWithString: "")
    private var pending: HotKeyShortcut?
    private(set) var isRecording = false
    private(set) var isTesting = false
    private var eventMonitor: Any?
    private var testTask: Task<Void, Never>?

    init(hotKey: GlobalHotKey, credentialsController: CredentialsViewController) {
        self.hotKey = hotKey
        self.credentialsController = credentialsController
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = GlassStyle.background()
        let back = button("‹ 返回翻译", action: #selector(back), identifier: "backToTranslate")
        let header = horizontal([back, NSView()])
        let brand = NSTextField(labelWithString: "蛋蛋翻译")
        brand.font = .systemFont(ofSize: 13, weight: .semibold)
        brand.textColor = AppColors.text
        let icon = NSImageView()
        if let url = AppResources.bundle?.url(forResource: "BrandIcon", withExtension: "png") {
            icon.image = NSImage(contentsOf: url)
        }
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.widthAnchor.constraint(equalToConstant: 26).isActive = true
        icon.wantsLayer = true
        icon.layer?.cornerRadius = 6
        icon.layer?.masksToBounds = true
        icon.heightAnchor.constraint(equalToConstant: 26).isActive = true
        icon.setAccessibilityElement(false)
        let brandRow = horizontal([icon, brand, NSView()])
        tabs.selectedSegment = 0
        tabs.segmentStyle = .rounded
        tabs.segmentDistribution = .fillEqually
        tabs.selectedSegmentBezelColor = AppColors.accent
        tabs.target = self
        tabs.action = #selector(changeTab)
        tabs.setAccessibilityIdentifier("settingsCategory")
        let root = vertical([brandRow, header, tabs, body], spacing: 10)
        root.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(root)
        NSLayoutConstraint.activate([
            root.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 16),
            root.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -16),
            root.topAnchor.constraint(equalTo: view.topAnchor, constant: 14),
            root.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -10)
        ])
        body.setContentHuggingPriority(.init(1), for: .vertical)
        addChild(credentialsController)
        for page in [shortcutPage, credentialsController.view] {
            page.translatesAutoresizingMaskIntoConstraints = false
            body.addSubview(page)
            NSLayoutConstraint.activate([
                page.leadingAnchor.constraint(equalTo: body.leadingAnchor),
                page.trailingAnchor.constraint(equalTo: body.trailingAnchor),
                page.topAnchor.constraint(equalTo: body.topAnchor),
                page.bottomAnchor.constraint(equalTo: body.bottomAnchor)
            ])
        }
        buildShortcutPage()
        credentialsController.view.isHidden = true
        refreshShortcut()
    }

    private func buildShortcutPage() {
        let title = NSTextField(labelWithString: "唤起蛋蛋翻译")
        title.font = .systemFont(ofSize: 13, weight: .semibold)
        title.textColor = AppColors.text
        let description = note("在其他应用中也能打开翻译窗口")
        configure(recorder, action: #selector(beginRecording), identifier: "recordShortcut")
        recorder.font = .systemFont(ofSize: 19, weight: .medium)
        recorder.heightAnchor.constraint(equalToConstant: 54).isActive = true
        configure(saveButton, action: #selector(saveShortcut), identifier: "saveShortcut", primary: true)
        configure(cancelButton, action: #selector(cancelRecording), identifier: "cancelShortcut")
        configure(testButton, action: #selector(testShortcut), identifier: "testShortcut")
        configure(restoreButton, action: #selector(restoreShortcut), identifier: "restoreShortcut")
        feedback.font = .systemFont(ofSize: 11)
        feedback.setAccessibilityIdentifier("shortcutStatus")
        testMessage.font = .systemFont(ofSize: 11)
        testMessage.setAccessibilityIdentifier("shortcutTestStatus")
        let actions = horizontal([testButton, restoreButton, cancelButton, saveButton])
        let card = GlassStyle.card(containing: vertical([title, description, recorder, feedback, actions], spacing: 10))
        let content = vertical([
            card, testMessage,
            note("设置成功不代表没有拦截。如果按键无法唤起窗口，可从菜单栏打开这里重新设置。"),
            note("系统明确报告占用时提示冲突；其他应用的键盘监听和部分系统保留按键可能无法识别。不会注销当前快捷键来反复检查。"),
            note("按键名称按键盘物理键位显示。")
        ], spacing: 12)
        content.translatesAutoresizingMaskIntoConstraints = false
        shortcutPage.addSubview(content)
        NSLayoutConstraint.activate([
            content.leadingAnchor.constraint(equalTo: shortcutPage.leadingAnchor),
            content.trailingAnchor.constraint(equalTo: shortcutPage.trailingAnchor),
            content.topAnchor.constraint(equalTo: shortcutPage.topAnchor, constant: 4),
            content.bottomAnchor.constraint(lessThanOrEqualTo: shortcutPage.bottomAnchor)
        ])
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        installMonitor()
    }

    override func viewWillDisappear() {
        stopInteractions()
        super.viewWillDisappear()
    }

    func stopInteractions() {
        stopTest()
        isRecording = false
        pending = nil
        if let eventMonitor { NSEvent.removeMonitor(eventMonitor) }
        eventMonitor = nil
        if isViewLoaded { refreshShortcut() }
    }

    func showShortcut() {
        _ = view
        tabs.selectedSegment = 0
        changeTab(nil)
    }

    func showServices() {
        _ = view
        tabs.selectedSegment = 1
        changeTab(nil)
    }

    func focusFirstField() {
        _ = view
        installMonitor()
        if tabs.selectedSegment == 1 { credentialsController.focusFirstField() }
        else { view.window?.makeFirstResponder(recorder) }
    }

    private func installMonitor() {
        guard eventMonitor == nil else { return }
        eventMonitor = NSEvent.addLocalMonitorForEvents(matching: .keyDown) { [weak self] event in
            let handled = MainActor.assumeIsolated {
                guard let self, self.view.window?.isKeyWindow == true,
                      event.window === self.view.window else { return false }
                return self.handleShortcutEvent(event)
            }
            return handled ? nil : event
        }
    }

    /// 已注册的快捷键走 Carbon 回调；不能把普通 keyDown 当作全局注册验证成功。
    @discardableResult
    func handleRegisteredShortcut() -> Bool {
        if isRecording {
            pending = hotKey.shortcut
            recorder.title = hotKey.shortcut.displayName
            saveButton.isEnabled = true
            setFeedback("当前快捷键未改变，点击保存继续使用。")
            return true
        }
        guard isTesting else { return false }
        stopTest()
        testMessage.stringValue = "测试成功 · 已收到全局快捷键事件。"
        testMessage.textColor = AppColors.success
        testMessage.isHidden = false
        return true
    }

    @discardableResult
    func handleShortcutEvent(_ event: NSEvent) -> Bool {
        guard tabs.selectedSegment == 0 else { return false }
        if event.keyCode == 53 {
            if isRecording { cancelRecording(nil); return true }
            if isTesting { stopTest(); return true }
        }
        guard isRecording else { return false }
        guard !event.isARepeat else { return true }
        guard let shortcut = HotKeyShortcut(event: event) else {
            pending = nil
            saveButton.isEnabled = false
            setFeedback("请使用 ⌘、⌥ 或 ⌃ 搭配字母、数字、空格、方向键或功能键。", error: true)
            return true
        }
        pending = shortcut
        recorder.title = shortcut.displayName
        saveButton.isEnabled = true
        setFeedback("待保存 · 注册失败不会替换原快捷键。")
        return true
    }

    @objc private func beginRecording(_ sender: Any?) {
        stopTest()
        installMonitor()
        isRecording = true
        pending = nil
        refreshShortcut()
        recorder.title = "请按组合键 · Esc 取消"
        setFeedback("请包含 ⌘、⌥ 或 ⌃；保存成功前原快捷键不变。")
        view.window?.makeFirstResponder(recorder)
    }

    @objc private func cancelRecording(_ sender: Any?) {
        isRecording = false
        pending = nil
        refreshShortcut()
    }

    @objc private func saveShortcut(_ sender: Any?) {
        guard let pending else { return }
        save(pending)
    }

    private func save(_ shortcut: HotKeyShortcut) {
        let result = hotKey.update(shortcut)
        guard result == noErr else {
            setFeedback("\(GlobalHotKey.failureDescription(result)) 未保存；原快捷键 \(hotKey.shortcut.displayName)\(hotKey.isRegistered ? " 仍有效。" : " 仍不可用，请重新设置。")", error: true)
            return
        }
        isRecording = false
        pending = nil
        refreshShortcut()
        setFeedback("已保存，请测试实际按键响应。")
        onShortcutChanged?()
    }

    @objc private func restoreShortcut(_ sender: Any?) {
        stopTest()
        save(.defaultShortcut)
    }

    @objc private func testShortcut(_ sender: Any?) {
        if isTesting { stopTest(); return }
        guard hotKey.isRegistered else { return }
        isTesting = true
        testButton.title = "取消测试"
        testMessage.stringValue = "请在 8 秒内按 \(hotKey.shortcut.displayName)"
        testMessage.textColor = AppColors.secondaryText
        testMessage.isHidden = false
        testTask = Task { [weak self] in
            do { try await Task.sleep(for: .seconds(8)) } catch { return }
            guard let self, !Task.isCancelled else { return }
            self.isTesting = false
            self.testButton.title = "测试快捷键"
            self.testMessage.stringValue = "未检测到按键。可能未按下或被系统 / 其他应用拦截，不能据此确定冲突。"
            self.testTask = nil
        }
    }

    private func stopTest() {
        testTask?.cancel()
        testTask = nil
        isTesting = false
        testButton.title = "测试快捷键"
        testMessage.isHidden = true
    }

    private func refreshShortcut() {
        recorder.title = hotKey.shortcut.displayName + "  ·  点击修改"
        cancelButton.isHidden = !isRecording
        saveButton.isHidden = !isRecording
        saveButton.isEnabled = pending != nil
        testButton.isHidden = isRecording
        restoreButton.isHidden = isRecording
        testButton.isEnabled = hotKey.isRegistered
        setFeedback(hotKey.statusDescription, error: !hotKey.isRegistered)
        if !isTesting { testMessage.isHidden = true }
    }

    private func setFeedback(_ text: String, error: Bool = false) {
        feedback.stringValue = text
        feedback.textColor = error ? AppColors.error : AppColors.secondaryText
    }

    @objc private func changeTab(_ sender: Any?) {
        stopTest()
        cancelRecording(nil)
        shortcutPage.isHidden = tabs.selectedSegment != 0
        credentialsController.view.isHidden = tabs.selectedSegment != 1
    }

    @objc private func back(_ sender: Any?) { stopInteractions(); onBack?() }
    override func cancelOperation(_ sender: Any?) {
        if isRecording { cancelRecording(sender) }
        else if isTesting { stopTest() }
        else { back(sender) }
    }

    private func configure(_ button: NSButton, action: Selector, identifier: String, primary: Bool = false) {
        GlassStyle.button(button, primary: primary)
        button.target = self
        button.action = action
        button.setAccessibilityIdentifier(identifier)
    }

    private func button(_ title: String, action: Selector, identifier: String) -> NSButton {
        let button = NSButton(title: title, target: nil, action: nil)
        configure(button, action: action, identifier: identifier)
        return button
    }

    private func note(_ text: String) -> NSTextField {
        let field = NSTextField(wrappingLabelWithString: text)
        field.font = .systemFont(ofSize: 11)
        field.textColor = AppColors.secondaryText
        return field
    }

    private func vertical(_ views: [NSView], spacing: CGFloat) -> NSStackView {
        let stack = NSStackView(views: views)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = spacing
        for child in views { child.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        return stack
    }

    private func horizontal(_ views: [NSView]) -> NSStackView {
        let stack = NSStackView(views: views)
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = 8
        return stack
    }
}
