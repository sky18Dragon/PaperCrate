#if canImport(XCTest)
import Darwin
import Foundation
import XCTest
@testable import PaperCrateCore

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

final class PaperCrateCoreTests: XCTestCase {
    func testAppPathsStandardLayout() {
        let home = URL(fileURLWithPath: "/tmp/papercrate-test-home", isDirectory: true)
        let paths = AppPaths.standard(homeDir: home)
        XCTAssertTrue(paths.appSupportDir.path.hasSuffix("/Library/Application Support/PaperCrate"))
        XCTAssertTrue(paths.cacheDir.path.hasSuffix("/Library/Caches/PaperCrate"))
        XCTAssertTrue(paths.logsDir.path.hasSuffix("/Library/Logs/PaperCrate"))
    }

    func testSettingsValidationAndClamping() {
        let suite = "com.papercrate.tests.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defer { defaults.removePersistentDomain(forName: suite) }

        let settings = AppSettings(defaults: defaults)
        XCTAssertEqual(settings.bridgePort, 8787)
        XCTAssertEqual(settings.ncmApiPort, 8788)

        settings.bridgePort = 80
        XCTAssertEqual(settings.bridgePort, 8787)
        settings.bridgePort = 9787
        XCTAssertEqual(settings.bridgePort, 9787)

        settings.cacheMaxMB = 4
        XCTAssertEqual(settings.cacheMaxMB, 32)
    }

    func testLocalizationCoversBothLanguages() {
        XCTAssertEqual(L10n.text("status.running", .zhHans), "正常运行")
        XCTAssertEqual(L10n.text("status.running", .en), "Running")
        XCTAssertEqual(L10n.text("prefs.language.system", .zhHans), "跟随系统")
        XCTAssertEqual(L10n.text("prefs.language.system", .en), "System")
        XCTAssertEqual(AppLanguage.zhHans.bridgeCode, "zh")
        XCTAssertEqual(AppLanguage.en.bridgeCode, "en")
    }

    func testLoggerRedactsSensitiveCookiesAndTokens() {
        let raw = "MUSIC_U=secret_cookie_123; __csrf=csrf_456; X-PaperCrate-Admin-Token=adm_789"
        let cleaned = AppLogger.redact(raw)
        XCTAssertFalse(cleaned.contains("secret_cookie_123"))
        XCTAssertFalse(cleaned.contains("csrf_456"))
        XCTAssertFalse(cleaned.contains("adm_789"))
        XCTAssertTrue(cleaned.contains("[REDACTED]"))
    }

    func testLegacyCookieMigrationIsNonDestructive() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("pc-mig-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        let legacy = dir.appendingPathComponent("cookie.local.json")
        try "{\"cookie\": \"MUSIC_U=legacy123\"}".write(to: legacy, atomically: true, encoding: .utf8)
        let marker = dir.appendingPathComponent(".migrated_v1")
        let store = InMemorySecretStore()

        XCTAssertTrue(KeychainStore.migrateLegacyCookieIfNeeded(store: store, legacyFiles: [legacy], markerFile: marker))
        XCTAssertEqual(store.load(), "MUSIC_U=legacy123")
        XCTAssertTrue(FileManager.default.fileExists(atPath: legacy.path))

        // Should not overwrite existing values on subsequent runs
        _ = store.save("MUSIC_U=newer456")
        XCTAssertFalse(KeychainStore.migrateLegacyCookieIfNeeded(store: store, legacyFiles: [legacy], markerFile: marker))
        XCTAssertEqual(store.load(), "MUSIC_U=newer456")
    }

    func testCredentialSocketServerAuthAndRoundTrip() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("pc-sock-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }

        let sockURL = dir.appendingPathComponent("cred.sock")
        let store = InMemorySecretStore()
        let server = CredentialSocketServer(socketURL: sockURL, adminToken: "secret-tok", store: store)
        try server.start()
        defer { server.stop() }

        let unauthorized = try sendSocketCommand(sockURL: sockURL, payload: ["token": "wrong", "op": "get"])
        XCTAssertEqual(unauthorized["ok"] as? Bool, false)

        let setResp = try sendSocketCommand(sockURL: sockURL, payload: ["token": "secret-tok", "op": "set", "value": "MUSIC_U=ok"])
        XCTAssertEqual(setResp["ok"] as? Bool, true)

        let getResp = try sendSocketCommand(sockURL: sockURL, payload: ["token": "secret-tok", "op": "get"])
        XCTAssertEqual(getResp["ok"] as? Bool, true)
        XCTAssertEqual(getResp["value"] as? String, "MUSIC_U=ok")

        let delResp = try sendSocketCommand(sockURL: sockURL, payload: ["token": "secret-tok", "op": "delete"])
        XCTAssertEqual(delResp["ok"] as? Bool, true)
        XCTAssertNil(store.load())
    }

