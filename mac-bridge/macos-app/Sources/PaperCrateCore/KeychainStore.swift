import Foundation
import Security

public protocol SecretBackingStore: AnyObject {
    func load() -> String?
    func save(_ value: String) -> Bool
    func delete() -> Bool
}

public final class KeychainStore: SecretBackingStore {
    private let service: String
    private let account: String

    public init(service: String = "com.papercrate.mac", account: String = "ncm_cookie") {
        self.service = service
        self.account = account
    }

    public func load() -> String? {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account,
            kSecReturnData as String: true,
            kSecMatchLimit as String: kSecMatchLimitOne
        ]
        var result: AnyObject?
        let status = SecItemCopyMatching(query as CFDictionary, &result)
        guard status == errSecSuccess,
              let data = result as? Data,
              let str = String(data: data, encoding: .utf8) else {
            return nil
        }
        return str
    }

    public func save(_ value: String) -> Bool {
        guard let data = value.data(using: .utf8) else { return false }
        let baseQuery: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account
        ]
        let attrs: [String: Any] = [
            kSecValueData as String: data,
            kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlock
        ]
        let updateStatus = SecItemUpdate(baseQuery as CFDictionary, attrs as CFDictionary)
        if updateStatus == errSecSuccess {
            return true
        }
        if updateStatus != errSecItemNotFound {
            _ = SecItemDelete(baseQuery as CFDictionary)
        }
        var addQuery = baseQuery
        addQuery[kSecValueData as String] = data
        addQuery[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlock
        return SecItemAdd(addQuery as CFDictionary, nil) == errSecSuccess
    }

    public func delete() -> Bool {
        let query: [String: Any] = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrService as String: service,
            kSecAttrAccount as String: account
        ]
        let status = SecItemDelete(query as CFDictionary)
        return status == errSecSuccess || status == errSecItemNotFound
    }

    public static func migrateLegacyCookieIfNeeded(
        store: SecretBackingStore,
        legacyFiles: [URL],
        markerFile: URL
    ) -> Bool {
        let fm = FileManager.default
        if fm.fileExists(atPath: markerFile.path) {
            return false
        }
        if let existing = store.load(), !existing.isEmpty {
            try? "existing\n".write(to: markerFile, atomically: true, encoding: .utf8)
            return false
        }
        for url in legacyFiles {
            guard fm.fileExists(atPath: url.path),
                  let data = try? Data(contentsOf: url),
                  let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
                  let cookie = json["cookie"] as? String,
                  !cookie.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else {
                continue
            }
            if store.save(cookie) {
                try? fm.createDirectory(at: markerFile.deletingLastPathComponent(), withIntermediateDirectories: true)
                try? "migrated\n".write(to: markerFile, atomically: true, encoding: .utf8)
                return true
            }
        }
        return false
    }
}
