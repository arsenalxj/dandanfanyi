import AppKit
import ServiceManagement

@MainActor
final class SettingsViewController: NSViewController {
    enum Tab: Int { case triggers = 0, general = 1, services = 2 }

    var onBack: (() -> Void)?
    var onShortcutChanged: (() -> Void)?
    var onPreferencesChanged: (() -> Void)?

    let credentialsController: CredentialsViewController
    private let hotKeyManager: HotKeyManager
    private let preferences: AppPreferences

    private let tabs = MonochromeTabBar(labels: ["触发", "常规", "服务"])
    private let body = NSView()
    private let triggersPage = NSView()
    private let generalPage = NSView()

    // 触发页控件（按功能闭环聚合：输入 / 划词 / 截图 OCR）
    private var recorderButtons: [HotKeyAction: ActionButton] = [:]
    private let conflictLabel = NSTextField(wrappingLabelWithString: "")
    private let accessibilityBadge = MicroPillButton(title: "")
    private let screenRecordingBadge = MicroPillButton(title: "")
    private let relaunchButton = MicroPillButton(title: "重启生效")
    private let floatingOrbSwitch = NSSwitch()
    private let blacklistHeaderRow = NSStackView()
    private let addAppPopup = NSPopUpButton(frame: .zero, pullsDown: true)
    private let blacklistStack = NSStackView()
    private var availableAddApps: [AppPreferences.ExcludedApp] = []
    private var didPromptScreenRecording = false

    // 常规页控件
    private let launchSwitch = NSSwitch()
    private let loginItem: LoginItem
    private let approveLogin = MicroPillButton(title: "需系统批准 · 去开启")
    private let loginError = NSTextField(labelWithString: "")
    private let relaunchError = NSTextField(labelWithString: "重启失败，已保留当前窗口。请重试或手动重新打开应用。")
    private let pinOnDragSwitch = NSSwitch()
    private let instantDictSwitch = NSSwitch()

    private(set) var recordingAction: HotKeyAction?
    var isRecording: Bool { recordingAction != nil }
    private var conflictMessage = ""
    private var eventMonitor: Any?
    private var permissionPollTask: Task<Void, Never>?
    private var lastKnownAccessibility = false

    init(hotKeyManager: HotKeyManager, preferences: AppPreferences, credentialsController: CredentialsViewController,
         loginItem: LoginItem = .mainApp) {
        self.loginItem = loginItem
        self.hotKeyManager = hotKeyManager
        self.preferences = preferences
        self.credentialsController = credentialsController
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }

