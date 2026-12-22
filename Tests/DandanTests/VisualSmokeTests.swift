import AppKit
import XCTest
@testable import Dandan
import TranslationCore

final class VisualSmokeTests: XCTestCase, @unchecked Sendable {
    @MainActor
    func testFloatingPanelRendersVisiblyWithoutOverdrawInLightAndDarkModes() async throws {
        _ = NSApplication.shared
        let dumpDir = ProcessInfo.processInfo.environment["DANDAN_SMOKE_DIR"].map { URL(fileURLWithPath: $0, isDirectory: true) }
        if let dumpDir {
            try FileManager.default.createDirectory(at: dumpDir, withIntermediateDirectories: true)
        }

        let id = UUID().uuidString
        let suite = "Dandan.VisualSmoke.\(id)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let state = RoutingState()
        state.machineTranslated = "务实的方法可以避免阻塞主线程。"
        state.aiTranslated = "务实的方案既不阻塞主线程，也更清晰可控。"
        RoutingProtocol.registry.add(state, id: id)
        defer { RoutingProtocol.registry.remove(id) }

        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [RoutingProtocol.self]
        config.httpAdditionalHeaders = ["X-Routing-Fixture": id]
        let session = URLSession(configuration: config)
        defer { session.invalidateAndCancel() }

        let prefs = AppPreferences(defaults: defaults)
        prefs.instantDict = false
        let translator = TranslationViewController(
            client: TranslationClient(session: session),
            preferences: prefs,
            credentials: APICredentials(alibabaAccessKeyID: "id", alibabaAccessKeySecret: "sec", qwenAPIKey: "key"),
            credentialsReady: true,
            dictionaryLookup: { term in
                if term == "gave" {
                    return .definition("gave  /ɡeɪv/\nv. 给（give 的过去式）\n\n原形释义 · give  /ɡɪv/\nvt. 给；让步；举办")
                }
                return term == "temporary" ? .definition("temporary  /ˈtempərəri/\nadj. 暂时的，临时的") : .notFound
            }
        )
        let hotKeys = HotKeyManager(defaults: defaults) { _ in }
        defer { hotKeys.unregisterAll() }
        let creds = CredentialsViewController(saveCredentials: { _ in })
        creds.updateCredentials(APICredentials(alibabaAccessKeyID: "id", alibabaAccessKeySecret: "sec", qwenAPIKey: "key"))
        let settings = SettingsViewController(hotKeyManager: hotKeys, preferences: prefs, credentialsController: creds)

        let pages = SmokePages()
        pages.display(translator)
        let panelController = FloatingPanelController(contentViewController: pages, preferences: prefs)
        translator.onPreferredHeightChange = { height in
            panelController.updateHeight(height, animated: false)
        }
        translator.updateShortcut(displayName: "⌥⇧T", hasConflict: false, screenshotShortcut: "⌥⇧S")
        panelController.panel.appearance = NSAppearance(named: .aqua)
        panelController.show(placement: .centerTop, height: translator.currentPreferredHeight, keepPositionIfPinned: false)
        let contentView = try XCTUnwrap(panelController.panel.contentView)
        contentView.layoutSubtreeIfNeeded()

        // 验证主按钮和图标尺寸未塌陷
        let primaryBtn = try XCTUnwrap(find("primaryTranslate", in: translator.view))
        XCTAssertEqual(primaryBtn.frame.height, 28, accuracy: 0.5)
        let pinBtn = try XCTUnwrap(find("pinPanel", in: translator.view))
        XCTAssertEqual(pinBtn.frame.height, 26, accuracy: 0.5)

        // 浅色画布空白区域应为纯白 #FFFFFF（防止 HairlineView 越界覆盖成 #EAEAE6）
        let lightRep = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("empty-light.png"))
        let lightBg = try sampleColor(in: lightRep, view: contentView, point: NSPoint(x: 200, y: 60))
        XCTAssertGreaterThan(lightBg.redComponent, 0.98)
        XCTAssertGreaterThan(lightBg.greenComponent, 0.98)
        XCTAssertGreaterThan(lightBg.blueComponent, 0.98)

