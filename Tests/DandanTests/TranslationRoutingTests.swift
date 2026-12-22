import AppKit
import Foundation
import XCTest
@testable import Dandan
import TranslationCore

final class TranslationRoutingTests: XCTestCase, @unchecked Sendable {
    @MainActor
    private func fixture(
        credentials: APICredentials = APICredentials(alibabaAccessKeyID: "test-id", alibabaAccessKeySecret: "test-secret", qwenAPIKey: "test-key"),
        instantDict: Bool = false,
        instantDelayMs: UInt64 = 0,
        pasteboard: NSPasteboard = .general,
        dictionaryLookup: @escaping @Sendable (String) async -> DictionaryLookupResult = { _ in .notFound }
    ) -> (TranslationViewController, URLSession, RoutingState, String, String) {
        _ = NSApplication.shared
        let id = UUID().uuidString
        let suite = "Dandan.RoutingTests.\(id)"
        let defaults = UserDefaults(suiteName: suite)!
        let prefs = AppPreferences(defaults: defaults)
        prefs.instantDict = instantDict
        let state = RoutingState()
        RoutingProtocol.registry.add(state, id: id)
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [RoutingProtocol.self]
        config.httpAdditionalHeaders = ["X-Routing-Fixture": id]
        let session = URLSession(configuration: config)
        let controller = TranslationViewController(
            client: TranslationClient(session: session),
            preferences: prefs,
            credentials: credentials,
            credentialsReady: true,
            instantDelayMs: instantDelayMs,
            pasteboard: pasteboard,
            dictionaryLookup: dictionaryLookup
        )
        _ = controller.view
        return (controller, session, state, id, suite)
    }

    @MainActor
    private func cleanup(_ session: URLSession, _ id: String, _ suite: String) {
        session.invalidateAndCancel()
        RoutingProtocol.registry.remove(id)
        UserDefaults(suiteName: suite)?.removePersistentDomain(forName: suite)
    }

    @MainActor
    private func setSource(_ text: String, on controller: TranslationViewController) {
        controller.sourceTextView.string = text
        controller.sourceTextDidChange()
    }

    @MainActor
    func testAutomaticDirectionForEnglishMixedAndSupplementaryHan() {
        XCTAssertEqual(translationTarget(for: "Hello, world!"), .chinese)
        XCTAssertEqual(translationTarget(for: "你好，世界！"), .english)
        XCTAssertEqual(translationTarget(for: "繁體與 English 混合"), .english)
        XCTAssertEqual(translationTarget(for: "𠀀"), .english)
        XCTAssertEqual(translationTarget(for: "㐀"), .english)
        XCTAssertEqual(translationTarget(for: "123 😀"), .chinese)
    }

