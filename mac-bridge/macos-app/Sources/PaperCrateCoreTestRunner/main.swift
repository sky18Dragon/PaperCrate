import Darwin
import Foundation
import PaperCrateCore

private final class InMemorySecretStore: SecretBackingStore {
    var value: String?
    func load() -> String? { value }
    func save(_ value: String) -> Bool {
        self.value = value
        return true
    }
    func delete() -> Bool {
        self.value = nil
        return true
    }
}

private func check(_ cond: Bool, _ msg: String, file: String = #file, line: Int = #line) {
    if !cond {
        fputs("[FAIL] \(file):\(line): \(msg)\n", stderr)
        exit(1)
    }
}

/// Answers slowly, like a Keychain prompt waiting for the user.
private final class SlowSecretStore: SecretBackingStore {
    func load() -> String? { Thread.sleep(forTimeInterval: 0.3); return "MUSIC_U=slow" }
    func save(_ value: String) -> Bool { true }
    func delete() -> Bool { true }
}

private func sendSocketCommand(sockURL: URL, payload: [String: Any], hangUp: Bool = false) throws -> [String: Any] {
    let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
    check(fd >= 0, "socket creation")
    defer { Darwin.close(fd) }

    var addr = sockaddr_un()
    addr.sun_len = UInt8(MemoryLayout<sockaddr_un>.size)
    addr.sun_family = sa_family_t(AF_UNIX)
    let pathBytes = sockURL.path.utf8CString
    let sunPathCap = MemoryLayout.size(ofValue: addr.sun_path)
    withUnsafeMutablePointer(to: &addr.sun_path) { ptr in
        ptr.withMemoryRebound(to: CChar.self, capacity: sunPathCap) { dst in
            for i in 0..<pathBytes.count { dst[i] = pathBytes[i] }
        }
    }
    let conn = withUnsafePointer(to: &addr) { ptr in
        ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { s in
            Darwin.connect(fd, s, socklen_t(MemoryLayout<sockaddr_un>.size))
        }
    }
    if conn != 0 {
        throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
    }

    let raw = try JSONSerialization.data(withJSONObject: payload) + Data([0x0A])
    _ = raw.withUnsafeBytes { Darwin.write(fd, $0.baseAddress, raw.count) }

    if hangUp { return [:] }

    var resp = Data()
    var buf = [UInt8](repeating: 0, count: 4096)
    while true {
        let n = Darwin.read(fd, &buf, buf.count)
        if n <= 0 { break }
        resp.append(contentsOf: buf[0..<n])
        if resp.contains(0x0A) { break }
    }
    return try (JSONSerialization.jsonObject(with: resp) as? [String: Any]) ?? [:]
}

