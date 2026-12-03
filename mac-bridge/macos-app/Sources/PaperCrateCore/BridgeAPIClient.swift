import AppKit
import Foundation

public final class BridgeAPIClient {
    private var port: Int
    private let adminToken: String
    private let session: URLSession

    public init(port: Int, adminToken: String) {
        self.port = port
        self.adminToken = adminToken
        let cfg = URLSessionConfiguration.ephemeral
        cfg.timeoutIntervalForRequest = 4.0
        cfg.timeoutIntervalForResource = 8.0
        cfg.requestCachePolicy = .reloadIgnoringLocalCacheData
        self.session = URLSession(configuration: cfg)
    }

    public func updatePort(_ newPort: Int) {
        self.port = newPort
    }

    private func makeURL(_ path: String) -> URL {
        URL(string: "http://127.0.0.1:\(port)\(path)")!
    }

    private func makeRequest(_ path: String, method: String = "GET", body: [String: Any]? = nil) throws -> URLRequest {
        var req = URLRequest(url: makeURL(path))
        req.httpMethod = method
        req.setValue(adminToken, forHTTPHeaderField: "X-PaperCrate-Admin-Token")
        req.setValue("http://127.0.0.1:\(port)", forHTTPHeaderField: "Origin")
        if let body {
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
        }
        return req
    }

    public func fetchAdminStatus() async throws -> DesktopStatusSnapshot {
        let req = try makeRequest("/api/admin/status")
        let (data, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 1, userInfo: [NSLocalizedDescriptionKey: "Status HTTP error"])
        }
        return try JSONDecoder().decode(DesktopStatusSnapshot.self, from: data)
    }

    public func fetchCoverImage() async -> NSImage? {
        guard let req = try? makeRequest("/api/admin/cover.png"),
              let (data, resp) = try? await session.data(for: req),
              let http = resp as? HTTPURLResponse,
              http.statusCode == 200 else {
            return nil
        }
        return NSImage(data: data)
    }

    public func sendCommand(_ action: String) async throws {
        let req = try makeRequest("/api/cmd", method: "POST", body: ["action": action])
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 2, userInfo: [NSLocalizedDescriptionKey: "Command failed"])
        }
    }

    public func refreshShelf() async throws {
        let req = try makeRequest("/api/shelf/refresh", method: "POST")
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 3, userInfo: [NSLocalizedDescriptionKey: "Refresh shelf failed"])
        }
    }

    public func startQRLogin() async throws -> QRStartResponse {
        let req = try makeRequest("/api/auth/qr/start")
        let (data, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 4, userInfo: [NSLocalizedDescriptionKey: "QR start failed"])
        }
        return try JSONDecoder().decode(QRStartResponse.self, from: data)
    }

    public func checkQRLogin(key: String) async throws -> QRCheckResponse {
        let encoded = key.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) ?? key
        let req = try makeRequest("/api/auth/qr/check?key=\(encoded)")
        let (data, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 5, userInfo: [NSLocalizedDescriptionKey: "QR check failed"])
        }
        return try JSONDecoder().decode(QRCheckResponse.self, from: data)
    }

    public func logout() async throws {
        let req = try makeRequest("/api/auth/logout", method: "POST")
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 6, userInfo: [NSLocalizedDescriptionKey: "Logout failed"])
        }
    }

    public func clearCache() async throws {
        let req = try makeRequest("/api/admin/cache/clear", method: "POST")
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 7, userInfo: [NSLocalizedDescriptionKey: "Clear cache failed"])
        }
    }

    public func refreshNetwork() async throws {
        let req = try makeRequest("/api/admin/network/refresh", method: "POST")
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 8, userInfo: [NSLocalizedDescriptionKey: "Network refresh failed"])
        }
    }

    public func updateRuntimeConfig(_ body: [String: Any]) async throws {
        let req = try makeRequest("/api/admin/config", method: "POST", body: body)
        let (_, resp) = try await session.data(for: req)
        guard let http = resp as? HTTPURLResponse, http.statusCode == 200 else {
            throw NSError(domain: "PaperCrateAPI", code: 9, userInfo: [NSLocalizedDescriptionKey: "Config update failed"])
        }
    }
}
