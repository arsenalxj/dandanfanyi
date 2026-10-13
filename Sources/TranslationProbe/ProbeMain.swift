import Darwin
import Foundation
import TranslationCore

@MainActor
@main
struct ProbeMain {
    static func main() async {
        let arguments = Array(CommandLine.arguments.dropFirst())
        guard arguments.isEmpty || arguments == ["--self-check"] else {
            fail("用法：translation-probe [--self-check]。凭据仅通过环境变量或终端输入，不接受命令行密钥。", status: 2)
        }

        guard TranslationClient.alibabaSignatureSelfCheck() else {
            fail("阿里云 V3 官方签名向量自检失败；未读取凭据、未发送请求。", status: 1)
        }
        print("阿里云 V3 官方签名向量自检通过（离线，不代表真实接口已验证）。")
        if arguments == ["--self-check"] {
            exit(0)
        }

        let environment = ProcessInfo.processInfo.environment
        let variableNames = ["ALIBABA_CLOUD_ACCESS_KEY_ID", "ALIBABA_CLOUD_ACCESS_KEY_SECRET", "DASHSCOPE_API_KEY"]
        let missing = variableNames.filter { isBlank(environment[$0] ?? "") }
        if !missing.isEmpty && isatty(STDIN_FILENO) != 1 {
            fail("非交互终端缺少凭据：\(missing.joined(separator: "、"))。请设置环境变量，或在本机 Terminal 交互运行探针。", status: 2)
        }

        let accessKeyID = credential("ALIBABA_CLOUD_ACCESS_KEY_ID", prompt: "机器翻译 RAM AccessKey ID（隐藏输入）：", environment: environment)
        let accessKeySecret = credential("ALIBABA_CLOUD_ACCESS_KEY_SECRET", prompt: "机器翻译 AccessKey Secret（隐藏输入）：", environment: environment)
        let qwenKey = credential("DASHSCOPE_API_KEY", prompt: "百炼 API Key（北京，隐藏输入）：", environment: environment)
        let client = TranslationClient()
        print("即将串行发送四次真实翻译请求，消耗账户额度；失败即停止，不重试、不切换服务或模型。")

        do {
            try await run(service: "阿里云机器翻译", direction: "英文 → 中文", requestedModel: nil) {
                try await client.translateWithAlibaba("Hello, world!", to: .chinese, accessKeyID: accessKeyID, accessKeySecret: accessKeySecret)
            }
            try await run(service: "阿里云机器翻译", direction: "中文 → 英文", requestedModel: nil) {
                try await client.translateWithAlibaba("你好，世界！", to: .english, accessKeyID: accessKeyID, accessKeySecret: accessKeySecret)
            }
            try await run(service: "Qwen", direction: "英文 → 中文", requestedModel: "qwen-mt-flash") {
                try await client.translateWithQwen("Hello, world!", to: .chinese, apiKey: qwenKey)
            }
            try await run(service: "Qwen", direction: "中文 → 英文", requestedModel: "qwen-mt-flash") {
                try await client.translateWithQwen("你好，世界！", to: .english, apiKey: qwenKey)
            }
        } catch {
            fail("探针已停止：\(error.localizedDescription)", status: 1)
        }

        print("四次真实请求均满足接口返回合同。退出码 0 不代表人工语义检查已通过。")
        print("请人工核对两服务的中文结果是否表达“你好，世界”，英文结果是否表达“Hello, world”；确认目标语言与语义均正确后，才可继续开发应用界面。")
        exit(0)
    }

    private static func isBlank(_ value: String) -> Bool {
        value.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    private static func credential(
        _ variable: String,
        prompt: String,
        environment: [String: String]
    ) -> String {
        if let value = environment[variable], !isBlank(value) {
            return value
        }
        guard isatty(STDIN_FILENO) == 1 else {
            fail("无法交互读取凭据：\(variable)。请在本机 Terminal 输入或设置该环境变量。", status: 2)
        }

        let value: String?
        if let buffer = getpass(prompt) {
            value = String(validatingCString: buffer)
            // getpass 使用静态缓冲区；复制后立即擦除其中的凭据。
            memset(buffer, 0, strlen(buffer))
        } else {
            value = nil
        }
        guard let value, !isBlank(value) else {
            fail("凭据未输入或输入已结束：\(variable)。未发送请求。", status: 2)
        }
        return value
    }

    private static func run(
        service: String,
        direction: String,
        requestedModel: String?,
        request: () async throws -> TranslationResult
    ) async throws {
        let clock = ContinuousClock()
        let start = clock.now
        let result: TranslationResult
        do {
            result = try await request()
        } catch {
            // 不打印请求、响应原文或凭据；错误说明由共享客户端脱敏。
            FileHandle.standardError.write(Data("\(service) · \(direction) 失败。\n".utf8))
            throw error
        }
        let elapsed = start.duration(to: clock.now).components
        let seconds = Double(elapsed.seconds) + Double(elapsed.attoseconds) / 1e18
        let model = requestedModel.map { " · 请求 model=\($0) · 响应 model=\(result.responseModel ?? "未返回")" } ?? ""
        print("\(service) · \(direction) · HTTP \(result.httpStatus) · \(String(format: "%.3f", seconds)) 秒\(model)")
        let sample = String(result.text.prefix(160))
        print("样例译文：\(sample)\(result.text.count > 160 ? "…" : "")")
    }

    private static func fail(_ message: String, status: Int32) -> Never {
        FileHandle.standardError.write(Data("\(message)\n".utf8))
        exit(status)
    }
}
