import AppKit
import Foundation
import XCTest
@testable import Dandan

final class V2FeatureTests: XCTestCase, @unchecked Sendable {
    // MARK: - TextNormalizer

    func testMergeLinesHandlesHyphenationEnglishChineseAndParagraphs() {
        let pdf = """
            Apple Vision runs text recognition
            entirely on-device using the Neural En-
            gine, delivering fast bilingual OCR.

            第二段第一行
            第二段第二行
            """
        let merged = TextNormalizer.mergeLines(pdf)
        XCTAssertEqual(
            merged,
            "Apple Vision runs text recognition entirely on-device using the Neural Engine, delivering fast bilingual OCR.\n\n第二段第一行第二段第二行"
        )
    }

    func testMergeFragmentsSortsTopToBottomLeftToRightAndPreservesParagraphGaps() {
        let fragments = [
            TextNormalizer.Fragment(text: "second", boundingBox: CGRect(x: 0.4, y: 0.8, width: 0.2, height: 0.05)),
            TextNormalizer.Fragment(text: "first", boundingBox: CGRect(x: 0.1, y: 0.8, width: 0.2, height: 0.05)),
            TextNormalizer.Fragment(text: "continuation", boundingBox: CGRect(x: 0.1, y: 0.72, width: 0.3, height: 0.05)),
            TextNormalizer.Fragment(text: "new paragraph", boundingBox: CGRect(x: 0.1, y: 0.55, width: 0.3, height: 0.05))
        ]
        XCTAssertEqual(TextNormalizer.mergeFragments(fragments), "first second continuation\n\nnew paragraph")
    }

    // MARK: - SessionHistory

    func testSessionHistoryCapDraftRestoreAndInPlaceUpdate() {
        var history = SessionHistory()
        for i in 1...12 {
            var s = TranslationSession("word \(i)")
            s.publish("译文 \(i)", from: .machine)
            history.record(s)
        }

        // 开始输入未提交草稿，上限 10 条（word 3 ... word 12）
        history.beginEditing()
        var current = TranslationSession("unsaved draft")
        current.selection = NSRange(location: 4, length: 3)
        var backCount = 0
        var lastVisited = current
        while let prev = history.move(forward: false, from: lastVisited) {
            backCount += 1
            lastVisited = prev
        }
        XCTAssertEqual(backCount, 10)
        XCTAssertEqual(lastVisited.source, "word 3")

        // 一路向前可恢复草稿且保留光标，草稿不占历史名额
        var forwardTarget = lastVisited
        while let next = history.move(forward: true, from: forwardTarget) {
            forwardTarget = next
        }
        XCTAssertEqual(forwardTarget.source, "unsaved draft")
        XCTAssertEqual(forwardTarget.selection, NSRange(location: 4, length: 3))
        XCTAssertFalse(history.canGoForward)

        // 同一任务追加 AI 只更新当前条，不新增历史
        var latest = history.move(forward: false, from: forwardTarget)!
        XCTAssertEqual(latest.source, "word 12")
        latest.publish("AI 12", from: .ai)
        history.record(latest)
        let prev = history.move(forward: false, from: latest)!
        XCTAssertEqual(prev.source, "word 11")
    }

    // MARK: - FloatingPanelLayout

    @MainActor
    func testReplacementScreenshotRestoresOnlyAnOriginallyVisiblePanel() throws {
        _ = NSApplication.shared
        let suite = "Dandan.Suspension.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let prefs = AppPreferences(defaults: defaults)
        let editor = TranslationViewController(preferences: prefs)
        let controller = FloatingPanelController(contentViewController: editor, preferences: prefs)
        defer { controller.close() }
        controller.suspendForScreenshot()
        controller.resumeAfterCancellation()
        XCTAssertFalse(controller.isVisible)
        controller.show(placement: .centerTop, height: 280, keepPositionIfPinned: false)
        editor.sourceTextView.string = "未提交草稿"
        editor.sourceTextDidChange()
        let initial = controller.panel.frame
        controller.suspendForScreenshot()
        controller.suspendForScreenshot()
        XCTAssertFalse(controller.isVisible)
        controller.resumeAfterCancellation()
        XCTAssertTrue(controller.isVisible)
        XCTAssertEqual(controller.panel.frame, initial)
        XCTAssertEqual(editor.session.source, "未提交草稿")
        controller.isPinned = true
        controller.suspendForScreenshot()
        XCTAssertTrue(controller.isVisible)
        controller.close()
        controller.resumeAfterCancellation()
        XCTAssertFalse(controller.isVisible)
    }

