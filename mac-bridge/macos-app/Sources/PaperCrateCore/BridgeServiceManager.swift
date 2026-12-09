import Darwin
import Foundation

private struct PersistedPIDs: Codable {
    let ncmPid: Int32?
    let bridgePid: Int32?
}

public final class BridgeServiceManager: @unchecked Sendable {
    public private(set) var lifecycleState: ServiceLifecycleState = .stopped
    public private(set) var lastError: String?
    public private(set) var latestSnapshot: DesktopStatusSnapshot?
    public let adminToken: String
    public let apiClient: BridgeAPIClient

    public var onStateChanged: ((ServiceLifecycleState, DesktopStatusSnapshot?, String?) -> Void)?

    private let settings: AppSettings
    private let paths: AppPaths
    private let logger: AppLogger
    private let keychain: SecretBackingStore
    private var credServer: CredentialSocketServer?
    private var runtime: BundledRuntimePaths?

    private var instanceLockFD: Int32 = -1
    private var ncmProcess: Process?
    private var bridgeProcess: Process?
    private var ncmLogHandle: FileHandle?
    private var bridgeLogHandle: FileHandle?

    private let queue = DispatchQueue(label: "com.papercrate.servicemanager")
    private var monitorTimer: DispatchSourceTimer?
    private let stopRequestLock = NSLock()
    private var wantsStop = false
    private var stopRequested: Bool {
        get {
            stopRequestLock.lock()
            defer { stopRequestLock.unlock() }
            return wantsStop
        }
        set {
            stopRequestLock.lock()
            wantsStop = newValue
            stopRequestLock.unlock()
        }
    }
    private var isStarting = false
    private var serviceGeneration: UInt64 = 0
    private var restartTimestamps: [Date] = []
    private let maxRestartsInWindow = 3
    private let restartWindowSeconds: TimeInterval = 120

    public init(
        settings: AppSettings,
        paths: AppPaths = .standard(),
        logger: AppLogger,
        keychain: SecretBackingStore? = nil
    ) {
        self.settings = settings
        self.paths = paths
        self.logger = logger
        self.keychain = keychain ?? KeychainStore.defaultStore(paths: paths)
        self.adminToken = Self.generateAdminToken()
        self.apiClient = BridgeAPIClient(port: settings.bridgePort, adminToken: adminToken)
    }

    public static func generateAdminToken() -> String {
        var bytes = [UInt8](repeating: 0, count: 24)
        _ = SecRandomCopyBytes(kSecRandomDefault, bytes.count, &bytes)
        return bytes.map { String(format: "%02x", $0) }.joined()
    }

    public static func restartDelaySeconds(attemptIndex: Int) -> TimeInterval {
        let clamped = max(0, min(attemptIndex, 4))
        return pow(2.0, Double(clamped))
    }

    public static func isPortAvailable(_ port: Int) -> Bool {
        let fd = Darwin.socket(AF_INET, SOCK_STREAM, 0)
        guard fd >= 0 else { return false }
        defer { Darwin.close(fd) }

        var addr = sockaddr_in()
        addr.sin_len = UInt8(MemoryLayout<sockaddr_in>.size)
        addr.sin_family = sa_family_t(AF_INET)
        addr.sin_port = in_port_t(UInt16(port).bigEndian)
        addr.sin_addr = in_addr(s_addr: inet_addr("127.0.0.1"))

        let res = withUnsafePointer(to: &addr) { ptr in
            ptr.withMemoryRebound(to: sockaddr.self, capacity: 1) { sockPtr in
                Darwin.connect(fd, sockPtr, socklen_t(MemoryLayout<sockaddr_in>.size))
            }
        }
        // If connect succeeds, something is already listening on this port.
        return res != 0
    }

    public func acquireSingleInstanceLock() -> Bool {
        try? paths.ensureDirectoriesExist()
        let fd = Darwin.open(paths.instanceLockFile.path, O_CREAT | O_RDWR, 0o600)
        guard fd >= 0 else { return false }
        var fl = flock()
        fl.l_type = Int16(F_WRLCK)
        fl.l_whence = Int16(SEEK_SET)
        fl.l_start = 0
        fl.l_len = 0
        if Darwin.fcntl(fd, F_SETLK, &fl) != 0 {
            Darwin.close(fd)
            return false
        }
        instanceLockFD = fd
        return true
    }

    public func releaseSingleInstanceLock() {
        if instanceLockFD >= 0 {
            var fl = flock()
            fl.l_type = Int16(F_UNLCK)
            fl.l_whence = Int16(SEEK_SET)
            fl.l_start = 0
            fl.l_len = 0
            _ = Darwin.fcntl(instanceLockFD, F_SETLK, &fl)
            Darwin.close(instanceLockFD)
            instanceLockFD = -1
        }
    }