    override func loadView() {
        view = Style.background()
        preferredContentSize = NSSize(width: FloatingPanelLayout.panelWidth, height: 460)

        let back = NSButton(title: "‹ 返回", target: self, action: #selector(back))
        back.isBordered = false
        back.font = .systemFont(ofSize: 12.5, weight: .medium)
        back.contentTintColor = AppColors.text
        back.setContentHuggingPriority(.required, for: .horizontal)
        back.setAccessibilityIdentifier("backToTranslate")

        let brand = NSTextField(labelWithString: "蛋蛋翻译")
        brand.font = .systemFont(ofSize: 13, weight: .semibold)
        brand.textColor = AppColors.text
        brand.setContentHuggingPriority(.required, for: .horizontal)
        let headerSpacer = NSView()
        headerSpacer.setContentHuggingPriority(.init(1), for: .horizontal)
        let header = horizontal([back, headerSpacer, Style.brandIcon(size: 18), brand], spacing: 6)
        header.edgeInsets = NSEdgeInsets(top: 0, left: 12, bottom: 0, right: 16)
        header.heightAnchor.constraint(equalToConstant: 38).isActive = true

        tabs.onSelect = { [weak self] index in
            if let tab = Tab(rawValue: index) { self?.showTab(tab) }
        }
        tabs.setAccessibilityIdentifier("settingsCategory")
        let tabsWrap = NSView()
        tabsWrap.translatesAutoresizingMaskIntoConstraints = false
        tabs.translatesAutoresizingMaskIntoConstraints = false
        tabsWrap.addSubview(tabs)
        NSLayoutConstraint.activate([
            tabs.leadingAnchor.constraint(equalTo: tabsWrap.leadingAnchor, constant: 16),
            tabs.trailingAnchor.constraint(equalTo: tabsWrap.trailingAnchor, constant: -16),
            tabs.topAnchor.constraint(equalTo: tabsWrap.topAnchor, constant: 10),
            tabs.bottomAnchor.constraint(equalTo: tabsWrap.bottomAnchor, constant: -6)
        ])

        body.translatesAutoresizingMaskIntoConstraints = false
        body.setContentHuggingPriority(.init(1), for: .vertical)

        let root = NSStackView(views: [header, Style.separator(), tabsWrap, body])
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
        for child in root.arrangedSubviews {
            child.widthAnchor.constraint(equalTo: root.widthAnchor).isActive = true
        }

        addChild(credentialsController)
        for page in [triggersPage, generalPage, credentialsController.view] {
            page.wantsLayer = true
            page.translatesAutoresizingMaskIntoConstraints = false
            body.addSubview(page)
            NSLayoutConstraint.activate([
                page.leadingAnchor.constraint(equalTo: body.leadingAnchor, constant: 16),
                page.trailingAnchor.constraint(equalTo: body.trailingAnchor, constant: -16),
                page.topAnchor.constraint(equalTo: body.topAnchor, constant: 4),
                page.bottomAnchor.constraint(equalTo: body.bottomAnchor, constant: -10)
            ])
        }

        buildTriggersPage()
        buildGeneralPage()
        showTab(.triggers, animated: false)
    }

    private func buildTriggersPage() {
        let restore = NSButton(title: "恢复默认", target: self, action: #selector(restoreDefaults))
        restore.isBordered = false
        restore.font = .systemFont(ofSize: 11)
        restore.contentTintColor = AppColors.secondaryText
        restore.setAccessibilityIdentifier("restoreShortcut")

        conflictLabel.font = .systemFont(ofSize: 11)
        conflictLabel.textColor = AppColors.warning
        conflictLabel.setAccessibilityIdentifier("shortcutConflictStatus")
        conflictLabel.isHidden = true

        // 1. 输入翻译
        let inputHeader = horizontal([sectionHeader("输入翻译"), NSView(), restore], spacing: 8)
        let inputKeyRow = actionRow("唤起窗口", subtitle: nil, control: makeRecorderButton(for: .toggleInput))

        // 2. 划词翻译（权限 + 快捷键 + 鼠标浮标 + 排除应用收敛在一处）
        accessibilityBadge.target = self
        accessibilityBadge.action = #selector(openAccessibilityPermission)
        accessibilityBadge.setAccessibilityIdentifier("accessibilityPermission")
        let selectionHeader = horizontal([sectionHeader("划词翻译"), NSView(), accessibilityBadge], spacing: 8)
        let selectionKeyRow = actionRow("快捷键划词", subtitle: nil, control: makeRecorderButton(for: .translateSelection))

        floatingOrbSwitch.target = self
        floatingOrbSwitch.action = #selector(toggleFloatingOrb)
        floatingOrbSwitch.setAccessibilityIdentifier("floatingOrbSwitch")
        let orbRow = toggleRow("鼠标划词浮标", subtitle: "选中后光标旁显示图标", toggle: floatingOrbSwitch)

        addAppPopup.controlSize = .small
        addAppPopup.font = .systemFont(ofSize: 11)
        addAppPopup.target = self
        addAppPopup.action = #selector(addExcludedApp)
        addAppPopup.setAccessibilityIdentifier("addExcludedApp")

        blacklistHeaderRow.wantsLayer = true
        blacklistHeaderRow.orientation = .horizontal
        blacklistHeaderRow.alignment = .centerY
        blacklistHeaderRow.spacing = 8
        blacklistHeaderRow.addArrangedSubview(subLabel("排除应用"))
        blacklistHeaderRow.addArrangedSubview(NSView())
        blacklistHeaderRow.addArrangedSubview(addAppPopup)

        blacklistStack.wantsLayer = true
        blacklistStack.orientation = .vertical
        blacklistStack.alignment = .leading
        blacklistStack.spacing = 6

        // 3. 截图 OCR（权限 + 一键重启 + 快捷键收敛在一处）
        screenRecordingBadge.target = self
        screenRecordingBadge.action = #selector(openScreenRecordingPermission)
        screenRecordingBadge.setAccessibilityIdentifier("screenRecordingPermission")
        relaunchButton.target = self
        relaunchButton.action = #selector(relaunchApp)
        relaunchButton.setAccessibilityIdentifier("relaunchForPermission")
        relaunchButton.isHidden = true
        relaunchError.setAccessibilityIdentifier("relaunchError")
        relaunchError.font = .systemFont(ofSize: 11)
        relaunchError.textColor = AppColors.error
        relaunchError.isHidden = true
        let ocrHeader = horizontal([sectionHeader("截图 OCR"), NSView(), relaunchButton, screenRecordingBadge], spacing: 6)
        let ocrKeyRow = actionRow("截图快捷键", subtitle: nil, control: makeRecorderButton(for: .translateScreenshot))

        let items: [NSView] = [
            inputHeader,
            conflictLabel,
            inputKeyRow,
            Style.separator(),
            selectionHeader,
            selectionKeyRow,
            orbRow,
            blacklistHeaderRow,
            blacklistStack,
            Style.separator(),
            ocrHeader,
            ocrKeyRow,
            relaunchError
        ]
        let stack = vertical(items, spacing: 9)
        let scroll = NSScrollView()
        scroll.borderType = .noBorder
        scroll.drawsBackground = false
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.translatesAutoresizingMaskIntoConstraints = false
        let doc = FlippedContainer()
        doc.translatesAutoresizingMaskIntoConstraints = false
        doc.addSubview(stack)
        scroll.documentView = doc
        triggersPage.addSubview(scroll)
        NSLayoutConstraint.activate([
            scroll.leadingAnchor.constraint(equalTo: triggersPage.leadingAnchor),
            scroll.trailingAnchor.constraint(equalTo: triggersPage.trailingAnchor),
            scroll.topAnchor.constraint(equalTo: triggersPage.topAnchor),
            scroll.bottomAnchor.constraint(equalTo: triggersPage.bottomAnchor),
            doc.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor),
            stack.leadingAnchor.constraint(equalTo: doc.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: doc.trailingAnchor),
            stack.topAnchor.constraint(equalTo: doc.topAnchor, constant: 4),
            stack.bottomAnchor.constraint(equalTo: doc.bottomAnchor, constant: -10)
        ])
    }

    private func buildGeneralPage() {
        launchSwitch.target = self
        launchSwitch.action = #selector(toggleLaunchAtLogin)
        launchSwitch.setAccessibilityIdentifier("launchAtLoginSwitch")
        launchSwitch.controlSize = .small
        approveLogin.target = self
        approveLogin.action = #selector(openLoginSettings)
        approveLogin.setAccessibilityIdentifier("approveLoginItem")
        loginError.setAccessibilityIdentifier("loginItemError")
        loginError.font = .systemFont(ofSize: 11)
        loginError.textColor = AppColors.error
        loginError.isHidden = true

        pinOnDragSwitch.target = self
        pinOnDragSwitch.action = #selector(togglePinOnDrag)
        pinOnDragSwitch.setAccessibilityIdentifier("pinOnDragSwitch")

        instantDictSwitch.target = self
        instantDictSwitch.action = #selector(toggleInstantDict)
        instantDictSwitch.setAccessibilityIdentifier("instantDictSwitch")

        let rows: [NSView] = [
            actionRow("登录时启动", subtitle: nil, control: horizontal([loginError, approveLogin, launchSwitch], spacing: 6)),
            toggleRow("拖拽后置顶", subtitle: nil, toggle: pinOnDragSwitch),
            toggleRow("英文短词即时查词", subtitle: "仅查本地词库", toggle: instantDictSwitch)
        ]
        let stack = vertical(rows, spacing: 12)
        embedTop(stack, in: generalPage)
    }

    private func makeRecorderButton(for action: HotKeyAction) -> ActionButton {
        let btn = ActionButton(title: "", target: self, action: #selector(beginRecording(_:)))
        Style.button(btn)
        btn.font = .systemFont(ofSize: 12, weight: .medium)
        btn.tag = HotKeyAction.allCases.firstIndex(of: action) ?? 0
        btn.setAccessibilityIdentifier("recordShortcut_\(action.rawValue)")
        btn.widthAnchor.constraint(greaterThanOrEqualToConstant: 78).isActive = true
        recorderButtons[action] = btn
        return btn
    }

    override func viewDidAppear() {
        super.viewDidAppear()
        installMonitor()
        refreshAll()
        startPermissionPollingIfNeeded()
    }

    override func viewWillDisappear() {
        stopInteractions()
        super.viewWillDisappear()
    }

    func showTab(_ tab: Tab, animated: Bool = true) {
        _ = view
        let previousIndex = tabs.selectedIndex
        stopRecording()
        tabs.select(tab.rawValue, animated: animated)
        triggersPage.isHidden = tab != .triggers
        generalPage.isHidden = tab != .general
        credentialsController.view.isHidden = tab != .services
        if animated, previousIndex != tab.rawValue, view.window?.isVisible == true {
            let activePage: NSView
            switch tab {
            case .triggers: activePage = triggersPage
            case .general: activePage = generalPage
            case .services: activePage = credentialsController.view
            }
            let dx: CGFloat = tab.rawValue > previousIndex ? 10 : -10
            Motion.animateReveal(layer: activePage.layer, dx: dx, dy: 0, duration: Motion.Duration.contentFade)
        }
        refreshAll()
        if tab == .triggers, view.window != nil {
            startPermissionPollingIfNeeded()
        } else {
            stopPermissionPolling()
        }
    }

    func showTriggers() { showTab(.triggers) }
    func showShortcut() { showTab(.triggers) }
    func showGeneral() { showTab(.general) }
    func showServices() { showTab(.services) }

    func focusFirstField() {
        _ = view
        installMonitor()
        if tabs.selectedIndex == Tab.services.rawValue {
            credentialsController.focusFirstField()
        }
    }

    func stopInteractions() {
        stopRecording()
        stopPermissionPolling()
        if let eventMonitor { NSEvent.removeMonitor(eventMonitor) }
        eventMonitor = nil
    }

    private func startPermissionPollingIfNeeded() {
        guard tabs.selectedIndex == Tab.triggers.rawValue,
              (!PermissionManager.accessibility || !PermissionManager.screenRecording) else {
            stopPermissionPolling()
            return
        }
        guard permissionPollTask == nil else { return }
        lastKnownAccessibility = PermissionManager.accessibility
        permissionPollTask = Task { [weak self] in
            while !Task.isCancelled {
                try? await Task.sleep(for: .milliseconds(1200))
                guard !Task.isCancelled, let self, self.view.window != nil,
                      self.tabs.selectedIndex == Tab.triggers.rawValue else {
                    if !Task.isCancelled { self?.permissionPollTask = nil }
                    return
                }
                let axNow = PermissionManager.accessibility
                let screenNow = PermissionManager.screenRecording
                self.refreshTriggers()
                if axNow != self.lastKnownAccessibility {
                    self.lastKnownAccessibility = axNow
                    self.onPreferencesChanged?()
                }
                if axNow && screenNow {
                    self.permissionPollTask = nil
                    return
                }
            }
        }
    }

    private func stopPermissionPolling() {
        permissionPollTask?.cancel()
        permissionPollTask = nil
    }

    func handleEscape() {
        if isRecording {
            stopRecording()
        } else {
            back(nil)
        }
    }

    override func cancelOperation(_ sender: Any?) {
        handleEscape()
    }

    @discardableResult
    func handleRegisteredShortcut(_ action: HotKeyAction) -> Bool {
        guard let target = recordingAction else { return false }
        let pressed = hotKeyManager.shortcut(for: action)
        applyRecordedShortcut(pressed, to: target)
        return true
    }

    @discardableResult
    func handleShortcutEvent(_ event: NSEvent) -> Bool {
        guard tabs.selectedIndex == Tab.triggers.rawValue, let target = recordingAction else { return false }
        if event.keyCode == 53 {
            stopRecording()
            return true
        }
        guard !event.isARepeat else { return true }
        guard let shortcut = HotKeyShortcut(event: event) else {
            conflictMessage = "请含 ⌘、⌥ 或 ⌃ 修饰键"
            refreshTriggers()
            return true
        }
        applyRecordedShortcut(shortcut, to: target)
        return true
    }

    private func applyRecordedShortcut(_ shortcut: HotKeyShortcut, to action: HotKeyAction) {
        let result = hotKeyManager.update(action, to: shortcut)
        recordingAction = nil
        switch result {
        case .success:
            conflictMessage = ""
            onShortcutChanged?()
        case .duplicate(let owner):
            conflictMessage = "与「\(owner.title)」冲突，保留原键"
        case .systemConflict(let status):
            conflictMessage = "\(HotKeyManager.failureDescription(status))，保留原键"
        case .invalid:
            conflictMessage = "无效组合，保留原键"
        }
        refreshTriggers()
    }

    func refreshAll() {
        guard isViewLoaded else { return }
        refreshLoginItem()
        pinOnDragSwitch.state = preferences.pinOnDrag ? .on : .off
        instantDictSwitch.state = preferences.instantDict ? .on : .off
        refreshTriggers()
        refreshBlacklist()
    }

    private func refreshTriggers() {
        for action in HotKeyAction.allCases {
            guard let btn = recorderButtons[action] else { continue }
            let isRec = recordingAction == action
            let nextTitle = isRec ? "请按键" : hotKeyManager.shortcut(for: action).displayName
            if btn.title != nextTitle, view.window?.isVisible == true {
                Motion.crossfade(layer: btn.layer, duration: 0.12)
            }
            btn.title = nextTitle
            btn.isRecordingPulse = isRec
            btn.needsDisplay = true
        }

        let axGranted = PermissionManager.accessibility
        accessibilityBadge.title = axGranted ? "辅助功能已授权" : "需辅助功能 · 去开启"
        accessibilityBadge.contentTintColor = axGranted ? AppColors.success : AppColors.warning

        let screenGranted = PermissionManager.screenRecording
        if screenGranted { didPromptScreenRecording = false }
        screenRecordingBadge.title = screenGranted ? "屏幕录制已授权" : "需屏幕录制 · 去开启"
        screenRecordingBadge.contentTintColor = screenGranted ? AppColors.success : AppColors.warning
        relaunchButton.isHidden = screenGranted || !didPromptScreenRecording

        var notices: [String] = []
        if !conflictMessage.isEmpty { notices.append(conflictMessage) }
        for action in HotKeyAction.allCases {
            if let desc = hotKeyManager.conflictDescription(for: action) {
                notices.append("\(action.title)：\(desc)")
            }
        }
        conflictLabel.stringValue = notices.joined(separator: " · ")
        conflictLabel.isHidden = notices.isEmpty

        let orbOn = preferences.floatingOrbEnabled
        let wasBlacklistHidden = blacklistHeaderRow.isHidden
        floatingOrbSwitch.state = orbOn ? .on : .off
        blacklistHeaderRow.isHidden = !orbOn
        blacklistStack.isHidden = !orbOn
        if wasBlacklistHidden && orbOn && view.window?.isVisible == true {
            Motion.animateReveal(layer: blacklistHeaderRow.layer, dx: 0, dy: -4, duration: 0.15)
            Motion.animateReveal(layer: blacklistStack.layer, dx: 0, dy: -4, duration: 0.15)
        }
    }

    private func refreshBlacklist() {
        let excluded = preferences.excludedApps
        let excludedIDs = Set(excluded.map(\.bundleID))
        var candidates: [AppPreferences.ExcludedApp] = AppPreferences.defaultExcludedApps
        for running in NSWorkspace.shared.runningApplications where running.activationPolicy == .regular {
            guard let id = running.bundleIdentifier, let name = running.localizedName else { continue }
            if !candidates.contains(where: { $0.bundleID == id }) {
                candidates.append(.init(bundleID: id, name: name))
            }
        }
        availableAddApps = candidates.filter { !excludedIDs.contains($0.bundleID) }
        addAppPopup.removeAllItems()
        addAppPopup.addItem(withTitle: "添加应用")
        for app in availableAddApps {
            addAppPopup.addItem(withTitle: app.name)
        }
        addAppPopup.isEnabled = !availableAddApps.isEmpty

        for view in blacklistStack.arrangedSubviews {
            blacklistStack.removeArrangedSubview(view)
            view.removeFromSuperview()
        }
        var currentRow = NSStackView()
        currentRow.orientation = .horizontal
        currentRow.spacing = 6
        var rowWidth: CGFloat = 0
        let maxRowWidth: CGFloat = 370

        for app in excluded {
            let chip = makeBlacklistChip(app)
            let chipWidth = chip.fittingSize.width + 6
            if rowWidth > 0, rowWidth + chipWidth > maxRowWidth {
                blacklistStack.addArrangedSubview(currentRow)
                currentRow = NSStackView()
                currentRow.orientation = .horizontal
                currentRow.spacing = 6
                rowWidth = 0
            }
            currentRow.addArrangedSubview(chip)
            rowWidth += chipWidth
        }
        if !currentRow.arrangedSubviews.isEmpty {
            blacklistStack.addArrangedSubview(currentRow)
        }
    }

    private func makeBlacklistChip(_ app: AppPreferences.ExcludedApp) -> NSView {
        let removable = app.bundleID != "local.dandan.translator" && app.bundleID != Bundle.main.bundleIdentifier
        let btn = NSButton(title: removable ? "\(app.name) ×" : app.name, target: self, action: #selector(removeExcludedApp(_:)))
        btn.isBordered = false
        btn.font = .systemFont(ofSize: 11)
        btn.contentTintColor = AppColors.secondaryText
        btn.identifier = NSUserInterfaceItemIdentifier(app.bundleID)
        btn.isEnabled = removable
        let container = SubtleChipView()
        btn.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(btn)
        NSLayoutConstraint.activate([
            btn.leadingAnchor.constraint(equalTo: container.leadingAnchor, constant: 8),
            btn.trailingAnchor.constraint(equalTo: container.trailingAnchor, constant: -8),
            btn.topAnchor.constraint(equalTo: container.topAnchor, constant: 3),
            btn.bottomAnchor.constraint(equalTo: container.bottomAnchor, constant: -3)
        ])
        return container
    }

    private func installMonitor() {
        guard eventMonitor == nil else { return }
        eventMonitor = NSEvent.addLocalMonitorForEvents(matching: [.keyDown, .leftMouseDown]) { [weak self] event in
            let consumed = MainActor.assumeIsolated {
                guard let self, self.view.window?.isKeyWindow == true,
                      event.window === self.view.window else { return false }
                if event.type == .leftMouseDown, self.isRecording {
                    let point = self.view.convert(event.locationInWindow, from: nil)
                    let hit = self.view.hitTest(point)
                    let isRecorder = self.recorderButtons.values.contains { $0 === hit || hit?.isDescendant(of: $0) == true }
                    if !isRecorder { self.stopRecording() }
                    return false
                }
                if event.type == .keyDown {
                    return self.handleShortcutEvent(event)
                }
                return false
            }
            return consumed ? nil : event
        }
    }

    func stopRecording() {
        guard recordingAction != nil else { return }
        recordingAction = nil
        if isViewLoaded { refreshTriggers() }
    }

    // MARK: - Actions

    @objc private func back(_ sender: Any?) {
        stopInteractions()
        onBack?()
    }

    private func refreshLoginItem(requested: Bool? = nil, error: Error? = nil) {
        let status = loginItem.status()
        let enabled = status == .enabled
        launchSwitch.state = enabled ? .on : .off
        launchSwitch.isEnabled = status != .requiresApproval
        approveLogin.isHidden = status != .requiresApproval
        let failed = error != nil || (requested != nil && requested != enabled && status != .requiresApproval)
        loginError.isHidden = !failed
        loginError.stringValue = failed ? (requested == true ? "开启失败，请重试" : "关闭失败，请重试") : ""
        loginError.toolTip = error?.localizedDescription
    }

    @objc private func openLoginSettings() { loginItem.openSettings() }

    @objc private func toggleLaunchAtLogin(_ sender: NSSwitch) {
        let enabled = sender.state == .on
        do {
            try loginItem.setEnabled(enabled)
            refreshLoginItem(requested: enabled)
        } catch {
            refreshLoginItem(requested: enabled, error: error)
        }
    }

    @objc private func togglePinOnDrag(_ sender: NSSwitch) {
        preferences.pinOnDrag = sender.state == .on
        onPreferencesChanged?()
    }

    @objc private func toggleInstantDict(_ sender: NSSwitch) {
        preferences.instantDict = sender.state == .on
        onPreferencesChanged?()
    }

    @objc private func toggleFloatingOrb(_ sender: NSSwitch) {
        let wantsOn = sender.state == .on
        preferences.floatingOrbEnabled = wantsOn
        if wantsOn, view.window != nil, !PermissionManager.accessibility {
            PermissionManager.openAccessibility()
        }
        onPreferencesChanged?()
        refreshAll()
        if wantsOn, view.window != nil { startPermissionPollingIfNeeded() }
    }

    @objc private func openAccessibilityPermission(_ sender: Any?) {
        PermissionManager.openAccessibility()
        refreshAll()
    }

    @objc private func openScreenRecordingPermission(_ sender: Any?) {
        didPromptScreenRecording = true
        PermissionManager.openScreenRecording()
        refreshAll()
    }

    @objc private func relaunchApp(_ sender: Any?) {
        guard relaunchButton.isEnabled else { return }
        stopRecording()
        relaunchButton.isEnabled = false
        relaunchError.isHidden = true
        Task {
            do {
                try await PermissionManager.relaunchApp(hotKeys: hotKeyManager)
            } catch {
                refreshTriggers()
                onShortcutChanged?()
                relaunchError.toolTip = error.localizedDescription
                relaunchError.isHidden = false
            }
            relaunchButton.isEnabled = true
        }
    }

    @objc private func beginRecording(_ sender: NSButton) {
        guard relaunchButton.isEnabled, sender.tag >= 0, sender.tag < HotKeyAction.allCases.count else { return }
        let action = HotKeyAction.allCases[sender.tag]
        installMonitor()
        conflictMessage = ""
        recordingAction = recordingAction == action ? nil : action
        refreshTriggers()
    }

    @objc private func restoreDefaults(_ sender: Any?) {
        guard relaunchButton.isEnabled else { return }
        stopRecording()
        switch hotKeyManager.restoreDefaults() {
        case .success:
            conflictMessage = ""
            onShortcutChanged?()
        case .systemConflict(let status):
            conflictMessage = "恢复默认失败（\(HotKeyManager.failureDescription(status))）"
        case .duplicate, .invalid:
            conflictMessage = "恢复默认失败"
        }
        refreshTriggers()
    }

    @objc private func addExcludedApp(_ sender: NSPopUpButton) {
        let index = sender.indexOfSelectedItem - 1
        guard index >= 0, index < availableAddApps.count else { return }
        preferences.addExcluded(availableAddApps[index])
        onPreferencesChanged?()
        refreshBlacklist()
    }

    @objc private func removeExcludedApp(_ sender: NSButton) {
        guard let bundleID = sender.identifier?.rawValue else { return }
        preferences.removeExcluded(bundleID: bundleID)
        onPreferencesChanged?()
        refreshBlacklist()
    }

    // MARK: - 布局辅助

    private func sectionHeader(_ text: String) -> NSTextField {
        let field = NSTextField(labelWithString: text)
        field.font = .systemFont(ofSize: 11.5, weight: .semibold)
        field.textColor = AppColors.secondaryText
        return field
    }

    private func subLabel(_ text: String) -> NSTextField {
        let field = NSTextField(labelWithString: text)
        field.font = .systemFont(ofSize: 11)
        field.textColor = AppColors.secondaryText
        return field
    }

    private func toggleRow(_ title: String, subtitle: String?, toggle: NSSwitch) -> NSView {
        toggle.controlSize = .small
        return actionRow(title, subtitle: subtitle, control: toggle)
    }

    private func actionRow(_ title: String, subtitle: String?, control: NSView) -> NSView {
        let titleLabel = NSTextField(labelWithString: title)
        titleLabel.font = .systemFont(ofSize: 12.5)
        titleLabel.textColor = AppColors.text
        let left: NSView
        if let subtitle {
            let sub = subLabel(subtitle)
            let stack = NSStackView(views: [titleLabel, sub])
            stack.orientation = .vertical
            stack.alignment = .leading
            stack.spacing = 1
            left = stack
        } else {
            left = titleLabel
        }
        return horizontal([left, NSView(), control], spacing: 10)
    }

    private func horizontal(_ views: [NSView], spacing: CGFloat) -> NSStackView {
        let stack = NSStackView(views: views)
        stack.orientation = .horizontal
        stack.alignment = .centerY
        stack.spacing = spacing
        return stack
    }

    private func vertical(_ views: [NSView], spacing: CGFloat) -> NSStackView {
        let stack = NSStackView(views: views)
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = spacing
        for child in views { child.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true }
        return stack
    }

    private func embedTop(_ content: NSView, in container: NSView) {
        content.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(content)
        NSLayoutConstraint.activate([
            content.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            content.trailingAnchor.constraint(equalTo: container.trailingAnchor),
            content.topAnchor.constraint(equalTo: container.topAnchor, constant: 6),
            content.bottomAnchor.constraint(lessThanOrEqualTo: container.bottomAnchor)
        ])
    }
}

@MainActor
private final class FlippedContainer: NSView {
    override var isFlipped: Bool { true }
}

@MainActor
private final class SubtleChipView: NSView {
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        clipsToBounds = true
        layer?.cornerRadius = 10
    }

    required init?(coder: NSCoder) { fatalError("仅支持代码初始化") }
    override var wantsUpdateLayer: Bool { true }

    override func updateLayer() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = AppColors.subtle.cgColor
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}
