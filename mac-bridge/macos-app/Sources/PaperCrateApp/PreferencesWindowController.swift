import AppKit
import Foundation
import PaperCrateCore

public final class PreferencesWindowController: NSWindowController {
    private let settings: AppSettings
    private let serviceManager: BridgeServiceManager
    private let loginManager = LaunchAtLoginManager()
    private let onOpenQRLogin: () -> Void
    private let onOpenLogs: () -> Void
    private let onExportDiagnostics: () -> Void
    private let onSettingsChanged: () -> Void

    private let tabView = NSTabView()

    // Tab 1: General & Service
    private let serviceStatusLabel = NSTextField(labelWithString: "")
    private let startStopButton = NSButton(title: "", target: nil, action: nil)
    private let restartButton = NSButton(title: "", target: nil, action: nil)
    private let launchAtLoginCheck = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    private let autoStartCheck = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    private let autoRestartCheck = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    private let languagePopup = NSPopUpButton()
    private let checkUpdatesButton = NSButton(title: "", target: nil, action: nil)

    // Tab 2: Account & Playback
    private let accountStatusLabel = NSTextField(labelWithString: "")
    private let accountButton = NSButton(title: "", target: nil, action: nil)
    private let refreshShelfButton = NSButton(title: "", target: nil, action: nil)
    private let mirrorCheck = NSButton(checkboxWithTitle: "", target: nil, action: nil)
    private let mirrorStatusLabel = NSTextField(labelWithString: "")
    private let cacheLimitField = NSTextField()
    private let cacheUsageLabel = NSTextField(labelWithString: "")
    private let clearCacheButton = NSButton(title: "", target: nil, action: nil)

    // Tab 3: Network & Diagnostics
    private let interfacePopup = NSPopUpButton()
    private let advertiseIPField = NSTextField()
    private let bridgePortField = NSTextField()
    private let ncmPortField = NSTextField()
    private let mdnsStatusLabel = NSTextField(labelWithString: "")
    private let deviceTelemetryLabel = NSTextField(labelWithString: "")
    private let logLevelPopup = NSPopUpButton()
    private let viewLogsButton = NSButton(title: "", target: nil, action: nil)
    private let exportDiagButton = NSButton(title: "", target: nil, action: nil)

    private let saveButton = NSButton(title: "", target: nil, action: nil)

