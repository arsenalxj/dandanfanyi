import CryptoKit
import Foundation
import XCTest
@testable import TranslationCore

final class TranslationClientTests: XCTestCase, @unchecked Sendable {
    func testOfficialSignatureVector() {
        XCTAssertTrue(TranslationClient.alibabaSignatureSelfCheck())
    }

    func testFormRoundTripSignatureAndCompleteTranslation() async throws {
        let (client, session) = fixture("form")
        defer { session.invalidateAndCancel() }
        let result = try await client.translateWithAlibaba(
            "C++ & 你好\n50% = 好", to: .english, accessKeyID: "test-ak-id", accessKeySecret: "test-ak-secret"
        )
        XCTAssertEqual(result.text, "First line\nSecond line")
        XCTAssertEqual(result.httpStatus, 200)
        XCTAssertNil(result.responseModel)
    }

    func testAlibabaBusinessErrorsAndInvalidSuccesses() async {
        let cases: [(String, Int, String?)] = [
            ("alibabaStringError", 200, "10008"), ("alibabaIntegerError", 200, "10008"),
            ("signatureError", 401, "SignatureDoesNotMatch"), ("permissionError", 401, "Forbidden"),
            ("unknownCode", 200, "UnexpectedCode"), ("serverError", 500, "200"),
            ("serverBadJSON", 500, nil), ("badJSON", 200, nil),
            ("emptyAlibaba", 200, nil), ("blankTranslation", 200, "200"),
            ("missingCode", 200, nil), ("nullCode", 200, nil), ("missingData", 200, "200"),
            ("wrappedResponse", 200, nil)
        ]
        for (name, status, code) in cases {
            let (client, session) = fixture(name)
            defer { session.invalidateAndCancel() }
            do {
                _ = try await client.translateWithAlibaba("Hello", to: .chinese, accessKeyID: "test-ak-id", accessKeySecret: "test-ak-secret")
                XCTFail("错误响应不应成为成功译文：\(name)")
            } catch let error as TranslationError {
                XCTAssertEqual(error.httpStatus, status, name)
                XCTAssertEqual(error.code, code, name)
            } catch { XCTFail("意外错误类型：\(error)") }
        }
    }

    func testQwenCompleteTranslationAndFailureBoundaries() async throws {
        let (client, session) = fixture("qwenValid")
        defer { session.invalidateAndCancel() }
        let result = try await client.translateWithQwen("你好", to: .english, apiKey: "test-key")
        XCTAssertEqual(result.text, "Hello")
        XCTAssertEqual(result.responseModel, "qwen-mt-flash")
        for name in ["qwenAuth", "emptyQwen", "truncatedQwen"] {
            let (failingClient, failingSession) = fixture(name)
            defer { failingSession.invalidateAndCancel() }
            do {
                _ = try await failingClient.translateWithQwen("你好", to: .english, apiKey: "test-key")
                XCTFail("错误或截断响应不应成为成功译文：\(name)")
            } catch let error as TranslationError {
                XCTAssertEqual(error.httpStatus, name == "qwenAuth" ? 401 : 200)
                if name == "qwenAuth" { XCTAssertEqual(error.code, "invalid_api_key") }
            }
        }
    }

    func testEmptyInputAndMissingCredentialsFailBeforeNetwork() async {
        let (client, session) = fixture("unexpectedNetwork")
        defer { session.invalidateAndCancel() }
        let operations: [@Sendable () async throws -> TranslationResult] = [
            { try await client.translateWithAlibaba(" \n", to: .chinese, accessKeyID: "id", accessKeySecret: "secret") },
            { try await client.translateWithAlibaba("Hello", to: .chinese, accessKeyID: "", accessKeySecret: "secret") },
            { try await client.translateWithAlibaba("Hello", to: .chinese, accessKeyID: "id", accessKeySecret: " \n") },
            { try await client.translateWithQwen(" \n", to: .chinese, apiKey: "key") },
            { try await client.translateWithQwen("Hello", to: .chinese, apiKey: " ") }
        ]
        for operation in operations {
            do { _ = try await operation(); XCTFail("本地无效输入必须拒绝") }
            catch let error as TranslationError { XCTAssertNil(error.httpStatus) }
            catch { XCTFail("意外错误类型：\(error)") }
        }
    }

    func testAlibabaUTF16Limit() async throws {
        let (client, session) = fixture("alibabaValid")
        defer { session.invalidateAndCancel() }
        let accepted = try await client.translateWithAlibaba(String(repeating: "😀", count: 2500), to: .english, accessKeyID: "id", accessKeySecret: "secret")
        XCTAssertEqual(accepted.text, "Good")
        let (rejectingClient, rejectingSession) = fixture("unexpectedNetwork")
        defer { rejectingSession.invalidateAndCancel() }
        do {
            _ = try await rejectingClient.translateWithAlibaba(String(repeating: "😀", count: 2501), to: .english, accessKeyID: "id", accessKeySecret: "secret")
            XCTFail("超过 UTF-16 上限必须拒绝")
        } catch let error as TranslationError { XCTAssertNil(error.httpStatus) }
    }