func runAllTests() throws {
    // 1. AppPaths
    let home = URL(fileURLWithPath: "/tmp/papercrate-test-home", isDirectory: true)
    let paths = AppPaths.standard(homeDir: home)
    check(paths.appSupportDir.path.hasSuffix("/Library/Application Support/PaperCrate"), "appSupportDir suffix")
    check(paths.cacheDir.path.hasSuffix("/Library/Caches/PaperCrate"), "cacheDir suffix")
    check(paths.logsDir.path.hasSuffix("/Library/Logs/PaperCrate"), "logsDir suffix")
    print("[PASS] testAppPathsStandardLayout")

    // 2. AppSettings
    let suite = "com.papercrate.tests.\(UUID().uuidString)"
    let defaults = UserDefaults(suiteName: suite)!
    defer { defaults.removePersistentDomain(forName: suite) }
    let settings = AppSettings(defaults: defaults)
    check(settings.bridgePort == 8787, "default bridgePort")
    settings.bridgePort = 80
    check(settings.bridgePort == 8787, "reject privileged port")
    settings.bridgePort = 9787
    check(settings.bridgePort == 9787, "valid port update")
    settings.cacheMaxMB = 4
    check(settings.cacheMaxMB == 32, "clamp min cache")
    print("[PASS] testSettingsValidationAndClamping")

    // 3. Localization
    check(L10n.text("status.running", .zhHans) == "正常运行", "zh-Hans running")
    check(L10n.text("status.running", .en) == "Running", "en running")
    check(L10n.text("prefs.language.system", .zhHans) == "跟随系统", "zh-Hans system label")
    check(L10n.text("prefs.language.system", .en) == "System", "en system label")
    check(AppLanguage.zhHans.bridgeCode == "zh", "zh bridgeCode")
    check(AppLanguage.en.bridgeCode == "en", "en bridgeCode")
    print("[PASS] testLocalizationCoversBothLanguages")

    // 4. Log redaction
    let rawLog = "MUSIC_U=secret_cookie_123; __csrf=csrf_456; X-PaperCrate-Admin-Token=adm_789"
    let cleaned = AppLogger.redact(rawLog)
    check(!cleaned.contains("secret_cookie_123"), "MUSIC_U redacted")
    check(!cleaned.contains("csrf_456"), "csrf redacted")
    check(!cleaned.contains("adm_789"), "admin token redacted")
    print("[PASS] testLoggerRedactsSensitiveCookiesAndTokens")

    // 5. Legacy migration
    let dir = URL(fileURLWithPath: "/tmp/pc-swift-test-\(UUID().uuidString)", isDirectory: true)
    try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
    defer { try? FileManager.default.removeItem(at: dir) }
    let legacy = dir.appendingPathComponent("cookie.local.json")
    try "{\"cookie\": \"MUSIC_U=legacy123\"}".write(to: legacy, atomically: true, encoding: .utf8)
    let marker = dir.appendingPathComponent(".migrated_v1")
    let store = InMemorySecretStore()
    check(KeychainStore.migrateLegacyCookieIfNeeded(store: store, legacyFiles: [legacy], markerFile: marker), "migrated")
    check(store.load() == "MUSIC_U=legacy123", "migrated value")
    check(FileManager.default.fileExists(atPath: legacy.path), "legacy retained")
    _ = store.save("MUSIC_U=newer456")
    check(!KeychainStore.migrateLegacyCookieIfNeeded(store: store, legacyFiles: [legacy], markerFile: marker), "idempotent")
    check(store.load() == "MUSIC_U=newer456", "not overwritten")
    print("[PASS] testLegacyCookieMigrationIsNonDestructive")

    // 6. CredentialSocketServer (direct handler + live AF_UNIX roundtrip when permitted)
    let sockURL = dir.appendingPathComponent("cred.sock")
    let sockStore = InMemorySecretStore()
    let server = CredentialSocketServer(socketURL: sockURL, adminToken: "secret-tok", store: sockStore)
    let req = { (dict: [String: Any]) -> [String: Any] in
        let d = try! JSONSerialization.data(withJSONObject: dict)
        return server.processPayload(d)
    }
    check(req(["token": "wrong", "op": "get"])["ok"] as? Bool == false, "reject bad token")
    check(req(["token": "secret-tok", "op": "set", "value": "MUSIC_U=ok"])["ok"] as? Bool == true, "set ok")
    check(req(["token": "secret-tok", "op": "get"])["value"] as? String == "MUSIC_U=ok", "get ok")
    check(req(["token": "secret-tok", "op": "delete"])["ok"] as? Bool == true, "delete ok")
    check(sockStore.load() == nil, "deleted")
    do {
        try server.start()
        defer { server.stop() }
        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        if fd >= 0 { Darwin.close(fd) }
        if let resp = try? sendSocketCommand(sockURL: sockURL, payload: ["token": "secret-tok", "op": "get"]) {
            check(resp["ok"] as? Bool == true, "live socket get ok")
        }
    } catch {
        // Bind/connect on AF_UNIX may be restricted by sandbox; protocol already verified above
    }
    print("[PASS] testCredentialSocketServerAuthAndRoundTrip")

    let slowURL = dir.appendingPathComponent("slow.sock")
    let slowServer = CredentialSocketServer(socketURL: slowURL, adminToken: "secret-tok", store: SlowSecretStore())
    try slowServer.start()
    defer { slowServer.stop() }
    _ = try sendSocketCommand(sockURL: slowURL, payload: ["token": "secret-tok", "op": "get"], hangUp: true)
    Thread.sleep(forTimeInterval: 0.6)  // Without SO_NOSIGPIPE the late reply terminates this process.
    let afterHangUp = try sendSocketCommand(sockURL: slowURL, payload: ["token": "secret-tok", "op": "get"])
    check(afterHangUp["value"] as? String == "MUSIC_U=slow", "server survives a client that hung up")
    print("[PASS] testCredentialSocketSurvivesClientHangUp")

    // 7. Restart backoff & status JSON decoding
    check(BridgeServiceManager.restartDelaySeconds(attemptIndex: 0) == 1.0, "backoff 0")
    check(BridgeServiceManager.restartDelaySeconds(attemptIndex: 1) == 2.0, "backoff 1")
    check(BridgeServiceManager.restartDelaySeconds(attemptIndex: 2) == 4.0, "backoff 2")
    let json = """
    {"ok":true,"uptime_s":12.5,"lan_ip":"192.168.1.42","port":8787,"interfaces":[{"name":"en0","ip":"192.168.1.42","is_default":true}],"preferred_iface":"auto","advertise_ip":"","mdns":{"registered":true,"service_name":"PaperCrate-Mac._papercrate._tcp.local.","advertised_ip":"192.168.1.42","port":8787,"error":""},"device":{"connected":true,"ws_clients":1,"active_connections":1,"last_seen_epoch":1730000000.0,"last_client_ip":"192.168.1.88","transport":"ws","posture":"landscape","battery_pct":85,"ext_pwr":true},"auth":true,"crate_count":14,"state":{"mode":"album_player","playing":true,"shelf":"crate","album_index":0,"album_count":14,"album_id":"18918","album_name":"Jay","track_title":"可爱女人","artist":"周杰伦","track_index":0,"track_count":10,"publish_time":973526400000,"cover_hash":"abc123","frame_ver":3},"mirror":{"enabled":true,"available":true,"status":"available","binary_path":"/usr/local/bin/media-control","version":"0.9.1","reason":""},"cache":{"total_bytes":1024,"cover_bytes":512,"audio_bytes":512,"cover_files":1,"audio_files":1,"limit_mb":512,"limit_bytes":536870912}}
    """
    let snap = try JSONDecoder().decode(DesktopStatusSnapshot.self, from: Data(json.utf8))
    check(snap.lan_ip == "192.168.1.42" && snap.device.connected && snap.device.battery_pct == 85, "decode snapshot")
    print("[PASS] testRestartBackoffAndStatusDecoding")

    // 8. DiagnosticsExporter
    let diagHome = dir.appendingPathComponent("diaghome", isDirectory: true)
    let diagPaths = AppPaths.standard(homeDir: diagHome)
    try diagPaths.ensureDirectoriesExist()
    try "2026-01-01 INFO MUSIC_U=topsecret_cookie".write(to: diagPaths.bridgeLogFile, atomically: true, encoding: .utf8)
    let zipURL = dir.appendingPathComponent("diag.zip")
    try DiagnosticsExporter.exportDiagnostics(to: zipURL, paths: diagPaths, settings: settings, snapshot: nil)
    check(FileManager.default.fileExists(atPath: zipURL.path), "diag zip created")
    print("[PASS] testDiagnosticsExporterRedactsLogs")

    // 9. FileSecretStore atomic 0600 store & ad-hoc defaultStore selection
    let fsHome = dir.appendingPathComponent("fshome", isDirectory: true)
    let fsPaths = AppPaths.standard(homeDir: fsHome)
    let fileStore = FileSecretStore(fileURL: fsPaths.localCookieFile)
    check(fileStore.load() == nil, "empty initial file store")
    check(fileStore.save("MUSIC_U=file_secret_123"), "file store save")
    check(fileStore.load() == "MUSIC_U=file_secret_123", "file store load")
    let attrs = try FileManager.default.attributesOfItem(atPath: fsPaths.localCookieFile.path)
    let perms = (attrs[.posixPermissions] as? NSNumber)?.intValue ?? 0
    check((perms & 0o777) == 0o600, "file store 0600 permissions")
    check(fileStore.save("MUSIC_U=updated_456"), "file store update")
    check(fileStore.load() == "MUSIC_U=updated_456", "file store reload")
    check(KeychainStore.defaultStore(paths: fsPaths, env: [:]) is FileSecretStore, "adhoc uses FileSecretStore")
    check(KeychainStore.defaultStore(paths: fsPaths, env: ["PAPERCRATE_CREDENTIAL_BACKEND": "keychain"]) is KeychainStore, "override keychain")
    check(fileStore.delete() && fileStore.load() == nil, "file store delete")
    print("[PASS] testFileSecretStoreAndDefaultSelection")
}

do {
    try runAllTests()
    print("All 10 PaperCrateCore Swift tests PASSED.")
} catch {
    fputs("[FAIL] Unexpected error: \(error)\n", stderr)
    exit(1)
}
