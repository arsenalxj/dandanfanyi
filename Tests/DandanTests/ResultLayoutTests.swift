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
    }

    @MainActor
    private func fixture() -> LayoutFixture {
        _ = NSApplication.shared
        let id = UUID().uuidString
        let state = RoutingState()
        RoutingProtocol.registry.add(state, id: id)
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [RoutingProtocol.self]
        config.httpAdditionalHeaders = ["X-Routing-Fixture": id]
        let session = URLSession(configuration: config)
        let controller = TranslationViewController(
            client: TranslationClient(session: session),
            credentials: APICredentials(alibabaAccessKeyID: "id", alibabaAccessKeySecret: "secret", qwenAPIKey: "key"),
            credentialsReady: true, dictionaryLookup: { _ in .notFound })
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 420, height: 480),
                              styleMask: [.titled], backing: .buffered, defer: false)
        window.contentView = controller.view
        window.orderBack(nil)
        controller.view.layoutSubtreeIfNeeded()
        controller.onPreferredHeightChange = { [weak window] height in
            window?.setContentSize(NSSize(width: 420, height: max(480, ceil(height))))
        }
        return LayoutFixture(controller: controller, window: window, session: session, state: state, id: id)
    }

    @MainActor
    private func cleanup(_ fixture: LayoutFixture) {
        fixture.session.invalidateAndCancel()
        RoutingProtocol.registry.remove(fixture.id)
        fixture.window.orderOut(nil)
    }

    @MainActor
    private func translate(on fixture: LayoutFixture, ai: Bool) async {
        if ai { fixture.controller.translateWithQwen(nil) }
        else { fixture.controller.translatePrimary(nil) }
        await fixture.controller.requestTask?.value
        XCTAssertEqual(ai ? fixture.controller.qwenErrorText : fixture.controller.primaryErrorText, "")
        XCTAssertEqual(ai ? fixture.controller.qwenResultText : fixture.controller.primaryResultText,
                       ai ? fixture.state.aiTranslated : fixture.state.machineTranslated)
        fixture.controller.view.layoutSubtreeIfNeeded()
    }

    /// 结果区外壳（含来源标签与滚动视图）及其所在 stack。
    @MainActor
    private func resultPane(_ identifier: String, in controller: TranslationViewController) throws -> NSView {
        let textView = try XCTUnwrap(controller.view.firstView(withIdentifier: identifier) as? NSTextView)
        let scroll = try XCTUnwrap(textView.enclosingScrollView)
        return try XCTUnwrap(scroll.superview)
    }

    @MainActor
    private func scrollView(of pane: NSView) throws -> NSScrollView {
        try XCTUnwrap(pane.subviews.compactMap { $0 as? NSScrollView }.first)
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
    func testAIPaneStaysHiddenUntilInvokedAndBothPanesFitContentFromTop() async throws {
        let fixture = fixture()
        defer { cleanup(fixture) }
        fixture.controller.sourceTextView.string = "弹窗出来时默认全选原文。"
        fixture.controller.sourceTextDidChange()
        fixture.state.machineTranslated = paragraph + "\n\n" + "Keep the original paragraph break."
        fixture.state.aiTranslated = paragraph

        let aiPane = try resultPane("qwenResult", in: fixture.controller)
        let machinePane = try resultPane("primaryResult", in: fixture.controller)
        let results = try XCTUnwrap(machinePane.superview as? NSStackView)
        XCTAssertTrue(aiPane.isHidden)
        XCTAssertTrue(results.arrangedSubviews.filter { $0 is NSBox }.allSatisfy(\.isHidden))

        await translate(on: fixture, ai: false)
        XCTAssertFalse(machinePane.isHidden)
        XCTAssertTrue(aiPane.isHidden)
        let machineScroll = try scrollView(of: machinePane)
        let machineDocument = try XCTUnwrap(machineScroll.documentView)
        // 结果自顶部开始，且高度贴合内容、无需滚动。
        XCTAssertEqual(machineScroll.contentView.bounds.origin.y, 0, accuracy: 0.01)
        XCTAssertEqual(machineDocument.frame.maxY, machineScroll.contentView.bounds.height, accuracy: 0.5)
        XCTAssertLessThanOrEqual(machineDocument.frame.height, machineScroll.frame.height + 0.5)

        await translate(on: fixture, ai: true)
        XCTAssertFalse(aiPane.isHidden)
        XCTAssertTrue(results.arrangedSubviews.filter { $0 is NSBox }.allSatisfy { !$0.isHidden })
        let aiScroll = try scrollView(of: aiPane)
        let aiDocument = try XCTUnwrap(aiScroll.documentView)
        XCTAssertEqual(aiScroll.contentView.bounds.origin.y, 0, accuracy: 0.01)
        XCTAssertEqual(aiDocument.frame.maxY, aiScroll.contentView.bounds.height, accuracy: 0.5)
        XCTAssertEqual(aiScroll.frame.height, aiDocument.frame.height, accuracy: 0.5)
        // 高度互相独立：两段译文的机翻面板高于单段的 AI 面板。
        XCTAssertGreaterThan(machineScroll.frame.height, aiScroll.frame.height)
    }

    @MainActor
    func testLongResultsCapThenEditingHidesAIPaneAgain() async throws {
        let fixture = fixture()
        defer { cleanup(fixture) }
        fixture.controller.sourceTextView.string = "较长译文的滚动边界。"
        fixture.controller.sourceTextDidChange()
        fixture.state.machineTranslated = String(repeating: paragraph + "\n", count: 8)
        fixture.state.aiTranslated = fixture.state.machineTranslated
        await translate(on: fixture, ai: false)
        await translate(on: fixture, ai: true)
        XCTAssertGreaterThan(fixture.window.contentView!.frame.height, 480)

        let aiPane = try resultPane("qwenResult", in: fixture.controller)
        for pane in [try resultPane("primaryResult", in: fixture.controller), aiPane] {
            let scroll = try scrollView(of: pane)
            let document = try XCTUnwrap(scroll.documentView)
            XCTAssertEqual(scroll.frame.height, 240, accuracy: 0.5)
            XCTAssertGreaterThan(document.frame.height, scroll.frame.height)
            XCTAssertEqual(scroll.contentView.bounds.origin.y, 0, accuracy: 0.01)
            scroll.contentView.scroll(to: NSPoint(x: 0, y: document.frame.height - scroll.contentSize.height))
            XCTAssertGreaterThan(scroll.contentView.bounds.origin.y, 0)
        }
        await translate(on: fixture, ai: false)
        await translate(on: fixture, ai: true)
        for pane in [try resultPane("primaryResult", in: fixture.controller), aiPane] {
            XCTAssertEqual(try scrollView(of: pane).contentView.bounds.origin.y, 0, accuracy: 0.01)
        }

        fixture.controller.sourceTextView.string = "新原文"
        fixture.controller.sourceTextDidChange()
        fixture.controller.view.layoutSubtreeIfNeeded()
        XCTAssertEqual(fixture.controller.primaryResultText, "")
        XCTAssertEqual(fixture.controller.qwenResultText, "")
        XCTAssertEqual(fixture.window.contentView!.frame.height, 480, accuracy: 0.5)
        XCTAssertTrue(aiPane.isHidden)
        XCTAssertLessThan(try scrollView(of: resultPane("primaryResult", in: fixture.controller)).frame.height, 240)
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
