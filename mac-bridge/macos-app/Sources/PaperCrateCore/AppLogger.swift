import Foundation

public final class AppLogger {
    private let logFile: URL
    private let maxBytes: UInt64
    private let backups: Int
    private let queue = DispatchQueue(label: "com.papercrate.logger")
    private let formatter: DateFormatter

    public init(logFile: URL, maxBytes: UInt64 = 5 * 1024 * 1024, backups: Int = 3) {
        self.logFile = logFile
        self.maxBytes = maxBytes
        self.backups = backups
        self.formatter = DateFormatter()
        self.formatter.dateFormat = "yyyy-MM-dd HH:mm:ss"
    }

    public static func redact(_ text: String) -> String {
        let patterns: [(String, String)] = [
            ("(MUSIC_U=)[^;\\s\"']+", "$1[REDACTED]"),
            ("(__csrf=)[^;\\s\"']+", "$1[REDACTED]"),
            ("(NMTID=)[^;\\s\"']+", "$1[REDACTED]"),
            ("(X-NCM-Cookie\\s*[:=]\\s*)[^\\s,;\"']+", "$1[REDACTED]"),
            ("(X-PaperCrate-Admin-Token\\s*[:=]\\s*)[^\\s,;\"']+", "$1[REDACTED]"),
            ("(X-PaperCrate-Device-Token\\s*[:=]\\s*)[^\\s,;\"']+", "$1[REDACTED]")
        ]
        var result = text
        for (pattern, replacement) in patterns {
            if let regex = try? NSRegularExpression(pattern: pattern, options: [.caseInsensitive]) {
                let range = NSRange(result.startIndex..., in: result)
                result = regex.stringByReplacingMatches(in: result, options: [], range: range, withTemplate: replacement)
            }
        }
        return result
    }

    public func log(_ level: String, _ message: String) {
        let line = "\(formatter.string(from: Date())) [\(level)] \(Self.redact(message))\n"
        queue.async {
            self.writeLine(line)
        }
    }

    public func info(_ message: String) { log("INFO", message) }
    public func warn(_ message: String) { log("WARN", message) }
    public func error(_ message: String) { log("ERROR", message) }

    public func readRecentText(maxChars: Int = 32_000) -> String {
        queue.sync {
            guard let data = try? Data(contentsOf: logFile),
                  let text = String(data: data, encoding: .utf8) else {
                return ""
            }
            if text.count <= maxChars { return text }
            return String(text.suffix(maxChars))
        }
    }

    private func writeLine(_ line: String) {
        let fm = FileManager.default
        let dir = logFile.deletingLastPathComponent()
        try? fm.createDirectory(at: dir, withIntermediateDirectories: true)

        if let attrs = try? fm.attributesOfItem(atPath: logFile.path),
           let size = attrs[.size] as? UInt64,
           size >= maxBytes {
            rotateLocked()
        }

        if !fm.fileExists(atPath: logFile.path) {
            fm.createFile(atPath: logFile.path, contents: nil, attributes: [.posixPermissions: 0o600])
        }
        if let handle = try? FileHandle(forWritingTo: logFile) {
            defer { try? handle.close() }
            _ = try? handle.seekToEnd()
            if let data = line.data(using: .utf8) {
                try? handle.write(contentsOf: data)
            }
        }
    }

    private func rotateLocked() {
        let fm = FileManager.default
        if backups > 0 {
            let oldest = URL(fileURLWithPath: "\(logFile.path).\(backups)")
            try? fm.removeItem(at: oldest)
            for idx in stride(from: backups - 1, through: 1, by: -1) {
                let src = URL(fileURLWithPath: "\(logFile.path).\(idx)")
                let dst = URL(fileURLWithPath: "\(logFile.path).\(idx + 1)")
                if fm.fileExists(atPath: src.path) {
                    try? fm.moveItem(at: src, to: dst)
                }
            }
            let first = URL(fileURLWithPath: "\(logFile.path).1")
            if fm.fileExists(atPath: logFile.path) {
                try? fm.moveItem(at: logFile, to: first)
            }
        } else {
            try? fm.removeItem(at: logFile)
        }
    }
}