    @MainActor
    func testEditingIsLocalAndMachineFailureNeverCallsAI() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        setSource("Hello", on: controller)
        setSource("Hello again", on: controller)
        XCTAssertEqual(state.requests.count, 0)
        state.failMachine = true
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(controller.primaryResultText, "")
        XCTAssertFalse(controller.statusText.isEmpty)
        XCTAssertEqual(controller.qwenResultText, "")
    }

    @MainActor
    func testDualResultsUseOriginalAndSameAutomaticDirection() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        let source = "C++ & 你好\n50% = 好"
        setSource(source, on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        let machine = controller.primaryResultText
        XCTAssertEqual(machine, "机器翻译成功", controller.statusText)
        XCTAssertEqual(controller.qwenResultText, "")
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, machine)
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功", controller.statusText)
        let requests = state.requests
        XCTAssertEqual(requests.map(\.service), ["machine", "ai"])
        XCTAssertEqual(requests.map(\.source), [source, source])
        XCTAssertEqual(requests.map(\.target), ["en", "English"])
        XCTAssertEqual(requests.last?.model, "qwen-mt-flash")
    }

    @MainActor
    func testEditingRetainsStaleResultsUntilClearedAndFailurePreservesBothResults() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        setSource("Hello", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        let machine = controller.primaryResultText
        let ai = controller.qwenResultText

        state.failAI = true
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, machine)
        XCTAssertEqual(controller.qwenResultText, ai)
        XCTAssertFalse(controller.statusText.isEmpty)

        state.failMachine = true
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, machine)
        XCTAssertEqual(controller.qwenResultText, ai)

        // V2 契约：编辑保留旧结果并标待更新（不触发新请求），清空才移除两栏。
        let count = state.requests.count
        setSource("A new source", on: controller)
        XCTAssertEqual(controller.primaryResultText, machine)
        XCTAssertEqual(controller.qwenResultText, ai)
        XCTAssertEqual(controller.statusText, "按 ↩ 更新")
        XCTAssertEqual(state.requests.count, count)

        setSource("", on: controller)
        XCTAssertEqual(controller.primaryResultText, "")
        XCTAssertEqual(controller.qwenResultText, "")
        XCTAssertEqual(controller.statusText, "")
    }

    @MainActor
    func testPartialCredentialsAndMissingInputDoNotCauseRequestsOrFallback() async {
        let creds = APICredentials(alibabaAccessKeyID: "test-id", alibabaAccessKeySecret: "test-secret")
        let (controller, session, state, id, suite) = fixture(credentials: creds)
        defer { cleanup(session, id, suite) }
        controller.translatePrimary(nil)
        controller.translateWithQwen(nil)
        XCTAssertEqual(state.requests.count, 0)
        setSource("Hello", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.statusText, "AI 未配置")
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        controller.updateCredentials(APICredentials(qwenAPIKey: "test-key"))
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功")
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine", "ai"])
    }

    @MainActor
    func testCommandReturnIMEAndCredentialLoadingDoesNotBlockLocalDictionaryOrSettings() async {
        let (controller, session, state, id, suite) = fixture(dictionaryLookup: { _ in .definition("bank\n银行") })
        defer { cleanup(session, id, suite) }
        setSource("bank", on: controller)
        let event = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: 0, context: nil, characters: "\r", charactersIgnoringModifiers: "\r", isARepeat: false, keyCode: 36)!
        controller.sourceTextView.setMarkedText("候选", selectedRange: NSRange(location: 0, length: 2), replacementRange: NSRange(location: 0, length: 4))
        _ = controller.sourceTextView.performKeyEquivalent(with: event)
        XCTAssertNil(controller.requestTask)
        controller.sourceTextView.unmarkText()

        // V2 契约：凭据加载中不阻塞设置与本地离线查词。
        controller.setCredentialsLoading(true)
        XCTAssertTrue(controller.settingsEnabled)
        setSource("bank", on: controller)
        _ = controller.sourceTextView.performKeyEquivalent(with: event)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "bank\n银行")
        XCTAssertTrue(state.requests.isEmpty)
    }

    @MainActor
    func testDictionaryUnavailableRequiresExplicitMachineActionAndEditingInvalidatesRecovery() async {
        let (controller, session, state, id, suite) = fixture(dictionaryLookup: { _ in .unavailable })
        defer { cleanup(session, id, suite) }
        setSource("temporary", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertTrue(state.requests.isEmpty)
        XCTAssertEqual(controller.primaryResultText, "")
        XCTAssertEqual(controller.statusText, "词库不可用")

        controller.translateMachineOnly(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")

        // 再次触发词库不可用，编辑后继续机翻入口失效
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.statusText, "词库不可用")
        setSource("bank", on: controller)
        controller.translateMachineOnly(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.count, 1)
    }

    @MainActor
    func testSentenceBypassesUnavailableDictionaryAndDoesNotCallAI() async {
        let (controller, session, state, id, suite) = fixture(dictionaryLookup: { _ in
            XCTFail("句子不应查询词典")
            return .unavailable
        })
        defer { cleanup(session, id, suite) }
        let sentence = "This is a temporary file."
        setSource(sentence, on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(state.requests.first?.source, sentence)
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
    }

    @MainActor
    func testInstantLocalLookupNeverCallsNetworkOrCommitsToHistory() async {
        let (controller, session, state, id, suite) = fixture(
            instantDict: true,
            instantDelayMs: 0,
            dictionaryLookup: { term in term == "cache" ? .definition("cache\n缓存") : .notFound }
        )
        defer { cleanup(session, id, suite) }

        setSource("cache", on: controller)
        await controller.instantLookupTask?.value
        XCTAssertEqual(controller.primaryResultText, "cache\n缓存")
        XCTAssertTrue(state.requests.isEmpty)
        XCTAssertFalse(controller.history.canGoBack)

        setSource("unknownword", on: controller)
        await controller.instantLookupTask?.value
        XCTAssertTrue(state.requests.isEmpty)
    }

    @MainActor
    func testLateCallbackAfterEditOrClearIsIgnored() async {
        let gate = DictionaryLookupGate()
        let (controller, session, state, id, suite) = fixture(dictionaryLookup: { _ in await gate.lookup() })
        defer { cleanup(session, id, suite) }

        setSource("bank", on: controller)
        controller.translatePrimary(nil)
        await gate.waitUntilStarted()
        let oldTask = controller.requestTask

        setSource("", on: controller)
        await gate.finish(.definition("bank\n银行"))
        await oldTask?.value

        XCTAssertTrue(state.requests.isEmpty)
        XCTAssertEqual(controller.primaryResultText, "")
        XCTAssertFalse(controller.history.canGoBack)
    }

    @MainActor
    func testDirectionFlipLocksTargetAndEditingUnlocks() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }

        setSource("报错: Failed to register", on: controller)
        XCTAssertEqual(controller.session.target, .english)
        XCTAssertFalse(controller.session.locked)

        let flipEvent = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: 0, context: nil, characters: "l", charactersIgnoringModifiers: "l", isARepeat: false, keyCode: 37)!
        XCTAssertTrue(controller.handlePanelKeyEquivalent(flipEvent))
        await controller.requestTask?.value

        XCTAssertEqual(controller.session.target, .chinese)
        XCTAssertTrue(controller.session.locked)
        XCTAssertEqual(state.requests.last?.target, "zh")

        setSource("报错: Another error", on: controller)
        XCTAssertEqual(controller.session.target, .english)
        XCTAssertFalse(controller.session.locked)
    }

    @MainActor
    func testPlainEnterTranslatesShiftEnterInsertsNewlineAndIMEEnterIgnored() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }

        setSource("Hello world.", on: controller)
        // IME 组字态按 Enter 不触发翻译
        controller.sourceTextView.setMarkedText("你好", selectedRange: NSRange(location: 0, length: 2), replacementRange: NSRange(location: 0, length: 0))
        let plainEnter = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: [], timestamp: 0, windowNumber: 0, context: nil, characters: "\r", charactersIgnoringModifiers: "\r", isARepeat: false, keyCode: 36)!
        controller.sourceTextView.keyDown(with: plainEnter)
        XCTAssertNil(controller.requestTask)
        controller.sourceTextView.unmarkText()

        // ⇧↩ 插入换行而不触发翻译
        setSource("Line 1", on: controller)
        controller.sourceTextView.setSelectedRange(NSRange(location: 6, length: 0))
        let shiftEnter = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .shift, timestamp: 0, windowNumber: 0, context: nil, characters: "\r", charactersIgnoringModifiers: "\r", isARepeat: false, keyCode: 36)!
        controller.sourceTextView.keyDown(with: shiftEnter)
        XCTAssertNil(controller.requestTask)
        XCTAssertTrue(controller.sourceTextView.string.contains("\n"))

        // 普通 Enter 直接触发翻译
        setSource("Hello world.", on: controller)
        controller.sourceTextView.keyDown(with: plainEnter)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
    }

    @MainActor
    func testFirstCaptureRequiresConfirmationAcrossDirectionChangesAndDraftReplay() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        let prefs = AppPreferences(defaults: try XCTUnwrap(UserDefaults(suiteName: suite)))
        func click(_ name: String) throws {
            let button = try XCTUnwrap(findView(name, in: controller.view) as? NSButton)
            XCTAssertFalse(button.isHidden)
            button.performClick(nil)
        }
        setSource("A previous task.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        controller.acceptExternalText("Original\nselection.", explainPrivacy: true)
        let flip = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command,
            timestamp: 0, windowNumber: 0, context: nil, characters: "l", charactersIgnoringModifiers: "l", isARepeat: false, keyCode: 37))
        XCTAssertTrue(controller.handlePanelKeyEquivalent(flip))
        XCTAssertEqual(controller.session.target, .english)
        XCTAssertNil(controller.requestTask)
        try click("directionToggle")
        XCTAssertEqual(controller.session.target, .chinese)
        try click("mergeLines")
        XCTAssertTrue(controller.session.needsExternalConfirmation)
        try click("historyPrev")
        try click("historyNext")
        XCTAssertEqual(controller.session.source, "Original selection.")
        try click("directionToggle")
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.count, 1)
        XCTAssertFalse(prefs.privacyNoticeShown)
        try click("confirmExternal")
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.source), ["A previous task.", "Original selection."])
        XCTAssertEqual(state.requests.last?.target, "en")
        XCTAssertTrue(prefs.privacyNoticeShown)
    }

    @MainActor
    func testPartialEditsCannotSubmitFirstCaptureOrGrantConsent() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        let input = controller.sourceTextView
        let flip = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command,
            timestamp: 0, windowNumber: 0, context: nil, characters: "l", charactersIgnoringModifiers: "l", isARepeat: false, keyCode: 37))
        controller.acceptExternalText("External sentence.", explainPrivacy: true)
        for (range, replacement) in [(NSRange(location: 18, length: 0), "!"),
                                     (NSRange(location: 0, length: 1), "e"),
                                     (NSRange(location: 2, length: 3), "")] {
            input.insertText(replacement, replacementRange: range)
            XCTAssertTrue(controller.session.needsExternalConfirmation)
            XCTAssertTrue(controller.handlePanelKeyEquivalent(flip))
            await controller.requestTask?.value
            controller.translateWithQwen(nil)
            await controller.requestTask?.value
            XCTAssertTrue(state.requests.isEmpty)
        }
        XCTAssertEqual(controller.session.source, "exnal sentence.!")
        XCTAssertFalse(AppPreferences(defaults: try XCTUnwrap(UserDefaults(suiteName: suite))).privacyNoticeShown)
        try XCTUnwrap(findView("confirmExternal", in: controller.view) as? NSButton).performClick(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.source), ["exnal sentence.!"])
    }

    @MainActor
    func testCompleteReplacementUnlocksManualTranslationWithoutConsent() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        controller.acceptExternalText("外部文字🙂", explainPrivacy: true)
        XCTAssertTrue(controller.session.needsExternalConfirmation)
        controller.sourceTextView.selectAll(nil)
        controller.sourceTextView.insertText("User typed replacement.", replacementRange: NSRange(location: NSNotFound, length: 0))
        XCTAssertFalse(controller.session.needsExternalConfirmation)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.source), ["User typed replacement."])
        XCTAssertFalse(AppPreferences(defaults: try XCTUnwrap(UserDefaults(suiteName: suite))).privacyNoticeShown)
    }

    @MainActor
    func testUndoFullReplacementRestoresFirstCaptureProtection() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 420, height: 340), styleMask: [.borderless], backing: .buffered, defer: false)
        window.contentViewController = controller
        let editor = controller.sourceTextView
        window.makeFirstResponder(editor)
        controller.acceptExternalText("External sentence.", explainPrivacy: true)
        let manager = try XCTUnwrap(editor.undoManager)
        manager.beginUndoGrouping()
        editor.selectAll(nil)
        editor.insertText("Manual.", replacementRange: NSRange(location: NSNotFound, length: 0))
        manager.endUndoGrouping()
        XCTAssertFalse(controller.session.needsExternalConfirmation)
        manager.undo()
        XCTAssertEqual(controller.session.source, "External sentence.")
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertTrue(controller.session.needsExternalConfirmation)
        XCTAssertTrue(state.requests.isEmpty)
        manager.redo()
        XCTAssertEqual(controller.session.source, "Manual.")
        XCTAssertFalse(controller.session.needsExternalConfirmation)
    }

    @MainActor
    func testClearFirstCaptureDoesNotConsentOrBlockManualInput() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        controller.acceptExternalText("External.", explainPrivacy: true)
        try XCTUnwrap(findView("clearSource", in: controller.view) as? NSButton).performClick(nil)
        setSource("Manually entered.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.source), ["Manually entered."])
        XCTAssertFalse(AppPreferences(defaults: try XCTUnwrap(UserDefaults(suiteName: suite))).privacyNoticeShown)
    }

    @MainActor
    func testFirstExternalCaptureWaitsForDisclosureAndEditCancelsRecognition() async throws {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }
        controller.acceptExternalText("First sentence.", explainPrivacy: true)
        XCTAssertNil(controller.requestTask)
        XCTAssertTrue(state.requests.isEmpty)
        let confirm = try XCTUnwrap(findView("confirmExternal", in: controller.view) as? NSButton)
        confirm.performClick(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.source), ["First sentence."])
        let gate = DictionaryLookupGate()
        controller.beginCapture {
            _ = await gate.lookup()
            if !Task.isCancelled { controller.acceptExternalText("late result") }
        }
        let capture = controller.captureTask
        await gate.waitUntilStarted()
        controller.showRecognitionProgress()
        setSource("new draft", on: controller)
        await gate.finish(.notFound)
        await capture?.value
        XCTAssertEqual(controller.session.source, "new draft")
        XCTAssertFalse(controller.statusText.contains("识别"))
        XCTAssertNil(controller.requestTask)
    }

    @MainActor
    func testFirstExternalCaptureAwaitsCredentialsLoadInsteadOfFailing() async {
        let (controller, session, state, id, suite) = fixture(credentials: APICredentials())
        defer { cleanup(session, id, suite) }

        // 模拟冷启动尚未读完钥匙串时的首次划词翻译
        let readyCreds = APICredentials(alibabaAccessKeyID: "loaded-id", alibabaAccessKeySecret: "loaded-secret", qwenAPIKey: "loaded-key")
        let coldController = TranslationViewController(
            client: TranslationClient(session: session),
            credentials: APICredentials(),
            credentialsReady: false,
            dictionaryLookup: { _ in .notFound }
        )
        coldController.ensureCredentialsLoaded = {
            try? await Task.sleep(for: .milliseconds(15))
            coldController.updateCredentials(readyCreds)
        }
        _ = coldController.view
        coldController.acceptExternalText("This is a full sentence.")
        await coldController.requestTask?.value

        XCTAssertEqual(coldController.primaryResultText, "机器翻译成功")
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        _ = controller
    }

    @MainActor
    func testLongAPIErrorShowsWrappingBannerWithoutOverwritingExistingResult() async {
        let (controller, session, state, id, suite) = fixture()
        defer { cleanup(session, id, suite) }

        setSource("Hello world.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")

        state.failAI = true
        controller.translateWithQwen(nil)
        await controller.requestTask?.value

        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
        XCTAssertEqual(controller.statusText, "请求失败")
        let banner = findView("detailedErrorBanner", in: controller.view) as? NSTextView
        XCTAssertTrue(banner?.string.contains("Invalid API key") == true || banner?.string.contains("401") == true)
    }

    @MainActor
    func testSmartCommandCCopiesPrimaryWhenNoSelectionAndPassesThroughWhenSelected() async throws {
        let pb = NSPasteboard.withUniqueName()
        defer { pb.releaseGlobally() }
        let (controller, session, state, id, suite) = fixture(pasteboard: pb)
        defer { cleanup(session, id, suite) }

        let window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 420, height: 320), styleMask: [.borderless], backing: .buffered, defer: false)
        window.contentViewController = controller
        window.makeFirstResponder(controller.sourceTextView)

        setSource("Hello world.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
        XCTAssertEqual(state.requests.count, 1)

        // 有文本选中时，普通 ⌘C 不被劫持（交给系统复制选中原文）
        controller.sourceTextView.setSelectedRange(NSRange(location: 0, length: 5))
        let cmdC = try XCTUnwrap(NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: window.windowNumber, context: nil, characters: "c", charactersIgnoringModifiers: "c", isARepeat: false, keyCode: 8))
        XCTAssertFalse(controller.handlePanelKeyEquivalent(cmdC))

        // 使用独立剪贴板，不读写用户的通用剪贴板。
        controller.sourceTextView.setSelectedRange(NSRange(location: 0, length: 0))
        XCTAssertTrue(controller.handlePanelKeyEquivalent(cmdC))
        XCTAssertEqual(pb.string(forType: .string), "机器翻译成功")
    }

    @MainActor
    func testInstantDictRequiresTwoCharactersWhileExplicitEnterStillLooksUpSingleChar() async {
        let (controller, session, _, id, suite) = fixture(
            instantDict: true,
            instantDelayMs: 0,
            dictionaryLookup: { term in .definition("\(term)\n释义") }
        )
        defer { cleanup(session, id, suite) }

        // 输入 1 个字母不触发即时查词，避免打字初期窗口高度反复跳动
        setSource("a", on: controller)
        XCTAssertNil(controller.instantLookupTask)
        XCTAssertEqual(controller.primaryResultText, "")

        // 输入 >= 2 个字母触发即时查词
        setSource("ap", on: controller)
        await controller.instantLookupTask?.value
        XCTAssertEqual(controller.primaryResultText, "ap\n释义")

        // 显式按翻译按钮查单字母依然生效
        setSource("a", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "a\n释义")
    }

    @MainActor
    func testNewPrimaryTranslationClearsStaleAIAndPreservesItInHistory() async throws {
        let (controller, session, _, id, suite) = fixture(
            dictionaryLookup: { term in term == "anthropic" ? .definition("anthropic\na. 人类的") : .notFound }
        )
        defer { cleanup(session, id, suite) }

        setSource("Long previous sentence.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        let qwenPane = try XCTUnwrap(findView("qwenResultPane", in: controller.view))
        XCTAssertFalse(qwenPane.isHidden)
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功")

        // 进行全新翻译后，上一条旧 AI 译文必须清除并收起 AI 栏
        setSource("anthropic", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.primaryResultText, "anthropic\na. 人类的")
        XCTAssertEqual(controller.qwenResultText, "")
        XCTAssertTrue(qwenPane.isHidden)

        // 历史回看依然保留上一条完整的机翻与 AI 双栏结果
        let prevBtn = try XCTUnwrap(findView("historyPrev", in: controller.view) as? NSButton)
        prevBtn.performClick(nil)
        XCTAssertEqual(controller.sourceTextView.string, "Long previous sentence.")
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功")
        XCTAssertFalse(qwenPane.isHidden)
    }

    @MainActor
    func testScreenshotRecognitionHidesStaleContentAndRestoresOnFailure() async throws {
        let (controller, session, _, id, suite) = fixture()
        defer { cleanup(session, id, suite) }

        setSource("Previous source.", on: controller)
        controller.translatePrimary(nil)
        await controller.requestTask?.value
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        let qwenPane = try XCTUnwrap(findView("qwenResultPane", in: controller.view))
        XCTAssertFalse(qwenPane.isHidden)

        // 截图识别期间应清空展示态，不显示上一条原文与译文
        controller.showRecognitionProgress()
        XCTAssertEqual(controller.sourceTextView.string, "")
        XCTAssertEqual(controller.sourceTextView.placeholder, "正在识别截图文字…")
        XCTAssertEqual(controller.primaryResultText, "")
        XCTAssertEqual(controller.qwenResultText, "")
        XCTAssertTrue(qwenPane.isHidden)
        XCTAssertEqual(controller.statusText, "识别中…")

        // 识别未检测到文字后自动恢复原有草稿与双栏结果
        controller.showTransientNotice("未识别到文字")
        XCTAssertEqual(controller.sourceTextView.string, "Previous source.")
        XCTAssertEqual(controller.sourceTextView.placeholder, "输入原文")
        XCTAssertEqual(controller.primaryResultText, "机器翻译成功")
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功")
        XCTAssertFalse(qwenPane.isHidden)
        XCTAssertEqual(controller.statusText, "未识别到文字")
    }

    @MainActor
    private func findView(_ identifier: String, in view: NSView) -> NSView? {
        if view.accessibilityIdentifier() == identifier { return view }
        for child in view.subviews { if let match = findView(identifier, in: child) { return match } }
        return nil
    }
}