    public func start() {
        stopRequested = false
        queue.async {
            self.startInternal()
        }
    }

    public func stop(completion: (() -> Void)? = nil) {
        stopRequested = true
        queue.async {
            self.stopInternal()
            if let completion {
                DispatchQueue.main.async { completion() }
            }
        }
    }

    public func stopSync() {
        stopRequested = true
        queue.sync {
            self.stopInternal(emitAsync: false)
        }
    }

    public func restart() {
        stopRequested = false
        queue.async {
            self.stopInternal()
            self.restartTimestamps.removeAll()
            self.startInternal()
        }
    }

    public func notifyNetworkChanged() {
        queue.async {
            guard self.lifecycleState == .running || self.lifecycleState == .waitingNetwork else { return }
            let generation = self.serviceGeneration
            Task {
                try? await self.apiClient.refreshNetwork()
                await self.pollHealthOnce(generation: generation)
            }
        }
    }

    public func applyUpdatedSettings() {
        restart()
    }

    private func emit(_ state: ServiceLifecycleState, error: String? = nil) {
        lifecycleState = state
        lastError = error
        let snap = latestSnapshot
        let cb = onStateChanged
        DispatchQueue.main.async {
            cb?(state, snap, error)
        }
    }

    private func startInternal() {
        if stopRequested || isStarting || bridgeProcess != nil || ncmProcess != nil {
            return
        }
        serviceGeneration &+= 1
        isStarting = true
        defer { isStarting = false }

        emit(.starting, error: nil)
        logger.info("Starting PaperCrate background bridge services")

        do {
            try paths.ensureDirectoriesExist()
        } catch {
            logger.error("Failed to create application directories: \(error.localizedDescription)")
            emit(.error, error: "Failed to initialize ~/Library directories")
            return
        }

        // Step 1: Discover runtime resources
        guard let discovered = BundledRuntimePaths.discover() else {
            let msg = "Bundled Python/Node runtime not found inside app bundle"
            logger.error(msg)
            emit(.error, error: msg)
            return
        }
        runtime = discovered

        // Step 2: Migrate legacy cookie once (non-destructive) & reap stale PaperCrate orphan PIDs
        let isFileStore = keychain is FileSecretStore
        logger.info("Using credential store: \(isFileStore ? "FileSecretStore" : "KeychainStore")")
        let legacyCookie = discovered.pythonSrcDir
            .deletingLastPathComponent()
            .appendingPathComponent(".local/cookie.local.json")
        let repoLegacyCookie = FileManager.default.homeDirectoryForCurrentUser
            .appendingPathComponent("Documents/PaperCrate/mac-bridge/.local/cookie.local.json")
        _ = KeychainStore.migrateLegacyCookieIfNeeded(
            store: keychain,
            legacyFiles: [legacyCookie, repoLegacyCookie],
            markerFile: isFileStore ? paths.fileMigrationMarkerFile : paths.migrationMarkerFile
        )
        reapOwnedOrphans()

        // Step 3: Check port occupancy without touching foreign apps
        let ncmPort = settings.ncmApiPort
        let bridgePort = settings.bridgePort
        if ncmPort == bridgePort {
            emit(.error, error: "Bridge port and ncm-api port cannot be identical (\(bridgePort))")
            return
        }
        if !Self.isPortAvailable(ncmPort) {
            let msg = "Port \(ncmPort) (ncm-api) is already in use by another process"
            logger.warn(msg)
            emit(.error, error: msg)
            return
        }
        if !Self.isPortAvailable(bridgePort) {
            let msg = "Port \(bridgePort) (PaperCrate Bridge) is already in use by another process"
            logger.warn(msg)
            emit(.error, error: msg)
            return
        }

        apiClient.updatePort(bridgePort)

        // Step 4: Start authenticated Keychain credential socket
        let sockServer = CredentialSocketServer(
            socketURL: paths.credSocketFile,
            adminToken: adminToken,
            store: keychain,
            logger: logger
        )
        do {
            try sockServer.start()
            credServer = sockServer
        } catch {
            logger.error("Failed to start credential socket: \(error.localizedDescription)")
            emit(.error, error: "Failed to open credential socket")
            return
        }

        // Step 5: Launch Node.js ncm-api
        do {
            try launchNcmApi(runtime: discovered, ncmPort: ncmPort)
        } catch {
            logger.error("Failed to launch ncm-api: \(error.localizedDescription)")
            stopInternal()
            emit(.error, error: "Failed to launch ncm-api")
            return
        }

        // Step 6: Wait for ncm-api health
        if !waitForHTTPHealth(url: URL(string: "http://127.0.0.1:\(ncmPort)/health")!, timeout: 15.0, process: ncmProcess) {
            logger.error("ncm-api failed health check on port \(ncmPort)")
            stopInternal()
            emit(.error, error: "ncm-api failed to start on port \(ncmPort)")
            return
        }

        // Step 7: Launch Python FastAPI Bridge
        do {
            try launchPythonBridge(runtime: discovered, bridgePort: bridgePort, ncmPort: ncmPort)
        } catch {
            logger.error("Failed to launch Python bridge: \(error.localizedDescription)")
            stopInternal()
            emit(.error, error: "Failed to launch Python bridge")
            return
        }
        persistPIDs()

        // Step 8: Wait for Bridge /api/admin/status
        if !waitForAdminStatus(port: bridgePort, timeout: 15.0, process: bridgeProcess) {
            logger.error("Python bridge failed readiness check on port \(bridgePort)")
            stopInternal()
            emit(.error, error: "Bridge failed to become ready on port \(bridgePort)")
            return
        }

        // Step 9: Update final state & begin monitoring
        let initialState = resolveStateFromSnapshot(latestSnapshot)
        logger.info("Bridge services started cleanly (state=\(initialState.rawValue), port=\(bridgePort))")
        emit(initialState, error: nil)
        startMonitorTimer()
    }

