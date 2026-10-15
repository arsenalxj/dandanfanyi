import AppKit
import Foundation
import XCTest
@testable import Dandan
import TranslationCore

final class TranslationRoutingTests: XCTestCase, @unchecked Sendable {
    @MainActor
    private func fixture(credentials: APICredentials = APICredentials(alibabaAccessKeyID: "test-id", alibabaAccessKeySecret: "test-secret", qwenAPIKey: "test-key")) -> (TranslationViewController, URLSession, RoutingState, String) {
        _ = NSApplication.shared
        let id = UUID().uuidString
        let state = RoutingState()
        RoutingProtocol.registry.add(state, id: id)
        let config = URLSessionConfiguration.ephemeral
        config.protocolClasses = [RoutingProtocol.self]
        config.httpAdditionalHeaders = ["X-Routing-Fixture": id]
        let session = URLSession(configuration: config)
        let controller = TranslationViewController(client: TranslationClient(session: session), credentials: credentials, credentialsReady: true)
        _ = controller.view
        return (controller, session, state, id)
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
        let (controller, session, state, id) = fixture()
        defer { session.invalidateAndCancel(); RoutingProtocol.registry.remove(id) }
        setSource("Hello", on: controller)
        setSource("Hello again", on: controller)
        XCTAssertEqual(state.requests.count, 0)
        state.failMachine = true
        controller.translateWithAlibaba(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(controller.alibabaResultText, "")
        XCTAssertFalse(controller.alibabaErrorText.isEmpty)
        XCTAssertEqual(controller.qwenResultText, "")
        XCTAssertEqual(controller.qwenErrorText, "")
    }

    @MainActor
    func testDualResultsUseOriginalAndSameAutomaticDirection() async {
        let (controller, session, state, id) = fixture()
        defer { session.invalidateAndCancel(); RoutingProtocol.registry.remove(id) }
        let source = "C++ & 你好\n50% = 好"
        setSource(source, on: controller)
        controller.translateWithAlibaba(nil)
        await controller.requestTask?.value
        let machine = controller.alibabaResultText
        XCTAssertEqual(machine, "机器翻译成功", controller.alibabaErrorText)
        XCTAssertEqual(controller.qwenResultText, "")
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.alibabaResultText, machine)
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功", controller.qwenErrorText)
        let requests = state.requests
        XCTAssertEqual(requests.map(\.service), ["machine", "ai"])
        XCTAssertEqual(requests.map(\.source), [source, source])
        XCTAssertEqual(requests.map(\.target), ["en", "English"])
        XCTAssertEqual(requests.last?.model, "qwen-mt-flash")
    }

    @MainActor
    func testEachServiceFailurePreservesBothSuccessfulResultsAndEditingClearsThem() async {
        let (controller, session, state, id) = fixture()
        defer { session.invalidateAndCancel(); RoutingProtocol.registry.remove(id) }
        setSource("Hello", on: controller)
        controller.translateWithAlibaba(nil)
        await controller.requestTask?.value
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        let machine = controller.alibabaResultText
        let ai = controller.qwenResultText
        state.failAI = true
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.alibabaResultText, machine)
        XCTAssertEqual(controller.qwenResultText, ai)
        XCTAssertFalse(controller.qwenErrorText.isEmpty)
        XCTAssertEqual(controller.alibabaErrorText, "")
        state.failMachine = true
        controller.translateWithAlibaba(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.alibabaResultText, machine)
        XCTAssertEqual(controller.qwenResultText, ai)
        XCTAssertFalse(controller.alibabaErrorText.isEmpty)
        let count = state.requests.count
        setSource("A new source", on: controller)
        XCTAssertEqual(controller.alibabaResultText, "")
        XCTAssertEqual(controller.qwenResultText, "")
        XCTAssertEqual(controller.alibabaErrorText, "")
        XCTAssertEqual(controller.qwenErrorText, "")
        XCTAssertEqual(state.requests.count, count)
    }

    @MainActor
    func testPartialCredentialsAndMissingInputDoNotCauseRequestsOrFallback() async {
        let creds = APICredentials(alibabaAccessKeyID: "test-id", alibabaAccessKeySecret: "test-secret")
        let (controller, session, state, id) = fixture(credentials: creds)
        defer { session.invalidateAndCancel(); RoutingProtocol.registry.remove(id) }
        controller.translateWithAlibaba(nil)
        controller.translateWithQwen(nil)
        XCTAssertEqual(state.requests.count, 0)
        setSource("Hello", on: controller)
        controller.translateWithAlibaba(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.alibabaResultText, "机器翻译成功")
        controller.translateWithQwen(nil)
        XCTAssertFalse(controller.qwenErrorText.isEmpty)
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        controller.updateCredentials(APICredentials(qwenAPIKey: "test-key"))
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(controller.qwenResultText, "AI 翻译成功")
        controller.translateWithAlibaba(nil)
        XCTAssertEqual(state.requests.map(\.service), ["machine", "ai"])
    }

    @MainActor
    func testCommandReturnIMEAndRepeatedSubmissionBoundaries() async {
        let (controller, session, state, id) = fixture()
        defer { session.invalidateAndCancel(); RoutingProtocol.registry.remove(id) }
        setSource("Hello", on: controller)
        let event = NSEvent.keyEvent(with: .keyDown, location: .zero, modifierFlags: .command, timestamp: 0, windowNumber: 0, context: nil, characters: "\r", charactersIgnoringModifiers: "\r", isARepeat: false, keyCode: 36)!
        controller.sourceTextView.setMarkedText("候选", selectedRange: NSRange(location: 0, length: 2), replacementRange: NSRange(location: 0, length: 5))
        _ = controller.sourceTextView.performKeyEquivalent(with: event)
        XCTAssertEqual(state.requests.count, 0)
        controller.sourceTextView.unmarkText()
        setSource("Hello", on: controller)
        controller.setCredentialsLoading(true)
        controller.translateWithAlibaba(nil)
        XCTAssertNil(controller.requestTask)
        controller.setCredentialsLoading(false)
        _ = controller.sourceTextView.performKeyEquivalent(with: event)
        controller.translateWithAlibaba(nil)
        controller.translateWithQwen(nil)
        await controller.requestTask?.value
        XCTAssertEqual(state.requests.map(\.service), ["machine"])
        XCTAssertEqual(state.requests.first?.target, "zh")
    }

    @MainActor
    func testCredentialsLoadFailureKeepsSettingsReachable() {
        _ = NSApplication.shared
        let controller = TranslationViewController(client: TranslationClient())
        _ = controller.view
        controller.setCredentialsLoading(true)
        XCTAssertFalse(controller.settingsEnabled)
        XCTAssertTrue(controller.statusText.contains("正在读取凭据"), controller.statusText)
        // 读取失败路径：加载已结束但凭据未就绪，设置入口必须保持可用。
        controller.setCredentialsLoading(false)
        XCTAssertTrue(controller.settingsEnabled)
        XCTAssertTrue(controller.statusText.contains("凭据未就绪"), controller.statusText)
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
    /// 自定义返回译文，供布局回归测试注入长文本。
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
            let data = machineFailure ? Data(#"{"Code":10009,"Message":"Auth failed"}"#.utf8)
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

// 每份 session 使用独立 UUID fixture；不跨测试复用响应状态或日志。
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
