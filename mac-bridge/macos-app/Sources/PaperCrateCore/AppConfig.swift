import Foundation

public enum AppLanguage: String, CaseIterable, Codable, Sendable {
    case system = "system"
    case zhHans = "zh-Hans"
    case en = "en"

    public var resolvedCode: String {
        switch self {
        case .zhHans:
            return "zh-Hans"
        case .en:
            return "en"
        case .system:
            let preferred = Locale.preferredLanguages.first ?? "en"
            return preferred.hasPrefix("zh") ? "zh-Hans" : "en"
        }
    }

    public var bridgeCode: String {
        resolvedCode == "zh-Hans" ? "zh" : "en"
    }
}

public struct AppPaths: Sendable {
    public let appSupportDir: URL
    public let cacheDir: URL
    public let logsDir: URL
    public let pidStateFile: URL
    public let instanceLockFile: URL
    public let credSocketFile: URL
    public let migrationMarkerFile: URL
    public let localCookieFile: URL
    public let fileMigrationMarkerFile: URL
    public let appLogFile: URL
    public let bridgeLogFile: URL
    public let ncmLogFile: URL

    public static func standard(homeDir: URL = FileManager.default.homeDirectoryForCurrentUser) -> AppPaths {
        let library = homeDir.appendingPathComponent("Library", isDirectory: true)
        let appSupport = library.appendingPathComponent("Application Support/PaperCrate", isDirectory: true)
        let cache = library.appendingPathComponent("Caches/PaperCrate", isDirectory: true)
        let logs = library.appendingPathComponent("Logs/PaperCrate", isDirectory: true)
        return AppPaths(
            appSupportDir: appSupport,
            cacheDir: cache,
            logsDir: logs,
            pidStateFile: appSupport.appendingPathComponent("pids.json"),
            instanceLockFile: appSupport.appendingPathComponent("papercrate.lock"),
            credSocketFile: appSupport.appendingPathComponent("cred.sock"),
            migrationMarkerFile: appSupport.appendingPathComponent(".migrated_v1"),
            localCookieFile: appSupport.appendingPathComponent("cookie.local.json"),
            fileMigrationMarkerFile: appSupport.appendingPathComponent(".migrated_file_v1"),
            appLogFile: logs.appendingPathComponent("app.log"),
            bridgeLogFile: logs.appendingPathComponent("bridge.log"),
            ncmLogFile: logs.appendingPathComponent("ncm-api.log")
        )
    }

    public func ensureDirectoriesExist() throws {
        let fm = FileManager.default
        for dir in [appSupportDir, cacheDir, logsDir,
                    cacheDir.appendingPathComponent("covers", isDirectory: true),
                    cacheDir.appendingPathComponent("audio", isDirectory: true)] {
            try fm.createDirectory(at: dir, withIntermediateDirectories: true)
        }
    }
}

public struct BundledRuntimePaths: Sendable {
    public let pythonExecutable: URL
    public let pythonHome: URL
    public let pythonSitePackages: URL
    public let pythonSrcDir: URL
    public let nodeExecutable: URL
    public let ncmServerScript: URL
    public let mediaControlBinary: URL?
    public let assetsDir: URL
    public let fontsDir: URL?

    public static func discover(bundle: Bundle = .main, environment: [String: String] = ProcessInfo.processInfo.environment) -> BundledRuntimePaths? {
        let fm = FileManager.default
        if let resourceURL = bundle.resourceURL {
            let runtime = resourceURL.appendingPathComponent("runtime", isDirectory: true)
            let pyExe = runtime.appendingPathComponent("python/bin/python3")
            let pyHome = runtime.appendingPathComponent("python")
            let pySite = runtime.appendingPathComponent("python/site-packages")
            let pySrc = runtime.appendingPathComponent("bridge-src")
            let nodeExe = runtime.appendingPathComponent("node/bin/node")
            let ncmScript = runtime.appendingPathComponent("ncm-api/server.mjs")
            if fm.isExecutableFile(atPath: pyExe.path),
               fm.isExecutableFile(atPath: nodeExe.path),
               fm.fileExists(atPath: ncmScript.path),
               fm.fileExists(atPath: pySrc.path) {
                let mc = runtime.appendingPathComponent("media-control/bin/media-control")
                let fonts = resourceURL.appendingPathComponent("fonts", isDirectory: true)
                let assets = resourceURL.appendingPathComponent("assets", isDirectory: true)
                return BundledRuntimePaths(
                    pythonExecutable: pyExe,
                    pythonHome: pyHome,
                    pythonSitePackages: pySite,
                    pythonSrcDir: pySrc,
                    nodeExecutable: nodeExe,
                    ncmServerScript: ncmScript,
                    mediaControlBinary: fm.isExecutableFile(atPath: mc.path) ? mc : nil,
                    assetsDir: assets,
                    fontsDir: fm.fileExists(atPath: fonts.path) ? fonts : nil
                )
            }
        }

        // Development fallback when launched from `swift run` inside mac-bridge/macos-app
        if let rootEnv = environment["PAPERCRATE_DEV_ROOT"] {
            let root = URL(fileURLWithPath: rootEnv, isDirectory: true)
            if let dev = fromDevRoot(root) {
                return dev
            }
        }

        let cwd = URL(fileURLWithPath: fm.currentDirectoryPath, isDirectory: true)
        for candidate in [
            cwd,
            cwd.deletingLastPathComponent(),
            cwd.deletingLastPathComponent().deletingLastPathComponent(),
            Bundle.main.bundleURL.deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent()
        ] {
            if let dev = fromDevRoot(candidate) {
                return dev
            }
        }
        return nil
    }

