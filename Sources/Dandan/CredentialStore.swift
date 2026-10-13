import Foundation
import Security

struct APICredentials: Codable, Sendable, Equatable {
    var alibabaAccessKeyID = ""
    var alibabaAccessKeySecret = ""
    var qwenAPIKey = ""

    var isEmpty: Bool {
        [alibabaAccessKeyID, alibabaAccessKeySecret, qwenAPIKey].allSatisfy {
            $0.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        }
    }
}

actor CredentialStore {
    private let service: String
    private let account: String

    // 单独的 service/account 仅供隔离冒烟；正式 app 使用固定默认值。
    init(service: String = "local.dandan.translator", account: String = "api-credentials") {
        self.service = service
        self.account = account
    }

    private var query: [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: account,
         kSecAttrSynchronizable as String: false]
    }

    func load() throws -> APICredentials? {
        var attributes = query
        attributes[kSecReturnData as String] = true
        attributes[kSecMatchLimit as String] = kSecMatchLimitOne
        var item: CFTypeRef?
        let status = SecItemCopyMatching(attributes as CFDictionary, &item)
        if status == errSecItemNotFound { return nil }
        guard status == errSecSuccess else { throw StoreError.status(status) }
        guard let data = item as? Data,
              let credentials = try? JSONDecoder().decode(APICredentials.self, from: data) else {
            throw StoreError.invalidData
        }
        return credentials
    }

    func save(_ credentials: APICredentials) throws {
        let data = try JSONEncoder().encode(credentials)
        let update = [kSecValueData as String: data] as CFDictionary
        let status = SecItemUpdate(query as CFDictionary, update)
        if status == errSecItemNotFound {
            var attributes = query
            attributes[kSecValueData as String] = data
            let addStatus = SecItemAdd(attributes as CFDictionary, nil)
            guard addStatus == errSecSuccess else { throw StoreError.status(addStatus) }
        } else if status != errSecSuccess {
            throw StoreError.status(status)
        }
    }

    private enum StoreError: LocalizedError {
        case status(OSStatus)
        case invalidData

        var errorDescription: String? {
            switch self {
            case .status(let code):
                let explanation = SecCopyErrorMessageString(code, nil) as String? ?? "操作失败"
                return "钥匙串操作失败（错误码 \(code)）：\(explanation)。请检查本机钥匙串是否解锁及授权。"
            case .invalidData:
                return "钥匙串中的凭据格式无效，未将其当作空配置。请检查钥匙串中的蛋蛋翻译项目。"
            }
        }
    }
}