    @MainActor
    func testScreenChangeAndResizeDuringDragUseDropLocation() throws {
        _ = NSApplication.shared
        let prefs = AppPreferences(defaults: try XCTUnwrap(UserDefaults(suiteName: "Dandan.Drag.\(UUID())")))
        let content = NSViewController()
        content.view = NSView(frame: NSRect(x: 0, y: 0, width: 420, height: 300))
        let owner = FloatingPanelController(contentViewController: content, preferences: prefs)
        defer { owner.close() }
        owner.show(placement: .centerTop, height: 300, keepPositionIfPinned: false)
        let panel = owner.panel
        let initial = panel.frame
        func send(_ type: NSEvent.EventType, x: CGFloat) throws {
            panel.sendEvent(try XCTUnwrap(NSEvent.mouseEvent(with: type, location: NSPoint(x: x, y: 280),
                modifierFlags: [], timestamp: 0, windowNumber: panel.windowNumber, context: nil,
                eventNumber: 0, clickCount: 1, pressure: 1)))
        }
        owner.onMaxHeightChange = { [weak owner] _ in owner?.updateHeight(350, animated: false) }
        try send(.leftMouseDown, x: 170)
        try send(.leftMouseDragged, x: 220)
        owner.windowDidChangeScreen(Notification(name: NSWindow.didChangeScreenNotification, object: panel))
        owner.updateHeight(330, animated: false)
        XCTAssertEqual(panel.frame.minX, initial.minX + 50, accuracy: 1)
        XCTAssertEqual(panel.frame.height, initial.height, accuracy: 1)
        try send(.leftMouseUp, x: 170)
        XCTAssertEqual(panel.frame.minX, initial.minX + 50, accuracy: 1)
        XCTAssertEqual(panel.frame.maxY, initial.maxY, accuracy: 1)
        XCTAssertEqual(panel.frame.height, 350, accuracy: 1)
        XCTAssertTrue(owner.isPinned)
    }

    func testFloatingPanelLayoutKeepsTopEdgeUntilBottomAndFlipsNearRightEdge() {
        let visible = NSRect(x: 0, y: 0, width: 1440, height: 900)
        let anchor = PanelAnchor(x: 500, topY: 700)

        let compact = FloatingPanelLayout.frame(for: anchor, desiredHeight: 340, visibleFrame: visible)
        let taller = FloatingPanelLayout.frame(for: anchor, desiredHeight: 520, visibleFrame: visible)
        XCTAssertEqual(compact.maxY, 700)
        XCTAssertEqual(taller.maxY, 700) // 优先固定顶边向下展开
        XCTAssertLessThan(taller.minY, compact.minY)

        // 靠右边缘光标弹出时自动向左翻转，不遮挡选区
        let nearRight = FloatingPanelLayout.preferredAnchor(
            for: .nearPoint(NSPoint(x: 1380, y: 600)),
            size: NSSize(width: 420, height: 340),
            visibleFrame: visible
        )
        XCTAssertLessThan(nearRight.x, 1380 - 420)

        // 触底时上移保证整窗可见
        let nearBottom = PanelAnchor(x: 500, topY: 180)
        let clamped = FloatingPanelLayout.frame(for: nearBottom, desiredHeight: 400, visibleFrame: visible)
        XCTAssertGreaterThanOrEqual(clamped.minY, visible.minY + FloatingPanelLayout.screenMargin)
        XCTAssertLessThanOrEqual(clamped.height, FloatingPanelLayout.maxHeight(in: visible))
    }

    func testSecondaryScreenWithNegativeOriginAndShortViewport() {
        let visible = NSRect(x: -1024, y: -320, width: 1024, height: 520)
        let frame = FloatingPanelLayout.frame(for: PanelAnchor(x: -20, topY: -299), desiredHeight: 900, visibleFrame: visible)
        XCTAssertTrue(visible.contains(frame))
        XCTAssertLessThanOrEqual(frame.height, visible.height * 0.78)
        let allocation = FloatingPanelLayout.allocateResultHeights(availableForResults: 120, primaryDesired: 280, aiDesired: 280, aiVisible: true)
        XCTAssertEqual(allocation.primary + allocation.ai + 1, 120)
    }

