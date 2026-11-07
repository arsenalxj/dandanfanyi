import AppKit
import TranslationCore

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate, NSPopoverDelegate {
    private var statusItem: NSStatusItem?
    private var hotKey: GlobalHotKey?
    private var popover: NSPopover?
    private var pages: PopoverPages?
    private var translator: TranslationViewController?
    private var settings: SettingsViewController?
    private var credentialEditor: CredentialsViewController?
    private var credentialStore: CredentialStore?
    private let client: TranslationClient?
    private var credentials: APICredentials?
    private var loadTask: Task<Void, Never>?
    /// 翻译页当前目标高度；设置页固定使用基准高度，避免继承翻译结果撑高的尺寸。
    private var translationHeight: CGFloat = 480

    init(credentialStore: CredentialStore? = nil, client: TranslationClient? = nil) {
        self.credentialStore = credentialStore
        self.client = client
        super.init()
    }

    func applicationDidFinishLaunching(_ notification: Notification) {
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
            button.action = #selector(togglePopover)
        }
        statusItem = item
        let key = GlobalHotKey { [weak self] in
            guard let self else { return }
            if self.settings?.handleRegisteredShortcut() != true { self.showPopover() }
        }
        _ = key.register()
        hotKey = key
        refreshShortcutStatus()
    }

    func applicationWillTerminate(_ notification: Notification) {
        translator?.cancelTranslation()
        settings?.stopInteractions()
        credentialEditor?.cancelSave()
        loadTask?.cancel()
        hotKey?.unregister()
        if let statusItem { NSStatusBar.system.removeStatusItem(statusItem) }
    }

    @objc private func togglePopover(_ sender: Any?) {
        if popover?.isShown == true { closePopover() }
        else { showPopover() }
    }

    private func showPopover() {
        guard let button = statusItem?.button, button.window != nil else { return }
        if popover == nil { createPopover() }
        guard let popover else { return }
        refreshShortcutStatus()
        NSApplication.shared.activate(ignoringOtherApps: true)
        popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
        if pages?.current === settings { settings?.focusFirstField() }
        else { translator?.focusInput() }
        if credentials == nil, loadTask == nil { loadCredentials() }
    }

    private func closePopover() { popover?.performClose(nil) }

    func popoverDidClose(_ notification: Notification) { settings?.stopInteractions() }

    private func refreshShortcutStatus() {
        guard let hotKey else { return }
        statusItem?.button?.toolTip = "蛋蛋翻译 · \(hotKey.shortcut.displayName) · \(hotKey.statusDescription)"
        translator?.updateShortcut(hotKey.shortcut.displayName, warning: hotKey.isRegistered ? nil : hotKey.statusDescription)
    }

    private func createPopover() {
        let translator = TranslationViewController(client: client ?? TranslationClient())
        translator.onSettings = { [weak self] in self?.showSettings() }
        translator.onShortcutSettings = { [weak self] in
            self?.showSettings()
            self?.settings?.showShortcut()
        }
        translator.onQuit = { NSApplication.shared.terminate(nil) }
        translator.onClose = { [weak self] in self?.closePopover() }
        // 弹窗高度下限保持 480，译文超出时按需长高，避免输入清空结果时窗口抖动。
        translator.onPreferredHeightChange = { [weak self] height in
            guard let self else { return }
            translationHeight = max(480, ceil(height))
            applyPopoverSize(translationHeight)
        }
        self.translator = translator
        let store = credentialStore ?? CredentialStore()
        credentialStore = store
        let editor = CredentialsViewController(store: store)
        credentialEditor = editor
        guard let hotKey else { return }
        let settings = SettingsViewController(hotKey: hotKey, credentialsController: editor)
        settings.onBack = { [weak self] in self?.showTranslation() }
        settings.onShortcutChanged = { [weak self] in self?.refreshShortcutStatus() }
        editor.onRetryLoad = { [weak self] in self?.loadCredentials() }
        editor.onSaved = { [weak self] value in
            guard let self else { return }
            self.credentials = value
            self.translator?.updateCredentials(value)
        }
        self.settings = settings
        let pages = PopoverPages()
        pages.display(translator)
        self.pages = pages
        let popover = NSPopover()
        popover.behavior = .transient
        popover.delegate = self
        popover.animates = false
        popover.contentSize = NSSize(width: 420, height: 480)
        popover.contentViewController = pages
        self.popover = popover
        refreshShortcutStatus()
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
                self.showSettings()
                self.settings?.showServices()
            }
        }
    }

    private func showSettings() {
        guard let settings else { return }
        if let credentials { credentialEditor?.updateCredentials(credentials) }
        pages?.display(settings)
        applyPopoverSize(480)
        settings.focusFirstField()
    }

    private func showTranslation() {
        settings?.stopInteractions()
        guard let translator else { return }
        pages?.display(translator)
        applyPopoverSize(translationHeight)
        translator.focusInput()
    }

    private func applyPopoverSize(_ height: CGFloat) {
        let size = NSSize(width: 420, height: height)
        if popover?.contentSize != size { popover?.contentSize = size }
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
private final class PopoverPages: NSViewController {
    private(set) var current: NSViewController?

    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 480))
    }

    func display(_ controller: NSViewController) {
        guard current !== controller else { return }
        current?.view.removeFromSuperview()
        current?.removeFromParent()
        addChild(controller)
        let child = controller.view
        child.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(child)
        NSLayoutConstraint.activate([
            child.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            child.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            child.topAnchor.constraint(equalTo: view.topAnchor),
            child.bottomAnchor.constraint(equalTo: view.bottomAnchor)
        ])
        current = controller
    }
}
