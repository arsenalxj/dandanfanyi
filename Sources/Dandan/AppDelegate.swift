import AppKit
import TranslationCore

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate {
    private var statusItem: NSStatusItem?
    private let preferences = AppPreferences()
    private var hotKeyManager: HotKeyManager?
    private var panelController: FloatingPanelController?
    private var pages: PanelPages?
    private var translator: TranslationViewController?
    private var settings: SettingsViewController?
    private var credentialEditor: CredentialsViewController?
    private var credentialStore: CredentialStore?
    private let client: TranslationClient?
    private var floatingOrb: SelectionFloatingIconController?
    private let screenshotService = ScreenshotOCRService()

    private var credentials: APICredentials?
    private var loadTask: Task<Void, Never>?
    private var translationHeight: CGFloat = 268

    init(credentialStore: CredentialStore? = nil, client: TranslationClient? = nil) {
        self.credentialStore = credentialStore
        self.client = client
        super.init()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
        screenshotService.cleanUpAbandonedCaptures()
        createMenus()

        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        if let button = item.button {
            if let url = AppResources.bundle?.url(forResource: "StatusIcon", withExtension: "tiff"),
               let image = NSImage(contentsOf: url) {
                image.size = NSSize(width: 18, height: 18)
                image.isTemplate = true
                button.image = image
            } else {
                button.title = "译"
            }
            button.setAccessibilityLabel("蛋蛋翻译")
            button.setAccessibilityIdentifier("dandanStatusItem")
            button.toolTip = "蛋蛋翻译"
            button.target = self
            button.action = #selector(handleStatusItemClick(_:))
            button.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }
        statusItem = item

        let manager = HotKeyManager { [weak self] action in
            self?.handleHotKey(action)
        }
        manager.registerAll()
        hotKeyManager = manager

        let orb = SelectionFloatingIconController(preferences: preferences)
        orb.shouldSuppress = { [weak self] in
            guard let self else { return true }
            return self.translator?.captureTask != nil || (self.panelController?.isVisible == true && self.panelController?.panel.isKeyWindow == true)
        }
        orb.onTrigger = { [weak self] point, context in
            self?.performSelectionCapture(anchor: point, preCapturedContext: context)
        }
        orb.refreshMonitoring()
        floatingOrb = orb

        NotificationCenter.default.addObserver(
            self,
            selector: #selector(applicationDidBecomeActiveNotification),
            name: NSApplication.didBecomeActiveNotification,
            object: nil
        )
        refreshShortcutStatus()
    }

    func applicationWillTerminate(_ notification: Notification) {
        NotificationCenter.default.removeObserver(self)
        translator?.cancelTranslation()
        settings?.stopInteractions()
        credentialEditor?.cancelSave()
        loadTask?.cancel()
        hotKeyManager?.unregisterAll()
        floatingOrb?.stopMonitoring()
        if let statusItem { NSStatusBar.system.removeStatusItem(statusItem) }
    }

    @objc private func applicationDidBecomeActiveNotification() {
        floatingOrb?.refreshMonitoring()
        settings?.refreshAll()
    }

    // MARK: - 菜单栏点击（左击开关，右击快捷菜单）

    @objc private func handleStatusItemClick(_ sender: Any?) {
        floatingOrb?.hide()
        if NSApp.currentEvent?.type == .rightMouseUp {
            showStatusContextMenu()
            return
        }
        toggleFromMenuBar()
    }

    private func toggleFromMenuBar() {
        ensurePanel()
        guard let panelController else { return }
        // 若刚因点击菜单栏按钮触发了外部点击自动收起，不再重新打开，避免闪一下又弹回。
        if panelController.isVisible {
            closePanel()
            return
        }
        if panelController.recentlyAutoClosed {
            return
        }
        let placement: PanelPlacement
        if let button = statusItem?.button, let buttonWindow = button.window {
            let rect = buttonWindow.convertToScreen(button.convert(button.bounds, to: nil))
            placement = .belowStatusItem(rect)
        } else {
            placement = .centerTop
        }
        openPanel(placement: placement, keepPositionIfPinned: false, selectAll: true)
    }

    private func showStatusContextMenu() {
        guard let button = statusItem?.button else { return }
        let menu = NSMenu()
        let toggleName = hotKeyManager?.toggleDisplayName ?? HotKeyShortcut.defaultShortcut.displayName
        let selName = hotKeyManager?.shortcut(for: .translateSelection).displayName ?? HotKeyShortcut.defaultSelection.displayName
        let ocrName = hotKeyManager?.shortcut(for: .translateScreenshot).displayName ?? HotKeyShortcut.defaultScreenshot.displayName

        menu.addItem(withTitle: "唤起翻译（\(toggleName)）", action: #selector(menuOpenTranslate), keyEquivalent: "").target = self
        menu.addItem(withTitle: "划词翻译（\(selName)）", action: #selector(menuSelectionTranslate), keyEquivalent: "").target = self
        menu.addItem(withTitle: "截图翻译（\(ocrName)）", action: #selector(menuScreenshotTranslate), keyEquivalent: "").target = self
        menu.addItem(.separator())
        menu.addItem(withTitle: "设置…", action: #selector(menuOpenSettings), keyEquivalent: "").target = self
        menu.addItem(.separator())
        menu.addItem(withTitle: "退出蛋蛋翻译", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        menu.popUp(positioning: nil, at: NSPoint(x: 0, y: button.bounds.height + 4), in: button)
    }

    @objc private func menuOpenTranslate() {
        openPanel(placement: .centerTop, keepPositionIfPinned: false, selectAll: true)
    }

    @objc private func menuSelectionTranslate() {
        let anchor = NSEvent.mouseLocation
        let context = SelectionCaptureService.snapshotCurrentSource(at: anchor)
        performSelectionCapture(anchor: anchor, preCapturedContext: context)
    }

    @objc private func menuScreenshotTranslate() {
        performScreenshotCapture()
    }

    @objc private func menuOpenSettings() {
        openPanel(placement: .centerTop, keepPositionIfPinned: false, selectAll: false)
        showSettings(.triggers)
    }

    // MARK: - 全局热键分发

    private func handleHotKey(_ action: HotKeyAction) {
        if panelController?.panel.isKeyWindow == true, pages?.current === settings,
           settings?.handleRegisteredShortcut(action) == true {
            return
        }
        floatingOrb?.hide()
        switch action {
        case .toggleInput:
            handleToggleHotKey()
        case .translateSelection:
            let anchor = NSEvent.mouseLocation
            let context = SelectionCaptureService.snapshotCurrentSource(at: anchor)
            performSelectionCapture(anchor: anchor, preCapturedContext: context)
        case .translateScreenshot:
            performScreenshotCapture()
        }
    }

    private func handleToggleHotKey() {
        ensurePanel()
        guard let panelController else { return }
        if translator?.captureTask != nil { translator?.cancelTranslation() }
        if panelController.isVisible {
            if panelController.isPinned {
                showTranslation()
                panelController.panel.orderFrontRegardless()
                panelController.panel.makeKey()
                translator?.focusInput(selectAll: true)
            } else {
                closePanel()
            }
            return
        }
        openPanel(placement: .centerTop, keepPositionIfPinned: false, selectAll: true)
    }

    // MARK: - 划词与截图 OCR

    private func performSelectionCapture(anchor: NSPoint, preCapturedContext: SelectionCaptureService.SourceContext?) {
        ensurePanel()
        floatingOrb?.refreshMonitoring()
        translator?.beginCapture { [weak self] in
            guard let self else { return }
            let result = await SelectionCaptureService.capture(context: preCapturedContext, at: anchor)
            guard !Task.isCancelled else { return }
            showTranslation()
            openPanel(placement: .nearPoint(anchor), keepPositionIfPinned: true, selectAll: false)
            switch result {
            case .text(let text):
                translator?.acceptExternalText(text, explainPrivacy: !preferences.privacyNoticeShown)
            case .empty, .protectedField:
                translator?.showTransientNotice("未检测到选区")
            case .manualPasteRequired:
                translator?.showTransientNotice("请重新划词或手动粘贴")
            case .permissionDenied:
                translator?.showTransientNotice("需要辅助功能", permission: .accessibility)
            }
        }
    }

    private func performScreenshotCapture() {
        ensurePanel()
        guard let translator, let panelController else { return }
        guard PermissionManager.screenRecording else {
            showTranslation()
            translator.showTransientNotice("需要屏幕录制", permission: .screenRecording)
            openPanel(placement: .centerTop, keepPositionIfPinned: true, selectAll: false)
            return
        }
        floatingOrb?.hide()
        translator.beginCapture { [weak self] in
            guard let self else { return }
            panelController.suspendForScreenshot()
            var point = NSEvent.mouseLocation
            let outcome = await screenshotService.capture { [weak self] in
                guard !Task.isCancelled, let self else { return }
                point = NSEvent.mouseLocation
                self.showTranslation()
                translator.showRecognitionProgress()
                self.openPanel(placement: .nearPoint(point), keepPositionIfPinned: true, selectAll: false)
            }
            guard !Task.isCancelled else { return }
            if case .cancelled = outcome {
                panelController.resumeAfterCancellation()
                return
            }
            if case .failed = outcome {
                showTranslation()
                openPanel(placement: .nearPoint(point), keepPositionIfPinned: true, selectAll: false)
                translator.showTransientNotice("截图失败")
            } else if case .text(let text) = outcome {
                translator.acceptExternalText(text, explainPrivacy: !preferences.privacyNoticeShown)
            } else {
                translator.showTransientNotice("未识别到文字")
            }
        }
    }

    // MARK: - 浮窗管理

    private func ensurePanel() {
        guard panelController == nil else { return }
        let translator = TranslationViewController(client: client ?? TranslationClient(), preferences: preferences)
        translator.ensureCredentialsLoaded = { [weak self] in
            await self?.awaitCredentialsLoaded()
        }
        translator.onSettings = { [weak self] in self?.showSettings(.triggers) }
        translator.onShortcutSettings = { [weak self] in self?.showSettings(.triggers) }
        translator.onServiceSettings = { [weak self] in self?.showSettings(.services) }
        translator.onOpenPermission = { [weak self] kind in
            switch kind {
            case .accessibility: PermissionManager.openAccessibility()
            case .screenRecording: PermissionManager.openScreenRecording()
            }
            self?.floatingOrb?.refreshMonitoring()
        }
        translator.onTogglePin = { [weak self] in
            guard let self, let panelController = self.panelController else { return }
            panelController.isPinned.toggle()
        }
        translator.onScreenshot = { [weak self] in self?.performScreenshotCapture() }
        translator.onQuit = { NSApplication.shared.terminate(nil) }
        translator.onClose = { [weak self] in self?.closePanel() }
        translator.onPreferredHeightChange = { [weak self] height in
            guard let self else { return }
            self.translationHeight = ceil(height)
            if self.pages?.current === self.translator {
                self.panelController?.updateHeight(self.translationHeight)
            }
        }
        self.translator = translator

        let store = credentialStore ?? CredentialStore()
        credentialStore = store
        let editor = CredentialsViewController(store: store)
        credentialEditor = editor

        let manager = hotKeyManager ?? HotKeyManager { [weak self] action in self?.handleHotKey(action) }
        hotKeyManager = manager
        let settings = SettingsViewController(hotKeyManager: manager, preferences: preferences, credentialsController: editor)
        settings.onBack = { [weak self] in self?.showTranslation() }
        settings.onShortcutChanged = { [weak self] in self?.refreshShortcutStatus() }
        settings.onPreferencesChanged = { [weak self] in self?.floatingOrb?.refreshMonitoring() }
        editor.onRetryLoad = { [weak self] in self?.loadCredentials() }
        editor.onSaved = { [weak self] value in
            guard let self else { return }
            self.credentials = value
            self.translator?.updateCredentials(value)
        }
        self.settings = settings

        let pages = PanelPages()
        pages.display(translator)
        self.pages = pages

        let controller = FloatingPanelController(contentViewController: pages, preferences: preferences)
        controller.onPinChanged = { [weak self] pinned in
            self?.translator?.isPinned = pinned
        }
        controller.onMaxHeightChange = { [weak translator] height in translator?.maxPanelHeight = height }
        controller.onResignKey = { [weak settings] in settings?.stopRecording() }
        controller.onDidClose = { [weak self] in
            self?.settings?.stopInteractions()
            self?.translator?.pauseTimersOnHide()
        }
        controller.onKeyEquivalent = { [weak self] event in
            guard let self else { return false }
            if self.pages?.current === self.translator {
                return self.translator?.handlePanelKeyEquivalent(event) ?? false
            }
            return false
        }
        controller.onEscape = { [weak self] in
            guard let self else { return }
            if self.pages?.current === self.settings {
                self.settings?.handleEscape()
            } else {
                self.translator?.handleEscape()
            }
        }
        panelController = controller
        translator.maxPanelHeight = controller.currentMaxHeight
        translationHeight = ceil(translator.currentPreferredHeight)
        refreshShortcutStatus()
    }

    private func openPanel(placement: PanelPlacement, keepPositionIfPinned: Bool, selectAll: Bool) {
        ensurePanel()
        guard let panelController else { return }
        if selectAll, pages?.current === settings, let translator {
            settings?.stopInteractions()
            pages?.display(translator)
        }
        floatingOrb?.refreshMonitoring()
        refreshShortcutStatus()
        translator?.maxPanelHeight = panelController.maxHeight(for: placement, keepPositionIfPinned: keepPositionIfPinned)
        let height = pages?.current === settings ? 460 : translationHeight
        panelController.show(placement: placement, height: height, keepPositionIfPinned: keepPositionIfPinned)
        if pages?.current === settings {
            settings?.refreshAll()
            settings?.focusFirstField()
        } else if selectAll {
            translator?.focusInput(selectAll: true)
        } else {
            translator?.restoreFocus()
        }
        if pages?.current === settings, credentials == nil, loadTask == nil { loadCredentials() }
    }

    private func closePanel() {
        panelController?.close()
    }

    private func showSettings(_ tab: SettingsViewController.Tab) {
        guard let settings else { return }
        translator?.saveEditorSelection()
        translator?.pauseTimersOnHide()
        if credentials == nil, loadTask == nil { loadCredentials() }
        let animate = panelController?.isVisible == true
        pages?.display(settings, transition: animate ? .forward : .none)
        settings.showTab(tab, animated: false)
        panelController?.updateHeight(460, animated: animate)
        settings.focusFirstField()
    }

    private func showTranslation() {
        settings?.stopInteractions()
        guard let translator else { return }
        let animate = panelController?.isVisible == true && pages?.current === settings
        pages?.display(translator, transition: animate ? .backward : .none)
        panelController?.updateHeight(translationHeight, animated: animate)
        translator.restoreFocus()
    }

    private func refreshShortcutStatus() {
        guard let hotKeyManager else { return }
        let toggle = hotKeyManager.toggleDisplayName
        let selection = hotKeyManager.shortcut(for: .translateSelection).displayName
        let ocr = hotKeyManager.shortcut(for: .translateScreenshot).displayName
        statusItem?.button?.toolTip = "蛋蛋翻译 · \(toggle) 唤起 · \(selection) 划词 · \(ocr) 截图"
        translator?.updateShortcut(displayName: toggle, hasConflict: hotKeyManager.hasConflict, screenshotShortcut: ocr)
    }

    private func awaitCredentialsLoaded() async {
        if credentials != nil { return }
        if loadTask == nil { loadCredentials() }
        await loadTask?.value
    }

    private func loadCredentials() {
        guard loadTask == nil, let store = credentialStore else { return }
        translator?.setCredentialsLoading(true)
        credentialEditor?.setLoading()
        loadTask = Task { [weak self] in
            do {
                let value = try await store.load() ?? APICredentials()
                guard !Task.isCancelled, let self else { return }
                self.loadTask = nil
                self.credentials = value
                self.translator?.updateCredentials(value)
                self.credentialEditor?.updateCredentials(value)
            } catch {
                guard !Task.isCancelled, let self else { return }
                self.loadTask = nil
                self.translator?.setCredentialsLoading(false)
                self.credentialEditor?.showLoadError(error.localizedDescription)
            }
        }
    }

    private func createMenus() {
        let bar = NSMenu()
        let appItem = NSMenuItem()
        let appMenu = NSMenu(title: "蛋蛋翻译")
        appMenu.addItem(withTitle: "退出蛋蛋翻译", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        bar.addItem(appItem)
        let editItem = NSMenuItem()
        let editMenu = NSMenu(title: "编辑")
        editMenu.addItem(withTitle: "撤销", action: Selector(("undo:")), keyEquivalent: "z")
        let redo = editMenu.addItem(withTitle: "重做", action: Selector(("redo:")), keyEquivalent: "z")
        redo.keyEquivalentModifierMask = [.command, .shift]
        editMenu.addItem(.separator())
        editMenu.addItem(withTitle: "剪切", action: #selector(NSText.cut(_:)), keyEquivalent: "x")
        editMenu.addItem(withTitle: "复制", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        editMenu.addItem(withTitle: "粘贴", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        editMenu.addItem(withTitle: "全选", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        editItem.submenu = editMenu
        bar.addItem(editItem)
        NSApplication.shared.mainMenu = bar
    }
}

@MainActor
private final class PanelPages: NSViewController {
    enum PageTransition { case none, forward, backward }

    private(set) var current: NSViewController?
    private weak var outgoingView: NSView?
    private var transitionGeneration: UInt64 = 0

    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: FloatingPanelLayout.panelWidth, height: 268))
        view.wantsLayer = true
    }

    func display(_ controller: NSViewController, transition: PageTransition = .none) {
        guard current !== controller else { return }
        transitionGeneration &+= 1
        let gen = transitionGeneration

        if let stale = outgoingView {
            resetViewState(stale)
            stale.removeFromSuperview()
            outgoingView = nil
        }

        let previous = current
        let previousView = previous?.view
        let shouldAnimate = transition != .none && previousView != nil && view.window?.isVisible == true

        previous?.removeFromParent()
        if !shouldAnimate {
            previousView?.removeFromSuperview()
        }

        addChild(controller)
        let child = controller.view
        child.wantsLayer = true
        resetViewState(child)
        child.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(child)
        NSLayoutConstraint.activate([
            child.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            child.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            child.topAnchor.constraint(equalTo: view.topAnchor),
            child.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])
        current = controller

        guard shouldAnimate, let oldView = previousView else { return }
        oldView.wantsLayer = true
        outgoingView = oldView
        view.layoutSubtreeIfNeeded()

        let reduceMotion = Motion.reduceMotion
        let duration = reduceMotion ? Motion.Duration.reducedFade : Motion.Duration.pageSwitch
        let shiftIn: CGFloat = reduceMotion ? 0 : (transition == .forward ? 16 : -16)
        let shiftOut: CGFloat = reduceMotion ? 0 : (transition == .forward ? -10 : 10)

        if let newLayer = child.layer {
            Motion.animateReveal(layer: newLayer, dx: shiftIn, dy: 0, duration: duration)
        }
        if !reduceMotion, let oldLayer = oldView.layer {
            Motion.animateTransform(
                on: oldLayer,
                to: CATransform3DMakeTranslation(shiftOut, 0, 0),
                duration: duration,
                timing: Motion.Curve.easeOut,
                key: "motion.page.out"
            )
        }

        NSAnimationContext.runAnimationGroup({ ctx in
            ctx.duration = duration
            ctx.timingFunction = Motion.Curve.easeOut
            oldView.animator().alphaValue = 0
        }, completionHandler: { [weak self, weak oldView] in
            MainActor.assumeIsolated {
                guard let self, self.transitionGeneration == gen, let oldView else { return }
                if self.current?.view !== oldView {
                    oldView.removeFromSuperview()
                }
                self.resetViewState(oldView)
                if self.outgoingView === oldView { self.outgoingView = nil }
            }
        })
    }

    private func resetViewState(_ target: NSView) {
        target.alphaValue = 1
        if let layer = target.layer {
            layer.removeAnimation(forKey: "motion.page.out")
            layer.removeAnimation(forKey: "motion.reveal.opacity")
            layer.removeAnimation(forKey: "motion.reveal.transform")
            CATransaction.begin()
            CATransaction.setDisableActions(true)
            layer.transform = CATransform3DIdentity
            CATransaction.commit()
        }
    }
}