    func testServiceErrorsRedactCredentialsAndSource() async {
        let (client, session) = fixture("qwenEcho")
        defer { session.invalidateAndCancel() }
        do {
            _ = try await client.translateWithQwen("private source", to: .chinese, apiKey: "test-key")
            XCTFail("服务错误必须抛出")
        } catch let error as TranslationError {
            XCTAssertEqual(error.httpStatus, 400)
            XCTAssertFalse(error.localizedDescription.contains("test-key"))
            XCTAssertFalse(error.localizedDescription.contains("private source"))
            XCTAssertTrue(error.localizedDescription.contains("[已脱敏]"))
        } catch { XCTFail("意外错误类型：\(error)") }
    }

    func testAlibabaErrorsRedactCredentialsAuthorizationSignatureAndSource() async {
        let (client, session) = fixture("alibabaEcho")
        defer { session.invalidateAndCancel() }
        do {
            _ = try await client.translateWithAlibaba("private source\nprivate second line", to: .chinese,
                                                      accessKeyID: "test-ak-id", accessKeySecret: "test-ak-secret")
            XCTFail("服务错误必须抛出")
        } catch let error as TranslationError {
            XCTAssertEqual(error.httpStatus, 400)
            for value in ["test-ak-id", "test-ak-secret", "private source", "private second line",
                          "ACS3-HMAC-SHA256 Credential=", "Signature="] {
                XCTAssertFalse(error.localizedDescription.contains(value), value)
            }
            XCTAssertTrue(error.localizedDescription.contains("[已脱敏]"))
            XCTAssertLessThanOrEqual(error.code?.count ?? 0, 300)
            let serverMessage = error.message.components(separatedBy: "；服务说明：").last ?? ""
            XCTAssertLessThanOrEqual(serverMessage.count, 300)
            XCTAssertNil(error.message.range(of: #"[0-9a-f]{64}"#, options: .regularExpression))
        } catch { XCTFail("意外错误类型：\(error)") }
    }

    func testWhitespaceOnlySourceLineKeepsServiceMessageReadable() async {
        let (client, session) = fixture("spacedError")
        defer { session.invalidateAndCancel() }
        do {
            _ = try await client.translateWithAlibaba("Hello\n \nWorld", to: .chinese,
                                                      accessKeyID: "id", accessKeySecret: "secret")
            XCTFail("服务错误必须抛出")
        } catch let error as TranslationError {
            XCTAssertTrue(error.message.contains("Auth check failed"), error.message)
            XCTAssertFalse(error.message.contains("[已脱敏]"), error.message)
        } catch { XCTFail("意外错误类型：\(error)") }
    }

    private func fixture(_ name: String) -> (TranslationClient, URLSession) {
        let configuration = URLSessionConfiguration.ephemeral
        configuration.protocolClasses = [FixtureProtocol.self]
        configuration.httpAdditionalHeaders = ["X-Test-Fixture": name]
        let session = URLSession(configuration: configuration)
        return (TranslationClient(session: session), session)
    }
}

// 每个 session 独立选择不可变 fixture；不使用跨测试共享的可变 handler。
private final class FixtureProtocol: URLProtocol, @unchecked Sendable {
    override class func canInit(with request: URLRequest) -> Bool { true }
    override class func canonicalRequest(for request: URLRequest) -> URLRequest { request }
    override func stopLoading() {}

    override func startLoading() {
        var status = 200
        let body: String
        switch request.value(forHTTPHeaderField: "X-Test-Fixture") {
        case "form":
            let data = requestBody()
            let encoded = String(decoding: data, as: UTF8.self)
            var fields: [String: String] = [:]
            for pair in encoded.split(separator: "&") {
                let pieces = pair.split(separator: "=", maxSplits: 1, omittingEmptySubsequences: false)
                if pieces.count == 2 {
                    fields[String(pieces[0])] = String(pieces[1]).replacingOccurrences(of: "+", with: " ").removingPercentEncoding
                }
            }
            let text = "C++ & 你好\n50% = 好"
            let valid = fields == ["FormatType": "text", "SourceLanguage": "auto", "TargetLanguage": "en",
                                   "SourceText": text, "Scene": "general"] && validAlibabaSignature(body: data)
            status = valid ? 200 : 400
            body = valid ? #"{"Code":200,"Data":{"Translated":"First line\nSecond line"}}"# : #"{"Code":"SignatureDoesNotMatch"}"#
        case "alibabaStringError": body = #"{"Code":"10008","Message":"Too long"}"#
        case "spacedError": body = #"{"Code":10009,"Message":"Auth check failed"}"#
        case "alibabaIntegerError": body = #"{"Code":10008,"Message":"Too long"}"#
        case "signatureError": status = 401; body = #"{"Code":"SignatureDoesNotMatch"}"#
        case "permissionError": status = 401; body = #"{"Code":"Forbidden"}"#
        case "unknownCode": body = #"{"Code":"UnexpectedCode","Data":{"Translated":"不应显示"}}"#
        case "serverError": status = 500; body = #"{"Code":200,"Data":{"Translated":"不应显示"}}"#
        case "serverBadJSON": status = 500; body = "not-json"
        case "badJSON": body = "not-json"
        case "emptyAlibaba": body = "{}"
        case "blankTranslation": body = #"{"Code":200,"Data":{"Translated":" \n"}}"#
        case "missingCode": body = #"{"Data":{"Translated":"不应显示"}}"#
        case "nullCode": body = #"{"Code":null,"Data":{"Translated":"不应显示"}}"#
        case "missingData": body = #"{"Code":200}"#
        case "wrappedResponse": body = #"{"TranslateGeneralResponse":{"Code":200,"Data":{"Translated":"不应显示"}}}"#
        case "alibabaValid": body = #"{"Code":"200","Data":{"Translated":"Good"}}"#
        case "alibabaEcho":
            status = 400
            let authorization = request.value(forHTTPHeaderField: "Authorization") ?? ""
            let signature = authorization.components(separatedBy: "Signature=").last ?? ""
            let message = "test-ak-id test-ak-secret private source\nprivate second line "
                + authorization + " signature=" + signature
                + " private%20source private\\nsecond line " + String(repeating: "长", count: 400)
            let object = ["Code": "Unknown-test-ak-id", "Message": message]
            body = String(decoding: try! JSONSerialization.data(withJSONObject: object), as: UTF8.self)
        case "qwenValid": body = #"{"model":"qwen-mt-flash","choices":[{"finish_reason":"stop","message":{"content":"Hello"}}]}"#
        case "qwenAuth": status = 401; body = #"{"error":{"code":"invalid_api_key","message":"Invalid API key"}}"#
        case "emptyQwen": body = #"{"choices":[]}"#
        case "truncatedQwen": body = #"{"choices":[{"finish_reason":"length","message":{"content":"Partial"}}]}"#
        case "qwenEcho": status = 400; body = #"{"error":{"code":"InvalidParameter","message":"Authorization: Bearer test-key; input private source"}}"#
        default: status = 499; body = #"{"error":{"code":"UnexpectedNetwork","message":"本地校验未阻止请求"}}"#
        }
        let response = HTTPURLResponse(url: request.url!, statusCode: status, httpVersion: nil, headerFields: ["Content-Type": "application/json"])!
        client?.urlProtocol(self, didReceive: response, cacheStoragePolicy: .notAllowed)
        client?.urlProtocol(self, didLoad: Data(body.utf8))
        client?.urlProtocolDidFinishLoading(self)
    }

    private func validAlibabaSignature(body: Data) -> Bool {
        guard request.httpMethod == "POST", request.url?.absoluteString == "https://mt.cn-hangzhou.aliyuncs.com/",
              request.value(forHTTPHeaderField: "x-acs-action") == "TranslateGeneral",
              request.value(forHTTPHeaderField: "x-acs-version") == "2018-10-12",
              request.value(forHTTPHeaderField: "host") == "mt.cn-hangzhou.aliyuncs.com",
              request.value(forHTTPHeaderField: "content-type") == "application/x-www-form-urlencoded",
              let date = request.value(forHTTPHeaderField: "x-acs-date"),
              date.range(of: #"^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}Z$"#, options: .regularExpression) != nil,
              let nonce = request.value(forHTTPHeaderField: "x-acs-signature-nonce"), UUID(uuidString: nonce) != nil else { return false }
        let payloadHash = SHA256.hash(data: body).map { String(format: "%02x", $0) }.joined()
        guard request.value(forHTTPHeaderField: "x-acs-content-sha256") == payloadHash else { return false }
        let signedHeaders = "content-type;host;x-acs-action;x-acs-content-sha256;x-acs-date;x-acs-signature-nonce;x-acs-version"
        let canonicalHeaders = "content-type:application/x-www-form-urlencoded\n"
            + "host:mt.cn-hangzhou.aliyuncs.com\n"
            + "x-acs-action:TranslateGeneral\n"
            + "x-acs-content-sha256:\(payloadHash)\n"
            + "x-acs-date:\(date)\n"
            + "x-acs-signature-nonce:\(nonce)\n"
            + "x-acs-version:2018-10-12\n"
        let canonical = "POST\n/\n\n" + canonicalHeaders + "\n" + signedHeaders + "\n" + payloadHash
        let digest = SHA256.hash(data: Data(canonical.utf8)).map { String(format: "%02x", $0) }.joined()
        let signature = HMAC<SHA256>.authenticationCode(for: Data(("ACS3-HMAC-SHA256\n" + digest).utf8),
                                                       using: SymmetricKey(data: Data("test-ak-secret".utf8)))
            .map { String(format: "%02x", $0) }.joined()
        return request.value(forHTTPHeaderField: "Authorization")
            == "ACS3-HMAC-SHA256 Credential=test-ak-id,SignedHeaders=\(signedHeaders),Signature=\(signature)"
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