    private func launchNcmApi(runtime: BundledRuntimePaths, ncmPort: Int) throws {
        let proc = Process()
        proc.executableURL = runtime.nodeExecutable
        proc.arguments = [runtime.ncmServerScript.path]
        proc.currentDirectoryURL = runtime.ncmServerScript.deletingLastPathComponent()
        proc.environment = [
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": FileManager.default.homeDirectoryForCurrentUser.path,
            "NCM_API_PORT": String(ncmPort)
        ]

        let handle = openAppendLog(paths.ncmLogFile)
        ncmLogHandle = handle
        proc.standardOutput = handle
        proc.standardError = handle
        proc.terminationHandler = { [weak self] finished in
            self?.handleChildExit(finished, name: "ncm-api")
        }
        try proc.run()
        _ = setpgid(proc.processIdentifier, proc.processIdentifier)
        ncmProcess = proc
    }

    private func launchPythonBridge(runtime: BundledRuntimePaths, bridgePort: Int, ncmPort: Int) throws {
        let proc = Process()
        proc.executableURL = runtime.pythonExecutable
        proc.arguments = ["-s", "-m", "papercrate.server"]
        proc.currentDirectoryURL = paths.appSupportDir

        let pyPath: String
        if runtime.pythonSitePackages == runtime.pythonSrcDir {
            pyPath = runtime.pythonSrcDir.path
        } else {
            pyPath = "\(runtime.pythonSrcDir.path):\(runtime.pythonSitePackages.path)"
        }

        var env: [String: String] = [
            "PATH": "/usr/bin:/bin:/usr/sbin:/sbin",
            "HOME": FileManager.default.homeDirectoryForCurrentUser.path,
            "PYTHONHOME": runtime.pythonHome.path,
            "PYTHONPATH": pyPath,
            "PYTHONDONTWRITEBYTECODE": "1",
            "PYTHONUNBUFFERED": "1",
            "PAPERCRATE_APP_MODE": "1",
            "PAPERCRATE_DATA_DIR": paths.appSupportDir.path,
            "PAPERCRATE_CACHE_DIR": paths.cacheDir.path,
            "PAPERCRATE_LOG_DIR": paths.logsDir.path,
            "PAPERCRATE_ASSETS_DIR": runtime.assetsDir.path,
            "PAPERCRATE_HOST": "0.0.0.0",
            "PAPERCRATE_PORT": String(bridgePort),
            "PAPERCRATE_NCM_API_URL": "http://127.0.0.1:\(ncmPort)",
            "PAPERCRATE_ADMIN_TOKEN": adminToken,
            "PAPERCRATE_CRED_SOCKET": paths.credSocketFile.path,
            "PAPERCRATE_DEVICE_TOKEN": settings.deviceToken,
            "PAPERCRATE_PREFERRED_IFACE": settings.preferredInterface,
            "PAPERCRATE_ADVERTISE_IP": settings.advertiseIP,
            "PAPERCRATE_MIRROR_ENABLED": settings.mirrorEnabled ? "1" : "0",
            "PAPERCRATE_CACHE_MAX_MB": String(settings.cacheMaxMB),
            "PAPERCRATE_LOG_LEVEL": settings.logLevel,
            "PAPERCRATE_LANGUAGE": settings.language.bridgeCode
        ]
        if let fonts = runtime.fontsDir {
            env["PAPERCRATE_FONTS_DIR"] = fonts.path
        }
        if let mc = runtime.mediaControlBinary {
            env["PAPERCRATE_MEDIA_CONTROL_BIN"] = mc.path
        }
        proc.environment = env

        let handle = openAppendLog(paths.bridgeLogFile)
        bridgeLogHandle = handle
        proc.standardOutput = handle
        proc.standardError = handle
        proc.terminationHandler = { [weak self] finished in
            self?.handleChildExit(finished, name: "papercrate-bridge")
        }
        try proc.run()
        _ = setpgid(proc.processIdentifier, proc.processIdentifier)
        bridgeProcess = proc
    }

