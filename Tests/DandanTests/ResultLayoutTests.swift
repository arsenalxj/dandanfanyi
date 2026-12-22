import AppKit
import Foundation
import XCTest
@testable import Dandan
import TranslationCore

final class ResultLayoutTests: XCTestCase, @unchecked Sendable {
    private let paragraph = "When the pop-up window comes out, the input text is selected by default, so that I can directly input new text to overwrite it without deleting it first."

    private struct LayoutFixture {
        let controller: TranslationViewController
        let window: NSWindow
        let session: URLSession
        let state: RoutingState
        let id: String
        let suite: String
    }

    @MainActor
    private func fixture() -> LayoutFixture {
        _ = NSApplication.shared
        let id = UUID().uuidString
        let suite = "Dandan.ResultLayoutTests.\(id)"
        let defaults = UserDefaults(suiteName: suite)!
        let prefs = AppPreferences(defaults: defaults)
        prefs.instantDict = false
        let state = RoutingState()
        RoutingProtocol.registry.add(state, id: id)
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [RoutingProtocol.self]
        config.httpAdditionalHeaders = ["X-Routing-Fixture": id]
        let session = URLSession(configuration: config)
        let controller = TranslationViewController(
            client: TranslationClient(session: session),
            preferences: prefs,
            credentials: APICredentials(alibabaAccessKeyID: "id", alibabaAccessKeySecret: "secret", qwenAPIKey: "key"),
            credentialsReady: true,
            dictionaryLookup: { _ in .notFound }
        )
        controller.maxPanelHeight = 900
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 420, height: 340),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.contentView = controller.view
        window.orderBack(nil)
        controller.view.layoutSubtreeIfNeeded()
        controller.onPreferredHeightChange = { [weak window] height in
            window?.setContentSize(NSSize(width: 420, height: ceil(height)))
        }
        return LayoutFixture(controller: controller, window: window, session: session, state: state, id: id, suite: suite)
    }

    @MainActor
    private func cleanup(_ fixture: LayoutFixture) {
        fixture.session.invalidateAndCancel()
        RoutingProtocol.registry.remove(fixture.id)
        UserDefaults(suiteName: fixture.suite)?.removePersistentDomain(forName: fixture.suite)
        fixture.window.orderOut(nil)
    }

    @MainActor
    private func translate(on fixture: LayoutFixture, ai: Bool) async {
        if ai { fixture.controller.translateWithQwen(nil) }
        else { fixture.controller.translatePrimary(nil) }
        await fixture.controller.requestTask?.value
        XCTAssertEqual(ai ? fixture.controller.qwenResultText : fixture.controller.primaryResultText,
                       ai ? fixture.state.aiTranslated : fixture.state.machineTranslated)
        fixture.controller.view.layoutSubtreeIfNeeded()
    }

    @MainActor
    private func resultPane(_ identifier: String, in controller: TranslationViewController) throws -> TranslationResultPane {
        try XCTUnwrap(controller.view.firstView(withIdentifier: identifier + "Pane") as? TranslationResultPane)
    }

    @MainActor
    func testFocusInputSelectsAllSourceTextForReplacement() {
        let fixture = fixture()
        defer { cleanup(fixture) }
        let original = "旧原文 😀"
        fixture.controller.sourceTextView.string = original
        fixture.controller.focusInput()
        XCTAssertEqual(fixture.controller.sourceTextView.selectedRange(), NSRange(location: 0, length: original.utf16.count))
        fixture.controller.sourceTextView.insertText("新文字", replacementRange: NSRange(location: NSNotFound, length: 0))
        XCTAssertEqual(fixture.controller.sourceTextView.string, "新文字")
        XCTAssertEqual(fixture.state.requests.count, 0)
    }

    @MainActor
    func testAIPaneStaysHiddenUntilInvokedAndEditingDisablesStaleCopyThenClearCollapsesAI() async throws {
        let fixture = fixture()
        defer { cleanup(fixture) }
        fixture.controller.sourceTextView.string = "弹窗出来时默认全选原文。"
        fixture.controller.sourceTextDidChange()
        fixture.state.machineTranslated = paragraph + "\n\n" + "Keep the original paragraph break."
        fixture.state.aiTranslated = paragraph

        let primaryPane = try resultPane("primaryResult", in: fixture.controller)
        let aiPane = try resultPane("qwenResult", in: fixture.controller)
        XCTAssertTrue(aiPane.isHidden)

        await translate(on: fixture, ai: false)
        XCTAssertTrue(primaryPane.canCopy)
        XCTAssertTrue(aiPane.isHidden)

        await translate(on: fixture, ai: true)
        XCTAssertFalse(aiPane.isHidden)
        XCTAssertTrue(aiPane.canCopy)

        // 编辑原文保留旧结果但禁用两栏复制，避免复制过期译文
        fixture.controller.sourceTextView.string = "修改后的原文"
        fixture.controller.sourceTextDidChange()
        XCTAssertFalse(primaryPane.canCopy)
        XCTAssertFalse(aiPane.canCopy)
        XCTAssertFalse(aiPane.isHidden)

        // 清空原文后折叠 AI 栏并缩小高度
        let expandedHeight = fixture.window.contentView!.frame.height
        fixture.controller.sourceTextView.string = ""
        fixture.controller.sourceTextDidChange()
        fixture.controller.view.layoutSubtreeIfNeeded()
        XCTAssertTrue(aiPane.isHidden)
        XCTAssertLessThan(fixture.window.contentView!.frame.height, expandedHeight)
    }

    @MainActor
    func testRetranslationUpdatesOnlyItsOwnPaneAndRestartsAtTop() async throws {
        let f = fixture()
        defer { cleanup(f) }
        f.controller.sourceTextView.string = "相同原文"
        f.controller.sourceTextDidChange()
        f.state.machineTranslated = String(repeating: paragraph + "\n", count: 10)
        f.state.aiTranslated = f.state.machineTranslated
        await translate(on: f, ai: false)
        await translate(on: f, ai: true)
        let main = try XCTUnwrap(resultPane("primaryResult", in: f.controller).textView.enclosingScrollView)
        let ai = try XCTUnwrap(resultPane("qwenResult", in: f.controller).textView.enclosingScrollView)
        for scroll in [main, ai] {
            scroll.contentView.scroll(to: NSPoint(x: 0, y: 40))
            XCTAssertGreaterThan(scroll.contentView.bounds.minY, 0)
        }
        f.state.machineTranslated = "更新后的结果\n" + f.state.machineTranslated
        await translate(on: f, ai: false)
        XCTAssertEqual(main.contentView.bounds.minY, 0)
        XCTAssertEqual(ai.contentView.bounds.minY, 40, accuracy: 1)
        XCTAssertFalse(f.controller.history.canGoBack)
    }

    @MainActor
    func testLongResultsCapAndStayWithinMaxPanelHeight() async throws {
        let fixture = fixture()
        defer { cleanup(fixture) }
        fixture.controller.maxPanelHeight = 520
        fixture.controller.sourceTextView.string = "较长译文的滚动边界。"
        fixture.controller.sourceTextDidChange()
        fixture.state.machineTranslated = String(repeating: paragraph + "\n", count: 8)
        fixture.state.aiTranslated = fixture.state.machineTranslated

        await translate(on: fixture, ai: false)
        await translate(on: fixture, ai: true)

        XCTAssertLessThanOrEqual(fixture.window.contentView!.frame.height, 522)
        let primaryPane = try resultPane("primaryResult", in: fixture.controller)
        let aiPane = try resultPane("qwenResult", in: fixture.controller)
        XCTAssertGreaterThanOrEqual(primaryPane.frame.height, 72)
        XCTAssertGreaterThanOrEqual(aiPane.frame.height, 72)
    }
}

private extension NSView {
    func firstView(withIdentifier identifier: String) -> NSView? {
        if accessibilityIdentifier() == identifier { return self }
        for sub in subviews {
            if let found = sub.firstView(withIdentifier: identifier) { return found }
        }
        return nil
    }
}