        // 触发离线查词（含原形释义）并验证主按钮背景确为深色 #111110（非空白覆盖）
        translator.sourceTextView.string = "gave"
        translator.sourceTextDidChange()
        translator.translatePrimary(nil)
        await translator.requestTask?.value
        contentView.layoutSubtreeIfNeeded()
        let dictRep = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("dict-light.png"))
        let btnPoint = primaryBtn.convert(NSPoint(x: 4, y: primaryBtn.bounds.midY), to: contentView)
        let btnSample = try sampleColor(in: dictRep, view: contentView, point: btnPoint)
        XCTAssertLessThan(btnSample.redComponent, 0.20)

        // 多行文本展示「合行」+ 权限恢复「去开启」胶囊按钮
        translator.sourceTextView.string = "Apple Vision runs\non-device OCR."
        translator.sourceTextDidChange()
        translator.showTransientNotice("需要屏幕录制", permission: .screenRecording)
        contentView.layoutSubtreeIfNeeded()
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("recovery-light.png"))

        // 模拟长错误信息展示可读多行错误条（不截断成 8 个字）
        state.failMachine = true
        translator.translatePrimary(nil)
        await translator.requestTask?.value
        contentView.layoutSubtreeIfNeeded()
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("error-banner-light.png"))
        state.failMachine = false

        // 深色模式验证画布为 #141413（不被半透明分割线洗灰）
        panelController.panel.appearance = NSAppearance(named: .darkAqua)
        contentView.layoutSubtreeIfNeeded()
        let darkRep = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("dict-dark.png"))
        let darkBg = try sampleColor(in: darkRep, view: contentView, point: NSPoint(x: 350, y: 80))
        XCTAssertLessThan(darkBg.redComponent, 0.14)
        XCTAssertLessThan(darkBg.greenComponent, 0.14)
        XCTAssertLessThan(darkBg.blueComponent, 0.14)

        translator.translatePrimary(nil)
        await translator.requestTask?.value
        translator.translateWithQwen(nil)
        await translator.requestTask?.value
        contentView.layoutSubtreeIfNeeded()
        XCTAssertEqual(translator.primaryResultText, state.machineTranslated)
        XCTAssertEqual(translator.qwenResultText, state.aiTranslated)
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("dual-dark.png"))

        // 极端多行错误不能通过内容的最小高度反向撑开 NSPanel。
        translator.maxPanelHeight = 410
        state.machineFailureDetail = String(repeating: "ab\n", count: 85) + "最后一行"
        state.failMachine = true
        translator.translatePrimary(nil)
        await translator.requestTask?.value
        contentView.layoutSubtreeIfNeeded()
        let message = try XCTUnwrap(find("detailedErrorBanner", in: contentView) as? NSTextView)
        let scroll = try XCTUnwrap(message.enclosingScrollView)
        XCTAssertTrue(message.isSelectable && !message.isEditable)
        XCTAssertTrue(message.string.hasSuffix("最后一行"))
        XCTAssertLessThanOrEqual(translator.currentPreferredHeight, 410)
        XCTAssertLessThanOrEqual(panelController.panel.frame.height, 410)
        XCTAssertGreaterThan(message.bounds.height, scroll.contentSize.height)
        XCTAssertGreaterThan(scroll.contentSize.height, 0)
        XCTAssertGreaterThan(try XCTUnwrap(find("primaryResultPane", in: contentView)).bounds.height, 60)
        XCTAssertGreaterThan(try XCTUnwrap(find("qwenResultPane", in: contentView)).bounds.height, 60)
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("long-error.png"))
        message.scrollRangeToVisible(NSRange(location: message.string.utf16.count - 1, length: 1))
        XCTAssertGreaterThan(scroll.contentView.bounds.minY, 0)
        translator.maxPanelHeight = panelController.currentMaxHeight

        // 三个设置页均正常渲染不空白
        panelController.panel.appearance = NSAppearance(named: .aqua)
        pages.display(settings)
        panelController.updateHeight(460, animated: false)
        for tab in [SettingsViewController.Tab.triggers, .general, .services] {
            settings.showTab(tab)
            contentView.layoutSubtreeIfNeeded()
            let rep = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("settings-\(tab.rawValue).png"))
            let sample = try sampleColor(in: rep, view: contentView, point: NSPoint(x: 200, y: 20))
            XCTAssertGreaterThan(sample.redComponent, 0.98)
        }
        // 触发页开启鼠标浮标展开排除应用 + 深色渲染
        prefs.floatingOrbEnabled = true
        settings.showTab(.triggers)
        contentView.layoutSubtreeIfNeeded()
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("settings-triggers-orb-on.png"))
        panelController.panel.appearance = NSAppearance(named: .darkAqua)
        contentView.layoutSubtreeIfNeeded()
        _ = try render(contentView, dumpTo: dumpDir?.appendingPathComponent("settings-triggers-dark.png"))

        panelController.close()
    }

    @MainActor
    private func sampleColor(in rep: NSBitmapImageRep, view: NSView, point: NSPoint) throws -> NSColor {
        let sx = CGFloat(rep.pixelsWide) / max(1, view.bounds.width)
        let sy = CGFloat(rep.pixelsHigh) / max(1, view.bounds.height)
        let px = min(rep.pixelsWide - 1, max(0, Int(round(point.x * sx))))
        let py = min(rep.pixelsHigh - 1, max(0, Int(round((view.bounds.height - point.y) * sy))))
        return try XCTUnwrap(rep.colorAt(x: px, y: py)?.usingColorSpace(.sRGB))
    }

    @MainActor
    private func find(_ identifier: String, in view: NSView) -> NSView? {
        if view.accessibilityIdentifier() == identifier { return view }
        for child in view.subviews { if let match = find(identifier, in: child) { return match } }
        return nil
    }

    @MainActor
    private func render(_ view: NSView, dumpTo url: URL?) throws -> NSBitmapImageRep {
        view.layoutSubtreeIfNeeded()
        let bounds = view.bounds
        let rep = try XCTUnwrap(view.bitmapImageRepForCachingDisplay(in: bounds))
        view.cacheDisplay(in: bounds, to: rep)
        if let url, let data = rep.representation(using: .png, properties: [:]) {
            try data.write(to: url)
        }
        return rep
    }
}

@MainActor
private final class SmokePages: NSViewController {
    private(set) var current: NSViewController?
    override func loadView() {
        view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 340))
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