    func testAllocateResultHeightsBalancesTwoLongPanesWithinBudget() {
        let bothLong = FloatingPanelLayout.allocateResultHeights(
            availableForResults: 300,
            primaryDesired: 280,
            aiDesired: 280,
            aiVisible: true
        )
        XCTAssertLessThanOrEqual(bothLong.primary + bothLong.ai + 1, 300)
        XCTAssertGreaterThanOrEqual(bothLong.primary, 140)
        XCTAssertGreaterThanOrEqual(bothLong.ai, 140)
    }

    // MARK: - 取词只使用 AX，不读取或覆盖通用剪贴板

    @MainActor
    func testSelectionUsesDirectTextThenCompleteRangesOrRequestsManualPaste() {
        let ranges = [NSRange(location: 3, length: 2), NSRange(location: 7, length: 3)]
        let direct = SelectionCaptureService.selectedText("direct", ranges: nil) { _ in
            XCTFail("已有选中文字不应再读取范围")
            return nil
        }
        XCTAssertEqual(direct, .text("direct"))
        let multi = SelectionCaptureService.selectedText("", ranges: ranges) { $0 == ranges[0] ? "中文" : "abc" }
        XCTAssertEqual(multi, .text("中文\nabc"))
        let missing = SelectionCaptureService.selectedText(nil, ranges: ranges) { $0 == ranges[0] ? "中文" : nil }
        XCTAssertEqual(missing, .manualPasteRequired)
        XCTAssertEqual(SelectionCaptureService.selectedText(nil, ranges: nil) { _ in nil }, .manualPasteRequired)
        XCTAssertEqual(SelectionCaptureService.selectedText(nil, ranges: [.init(location: 1, length: 0)]) { _ in "旧文本" }, .empty)

        // WebKit / Typora 等内联代码场景下 AXSelectedText / CFRange 可能左偏一位，TextMarkerRange 必须优先采用
        let webMarker = SelectionCaptureService.selectedText(
            "`usag",
            ranges: [.init(location: 0, length: 5)],
            markerText: "usage",
            hasMarkerRange: true
        ) { _ in "`usag" }
        XCTAssertEqual(webMarker, .text("usage"))

        // 存在有效 TextMarkerRange 且返回空串代表折叠光标，应判定为 empty 而非回退读脏数据
        let collapsedMarker = SelectionCaptureService.selectedText(
            "stale",
            ranges: nil,
            markerText: "",
            hasMarkerRange: true
        ) { _ in "stale" }
        XCTAssertEqual(collapsedMarker, .empty)
    }

