import Foundation

public enum ServiceLifecycleState: String, Sendable, Equatable {
    case stopped
    case starting
    case running
    case waitingNetwork
    case error
}

public struct BridgePlaybackState: Codable, Sendable, Equatable {
    public let mode: String
    public let playing: Bool
    public let shelf: String
    public let album_index: Int
    public let album_count: Int
    public let album_id: String
    public let album_name: String
    public let track_title: String
    public let artist: String
    public let track_index: Int
    public let track_count: Int
    public let publish_time: Int64
    public let cover_hash: String
    public let frame_ver: Int
}

public struct NetworkInterfaceInfo: Codable, Sendable, Equatable {
    public let name: String
    public let ip: String
    public let is_default: Bool
}

public struct MdnsStatusInfo: Codable, Sendable, Equatable {
    public let registered: Bool
    public let service_name: String
    public let advertised_ip: String
    public let port: Int
    public let error: String
}

public struct DeviceStatusInfo: Codable, Sendable, Equatable {
    public let connected: Bool
    public let ws_clients: Int
    public let active_connections: Int
    public let last_seen_epoch: Double?
    public let last_client_ip: String?
    public let transport: String?
    public let posture: String?
    public let battery_pct: Int?
    public let ext_pwr: Bool?
}

public struct MirrorStatusInfo: Codable, Sendable, Equatable {
    public let enabled: Bool
    public let available: Bool
    public let status: String
    public let binary_path: String
    public let version: String
    public let reason: String
}

public struct CacheStatsInfo: Codable, Sendable, Equatable {
    public let total_bytes: Int64
    public let cover_bytes: Int64
    public let audio_bytes: Int64
    public let cover_files: Int
    public let audio_files: Int
    public let limit_mb: Int
    public let limit_bytes: Int64
}

public struct DesktopStatusSnapshot: Codable, Sendable, Equatable {
    public let ok: Bool
    public let uptime_s: Double
    public let lan_ip: String
    public let port: Int
    public let interfaces: [NetworkInterfaceInfo]
    public let preferred_iface: String
    public let advertise_ip: String
    public let mdns: MdnsStatusInfo
    public let device: DeviceStatusInfo
    public let auth: Bool
    public let language: String?
    public let crate_count: Int
    public let state: BridgePlaybackState
    public let mirror: MirrorStatusInfo
    public let cache: CacheStatsInfo
}

public struct QRStartResponse: Codable, Sendable {
    public let key: String
    public let qrurl: String
    public let qrimg: String
}

public struct QRCheckResponse: Codable, Sendable {
    public let code: Int
    public let message: String
}
