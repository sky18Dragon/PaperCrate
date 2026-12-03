import Foundation

public final class DiagnosticsExporter {
    public static func exportDiagnostics(
        to destinationZip: URL,
        paths: AppPaths,
        settings: AppSettings,
        snapshot: DesktopStatusSnapshot?
    ) throws {
        let fm = FileManager.default
        let staging = fm.temporaryDirectory.appendingPathComponent("PaperCrateDiag-\(UUID().uuidString)", isDirectory: true)
        try fm.createDirectory(at: staging, withIntermediateDirectories: true)
        defer { try? fm.removeItem(at: staging) }

        let summary: [String: Any] = [
            "exportedAt": ISO8601DateFormatter().string(from: Date()),
            "appVersion": Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "dev",
            "osVersion": ProcessInfo.processInfo.operatingSystemVersionString,
            "arch": currentArch(),
            "settings": [
                "bridgePort": settings.bridgePort,
                "ncmApiPort": settings.ncmApiPort,
                "preferredInterface": settings.preferredInterface,
                "mirrorEnabled": settings.mirrorEnabled,
                "cacheMaxMB": settings.cacheMaxMB,
                "logLevel": settings.logLevel,
                "language": settings.language.rawValue
            ],
            "bridgeStatus": snapshot.map {
                [
                    "ok": $0.ok,
                    "uptime_s": $0.uptime_s,
                    "lan_ip": $0.lan_ip,
                    "port": $0.port,
                    "mdns_registered": $0.mdns.registered,
                    "mdns_error": $0.mdns.error,
                    "device_connected": $0.device.connected,
                    "auth": $0.auth,
                    "crate_count": $0.crate_count,
                    "mirror_status": $0.mirror.status,
                    "mirror_reason": $0.mirror.reason,
                    "cache_total_bytes": $0.cache.total_bytes
                ]
            } ?? ["note": "bridge status unavailable"]
        ]
        if let summaryData = try? JSONSerialization.data(withJSONObject: summary, options: [.prettyPrinted, .sortedKeys]) {
            try summaryData.write(to: staging.appendingPathComponent("summary.json"))
        }

        for logURL in [paths.appLogFile, paths.bridgeLogFile, paths.ncmLogFile] {
            if fm.fileExists(atPath: logURL.path),
               let raw = try? String(contentsOf: logURL, encoding: .utf8) {
                let sanitized = AppLogger.redact(raw)
                let dst = staging.appendingPathComponent(logURL.lastPathComponent)
                try? sanitized.write(to: dst, atomically: true, encoding: .utf8)
            }
        }

        try? fm.removeItem(at: destinationZip)
        let proc = Process()
        proc.executableURL = URL(fileURLWithPath: "/usr/bin/zip")
        proc.currentDirectoryURL = staging
        proc.arguments = ["-r", "-q", destinationZip.path, "."]
        try proc.run()
        proc.waitUntilExit()
        if proc.terminationStatus != 0 {
            throw NSError(domain: "PaperCrateDiag", code: Int(proc.terminationStatus), userInfo: [NSLocalizedDescriptionKey: "Failed to archive diagnostics"])
        }
    }

    private static func currentArch() -> String {
        #if arch(arm64)
        return "arm64"
        #elseif arch(x86_64)
        return "x86_64"
        #else
        return "unknown"
        #endif
    }
}