    private func openAppendLog(_ url: URL) -> FileHandle {
        let fm = FileManager.default
        try? fm.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        if !fm.fileExists(atPath: url.path) {
            fm.createFile(atPath: url.path, contents: nil, attributes: [.posixPermissions: 0o600])
        } else if let attrs = try? fm.attributesOfItem(atPath: url.path),
                  let size = attrs[.size] as? UInt64,
                  size > 5 * 1024 * 1024 {
            let rotated = URL(fileURLWithPath: "\(url.path).1")
            try? fm.removeItem(at: rotated)
            try? fm.moveItem(at: url, to: rotated)
            fm.createFile(atPath: url.path, contents: nil, attributes: [.posixPermissions: 0o600])
        }
        return (try? FileHandle(forWritingTo: url)).map {
            _ = try? $0.seekToEnd()
            return $0
        } ?? FileHandle.nullDevice
    }

    private func waitForHTTPHealth(url: URL, timeout: TimeInterval, process: Process?) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if stopRequested { return false }
            if let process, !process.isRunning {
                return false
            }
            let sem = DispatchSemaphore(value: 0)
            var ok = false
            var req = URLRequest(url: url)
            req.timeoutInterval = 1.0
            URLSession.shared.dataTask(with: req) { _, resp, _ in
                if let http = resp as? HTTPURLResponse, http.statusCode == 200 {
                    ok = true
                }
                sem.signal()
            }.resume()
            _ = sem.wait(timeout: .now() + 1.2)
            if ok { return true }
            Thread.sleep(forTimeInterval: 0.2)
        }
        return false
    }

    private func waitForAdminStatus(port: Int, timeout: TimeInterval, process: Process?) -> Bool {
        let deadline = Date().addingTimeInterval(timeout)
        while Date() < deadline {
            if stopRequested { return false }
            if let process, !process.isRunning {
                return false
            }
            let sem = DispatchSemaphore(value: 0)
            var fetched: DesktopStatusSnapshot?
            Task {
                fetched = try? await self.apiClient.fetchAdminStatus()
                sem.signal()
            }
            _ = sem.wait(timeout: .now() + 1.5)
            if let fetched {
                latestSnapshot = fetched
                return true
            }
            Thread.sleep(forTimeInterval: 0.25)
        }
        return false
    }

    private func resolveStateFromSnapshot(_ snapshot: DesktopStatusSnapshot?) -> ServiceLifecycleState {
        guard let snapshot else { return .running }
        if snapshot.lan_ip == "127.0.0.1" && !snapshot.mdns.registered {
            return .waitingNetwork
        }
        return .running
    }

    private func startMonitorTimer() {
        stopMonitorTimer()
        let timer = DispatchSource.makeTimerSource(queue: queue)
        timer.schedule(deadline: .now() + 3.0, repeating: 3.0)
        timer.setEventHandler { [weak self] in
            guard let self else { return }
            let generation = self.serviceGeneration
            Task { await self.pollHealthOnce(generation: generation) }
        }
        monitorTimer = timer
        timer.resume()
    }

    private func stopMonitorTimer() {
        monitorTimer?.cancel()
        monitorTimer = nil
    }

    private func pollHealthOnce(generation: UInt64) async {
        do {
            let snap = try await apiClient.fetchAdminStatus()
            queue.async {
                guard generation == self.serviceGeneration, !self.stopRequested,
                      self.bridgeProcess != nil else { return }
                self.latestSnapshot = snap
                let resolved = self.resolveStateFromSnapshot(snap)
                self.emit(resolved, error: nil)
            }
        } catch {
            // Process termination handler handles crash recovery
        }
    }

    private func handleChildExit(_ process: Process, name: String) {
        queue.async {
            guard !self.stopRequested,
                  self.bridgeProcess === process || self.ncmProcess === process else { return }
            let status = process.terminationStatus
            self.logger.warn("Child process \(name) exited unexpectedly with status \(status)")
            self.stopInternal(keepErrorState: true)

            guard self.settings.autoRestartBridge else {
                self.emit(.error, error: "\(name) exited unexpectedly (status \(status))")
                return
            }

            let now = Date()
            self.restartTimestamps = self.restartTimestamps.filter { now.timeIntervalSince($0) <= self.restartWindowSeconds }
            guard self.restartTimestamps.count < self.maxRestartsInWindow else {
                let msg = "\(name) crashed repeatedly; automatic restart paused"
                self.logger.error(msg)
                self.emit(.error, error: msg)
                return
            }

            let attempt = self.restartTimestamps.count
            self.restartTimestamps.append(now)
            let delay = Self.restartDelaySeconds(attemptIndex: attempt)
            self.logger.info("Scheduling bridge restart attempt \(attempt + 1) in \(delay)s")
            self.emit(.starting, error: nil)
            let generation = self.serviceGeneration
            self.queue.asyncAfter(deadline: .now() + delay) {
                guard generation == self.serviceGeneration, !self.stopRequested else { return }
                self.startInternal()
            }
        }
    }

    private func stopInternal(keepErrorState: Bool = false, emitAsync: Bool = true) {
        serviceGeneration &+= 1
        stopMonitorTimer()

        terminateProcessGroup(bridgeProcess)
        bridgeProcess = nil
        terminateProcessGroup(ncmProcess)
        ncmProcess = nil

        try? bridgeLogHandle?.close()
        bridgeLogHandle = nil
        try? ncmLogHandle?.close()
        ncmLogHandle = nil

        credServer?.stop()
        credServer = nil
        try? FileManager.default.removeItem(at: paths.pidStateFile)

        latestSnapshot = nil
        if !keepErrorState {
            if emitAsync {
                emit(.stopped, error: nil)
            } else {
                lifecycleState = .stopped
                lastError = nil
            }
        }
    }

    private func terminateProcessGroup(_ proc: Process?) {
        guard let proc else { return }
        let pid = proc.processIdentifier
        if proc.isRunning {
            _ = Darwin.kill(-pid, SIGTERM)
            _ = Darwin.kill(pid, SIGTERM)
            proc.terminate()
            let deadline = Date().addingTimeInterval(2.0)
            while proc.isRunning && Date() < deadline {
                Thread.sleep(forTimeInterval: 0.05)
            }
            if proc.isRunning {
                _ = Darwin.kill(-pid, SIGKILL)
                _ = Darwin.kill(pid, SIGKILL)
            }
        }
    }

    private func persistPIDs() {
        let state = PersistedPIDs(
            ncmPid: ncmProcess?.processIdentifier,
            bridgePid: bridgeProcess?.processIdentifier
        )
        if let data = try? JSONEncoder().encode(state) {
            try? data.write(to: paths.pidStateFile, options: .atomic)
        }
    }

    private func reapOwnedOrphans() {
        guard let data = try? Data(contentsOf: paths.pidStateFile),
              let saved = try? JSONDecoder().decode(PersistedPIDs.self, from: data) else {
            return
        }
        if let pid = saved.bridgePid {
            terminateIfOwned(pid: pid, expectedToken: "papercrate.server")
        }
        if let pid = saved.ncmPid {
            terminateIfOwned(pid: pid, expectedToken: "ncm-api/server.mjs")
        }
        try? FileManager.default.removeItem(at: paths.pidStateFile)
    }

    private func terminateIfOwned(pid: Int32, expectedToken: String) {
        guard pid > 1, Darwin.kill(pid, 0) == 0 else { return }
        let ps = Process()
        ps.executableURL = URL(fileURLWithPath: "/bin/ps")
        ps.arguments = ["-p", String(pid), "-o", "args="]
        let pipe = Pipe()
        ps.standardOutput = pipe
        ps.standardError = FileHandle.nullDevice
        guard (try? ps.run()) != nil else { return }
        ps.waitUntilExit()
        let cmdLine = String(data: pipe.fileHandleForReading.readDataToEndOfFile(), encoding: .utf8) ?? ""
        guard cmdLine.contains(expectedToken) else { return }

        logger.warn("Reaping orphaned PaperCrate process \(pid): \(expectedToken)")
        _ = Darwin.kill(-pid, SIGTERM)
        _ = Darwin.kill(pid, SIGTERM)
        Thread.sleep(forTimeInterval: 0.4)
        if Darwin.kill(pid, 0) == 0 {
            _ = Darwin.kill(-pid, SIGKILL)
            _ = Darwin.kill(pid, SIGKILL)
        }
    }
}