    @MainActor
    func testStaleOrbRejectsChangedApplicationFocusRangeOrContents() {
        let element = AXUIElementCreateApplication(getpid())
        typealias Context = SelectionCaptureService.SourceContext
        func snapshot(_ pid: pid_t = 99, focus: AXUIElement? = nil, offset: Int = 0,
                      marker: CFTypeRef? = nil,
                      selection: SelectionCaptureResult = .text("same")) -> Context {
            Context(pid: pid, focusedElement: focus ?? element, element: element, selectionOwner: element,
                    window: nil, ranges: [.init(location: offset, length: 4)], markerRange: marker, selection: selection)
        }
        let previous = snapshot(marker: "marker-a" as CFString)
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(previous, current: snapshot(marker: "marker-a" as CFString)), .text("same"))
        for current in [snapshot(100, marker: "marker-a" as CFString),
                        snapshot(focus: AXUIElementCreateSystemWide(), marker: "marker-a" as CFString),
                        snapshot(offset: 5, marker: "marker-a" as CFString),
                        snapshot(marker: "marker-b" as CFString),
                        snapshot(marker: "marker-a" as CFString, selection: .text("edit")),
                        snapshot(marker: "marker-a" as CFString, selection: .empty)] {
            XCTAssertEqual(SelectionCaptureService.verifiedSelection(previous, current: current), .empty)
        }
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(previous, current: nil), .manualPasteRequired)
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(previous, current: snapshot(marker: "marker-a" as CFString, selection: .protectedField)), .protectedField)
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(nil, current: snapshot(100)), .manualPasteRequired)
        for initial in [SelectionCaptureResult.empty, .manualPasteRequired] {
            XCTAssertEqual(SelectionCaptureService.verifiedSelection(snapshot(selection: initial), current: snapshot()), initial)
        }
    }

    @MainActor
    func testFloatingIconDismissesOnScrollOrTypingAndReleasesMonitor() throws {
        _ = NSApplication.shared
        let suite = "Dandan.Orb.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }
        let prefs = AppPreferences(defaults: defaults)
        let orb = SelectionFloatingIconController(preferences: prefs)
        defer { orb.stopMonitoring() }
        let element = AXUIElementCreateApplication(getpid())
        let context = SelectionCaptureService.SourceContext(pid: getpid(), focusedElement: element, element: element,
            selectionOwner: element, window: nil, ranges: nil, markerRange: nil, selection: .text("fixture"))
        let wheel = try XCTUnwrap(CGEvent(scrollWheelEvent2Source: nil, units: .pixel, wheelCount: 1, wheel1: 1, wheel2: 0, wheel3: 0))
        let scroll = try XCTUnwrap(NSEvent(cgEvent: wheel))
        let key = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0,
                                                  windowNumber: 0, context: nil, characters: "a", charactersIgnoringModifiers: "a",
                                                  isARepeat: false, keyCode: 0))
        var triggered = false
        orb.onTrigger = { _, _ in triggered = true }
        for event in [scroll, key] {
            orb.show(near: .zero, context: context)
            XCTAssertTrue(orb.isVisible)
            orb.handleEvent(event)
            XCTAssertFalse(orb.isVisible)
            XCTAssertFalse(orb.isMonitoring)
        }
        orb.show(near: .zero, context: context)
        prefs.floatingOrbEnabled = false
        orb.refreshMonitoring()
        XCTAssertFalse(orb.isVisible)
        XCTAssertFalse(orb.isMonitoring)
        XCTAssertFalse(triggered)
    }

    @MainActor
    func testCancelledInspectionCannotDismissReplacement() async {
        _ = NSApplication.shared
        let orb = SelectionFloatingIconController(preferences: AppPreferences())
        defer { orb.stopMonitoring() }
        let element = AXUIElementCreateApplication(getpid())
        let context = SelectionCaptureService.SourceContext(pid: getpid(), focusedElement: element, element: element,
            selectionOwner: element, window: nil, ranges: nil, markerRange: nil, selection: .text("second"))
        let (started, ready) = AsyncStream<Void>.makeStream()
        var release: CheckedContinuation<Void, Never>?
        let first = orb.inspect(near: .zero) {
            await withCheckedContinuation { continuation in
                release = continuation
                ready.finish()
            }
            return nil
        }
        for await _ in started {}
        let second = orb.inspect(near: .zero) { context }
        await second.value
        XCTAssertTrue(orb.isVisible)
        release?.resume()
        await first.value
        XCTAssertTrue(orb.isVisible)
        XCTAssertFalse(second.isCancelled)
    }

    @MainActor
    func testNativeControlDoesNotBorrowMouseOrParentSelection() throws {
        let tree = SelectionTree()
        tree.role = "AXTextField"
        tree.direct = "input"
        tree.markerText = ""
        XCTAssertEqual(tree.sample().selection, .text("input"))
        tree.markerText = "unrelated page selection"
        XCTAssertEqual(tree.sample().selection, .text("input"))
        tree.direct = ""
        XCTAssertEqual(tree.sample().selection, .empty)
        XCTAssertEqual(tree.hitCount, 0)
        XCTAssertEqual(tree.activationCount, 0)
        XCTAssertEqual(tree.markerReads, 0)
        XCTAssertFalse(SelectionCaptureService.isWebHost(bundleID: "com.apple.TextEdit", bundleURL: nil))
        XCTAssertTrue(SelectionCaptureService.isWebHost(bundleID: "com.google.Chrome", bundleURL: nil))
        XCTAssertEqual(SelectionCaptureService.webHostKind(bundleID: "com.microsoft.edgemac", bundleURL: nil), .chromium)
        XCTAssertEqual(SelectionCaptureService.webHostKind(bundleID: "com.google.Chrome", bundleURL: nil), .chromium)
    }

    @MainActor
    func testActivationCannotAdoptTextAppearingAfterTrigger() {
        let tree = SelectionTree()
        tree.focus = tree.window
        let original = tree.sample()
        XCTAssertEqual(tree.activationCount, 1)
        tree.markerText = "new tab"
        tree.focus = tree.other
        let replacement = tree.sample()
        XCTAssertEqual(replacement.selection, .text("new tab"))
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(original, current: replacement), .manualPasteRequired)
        var reads = 0
        func unexpectedResample() -> SelectionCaptureService.SourceContext? { reads += 1; return replacement }
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(nil, current: unexpectedResample()), .manualPasteRequired)
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(original, current: unexpectedResample()), .manualPasteRequired)
        XCTAssertEqual(reads, 0)
    }

    @MainActor
    func testWebMarkerDoesNotReplaceFocusOrOwnerIdentity() {
        let tree = SelectionTree()
        tree.direct = "`usag"
        tree.markerText = "usage"
        let original = tree.sample()
        XCTAssertEqual(original.selection, .text("usage"))
        XCTAssertTrue(CFEqual(original.selectionOwner, tree.web))
        tree.focus = tree.other
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(original, current: tree.sample()), .empty)
        tree.focus = tree.first
        tree.web = AXUIElementCreateApplication(7004)
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(original, current: tree.sample()), .empty)
        tree.markerText = ""
        XCTAssertEqual(tree.sample().selection, .empty)
    }

    @MainActor
    func testHitRequiresSameFocusedContainerAndWebContent() {
        let tree = SelectionTree()
        tree.focus = tree.window
        tree.markerText = "selection"
        let original = tree.sample()
        XCTAssertEqual(original.selection, .text("selection"))
        tree.hit = tree.other
        XCTAssertEqual(SelectionCaptureService.verifiedSelection(original, current: tree.sample()), .empty)
        tree.hitWindow = AXUIElementCreateApplication(7009)
        XCTAssertNotEqual(tree.sample().selection, .text("selection"))
        tree.hitWindow = tree.window
        tree.webRole = "AXGroup"
        XCTAssertNotEqual(tree.sample().selection, .text("selection"))
    }

    @MainActor
    func testSecureAncestorStopsReadsBeforeMarkerOrDirectFallback() {
        let tree = SelectionTree()
        tree.direct = "fixture"
        tree.markerText = "marker"
        tree.secure = true
        for focus in [tree.first, tree.window] {
            tree.focus = focus
            XCTAssertEqual(tree.sample().selection, .protectedField)
        }
        XCTAssertEqual(tree.markerReads, 0)
        XCTAssertEqual(tree.childTextReads, 0)
    }

    // MARK: - ScreenshotFiles cleanup

    func testScreenshotFilesCleansOnlyDeadProcessCaptures() throws {
        let base = FileManager.default.temporaryDirectory.appendingPathComponent("dandan-test-\(UUID().uuidString)")
        defer { try? FileManager.default.removeItem(at: base) }
        try FileManager.default.createDirectory(at: base, withIntermediateDirectories: true)

        let files = ScreenshotFiles(temporaryDirectory: base)
        let liveCapture = try XCTUnwrap(files.newImageURL())
        try Data("live".utf8).write(to: liveCapture)

        let deadCapture = files.directory.appendingPathComponent("999999.\(UUID().uuidString).png")
        try Data("dead".utf8).write(to: deadCapture)

        let unrelated = files.directory.appendingPathComponent("notes.txt")
        try Data("keep".utf8).write(to: unrelated)

        files.cleanUpAbandonedCaptures()
        XCTAssertTrue(FileManager.default.fileExists(atPath: liveCapture.path))
        XCTAssertFalse(FileManager.default.fileExists(atPath: deadCapture.path))
        XCTAssertTrue(FileManager.default.fileExists(atPath: unrelated.path))
    }

    // MARK: - Topbar drag hitTest does not swallow nested button clicks

    @MainActor
    func testTopbarDragDoesNotSwallowSettingsBackButtonClick() throws {
        _ = NSApplication.shared
        let suite = "Dandan.TopbarDrag.\(UUID().uuidString)"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: suite))
        defer { defaults.removePersistentDomain(forName: suite) }

        let manager = HotKeyManager(defaults: defaults) { _ in }
        defer { manager.unregisterAll() }
        let settings = SettingsViewController(
            hotKeyManager: manager,
            preferences: AppPreferences(defaults: defaults),
            credentialsController: CredentialsViewController(saveCredentials: { _ in })
        )
        let panel = FloatingPanel(contentRect: NSRect(x: 0, y: 0, width: 420, height: 440))
        panel.contentViewController = settings
        panel.contentView?.layoutSubtreeIfNeeded()

        func find(_ id: String, in view: NSView) -> NSView? {
            if view.accessibilityIdentifier() == id { return view }
            for child in view.subviews { if let m = find(id, in: child) { return m } }
            return nil
        }
        let backBtn = try XCTUnwrap(find("backToTranslate", in: settings.view))
        let backPoint = backBtn.convert(NSPoint(x: backBtn.bounds.midX, y: backBtn.bounds.midY), to: nil)
        let backClick = try XCTUnwrap(NSEvent.mouseEvent(
            with: .leftMouseDown, location: backPoint, modifierFlags: [],
            timestamp: 0, windowNumber: panel.windowNumber, context: nil,
            eventNumber: 0, clickCount: 1, pressure: 1
        ))
        XCTAssertFalse(panel.shouldBeginTopbarDrag(for: backClick))

        let blankPoint = NSPoint(x: 210, y: (panel.contentView?.bounds.height ?? panel.frame.height) - 19)
        let blankClick = try XCTUnwrap(NSEvent.mouseEvent(
            with: .leftMouseDown, location: blankPoint, modifierFlags: [],
            timestamp: 0, windowNumber: panel.windowNumber, context: nil,
            eventNumber: 0, clickCount: 1, pressure: 1
        ))
        let hit = panel.contentView?.hitTest(panel.contentView!.convert(blankPoint, from: nil))
        XCTAssertTrue(
            panel.shouldBeginTopbarDrag(for: blankClick),
            "frame=\(panel.frame) contentBounds=\(String(describing: panel.contentView?.bounds)) hit=\(String(describing: hit)) super=\(String(describing: hit?.superview))"
        )
    }
}