    public init(
        settings: AppSettings,
        serviceManager: BridgeServiceManager,
        onOpenQRLogin: @escaping () -> Void,
        onOpenLogs: @escaping () -> Void,
        onExportDiagnostics: @escaping () -> Void,
        onSettingsChanged: @escaping () -> Void
    ) {
        self.settings = settings
        self.serviceManager = serviceManager
        self.onOpenQRLogin = onOpenQRLogin
        self.onOpenLogs = onOpenLogs
        self.onExportDiagnostics = onExportDiagnostics
        self.onSettingsChanged = onSettingsChanged

        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 490, height: 435),
            styleMask: [.titled, .closable],
            backing: .buffered,
            defer: false
        )
        window.title = L10n.text("prefs.title", settings.language)
        window.center()
        super.init(window: window)
        setupUI()
        loadValues()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func setupUI() {
        guard let content = window?.contentView else { return }
        let lang = settings.language

        tabView.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(tabView)

        let footer = NSStackView()
        footer.orientation = .horizontal
        footer.translatesAutoresizingMaskIntoConstraints = false
        saveButton.title = L10n.text("prefs.applyRestart", lang)
        saveButton.bezelStyle = .rounded
        saveButton.keyEquivalent = "\r"
        saveButton.target = self
        saveButton.action = #selector(saveClicked)
        footer.addArrangedSubview(NSView())
        footer.addArrangedSubview(saveButton)
        content.addSubview(footer)

        NSLayoutConstraint.activate([
            tabView.topAnchor.constraint(equalTo: content.topAnchor, constant: 14),
            tabView.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            tabView.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            tabView.bottomAnchor.constraint(equalTo: footer.topAnchor, constant: -12),
            footer.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            footer.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            footer.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -14)
        ])

        // Tab 1: General & Service
        let generalTab = NSTabViewItem(identifier: "general")
        generalTab.label = L10n.text("prefs.tab.general", lang)
        let generalStack = makeTabStack(in: generalTab)

        generalStack.addArrangedSubview(makeHeader(L10n.text("prefs.serviceControl", lang)))
        serviceStatusLabel.font = NSFont.systemFont(ofSize: 12)
        let svcRow = NSStackView()
        svcRow.orientation = .horizontal
        svcRow.alignment = .centerY
        svcRow.spacing = 8
        startStopButton.bezelStyle = .rounded
        startStopButton.target = self
        startStopButton.action = #selector(startStopClicked)
        restartButton.title = L10n.text("action.restartService", lang)
        restartButton.bezelStyle = .rounded
        restartButton.target = self
        restartButton.action = #selector(restartClicked)
        svcRow.addArrangedSubview(serviceStatusLabel)
        svcRow.addArrangedSubview(NSView())
        svcRow.addArrangedSubview(startStopButton)
        svcRow.addArrangedSubview(restartButton)
        generalStack.addArrangedSubview(svcRow)
        svcRow.widthAnchor.constraint(equalTo: generalStack.widthAnchor).isActive = true

        generalStack.addArrangedSubview(makeHeader(L10n.text("prefs.general", lang)))
        launchAtLoginCheck.title = L10n.text("prefs.launchAtLogin", lang)
        launchAtLoginCheck.isEnabled = loginManager.isSupported
        autoStartCheck.title = L10n.text("prefs.autoStartBridge", lang)
        autoRestartCheck.title = L10n.text("prefs.autoRestart", lang)
        generalStack.addArrangedSubview(launchAtLoginCheck)
        generalStack.addArrangedSubview(autoStartCheck)
        generalStack.addArrangedSubview(autoRestartCheck)

        languagePopup.addItems(withTitles: ["System", "简体中文", "English"])
        generalStack.addArrangedSubview(makeRow(label: L10n.text("prefs.language", lang), control: languagePopup))

        checkUpdatesButton.title = L10n.text("prefs.checkUpdates", lang)
        checkUpdatesButton.bezelStyle = .rounded
        checkUpdatesButton.target = self
        checkUpdatesButton.action = #selector(checkUpdatesClicked)
        generalStack.addArrangedSubview(checkUpdatesButton)
        tabView.addTabViewItem(generalTab)

        // Tab 2: Account & Playback
        let accountTab = NSTabViewItem(identifier: "account")
        accountTab.label = L10n.text("prefs.tab.account", lang)
        let accountStack = makeTabStack(in: accountTab)

        accountStack.addArrangedSubview(makeHeader(L10n.text("prefs.account", lang)))
        accountStatusLabel.font = NSFont.systemFont(ofSize: 12)
        accountButton.bezelStyle = .rounded
        accountButton.target = self
        accountButton.action = #selector(accountClicked)
        refreshShelfButton.title = L10n.text("action.refreshShelf", lang)
        refreshShelfButton.bezelStyle = .rounded
        refreshShelfButton.target = self
        refreshShelfButton.action = #selector(refreshShelfClicked)
        let acctRow = NSStackView()
        acctRow.orientation = .horizontal
        acctRow.alignment = .centerY
        acctRow.spacing = 8
        acctRow.addArrangedSubview(accountStatusLabel)
        acctRow.addArrangedSubview(NSView())
        acctRow.addArrangedSubview(accountButton)
        acctRow.addArrangedSubview(refreshShelfButton)
        accountStack.addArrangedSubview(acctRow)
        acctRow.widthAnchor.constraint(equalTo: accountStack.widthAnchor).isActive = true

        accountStack.addArrangedSubview(makeHeader(L10n.text("prefs.playback", lang)))
        mirrorCheck.title = L10n.text("prefs.mirrorEnabled", lang)
        mirrorStatusLabel.font = NSFont.systemFont(ofSize: 11)
        mirrorStatusLabel.textColor = .secondaryLabelColor
        accountStack.addArrangedSubview(mirrorCheck)
        accountStack.addArrangedSubview(mirrorStatusLabel)

        accountStack.addArrangedSubview(makeHeader(L10n.text("prefs.cache", lang)))
        accountStack.addArrangedSubview(makeRow(label: L10n.text("prefs.cacheLimit", lang), control: cacheLimitField))
        cacheUsageLabel.font = NSFont.systemFont(ofSize: 11)
        cacheUsageLabel.textColor = .secondaryLabelColor
        clearCacheButton.title = L10n.text("prefs.clearCache", lang)
        clearCacheButton.bezelStyle = .rounded
        clearCacheButton.target = self
        clearCacheButton.action = #selector(clearCacheClicked)
        let cacheRow = NSStackView()
        cacheRow.orientation = .horizontal
        cacheRow.alignment = .centerY
        cacheRow.spacing = 8
        cacheRow.addArrangedSubview(cacheUsageLabel)
        cacheRow.addArrangedSubview(NSView())
        cacheRow.addArrangedSubview(clearCacheButton)
        accountStack.addArrangedSubview(cacheRow)
        cacheRow.widthAnchor.constraint(equalTo: accountStack.widthAnchor).isActive = true
        tabView.addTabViewItem(accountTab)

        // Tab 3: Network & Diagnostics
        let netTab = NSTabViewItem(identifier: "network")
        netTab.label = L10n.text("prefs.tab.network", lang)
        let netStack = makeTabStack(in: netTab)

        netStack.addArrangedSubview(makeHeader(L10n.text("prefs.network", lang)))
        netStack.addArrangedSubview(makeRow(label: L10n.text("prefs.interface", lang), control: interfacePopup))
        advertiseIPField.placeholderString = "e.g. 192.168.1.50"
        netStack.addArrangedSubview(makeRow(label: L10n.text("prefs.advertiseIp", lang), control: advertiseIPField))
        netStack.addArrangedSubview(makeRow(label: L10n.text("prefs.bridgePort", lang), control: bridgePortField))
        netStack.addArrangedSubview(makeRow(label: L10n.text("prefs.ncmPort", lang), control: ncmPortField))

        netStack.addArrangedSubview(makeHeader(L10n.text("prefs.debugInfo", lang)))
        mdnsStatusLabel.font = NSFont.systemFont(ofSize: 11)
        mdnsStatusLabel.textColor = .secondaryLabelColor
        mdnsStatusLabel.isSelectable = true
        mdnsStatusLabel.maximumNumberOfLines = 2
        deviceTelemetryLabel.font = NSFont.systemFont(ofSize: 11)
        deviceTelemetryLabel.textColor = .secondaryLabelColor
        deviceTelemetryLabel.isSelectable = true
        deviceTelemetryLabel.maximumNumberOfLines = 2
        netStack.addArrangedSubview(mdnsStatusLabel)
        netStack.addArrangedSubview(deviceTelemetryLabel)

        netStack.addArrangedSubview(makeHeader(L10n.text("prefs.logLevel", lang)))
        logLevelPopup.addItems(withTitles: ["INFO", "DEBUG", "WARNING", "ERROR"])
        netStack.addArrangedSubview(makeRow(label: L10n.text("prefs.logLevel", lang), control: logLevelPopup))

        let diagRow = NSStackView()
        diagRow.orientation = .horizontal
        diagRow.spacing = 8
        viewLogsButton.title = L10n.text("action.viewLogs", lang)
        viewLogsButton.bezelStyle = .rounded
        viewLogsButton.target = self
        viewLogsButton.action = #selector(viewLogsClicked)
        exportDiagButton.title = L10n.text("action.exportDiag", lang)
        exportDiagButton.bezelStyle = .rounded
        exportDiagButton.target = self
        exportDiagButton.action = #selector(exportDiagClicked)
        diagRow.addArrangedSubview(viewLogsButton)
        diagRow.addArrangedSubview(exportDiagButton)
        netStack.addArrangedSubview(diagRow)
        tabView.addTabViewItem(netTab)
    }

    public func loadValues() {
        let lang = settings.language
        let state = serviceManager.lifecycleState
        switch state {
        case .starting: serviceStatusLabel.stringValue = L10n.text("status.starting", lang)
        case .running: serviceStatusLabel.stringValue = L10n.text("status.running", lang)
        case .waitingNetwork: serviceStatusLabel.stringValue = L10n.text("status.waitingNetwork", lang)
        case .stopped: serviceStatusLabel.stringValue = L10n.text("status.stopped", lang)
        case .error: serviceStatusLabel.stringValue = "\(L10n.text("status.error", lang))"
        }
        startStopButton.title = (state == .stopped || state == .error) ? L10n.text("action.startService", lang) : L10n.text("action.stopService", lang)

        launchAtLoginCheck.state = (loginManager.isEnabled() || settings.launchAtLogin) ? .on : .off
        autoStartCheck.state = settings.autoStartBridge ? .on : .off
        autoRestartCheck.state = settings.autoRestartBridge ? .on : .off
        mirrorCheck.state = settings.mirrorEnabled ? .on : .off

        switch settings.language {
        case .system: languagePopup.selectItem(at: 0)
        case .zhHans: languagePopup.selectItem(at: 1)
        case .en: languagePopup.selectItem(at: 2)
        }

        interfacePopup.removeAllItems()
        interfacePopup.addItem(withTitle: "auto")
        if let ifaces = serviceManager.latestSnapshot?.interfaces {
            for item in ifaces where item.name != "auto" {
                interfacePopup.addItem(withTitle: "\(item.name) (\(item.ip))")
            }
        }
        let prefIface = settings.preferredInterface
        if let match = interfacePopup.itemTitles.first(where: { $0 == prefIface || $0.hasPrefix("\(prefIface) ") }) {
            interfacePopup.selectItem(withTitle: match)
        }

        advertiseIPField.stringValue = settings.advertiseIP
        bridgePortField.stringValue = String(settings.bridgePort)
        ncmPortField.stringValue = String(settings.ncmApiPort)
        cacheLimitField.stringValue = String(settings.cacheMaxMB)
        logLevelPopup.selectItem(withTitle: settings.logLevel)

        let snap = serviceManager.latestSnapshot
        let isAuth = snap?.auth == true
        let running = (state == .running || state == .waitingNetwork)
        accountStatusLabel.stringValue = isAuth
            ? "\(L10n.text("music.auth.loggedIn", lang)) (\(snap?.crate_count ?? 0))"
            : L10n.text("music.auth.guest", lang)
        accountButton.title = isAuth ? L10n.text("action.logout", lang) : L10n.text("action.qrLogin", lang)
        accountButton.isEnabled = running
        refreshShelfButton.isEnabled = running
        clearCacheButton.isEnabled = running

        if let m = snap?.mirror {
            mirrorStatusLabel.stringValue = m.available ? "media-control: \(m.version.isEmpty ? "ready" : m.version)" : "\(m.status) \(m.reason)"
        } else {
            mirrorStatusLabel.stringValue = ""
        }
        if let cache = snap?.cache {
            let mb = Double(cache.total_bytes) / (1024.0 * 1024.0)
            cacheUsageLabel.stringValue = String(format: "%.1f MB (%d covers, %d audio)", mb, cache.cover_files, cache.audio_files)
        } else {
            cacheUsageLabel.stringValue = "-"
        }

        if let snap {
            mdnsStatusLabel.stringValue = snap.mdns.registered
                ? "\(L10n.text("device.mdns.ok", lang)): \(snap.mdns.service_name) (\(snap.mdns.advertised_ip):\(snap.mdns.port))"
                : "\(L10n.text("device.mdns.off", lang))\(snap.mdns.error.isEmpty ? "" : " (\(snap.mdns.error))")"

            var metaParts: [String] = []
            if let ip = snap.device.last_client_ip, !ip.isEmpty {
                metaParts.append("IP: \(ip)")
            }
            if let lastSeen = snap.device.last_seen_epoch {
                let dt = Date(timeIntervalSince1970: lastSeen)
                let df = DateFormatter()
                df.timeStyle = .medium
                df.dateStyle = .none
                metaParts.append("\(L10n.text("device.lastSeen", lang)): \(df.string(from: dt))")
            } else {
                metaParts.append("\(L10n.text("device.lastSeen", lang)): \(L10n.text("device.never", lang))")
            }
            if let batt = snap.device.battery_pct {
                let usb = (snap.device.ext_pwr == true) ? " USB" : ""
                metaParts.append("\(L10n.text("device.battery", lang)): \(batt)%\(usb)")
            }
            if let posture = snap.device.posture, !posture.isEmpty {
                metaParts.append("\(L10n.text("device.posture", lang)): \(posture)")
            }
            deviceTelemetryLabel.stringValue = metaParts.joined(separator: " · ")
        } else {
            mdnsStatusLabel.stringValue = L10n.text("device.mdns.off", lang)
            deviceTelemetryLabel.stringValue = L10n.text("device.never", lang)
        }
    }

    private func makeTabStack(in item: NSTabViewItem) -> NSStackView {
        let view = NSView()
        item.view = view
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 10
        stack.translatesAutoresizingMaskIntoConstraints = false
        view.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: view.topAnchor, constant: 14),
            stack.leadingAnchor.constraint(equalTo: view.leadingAnchor, constant: 14),
            stack.trailingAnchor.constraint(equalTo: view.trailingAnchor, constant: -14)
        ])
        return stack
    }

    private func makeHeader(_ title: String) -> NSTextField {
        let lbl = NSTextField(labelWithString: title)
        lbl.font = NSFont.systemFont(ofSize: 12, weight: .semibold)
        return lbl
    }

    private func makeRow(label: String, control: NSView) -> NSStackView {
        let row = NSStackView()
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 10
        let lbl = NSTextField(labelWithString: label)
        lbl.alignment = .right
        lbl.translatesAutoresizingMaskIntoConstraints = false
        lbl.widthAnchor.constraint(equalToConstant: 165).isActive = true
        row.addArrangedSubview(lbl)
        row.addArrangedSubview(control)
        return row
    }

    @objc private func startStopClicked() {
        if serviceManager.lifecycleState == .stopped || serviceManager.lifecycleState == .error {
            serviceManager.start()
        } else {
            serviceManager.stop()
        }
    }

    @objc private func restartClicked() {
        serviceManager.restart()
    }

    @objc private func accountClicked() {
        if serviceManager.latestSnapshot?.auth == true {
            Task { @MainActor in
                try? await serviceManager.apiClient.logout()
                self.loadValues()
            }
        } else {
            onOpenQRLogin()
        }
    }

    @objc private func refreshShelfClicked() {
        Task { @MainActor in
            try? await serviceManager.apiClient.refreshShelf()
            self.loadValues()
        }
    }

    @objc private func clearCacheClicked() {
        Task { @MainActor in
            try? await serviceManager.apiClient.clearCache()
            self.loadValues()
        }
    }

    @objc private func viewLogsClicked() { onOpenLogs() }
    @objc private func exportDiagClicked() { onExportDiagnostics() }

    @objc private func checkUpdatesClicked() {
        let ver = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.1.0"
        let alert = NSAlert()
        alert.messageText = L10n.text("update.title", settings.language)
        alert.informativeText = String(format: L10n.text("update.body", settings.language), ver)
        alert.addButton(withTitle: "OK")
        alert.runModal()
    }

    @objc private func saveClicked() {
        let oldBridgePort = settings.bridgePort
        let oldNcmPort = settings.ncmApiPort

        let loginWanted = (launchAtLoginCheck.state == .on)
        settings.launchAtLogin = loginWanted
        _ = loginManager.setEnabled(loginWanted)

        settings.autoStartBridge = (autoStartCheck.state == .on)
        settings.autoRestartBridge = (autoRestartCheck.state == .on)
        settings.mirrorEnabled = (mirrorCheck.state == .on)

        switch languagePopup.indexOfSelectedItem {
        case 1: settings.language = .zhHans
        case 2: settings.language = .en
        default: settings.language = .system
        }

        let rawIface = interfacePopup.titleOfSelectedItem ?? "auto"
        settings.preferredInterface = rawIface.components(separatedBy: " ").first ?? "auto"
        settings.advertiseIP = advertiseIPField.stringValue

        if let p = Int(bridgePortField.stringValue), (1024...65535).contains(p) {
            settings.bridgePort = p
        }
        if let np = Int(ncmPortField.stringValue), (1024...65535).contains(np) {
            settings.ncmApiPort = np
        }
        if let mb = Int(cacheLimitField.stringValue) {
            settings.cacheMaxMB = mb
        }
        settings.logLevel = logLevelPopup.titleOfSelectedItem ?? "INFO"

        onSettingsChanged()

        if settings.bridgePort != oldBridgePort || settings.ncmApiPort != oldNcmPort {
            serviceManager.applyUpdatedSettings()
        } else {
            Task {
                try? await serviceManager.apiClient.updateRuntimeConfig([
                    "mirror_enabled": settings.mirrorEnabled,
                    "preferred_iface": settings.preferredInterface,
                    "advertise_ip": settings.advertiseIP,
                    "cache_max_mb": settings.cacheMaxMB,
                    "log_level": settings.logLevel
                ])
            }
        }
        close()
    }
}