    public static func fromDevRoot(_ repoRoot: URL) -> BundledRuntimePaths? {
        let fm = FileManager.default
        let macBridge = repoRoot.appendingPathComponent("mac-bridge", isDirectory: true)
        let pyExe = macBridge.appendingPathComponent(".venv/bin/python")
        let pySrc = macBridge.appendingPathComponent("src")
        let ncmScript = macBridge.appendingPathComponent("ncm-api/server.mjs")
        guard fm.isExecutableFile(atPath: pyExe.path),
              fm.fileExists(atPath: pySrc.path),
              fm.fileExists(atPath: ncmScript.path) else {
            return nil
        }
        let nodeCandidates = ["/opt/homebrew/bin/node", "/usr/local/bin/node"]
        guard let nodePath = nodeCandidates.first(where: { fm.isExecutableFile(atPath: $0) }) else {
            return nil
        }
        let mcCandidates = ["/opt/homebrew/bin/media-control", "/usr/local/bin/media-control"]
        let mcPath = mcCandidates.first(where: { fm.isExecutableFile(atPath: $0) })
        let assets = repoRoot.appendingPathComponent("docs/assets", isDirectory: true)
        return BundledRuntimePaths(
            pythonExecutable: pyExe,
            pythonHome: pyExe.deletingLastPathComponent().deletingLastPathComponent(),
            pythonSitePackages: pySrc,
            pythonSrcDir: pySrc,
            nodeExecutable: URL(fileURLWithPath: nodePath),
            ncmServerScript: ncmScript,
            mediaControlBinary: mcPath.map { URL(fileURLWithPath: $0) },
            assetsDir: assets,
            fontsDir: nil
        )
    }
}

public final class AppSettings {
    public enum Keys {
        public static let autoStartBridge = "autoStartBridge"
        public static let autoRestartBridge = "autoRestartBridge"
        public static let launchAtLogin = "launchAtLogin"
        public static let bridgePort = "bridgePort"
        public static let ncmApiPort = "ncmApiPort"
        public static let preferredInterface = "preferredInterface"
        public static let advertiseIP = "advertiseIP"
        public static let mirrorEnabled = "mirrorEnabled"
        public static let cacheMaxMB = "cacheMaxMB"
        public static let logLevel = "logLevel"
        public static let language = "language"
        public static let deviceToken = "deviceToken"
    }

    private let defaults: UserDefaults

    public init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        defaults.register(defaults: [
            Keys.autoStartBridge: true,
            Keys.autoRestartBridge: true,
            Keys.launchAtLogin: false,
            Keys.bridgePort: 8787,
            Keys.ncmApiPort: 8788,
            Keys.preferredInterface: "auto",
            Keys.advertiseIP: "",
            Keys.mirrorEnabled: true,
            Keys.cacheMaxMB: 512,
            Keys.logLevel: "INFO",
            Keys.language: AppLanguage.system.rawValue,
            Keys.deviceToken: ""
        ])
    }

    public var autoStartBridge: Bool {
        get { defaults.bool(forKey: Keys.autoStartBridge) }
        set { defaults.set(newValue, forKey: Keys.autoStartBridge) }
    }

    public var autoRestartBridge: Bool {
        get { defaults.bool(forKey: Keys.autoRestartBridge) }
        set { defaults.set(newValue, forKey: Keys.autoRestartBridge) }
    }

    public var launchAtLogin: Bool {
        get { defaults.bool(forKey: Keys.launchAtLogin) }
        set { defaults.set(newValue, forKey: Keys.launchAtLogin) }
    }

    public var bridgePort: Int {
        get { clampPort(defaults.integer(forKey: Keys.bridgePort), fallback: 8787) }
        set { defaults.set(clampPort(newValue, fallback: 8787), forKey: Keys.bridgePort) }
    }

    public var ncmApiPort: Int {
        get { clampPort(defaults.integer(forKey: Keys.ncmApiPort), fallback: 8788) }
        set { defaults.set(clampPort(newValue, fallback: 8788), forKey: Keys.ncmApiPort) }
    }

    public var preferredInterface: String {
        get { defaults.string(forKey: Keys.preferredInterface) ?? "auto" }
        set { defaults.set(newValue.isEmpty ? "auto" : newValue, forKey: Keys.preferredInterface) }
    }

    public var advertiseIP: String {
        get { defaults.string(forKey: Keys.advertiseIP) ?? "" }
        set { defaults.set(newValue.trimmingCharacters(in: .whitespacesAndNewlines), forKey: Keys.advertiseIP) }
    }

    public var mirrorEnabled: Bool {
        get { defaults.bool(forKey: Keys.mirrorEnabled) }
        set { defaults.set(newValue, forKey: Keys.mirrorEnabled) }
    }

    public var cacheMaxMB: Int {
        get { max(32, min(8192, defaults.integer(forKey: Keys.cacheMaxMB))) }
        set { defaults.set(max(32, min(8192, newValue)), forKey: Keys.cacheMaxMB) }
    }

    public var logLevel: String {
        get { defaults.string(forKey: Keys.logLevel) ?? "INFO" }
        set { defaults.set(newValue, forKey: Keys.logLevel) }
    }

    public var language: AppLanguage {
        get { AppLanguage(rawValue: defaults.string(forKey: Keys.language) ?? "system") ?? .system }
        set { defaults.set(newValue.rawValue, forKey: Keys.language) }
    }

    public var deviceToken: String {
        get { defaults.string(forKey: Keys.deviceToken) ?? "" }
        set { defaults.set(newValue.trimmingCharacters(in: .whitespacesAndNewlines), forKey: Keys.deviceToken) }
    }

    private func clampPort(_ port: Int, fallback: Int) -> Int {
        (1024...65535).contains(port) ? port : fallback
    }
}