/// 只用 AX 元素作身份标识，不向任何进程发送辅助功能请求。
@MainActor
private final class SelectionTree {
    let first = AXUIElementCreateApplication(7001)
    let other = AXUIElementCreateApplication(7002)
    var web = AXUIElementCreateApplication(7003)
    let window = AXUIElementCreateApplication(7005)
    lazy var focus = first
    lazy var hit = first
    lazy var hitWindow = window
    var role = "AXStaticText"
    var webRole = "AXWebArea"
    var secure = false
    var direct: String?
    var markerText: String?
    var markerReads = 0
    var childTextReads = 0
    var hitCount = 0
    var activationCount = 0

    func sample() -> SelectionCaptureService.SourceContext {
        let reader = SelectionCaptureService.Reader(attribute: attribute, parameterized: { [self] _, _, _ in
            markerReads += 1
            return markerText as NSString?
        })
        return reader.snapshot(pid: 99, focus: focus, hit: { [self] in
            hitCount += 1
            return hit
        }, activateWebAX: { [self] in activationCount += 1 })
    }

    private func attribute(_ name: String, _ element: AXUIElement) -> CFTypeRef? {
        let isWindow = CFEqual(element, window) || CFEqual(element, hitWindow)
        let isWeb = CFEqual(element, web)
        switch name {
        case kAXRoleAttribute: return (isWindow ? "AXWindow" : isWeb ? webRole : role) as NSString
        case kAXParentAttribute: return isWindow ? nil : isWeb ? hitWindow : web
        case kAXWindowAttribute: return isWindow ? window : hitWindow
        case kAXSubroleAttribute where isWeb && secure: return kAXSecureTextFieldSubrole as NSString
        case "AXSelectedTextMarkerRange" where isWeb && markerText != nil: return "range" as NSString
        case kAXSelectedTextAttribute where !isWindow:
            childTextReads += 1
            return direct as NSString?
        default: return nil
        }
    }
}