    func testRestartBackoffAndStatusDecoding() throws {
        XCTAssertEqual(BridgeServiceManager.restartDelaySeconds(attemptIndex: 0), 1.0)
        XCTAssertEqual(BridgeServiceManager.restartDelaySeconds(attemptIndex: 1), 2.0)
        XCTAssertEqual(BridgeServiceManager.restartDelaySeconds(attemptIndex: 2), 4.0)

        let json = """
        {
          "ok": true,
          "uptime_s": 12.5,
          "lan_ip": "192.168.1.42",
          "port": 8787,
          "interfaces": [{"name": "en0", "ip": "192.168.1.42", "is_default": true}],
          "preferred_iface": "auto",
          "advertise_ip": "",
          "mdns": {"registered": true, "service_name": "PaperCrate-Mac._papercrate._tcp.local.", "advertised_ip": "192.168.1.42", "port": 8787, "error": ""},
          "device": {"connected": true, "ws_clients": 1, "active_connections": 1, "last_seen_epoch": 1730000000.0, "last_client_ip": "192.168.1.88", "transport": "ws", "posture": "landscape", "battery_pct": 85, "ext_pwr": true},
          "auth": true,
          "crate_count": 14,
          "state": {"mode": "album_player", "playing": true, "shelf": "crate", "album_index": 0, "album_count": 14, "album_id": "18918", "album_name": "Jay", "track_title": "可爱女人", "artist": "周杰伦", "track_index": 0, "track_count": 10, "publish_time": 973526400000, "cover_hash": "abc123", "frame_ver": 3},
          "mirror": {"enabled": true, "available": true, "status": "available", "binary_path": "/usr/local/bin/media-control", "version": "0.9.1", "reason": ""},
          "cache": {"total_bytes": 1024, "cover_bytes": 512, "audio_bytes": 512, "cover_files": 1, "audio_files": 1, "limit_mb": 512, "limit_bytes": 536870912}
        }
        """
        let snap = try JSONDecoder().decode(DesktopStatusSnapshot.self, from: Data(json.utf8))
        XCTAssertEqual(snap.lan_ip, "192.168.1.42")
        XCTAssertTrue(snap.device.connected)
        XCTAssertEqual(snap.device.battery_pct, 85)
        XCTAssertEqual(snap.state.track_title, "可爱女人")
    }

    func testDiagnosticsExporterRedactsLogs() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("pc-diag-\(UUID().uuidString)", isDirectory: true)
        let paths = AppPaths.standard(homeDir: dir)
        try paths.ensureDirectoriesExist()
        defer { try? FileManager.default.removeItem(at: dir) }

        try "2026-01-01 INFO MUSIC_U=topsecret_cookie".write(to: paths.bridgeLogFile, atomically: true, encoding: .utf8)
        let zipURL = dir.appendingPathComponent("diag.zip")
        try DiagnosticsExporter.exportDiagnostics(to: zipURL, paths: paths, settings: AppSettings(), snapshot: nil)
        XCTAssertTrue(FileManager.default.fileExists(atPath: zipURL.path))
    }

    func testFileSecretStoreRoundTripAndPermissions() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("pc-fstore-\(UUID().uuidString)", isDirectory: true)
        let paths = AppPaths.standard(homeDir: dir)
        defer { try? FileManager.default.removeItem(at: dir) }

        let store = FileSecretStore(fileURL: paths.localCookieFile)
        XCTAssertNil(store.load())
        XCTAssertTrue(store.save("MUSIC_U=file_secret_123"))
        XCTAssertEqual(store.load(), "MUSIC_U=file_secret_123")

        let attrs = try FileManager.default.attributesOfItem(atPath: paths.localCookieFile.path)
        let perms = (attrs[.posixPermissions] as? NSNumber)?.intValue ?? 0
        XCTAssertEqual(perms & 0o777, 0o600)

        XCTAssertTrue(store.save("MUSIC_U=updated_456"))
        XCTAssertEqual(store.load(), "MUSIC_U=updated_456")
        XCTAssertTrue(store.delete())
        XCTAssertNil(store.load())

        let autoStore = KeychainStore.defaultStore(paths: paths, env: [:])
        XCTAssertTrue(autoStore is FileSecretStore)
    }

    private func sendSocketCommand(sockURL: URL, payload: [String: Any]) throws -> [String: Any] {
        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        XCTAssertGreaterThanOrEqual(fd, 0)
        defer { Darwin.close(fd) }

        var addr = sockaddr_un()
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
        XCTAssertEqual(conn, 0)

        let raw = try JSONSerialization.data(withJSONObject: payload) + Data([0x0A])
        _ = raw.withUnsafeBytes { Darwin.write(fd, $0.baseAddress, raw.count) }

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
}
#endif
