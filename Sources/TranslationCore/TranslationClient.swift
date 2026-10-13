import CryptoKit
import Foundation

public enum TargetLanguage: String, CaseIterable, Sendable {
    case chinese = "zh"
    case english = "en"
}

public struct TranslationResult: Sendable {
    public let text: String
    public let httpStatus: Int
    public let responseModel: String?
}

public struct TranslationError: LocalizedError, Sendable {
    public let service: String
    public let httpStatus: Int?
    public let code: String?
    public let message: String

    public var errorDescription: String? {
        var details = [service]
        if let httpStatus { details.append("HTTP \(httpStatus)") }
        if let code { details.append("错误码 \(code)") }
        return details.joined(separator: " · ") + "：" + message
    }
}

public actor TranslationClient {
    private var session: URLSession?

    public init(session: URLSession? = nil) {
        self.session = session
    }

    public nonisolated static func alibabaSignatureSelfCheck() -> Bool {
        let headers = [
            "host": "ecs.cn-shanghai.aliyuncs.com",
            "x-acs-action": "RunInstances", "x-acs-version": "2014-05-26",
            "x-acs-date": "2023-10-26T10:22:32Z",
            "x-acs-signature-nonce": "3156853299f313e23d1673dc12e1703d",
            "x-acs-content-sha256": sha256(Data())
        ]
        let signed = alibabaAuthorization(
            headers: headers,
            canonicalQuery: "ImageId=win2019_1809_x64_dtc_zh-cn_40G_alibase_20230811.vhd&RegionId=cn-shanghai",
            accessKeyID: "YourAccessKeyId", accessKeySecret: "YourAccessKeySecret"
        )
        return signed.canonicalHash == "7ea06492da5221eba5297e897ce16e55f964061054b7695beedaac1145b1e259"
            && signed.signature == "06563a9e1b43f5dfe96b81484da74bceab24a1d853912eee15083a6f0f3283c0"
    }

    private nonisolated static func sha256(_ data: Data) -> String {
        SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
    }

    private nonisolated static func alibabaAuthorization(
        headers: [String: String], canonicalQuery: String = "",
        accessKeyID: String, accessKeySecret: String
    ) -> (authorization: String, signature: String, canonicalHash: String) {
        let names = headers.keys.sorted()
        let signedHeaders = names.joined(separator: ";")
        let canonicalHeaders = names.map { "\($0):\(headers[$0]!)\n" }.joined()
        let canonicalRequest = "POST\n/\n\(canonicalQuery)\n\(canonicalHeaders)\n\(signedHeaders)\n\(headers["x-acs-content-sha256"]!)"
        let canonicalHash = sha256(Data(canonicalRequest.utf8))
        let signature = HMAC<SHA256>.authenticationCode(
            for: Data(("ACS3-HMAC-SHA256\n" + canonicalHash).utf8),
            using: SymmetricKey(data: Data(accessKeySecret.utf8))
        ).map { String(format: "%02x", $0) }.joined()
        return ("ACS3-HMAC-SHA256 Credential=\(accessKeyID),SignedHeaders=\(signedHeaders),Signature=\(signature)",
                signature, canonicalHash)
    }

    public func translateWithAlibaba(
        _ text: String, to target: TargetLanguage, accessKeyID: String, accessKeySecret: String
    ) async throws -> TranslationResult {
        let service = "阿里云机器翻译"
        try validate(text: text, credentials: [accessKeyID, accessKeySecret], service: service)
        guard text.utf16.count <= 5000 else {
            throw failure(service, message: "阿里云单次最多 5000 个 UTF-16 单元，请缩短原文")
        }
        let fields = [("FormatType", "text"), ("SourceLanguage", "auto"),
                      ("TargetLanguage", target.rawValue), ("SourceText", text), ("Scene", "general")]
        let body = Data(fields.map { "\($0.0)=\(Self.formEncode($0.1))" }.joined(separator: "&").utf8)
        let formatter = ISO8601DateFormatter()
        formatter.formatOptions = [.withInternetDateTime]
        formatter.timeZone = TimeZone(secondsFromGMT: 0)
        let headers = [
            "host": "mt.cn-hangzhou.aliyuncs.com",
            "content-type": "application/x-www-form-urlencoded",
            "x-acs-action": "TranslateGeneral", "x-acs-version": "2018-10-12",
            "x-acs-date": formatter.string(from: Date()),
            "x-acs-signature-nonce": UUID().uuidString,
            "x-acs-content-sha256": Self.sha256(body)
        ]
        let signed = Self.alibabaAuthorization(headers: headers, accessKeyID: accessKeyID, accessKeySecret: accessKeySecret)
        var request = URLRequest(url: URL(string: "https://mt.cn-hangzhou.aliyuncs.com/")!)
        request.httpMethod = "POST"
        request.httpBody = body
        for (name, value) in headers { request.setValue(value, forHTTPHeaderField: name) }
        request.setValue(signed.authorization, forHTTPHeaderField: "Authorization")
        let (data, status) = try await send(request, service: service)
        let response: AlibabaResponse
        do { response = try JSONDecoder().decode(AlibabaResponse.self, from: data) }
        catch {
            throw failure(service, status: status, message: (200..<300).contains(status)
                          ? "服务返回无效 JSON，请手动重试" : httpMessage(status))
        }
        guard (200..<300).contains(status), response.code?.value == "200" else {
            throw serviceFailure(service, status: status, code: response.code?.value,
                                 message: response.message,
                                 privateValues: [text, accessKeyID, accessKeySecret, signed.authorization, signed.signature])
        }
        guard let translated = response.data?.translated,
              !translated.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            throw failure(service, status: status, code: response.code?.value, message: "服务未返回有效译文，请手动重试")
        }
        return TranslationResult(text: translated, httpStatus: status, responseModel: nil)
    }

    public func translateWithQwen(
        _ text: String, to target: TargetLanguage, apiKey: String
    ) async throws -> TranslationResult {
        let service = "Qwen-MT-Flash"
        try validate(text: text, credentials: [apiKey], service: service)
        var request = URLRequest(url: URL(string: "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions")!)
        request.httpMethod = "POST"
        request.setValue("Bearer " + apiKey, forHTTPHeaderField: "Authorization")
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.httpBody = try JSONEncoder().encode(QwenRequest(
            messages: [.init(role: "user", content: text)],
            translationOptions: .init(sourceLanguage: "auto", targetLanguage: target == .chinese ? "Chinese" : "English")
        ))
        let (data, status) = try await send(request, service: service)
        let response: QwenResponse
        do { response = try JSONDecoder().decode(QwenResponse.self, from: data) }
        catch {
            throw failure(service, status: status, message: (200..<300).contains(status)
                          ? "服务返回无效 JSON，请手动重试" : httpMessage(status))
        }
        if let error = response.error {
            throw serviceFailure(service, status: status, code: error.code?.value,
                                 message: error.message, privateValues: [text, apiKey, "Bearer " + apiKey])
        }
        guard (200..<300).contains(status) else {
            throw serviceFailure(service, status: status, code: response.code?.value,
                                 message: response.message, privateValues: [text, apiKey, "Bearer " + apiKey])
        }
        guard let choice = response.choices?.first else {
            throw failure(service, status: status, message: "服务未返回有效译文，请手动重试")
        }
        guard choice.finishReason == "stop" else {
            throw failure(service, status: status, message: "译文未完整返回，请缩短文本后手动重试")
        }
        guard let translated = choice.message?.content,
              !translated.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            throw failure(service, status: status, message: "服务未返回有效译文，请手动重试")
        }
        return TranslationResult(text: translated, httpStatus: status, responseModel: response.model)
    }

    private func validate(text: String, credentials: [String], service: String) throws {
        guard !text.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
            throw failure(service, message: "请输入需要翻译的原文")
        }
        guard credentials.allSatisfy({ !$0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty }) else {
            throw failure(service, message: "缺少本服务凭据，请配置后再翻译")
        }
    }

    private func send(_ request: URLRequest, service: String) async throws -> (Data, Int) {
        if session == nil {
            let configuration = URLSessionConfiguration.ephemeral
            configuration.urlCache = nil
            configuration.requestCachePolicy = .reloadIgnoringLocalCacheData
            configuration.timeoutIntervalForRequest = 15
            configuration.timeoutIntervalForResource = 30
            configuration.waitsForConnectivity = false
            session = URLSession(configuration: configuration)
        }
        do {
            let (data, response) = try await session!.data(for: request)
            guard let response = response as? HTTPURLResponse else {
                throw failure(service, message: "未收到 HTTP 响应，请检查网络后手动重试")
            }
            return (data, response.statusCode)
        } catch let error as TranslationError {
            throw error
        } catch let error as URLError {
            if error.code == .timedOut {
                throw failure(service, message: "请求超时，请手动重试")
            }
            if error.code == .cancelled { throw failure(service, message: "请求已取消") }
            throw failure(service, message: "网络请求失败，请检查网络连接后手动重试")
        } catch is CancellationError {
            throw failure(service, message: "请求已取消")
        } catch {
            throw failure(service, message: "网络请求失败，请检查网络连接后手动重试")
        }
    }

    private func failure(_ service: String, status: Int? = nil, code: String? = nil, message: String) -> TranslationError {
        TranslationError(service: service, httpStatus: status, code: code, message: message)
    }

    private func httpMessage(_ status: Int) -> String {
        switch status {
        case 401: "认证失败，请检查本服务凭据"
        case 403: "无调用权限，请检查服务开通状态和账户权限"
        case 429: "请求过于频繁，请稍后手动重试"
        default: "服务请求失败，请检查账户状态或稍后手动重试"
        }
    }

    private func serviceFailure(_ service: String, status: Int, code: String?, message: String?, privateValues: [String]) -> TranslationError {
        let normalized = code?.lowercased() ?? ""
        let explanation: String
        switch normalized {
        case "10001": explanation = "请求超时，请手动重试"
        case "10008": explanation = "文本长度超出限制，请缩短原文后手动重试"
        case "10009", "10011": explanation = "无调用权限，请检查阿里云机器翻译服务和 RAM 权限"
        case "10010": explanation = "机器翻译服务未开通，请在阿里云控制台开通通用版"
        case "signaturedoesnotmatch": explanation = "阿里云签名错误，请检查 AccessKey ID 与 Secret 是否配套"
        case let value where value.hasPrefix("invalidaccesskeyid"):
            explanation = "阿里云认证失败，请检查 AccessKey ID 和 Secret"
        case let value where value.hasPrefix("forbidden"):
            explanation = "无调用权限，请检查阿里云服务开通状态和 RAM 权限"
        case "10013", "arrearage", "insufficient_quota", "insufficientquota": explanation = "账户余额或额度不足，请充值或检查账户额度"
        case "rate_limit_exceeded": explanation = "请求过于频繁，请稍后手动重试"
        case let value where value.hasPrefix("throttling"):
            explanation = "请求过于频繁，请稍后手动重试"
        case "invalid_api_key", "invalidapikey", "authenticationerror": explanation = "认证失败，请检查中国内地百炼 API Key"
        case "accessdenied", "permissiondenied", "permission_denied": explanation = "无调用权限，请检查百炼账户和模型权限"
        case "modelnotfound", "model_not_found", "invalidmodel": explanation = "qwen-mt-flash 不可用，请检查该模型的地域和调用权限，不会自动换模型"
        case "invalidparameter", "invalid_parameter", "context_length_exceeded": explanation = "请求参数或文本长度不被服务接受，请缩短文本后手动重试"
        default: explanation = httpMessage(status)
        }
        let safeMessage = Self.sanitize(message ?? "", privateValues: privateValues)
        let safeCode = code.map { Self.sanitize($0, privateValues: privateValues) }
        return failure(service, status: status, code: safeCode,
                       message: explanation + (safeMessage.isEmpty ? "" : "；服务说明：" + safeMessage))
    }

    private nonisolated static func sanitize(_ value: String, privateValues: [String]) -> String {
        var result = value
        var redactions: [String] = []
        for privateValue in privateValues where !privateValue.isEmpty {
            let fragments = [privateValue] + privateValue.components(separatedBy: .newlines)
            // 纯空白片段（如单个空格行）会把服务说明中的全部空格替换掉，必须跳过。
            for fragment in fragments where !fragment.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
                redactions.append(fragment)
                redactions.append(formEncode(fragment))
                if let data = try? JSONEncoder().encode(fragment), let json = String(data: data, encoding: .utf8) {
                    redactions.append(String(json.dropFirst().dropLast()))
                }
            }
        }
        for secret in Set(redactions).sorted(by: { $0.count > $1.count }) {
            result = result.replacingOccurrences(of: secret, with: "[已脱敏]", options: .caseInsensitive)
        }
        result = result.replacingOccurrences(of: #"(?i)(authorization\s*[:=]\s*|bearer\s+)[^\s,;\"}]+"#,
                                             with: "[已脱敏]", options: .regularExpression)
        return String(result.prefix(300))
    }

    private nonisolated static func formEncode(_ value: String) -> String {
        var result = ""
        for byte in value.utf8 {
            switch byte {
            case 65...90, 97...122, 48...57, 45, 46, 95, 126:
                result.append(Character(UnicodeScalar(byte)))
            default:
                result += String(format: "%%%02X", byte)
            }
        }
        return result
    }
}