struct RoutingRequest {
    let service: String
    let source: String
    let target: String
    let model: String?
}

final class RoutingState: @unchecked Sendable {
    private let lock = NSLock()
    private var log: [RoutingRequest] = []
    private var machineFailure = false
    private var failureDetail = "Auth failed"
    var machineFailureDetail: String {
        get { lock.lock(); defer { lock.unlock() }; return failureDetail }
        set { lock.lock(); defer { lock.unlock() }; failureDetail = newValue }
    }
    private var aiFailure = false
    private var machineText = "机器翻译成功"
    private var aiText = "AI 翻译成功"
    var requests: [RoutingRequest] { lock.lock(); defer { lock.unlock() }; return log }
    var failMachine: Bool {
        get { lock.lock(); defer { lock.unlock() }; return machineFailure }
        set { lock.lock(); machineFailure = newValue; lock.unlock() }
    }
    var failAI: Bool {
        get { lock.lock(); defer { lock.unlock() }; return aiFailure }
        set { lock.lock(); aiFailure = newValue; lock.unlock() }
    }
    var machineTranslated: String {
        get { lock.lock(); defer { lock.unlock() }; return machineText }
        set { lock.lock(); defer { lock.unlock() }; machineText = newValue }
    }
    var aiTranslated: String {
        get { lock.lock(); defer { lock.unlock() }; return aiText }
        set { lock.lock(); defer { lock.unlock() }; aiText = newValue }
    }
    func response(_ request: URLRequest, body: Data) throws -> (Int, Data) {
        lock.lock(); defer { lock.unlock() }
        if request.url?.host == "mt.cn-hangzhou.aliyuncs.com" {
            let fields = Dictionary(uniqueKeysWithValues: String(decoding: body, as: UTF8.self).split(separator: "&").map { pair in
                let parts = pair.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
                return (String(parts[0]), String(parts[1]).removingPercentEncoding!)
            })
            log.append(RoutingRequest(service: "machine", source: fields["SourceText"]!, target: fields["TargetLanguage"]!, model: nil))
            let data = machineFailure ? try JSONSerialization.data(withJSONObject: ["Code": 10009, "Message": failureDetail])
                : try JSONSerialization.data(withJSONObject: ["Code": 200, "Data": ["Translated": machineText]])
            return (200, data)
        }
        let json = try JSONSerialization.jsonObject(with: body) as! [String: Any]
        let messages = json["messages"] as! [[String: Any]]
        let options = json["translation_options"] as! [String: String]
        log.append(RoutingRequest(service: "ai", source: messages[0]["content"] as! String, target: options["target_lang"]!, model: json["model"] as? String))
        let data = aiFailure ? Data(#"{"error":{"code":"invalid_api_key","message":"Invalid API key"}}"#.utf8)
            : try JSONSerialization.data(withJSONObject: ["model": "qwen-mt-flash", "choices": [["finish_reason": "stop", "message": ["content": aiText]]]])
        return (aiFailure ? 401 : 200, data)
    }
}

final class RoutingRegistry: @unchecked Sendable {
    private let lock = NSLock()
    private var states: [String: RoutingState] = [:]
    func add(_ state: RoutingState, id: String) { lock.lock(); states[id] = state; lock.unlock() }
    func remove(_ id: String) { lock.lock(); states.removeValue(forKey: id); lock.unlock() }
    func get(_ id: String) -> RoutingState? { lock.lock(); defer { lock.unlock() }; return states[id] }
}

final class RoutingProtocol: URLProtocol, @unchecked Sendable {
    static let registry = RoutingRegistry()
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}
    override func startLoading() {
        guard let id = request.value(forHTTPHeaderField: "X-Routing-Fixture"), let state = Self.registry.get(id) else {
            client?.urlProtocol(self, didFailWithError: URLError(.badURL)); return
        }
        do {
            let (status, data) = try state.response(request, body: requestBody())
            client?.urlProtocol(self, didReceive: HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: nil)!, cacheStoragePolicy: .notAllowed)
            client?.urlProtocol(self, didLoad: data)
            client?.urlProtocolDidFinishLoading(self)
        } catch { client?.urlProtocol(self, didFailWithError: error) }
    }
    private func requestBody() -> Data {
        if let body = request.httpBody { return body }
        guard let stream = request.httpBodyStream else { return Data() }
        stream.open()
        defer { stream.close() }
        var data = Data()
        var buffer = [UInt8](repeating: 0, count: 1024)
        while true {
            let count = stream.read(&buffer, maxLength: buffer.count)
            if count <= 0 { return data }
            data.append(contentsOf: buffer.prefix(count))
        }
    }
}

private actor DictionaryLookupGate {
    private var continuation: CheckedContinuation<DictionaryLookupResult, Never>?
    private var started: CheckedContinuation<Void, Never>?

    func lookup() async -> DictionaryLookupResult {
        await withCheckedContinuation { continuation in
            self.continuation = continuation
            started?.resume()
            started = nil
        }
    }

    func waitUntilStarted() async {
        if continuation != nil { return }
        await withCheckedContinuation { started = $0 }
    }

    func finish(_ result: DictionaryLookupResult) {
        continuation?.resume(returning: result)
        continuation = nil
    }
}
