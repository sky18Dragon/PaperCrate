import Darwin
import Foundation

/// Authenticated 0600 Unix-domain socket server bridging Keychain secrets to the Python Bridge.
public final class CredentialSocketServer {
    private let socketURL: URL
    private let adminToken: String
    private let store: SecretBackingStore
    private let logger: AppLogger?
    private let queue = DispatchQueue(label: "com.papercrate.credsock", attributes: .concurrent)

    private var serverFD: Int32 = -1
    private var running = false
    private var acceptThread: Thread?

    public init(socketURL: URL, adminToken: String, store: SecretBackingStore, logger: AppLogger? = nil) {
        self.socketURL = socketURL
        self.adminToken = adminToken
        self.store = store
        self.logger = logger
    }

    public func start() throws {
        stop()
        let fm = FileManager.default
        try fm.createDirectory(at: socketURL.deletingLastPathComponent(), withIntermediateDirectories: true)
        try? fm.removeItem(at: socketURL)

        let fd = Darwin.socket(AF_UNIX, SOCK_STREAM, 0)
        guard fd >= 0 else {
            throw NSError(domain: NSPOSIXErrorDomain, code: Int(errno))
        }

        var addr = sockaddr_un()
        addr.sun_len = UInt8(MemoryLayout<sockaddr_un>.size)
        addr.sun_family = sa_family_t(AF_UNIX)
        let pathBytes = socketURL.path.utf8CString
        let maxLen = MemoryLayout.size(ofValue: addr.sun_path)
        guard pathBytes.count <= maxLen else {
            Darwin.close(fd)
            throw NSError(domain: "PaperCrate", code: 1, userInfo: [NSLocalizedDescriptionKey: "Socket path too long"])
        }
        withUnsafeMutablePointer(to: &addr.sun_path) { ptr in
            ptr.withMemoryRebound(to: CChar.self, capacity: maxLen) { dst in
                for i in 0..<pathBytes.count {
                    dst[i] = pathBytes[i]
                }
            }
        }

        let bindRes = withUnsafePointer(to: &addr) { ptr in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sockPtr in
                Darwin.bind(fd, sockPtr, socklen_t(MemoryLayout<sockaddr_un>.size))
            }
        }
        guard bindRes == 0 else {
            let err = Int(errno)
            Darwin.close(fd)
            throw NSError(domain: NSPOSIXErrorDomain, code: err)
        }
        Darwin.chmod(socketURL.path, 0o600)

        guard Darwin.listen(fd, 8) == 0 else {
            let err = Int(errno)
            Darwin.close(fd)
            throw NSError(domain: NSPOSIXErrorDomain, code: err)
        }

        serverFD = fd
        running = true
        let thread = Thread { [weak self] in
            self?.acceptLoop()
        }
        thread.name = "PaperCrateCredentialSocket"
        acceptThread = thread
        thread.start()
    }

    public func stop() {
        running = false
        if serverFD >= 0 {
            Darwin.shutdown(serverFD, SHUT_RDWR)
            Darwin.close(serverFD)
            serverFD = -1
        }
        try? FileManager.default.removeItem(at: socketURL)
    }

    private func acceptLoop() {
        while running && serverFD >= 0 {
            let clientFD = Darwin.accept(serverFD, nil, nil)
            if clientFD < 0 {
                if errno == EINTR { continue }
                break
            }
            queue.async { [weak self] in
                self?.handleClient(clientFD)
            }
        }
    }

    private func handleClient(_ fd: Int32) {
        defer { Darwin.close(fd) }
        // The client may time out and hang up while a Keychain prompt is open; fail the write instead of raising SIGPIPE.
        var noSigPipe: Int32 = 1
        // setsockopt itself fails with EINVAL if the client is already gone; the request still runs, but nobody reads a reply.
        let canReply = Darwin.setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &noSigPipe, socklen_t(MemoryLayout<Int32>.size)) == 0
        var data = Data()
        var buffer = [UInt8](repeating: 0, count: 4096)
        while data.count < 65536 {
            let n = Darwin.read(fd, &buffer, buffer.count)
            if n <= 0 { break }
            data.append(contentsOf: buffer[0..<n])
            if data.contains(0x0A) { break }
        }

        let response = processPayload(data)
        guard canReply else { return }
        if let jsonData = try? JSONSerialization.data(withJSONObject: response),
           var out = String(data: jsonData, encoding: .utf8) {
            out.append("\n")
            let bytes = Array(out.utf8)
            _ = bytes.withUnsafeBytes { raw in
                Darwin.write(fd, raw.baseAddress, bytes.count)
            }
        }
    }

    public func processPayload(_ data: Data) -> [String: Any] {
        guard let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return ["ok": false, "error": "Invalid JSON"]
        }
        let token = obj["token"] as? String ?? ""
        guard constantTimeEqual(token, adminToken) else {
            logger?.warn("Rejected unauthorized credential socket request")
            return ["ok": false, "error": "Unauthorized"]
        }
        let op = obj["op"] as? String ?? ""
        switch op {
        case "get":
            return ["ok": true, "value": store.load() ?? ""]
        case "set":
            let value = obj["value"] as? String ?? ""
            return ["ok": store.save(value)]
        case "delete":
            return ["ok": store.delete()]
        default:
            return ["ok": false, "error": "Unsupported op"]
        }
    }

    private func constantTimeEqual(_ a: String, _ b: String) -> Bool {
        let lhs = Array(a.utf8)
        let rhs = Array(b.utf8)
        guard lhs.count == rhs.count && !lhs.isEmpty else { return false }
        var diff: UInt8 = 0
        for i in 0..<lhs.count {
            diff |= lhs[i] ^ rhs[i]
        }
        return diff == 0
    }
}