private struct ServiceCode: Decodable {
    let value: String
    init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if let string = try? container.decode(String.self) { value = string }
        else { value = String(try container.decode(Int.self)) }
    }
}

private struct AlibabaResponse: Decodable {
    struct Result: Decodable {
        let translated: String?
        enum CodingKeys: String, CodingKey { case translated = "Translated" }
    }
    let code: ServiceCode?
    let message: String?
    let data: Result?
    enum CodingKeys: String, CodingKey { case code = "Code", message = "Message", data = "Data" }
}

private struct QwenRequest: Encodable {
    struct Message: Encodable { let role: String; let content: String }
    struct Options: Encodable {
        let sourceLanguage: String
        let targetLanguage: String
        enum CodingKeys: String, CodingKey { case sourceLanguage = "source_lang", targetLanguage = "target_lang" }
    }
    let model = "qwen-mt-flash"
    let messages: [Message]
    let translationOptions: Options
    let stream = false
    enum CodingKeys: String, CodingKey { case model, messages, translationOptions = "translation_options", stream }
}

private struct QwenResponse: Decodable {
    struct ServiceError: Decodable { let code: ServiceCode?; let message: String? }
    struct Choice: Decodable {
        struct Message: Decodable { let content: String? }
        let message: Message?
        let finishReason: String?
        enum CodingKeys: String, CodingKey { case message, finishReason = "finish_reason" }
    }
    let model: String?
    let choices: [Choice]?
    let error: ServiceError?
    let code: ServiceCode?
    let message: String?
}
