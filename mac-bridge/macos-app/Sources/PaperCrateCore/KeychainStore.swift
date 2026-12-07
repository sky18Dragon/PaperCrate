import Darwin
import Foundation
import Security

public protocol SecretBackingStore: AnyObject {
    func load() -> String?
    func save(_ value: String) -> Bool
    func delete() -> Bool
}

/// Atomic 0600 JSON credential store used for locally ad-hoc signed builds so
/// re-packaging never triggers macOS Keychain password prompts.
public final class FileSecretStore: SecretBackingStore {
    public let fileURL: URL

    public init(fileURL: URL) {
        self.fileURL = fileURL
    }

    public func load() -> String? {
        let fm = FileManager.default
        guard fm.fileExists(atPath: fileURL.path),
              let data = try? Data(contentsOf: fileURL),
              let json = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
              let raw = json["cookie"] as? String else {
            return nil
        }
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        return trimmed.isEmpty ? nil : trimmed
    }

    public func save(_ value: String) -> Bool {
        let dir = fileURL.deletingLastPathComponent()
        let fm = FileManager.default
        do {
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
            let payload = try JSONSerialization.data(withJSONObject: ["cookie": value])
            let tmpURL = dir.appendingPathComponent(".cookie.\(UUID().uuidString).tmp")
            let fd = Darwin.open(tmpURL.path, O_WRONLY | O_CREAT | O_EXCL, 0o600)
            guard fd >= 0 else { return false }
            let written: Bool = payload.withUnsafeBytes { rawBuf in
                guard let base = rawBuf.baseAddress else { return false }
                var offset = 0
                while offset < payload.count {
                    let n = Darwin.write(fd, base.advanced(by: offset), payload.count - offset)
                    if n <= 0 { return false }
                    offset += n
                }
                return true
            }
            _ = Darwin.fchmod(fd, 0o600)
            Darwin.close(fd)
            guard written, Darwin.rename(tmpURL.path, fileURL.path) == 0 else {
                _ = Darwin.unlink(tmpURL.path)
                return false
            }
            _ = Darwin.chmod(fileURL.path, 0o600)
            return true
        } catch {
            return false
        }
    }

    public func delete() -> Bool {
        let fm = FileManager.default
        guard fm.fileExists(atPath: fileURL.path) else { return true }
        do {
            try fm.removeItem(at: fileURL)
            return true
        } catch {
            return false
        }
    }
}

public final class KeychainStore: SecretBackingStore {
    private let service: String
    private let account: String

    public init(service: String = "com.papercrate.mac", account: String = "ncm_cookie") {
        self.service = service
        self.account = account
    }

    public static func hasCertificateCodeSignature() -> Bool {
        var selfCode: SecCode?
        guard SecCodeCopySelf(SecCSFlags(), &selfCode) == errSecSuccess,
              let code = selfCode else {
            return false
        }
        var staticCode: SecStaticCode?
        guard SecCodeCopyStaticCode(code, SecCSFlags(), &staticCode) == errSecSuccess,
              let sCode = staticCode else {
            return false
        }
        var infoCF: CFDictionary?
        guard SecCodeCopySigningInformation(sCode, SecCSFlags(rawValue: kSecCSSigningInformation), &infoCF) == errSecSuccess,
              let info = infoCF as? [String: Any] else {
            return false
        }
        let flags = (info[kSecCodeInfoFlags as String] as? UInt32) ?? 0
        if (flags & SecCodeSignatureFlags.adhoc.rawValue) != 0 {
            return false
        }
        let certs = info[kSecCodeInfoCertificates as String] as? [Any]
        return certs != nil && !(certs?.isEmpty ?? true)
    }

    public static func defaultStore(
        paths: AppPaths,
        env: [String: String] = ProcessInfo.processInfo.environment
    ) -> SecretBackingStore {
        let mode = env["PAPERCRATE_CREDENTIAL_BACKEND"]?.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        if mode == "file" {
            return FileSecretStore(fileURL: paths.localCookieFile)
        }
        if mode == "keychain" {
            return KeychainStore()
        }
        if hasCertificateCodeSignature() {
            return KeychainStore()
        }
        return FileSecretStore(fileURL: paths.localCookieFile)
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
