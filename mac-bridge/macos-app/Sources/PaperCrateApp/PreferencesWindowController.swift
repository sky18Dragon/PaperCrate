import AppKit
import Foundation
import PaperCrateCore

private final class SettingsCardView: NSView {
    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    override var wantsUpdateLayer: Bool { true }

    override func updateLayer() {
        effectiveAppearance.performAsCurrentDrawingAppearance {
            layer?.backgroundColor = NSColor.controlBackgroundColor.withAlphaComponent(0.75).cgColor
            layer?.borderColor = NSColor.separatorColor.withAlphaComponent(0.42).cgColor
            layer?.borderWidth = 1.0
            layer?.cornerRadius = 10.0
        }
    }

    override func viewDidChangeEffectiveAppearance() {
        super.viewDidChangeEffectiveAppearance()
        needsDisplay = true
    }
}

public final class PreferencesWindowController: NSWindowController, NSToolbarDelegate {
    private enum PaneIdentifier {
        static let general = NSToolbarItem.Identifier("general")
        static let account = NSToolbarItem.Identifier("account")
        static let network = NSToolbarItem.Identifier("network")
    }

    private let settings: AppSettings
    private let serviceManager: BridgeServiceManager
    private let loginManager = LaunchAtLoginManager()
    private let onOpenQRLogin: () -> Void
    private let onOpenLogs: () -> Void
    private let onExportDiagnostics: () -> Void
    private let onSettingsChanged: () -> Void

    private let paneContainer = NSView()
    private let generalPane = NSView()
    private let accountPane = NSView()
    private let networkPane = NSView()
    private var activePaneID: NSToolbarItem.Identifier = PaneIdentifier.general
    private var toolbarItems: [(NSToolbarItem, String)] = []
    private var localizedLabels: [(NSTextField, String)] = []

    // Pane 1: General
    private let serviceDot = NSView()
    private let serviceStatusLabel = NSTextField(labelWithString: "")
    private let startStopButton = NSButton(title: "", target: nil, action: nil)
    private let restartButton = NSButton(title: "", target: nil, action: nil)
    private let launchAtLoginSwitch = NSSwitch()
    private let autoStartSwitch = NSSwitch()
    private let autoRestartSwitch = NSSwitch()
    private let languagePopup = NSPopUpButton()
    private let versionValueLabel = NSTextField(labelWithString: "")
    private let checkUpdatesButton = NSButton(title: "", target: nil, action: nil)

    // Pane 2: Account & Playback
    private let accountDot = NSView()
    private let accountStatusLabel = NSTextField(labelWithString: "")
    private let accountButton = NSButton(title: "", target: nil, action: nil)
    private let refreshShelfButton = NSButton(title: "", target: nil, action: nil)
    private let mirrorSwitch = NSSwitch()
    private let mirrorStatusLabel = NSTextField(labelWithString: "")
    private let cacheLimitField = NSTextField()
    private let cacheUsageLabel = NSTextField(labelWithString: "")
    private let clearCacheButton = NSButton(title: "", target: nil, action: nil)

    // Pane 3: Network & Diagnostics
    private let interfacePopup = NSPopUpButton()
    private let advertiseIPField = NSTextField()
    private let bridgePortField = NSTextField()
    private let ncmPortField = NSTextField()
    private let mdnsStatusLabel = NSTextField(labelWithString: "")
    private let deviceTelemetryLabel = NSTextField(labelWithString: "")
    private let logLevelPopup = NSPopUpButton()
    private let viewLogsButton = NSButton(title: "", target: nil, action: nil)
    private let exportDiagButton = NSButton(title: "", target: nil, action: nil)

    // Footer
    private let cancelButton = NSButton(title: "", target: nil, action: nil)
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
            contentRect: NSRect(x: 0, y: 0, width: 540, height: 520),
            styleMask: [.titled, .closable],
            backing: .buffered,
            defer: false
        )
        window.title = L10n.text("prefs.title", settings.language)
        window.toolbarStyle = .preference
        window.center()
        super.init(window: window)
        setupToolbar(in: window)
        setupUI()
        selectPane(PaneIdentifier.general)
        loadValues()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func setupToolbar(in window: NSWindow) {
        let toolbar = NSToolbar(identifier: "PaperCratePreferencesToolbar")
        toolbar.delegate = self
        toolbar.allowsUserCustomization = false
        toolbar.autosavesConfiguration = false
        toolbar.displayMode = .iconAndLabel
        toolbar.selectedItemIdentifier = PaneIdentifier.general
        window.toolbar = toolbar
    }

    public func toolbarAllowedItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [PaneIdentifier.general, PaneIdentifier.account, PaneIdentifier.network]
    }

    public func toolbarDefaultItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [PaneIdentifier.general, PaneIdentifier.account, PaneIdentifier.network]
    }

    public func toolbarSelectableItemIdentifiers(_ toolbar: NSToolbar) -> [NSToolbarItem.Identifier] {
        [PaneIdentifier.general, PaneIdentifier.account, PaneIdentifier.network]
    }

    public func toolbar(
        _ toolbar: NSToolbar,
        itemForItemIdentifier itemIdentifier: NSToolbarItem.Identifier,
        willBeInsertedIntoToolbar flag: Bool
    ) -> NSToolbarItem? {
        let lang = settings.language
        let item = NSToolbarItem(itemIdentifier: itemIdentifier)
        let (key, symbol): (String, String)
        switch itemIdentifier {
        case PaneIdentifier.account:
            key = "prefs.tab.account"
            symbol = "music.note.list"
        case PaneIdentifier.network:
            key = "prefs.tab.network"
            symbol = "network"
        default:
            key = "prefs.tab.general"
            symbol = "gearshape"
        }
        item.label = L10n.text(key, lang)
        item.image = NSImage(systemSymbolName: symbol, accessibilityDescription: item.label)
        item.target = self
        item.action = #selector(toolbarItemClicked(_:))
        if !toolbarItems.contains(where: { $0.0.itemIdentifier == itemIdentifier }) {
            toolbarItems.append((item, key))
        }
        return item
    }

    @objc private func toolbarItemClicked(_ sender: NSToolbarItem) {
        selectPane(sender.itemIdentifier)
    }

    private func selectPane(_ id: NSToolbarItem.Identifier) {
        activePaneID = id
        window?.toolbar?.selectedItemIdentifier = id
        generalPane.isHidden = (id != PaneIdentifier.general)
        accountPane.isHidden = (id != PaneIdentifier.account)
        networkPane.isHidden = (id != PaneIdentifier.network)
    }

    private func setupUI() {
        guard let content = window?.contentView else { return }
        let lang = settings.language

        paneContainer.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(paneContainer)

        for pane in [generalPane, accountPane, networkPane] {
            pane.translatesAutoresizingMaskIntoConstraints = false
            paneContainer.addSubview(pane)
            NSLayoutConstraint.activate([
                pane.topAnchor.constraint(equalTo: paneContainer.topAnchor),
                pane.leadingAnchor.constraint(equalTo: paneContainer.leadingAnchor),
                pane.trailingAnchor.constraint(equalTo: paneContainer.trailingAnchor),
                pane.bottomAnchor.constraint(equalTo: paneContainer.bottomAnchor)
            ])
        }

        let footerSep = NSBox()
        footerSep.boxType = .separator
        footerSep.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(footerSep)

        let footer = NSStackView()
        footer.orientation = .horizontal
        footer.alignment = .centerY
        footer.spacing = 10
        footer.translatesAutoresizingMaskIntoConstraints = false

        cancelButton.title = L10n.text("action.cancel", lang)
        cancelButton.bezelStyle = .rounded
        cancelButton.keyEquivalent = "\u{1b}"
        cancelButton.target = self
        cancelButton.action = #selector(cancelClicked)

        saveButton.title = L10n.text("prefs.applyRestart", lang)
        saveButton.bezelStyle = .rounded
        saveButton.keyEquivalent = "\r"
        saveButton.target = self
        saveButton.action = #selector(saveClicked)

        footer.addArrangedSubview(NSView())
        footer.addArrangedSubview(cancelButton)
        footer.addArrangedSubview(saveButton)
        content.addSubview(footer)

        NSLayoutConstraint.activate([
            paneContainer.topAnchor.constraint(equalTo: content.topAnchor, constant: 14),
            paneContainer.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            paneContainer.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            paneContainer.bottomAnchor.constraint(equalTo: footerSep.topAnchor, constant: -14),

            footerSep.leadingAnchor.constraint(equalTo: content.leadingAnchor),
            footerSep.trailingAnchor.constraint(equalTo: content.trailingAnchor),
            footerSep.bottomAnchor.constraint(equalTo: footer.topAnchor, constant: -12),

            footer.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 20),
            footer.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -20),
            footer.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -14)
        ])

        buildGeneralPane(lang: lang)
        buildAccountPane(lang: lang)
        buildNetworkPane(lang: lang)
    }

    private func buildGeneralPane(lang: AppLanguage) {
        let root = makePaneStack(in: generalPane)

        // Card 1: Service Control
        root.addArrangedSubview(makeSectionTitle("prefs.serviceControl", lang))
        configureDot(serviceDot)
        serviceStatusLabel.font = NSFont.systemFont(ofSize: 13, weight: .medium)
        startStopButton.bezelStyle = .rounded
        startStopButton.target = self
        startStopButton.action = #selector(startStopClicked)
        restartButton.title = L10n.text("action.restartService", lang)
        restartButton.bezelStyle = .rounded
        restartButton.target = self
        restartButton.action = #selector(restartClicked)
        let svcCard = makeCard(rows: [
            makeActionRow(
                dot: serviceDot,
                titleLabel: serviceStatusLabel,
                buttons: [startStopButton, restartButton]
            )
        ])
        addFullWidth(svcCard, to: root)

        // Card 2: Startup & Recovery
        root.addArrangedSubview(makeSectionTitle("prefs.section.startup", lang))
        launchAtLoginSwitch.isEnabled = loginManager.isSupported
        let startupCard = makeCard(rows: [
            makeToggleRow(titleKey: "prefs.launchAtLogin", toggle: launchAtLoginSwitch, lang: lang),
            makeToggleRow(titleKey: "prefs.autoStartBridge", toggle: autoStartSwitch, lang: lang),
            makeToggleRow(titleKey: "prefs.autoRestart", toggle: autoRestartSwitch, lang: lang)
        ])
        addFullWidth(startupCard, to: root)

        // Card 3: Display & Updates
        root.addArrangedSubview(makeSectionTitle("prefs.section.display", lang))
        languagePopup.addItems(withTitles: [L10n.text("prefs.language.system", lang), "简体中文", "English"])
        languagePopup.target = self
        languagePopup.action = #selector(languagePopupChanged)

        let ver = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.1.0"
        versionValueLabel.stringValue = "v\(ver)"
        versionValueLabel.font = NSFont.systemFont(ofSize: 12)
        versionValueLabel.textColor = .secondaryLabelColor
        checkUpdatesButton.title = L10n.text("prefs.checkUpdates", lang)
        checkUpdatesButton.bezelStyle = .rounded
        checkUpdatesButton.target = self
        checkUpdatesButton.action = #selector(checkUpdatesClicked)

        let displayCard = makeCard(rows: [
            makeControlRow(titleKey: "prefs.language", control: languagePopup, width: 180, lang: lang),
            makeActionRow(titleKey: "prefs.version", subtitleLabel: versionValueLabel, buttons: [checkUpdatesButton], lang: lang)
        ])
        addFullWidth(displayCard, to: root)
    }

    private func buildAccountPane(lang: AppLanguage) {
        let root = makePaneStack(in: accountPane)

        // Card 1: NetEase Account
        root.addArrangedSubview(makeSectionTitle("prefs.account", lang))
        configureDot(accountDot)
        accountStatusLabel.font = NSFont.systemFont(ofSize: 13, weight: .medium)
        refreshShelfButton.title = L10n.text("action.refreshShelf", lang)
        refreshShelfButton.bezelStyle = .rounded
        refreshShelfButton.target = self
        refreshShelfButton.action = #selector(refreshShelfClicked)
        accountButton.bezelStyle = .rounded
        accountButton.target = self
        accountButton.action = #selector(accountClicked)
        let acctCard = makeCard(rows: [
            makeActionRow(
                dot: accountDot,
                titleLabel: accountStatusLabel,
                buttons: [refreshShelfButton, accountButton]
            )
        ])
        addFullWidth(acctCard, to: root)

        // Card 2: Playback & Mirroring
        root.addArrangedSubview(makeSectionTitle("prefs.playback", lang))
        mirrorStatusLabel.font = NSFont.systemFont(ofSize: 11)
        mirrorStatusLabel.textColor = .secondaryLabelColor
        mirrorStatusLabel.lineBreakMode = .byTruncatingTail
        let playbackCard = makeCard(rows: [
            makeToggleRow(
                titleKey: "prefs.mirrorEnabled",
                subtitleLabel: mirrorStatusLabel,
                toggle: mirrorSwitch,
                lang: lang
            )
        ])
        addFullWidth(playbackCard, to: root)

        // Card 3: Local Cache
        root.addArrangedSubview(makeSectionTitle("prefs.section.cache", lang))
        configureNumericField(cacheLimitField)
        cacheUsageLabel.font = NSFont.systemFont(ofSize: 11)
        cacheUsageLabel.textColor = .secondaryLabelColor
        clearCacheButton.title = L10n.text("prefs.clearCache", lang)
        clearCacheButton.bezelStyle = .rounded
        clearCacheButton.target = self
        clearCacheButton.action = #selector(clearCacheClicked)
        let cacheCard = makeCard(rows: [
            makeControlRow(titleKey: "prefs.cacheLimit", control: cacheLimitField, width: 96, lang: lang),
            makeActionRow(titleKey: "prefs.cacheUsageTitle", subtitleLabel: cacheUsageLabel, buttons: [clearCacheButton], lang: lang)
        ])
        addFullWidth(cacheCard, to: root)
    }

    private func buildNetworkPane(lang: AppLanguage) {
        let root = makePaneStack(in: networkPane)

        // Card 1: Network & Ports
        root.addArrangedSubview(makeSectionTitle("prefs.network", lang))
        advertiseIPField.bezelStyle = .roundedBezel
        advertiseIPField.placeholderString = L10n.text("prefs.advertiseIp.placeholder", lang)
        configureNumericField(bridgePortField)
        configureNumericField(ncmPortField)

        let netCard = makeCard(rows: [
            makeControlRow(titleKey: "prefs.interface", control: interfacePopup, width: 180, lang: lang),
            makeControlRow(titleKey: "prefs.advertiseIp", control: advertiseIPField, width: 180, lang: lang),
            makeControlRow(titleKey: "prefs.bridgePort", control: bridgePortField, width: 96, lang: lang),
            makeControlRow(titleKey: "prefs.ncmPort", control: ncmPortField, width: 96, lang: lang)
        ])
        addFullWidth(netCard, to: root)

        // Card 2: Device & Diagnostics
        root.addArrangedSubview(makeSectionTitle("prefs.section.diagnostics", lang))
        mdnsStatusLabel.font = NSFont.systemFont(ofSize: 11)
        mdnsStatusLabel.textColor = .secondaryLabelColor
        mdnsStatusLabel.isSelectable = true
        mdnsStatusLabel.maximumNumberOfLines = 2
        mdnsStatusLabel.lineBreakMode = .byTruncatingMiddle

        deviceTelemetryLabel.font = NSFont.systemFont(ofSize: 11)
        deviceTelemetryLabel.textColor = .secondaryLabelColor
        deviceTelemetryLabel.isSelectable = true
        deviceTelemetryLabel.maximumNumberOfLines = 2
        deviceTelemetryLabel.lineBreakMode = .byTruncatingTail

        logLevelPopup.addItems(withTitles: ["INFO", "DEBUG", "WARNING", "ERROR"])
        viewLogsButton.title = L10n.text("action.viewLogs", lang)
        viewLogsButton.bezelStyle = .rounded
        viewLogsButton.target = self
        viewLogsButton.action = #selector(viewLogsClicked)
        exportDiagButton.title = L10n.text("action.exportDiag", lang)
        exportDiagButton.bezelStyle = .rounded
        exportDiagButton.target = self
        exportDiagButton.action = #selector(exportDiagClicked)

        let diagCard = makeCard(rows: [
            makeInfoRow(titleKey: "prefs.mdnsTitle", subtitleLabel: mdnsStatusLabel, lang: lang),
            makeInfoRow(titleKey: "prefs.telemetryTitle", subtitleLabel: deviceTelemetryLabel, lang: lang),
            makeControlRow(titleKey: "prefs.logLevel", control: logLevelPopup, width: 180, lang: lang),
            makeActionRow(titleKey: "prefs.diagnostics", buttons: [viewLogsButton, exportDiagButton], lang: lang)
        ])
        addFullWidth(diagCard, to: root)
    }

    public func loadValues() {
        let lang = settings.language
        applyLocalization(lang)

        switch lang {
        case .system: languagePopup.selectItem(at: 0)
        case .zhHans: languagePopup.selectItem(at: 1)
        case .en: languagePopup.selectItem(at: 2)
        }

        launchAtLoginSwitch.state = (loginManager.isEnabled() || settings.launchAtLogin) ? .on : .off
        autoStartSwitch.state = settings.autoStartBridge ? .on : .off
        autoRestartSwitch.state = settings.autoRestartBridge ? .on : .off
        mirrorSwitch.state = settings.mirrorEnabled ? .on : .off

        refreshInterfaceChoices(selected: settings.preferredInterface)

        advertiseIPField.stringValue = settings.advertiseIP
        bridgePortField.stringValue = String(settings.bridgePort)
        ncmPortField.stringValue = String(settings.ncmApiPort)
        cacheLimitField.stringValue = String(settings.cacheMaxMB)
        logLevelPopup.selectItem(withTitle: settings.logLevel)

        refreshDynamicLabels(lang: lang)
    }

    public func refreshStatus() {
        refreshInterfaceChoices(selected: selectedInterface)
        refreshDynamicLabels(lang: selectedLanguageFromPopup())
    }

    private var selectedInterface: String {
        (interfacePopup.titleOfSelectedItem ?? "auto").components(separatedBy: " ").first ?? "auto"
    }

    private func refreshInterfaceChoices(selected: String) {
        let interfaces = serviceManager.latestSnapshot?.interfaces ?? []
        var titles = ["auto"] + interfaces.filter { $0.name != "auto" }.map { "\($0.name) (\($0.ip))" }
        let selection = titles.first { $0 == selected || $0.hasPrefix("\(selected) ") } ?? selected
        if !titles.contains(selection) {
            titles.append(selection)
        }
        if interfacePopup.itemTitles != titles {
            interfacePopup.removeAllItems()
            interfacePopup.addItems(withTitles: titles)
        }
        interfacePopup.selectItem(withTitle: selection)
    }

    private func applyLocalization(_ lang: AppLanguage) {
        window?.title = L10n.text("prefs.title", lang)
        for (item, key) in toolbarItems {
            let text = L10n.text(key, lang)
            item.label = text
            item.image?.accessibilityDescription = text
        }
        for (label, key) in localizedLabels {
            label.stringValue = L10n.text(key, lang)
        }

        cancelButton.title = L10n.text("action.cancel", lang)
        saveButton.title = L10n.text("prefs.applyRestart", lang)
        restartButton.title = L10n.text("action.restartService", lang)
        languagePopup.item(at: 0)?.title = L10n.text("prefs.language.system", lang)
        checkUpdatesButton.title = L10n.text("prefs.checkUpdates", lang)
        refreshShelfButton.title = L10n.text("action.refreshShelf", lang)
        clearCacheButton.title = L10n.text("prefs.clearCache", lang)
        advertiseIPField.placeholderString = L10n.text("prefs.advertiseIp.placeholder", lang)
        viewLogsButton.title = L10n.text("action.viewLogs", lang)
        exportDiagButton.title = L10n.text("action.exportDiag", lang)
    }

    private func refreshDynamicLabels(lang: AppLanguage) {
        let state = serviceManager.lifecycleState
        switch state {
        case .starting:
            serviceDot.layer?.backgroundColor = NSColor.systemOrange.cgColor
            serviceStatusLabel.stringValue = L10n.text("status.starting", lang)
        case .running:
            serviceDot.layer?.backgroundColor = NSColor.systemGreen.cgColor
            serviceStatusLabel.stringValue = L10n.text("status.running", lang)
        case .waitingNetwork:
            serviceDot.layer?.backgroundColor = NSColor.systemYellow.cgColor
            serviceStatusLabel.stringValue = L10n.text("status.waitingNetwork", lang)
        case .stopped:
            serviceDot.layer?.backgroundColor = NSColor.systemGray.cgColor
            serviceStatusLabel.stringValue = L10n.text("status.stopped", lang)
        case .error:
            serviceDot.layer?.backgroundColor = NSColor.systemRed.cgColor
            serviceStatusLabel.stringValue = L10n.text("status.error", lang)
        }
        startStopButton.title = (state == .stopped || state == .error)
            ? L10n.text("action.startService", lang)
            : L10n.text("action.stopService", lang)

        let snap = serviceManager.latestSnapshot
        let isAuth = snap?.auth == true
        let running = (state == .running || state == .waitingNetwork)
        accountDot.layer?.backgroundColor = (isAuth ? NSColor.systemGreen : NSColor.systemGray).cgColor
        accountStatusLabel.stringValue = isAuth
            ? "\(L10n.text("music.auth.loggedIn", lang)) (\(snap?.crate_count ?? 0))"
            : L10n.text("music.auth.guest", lang)
        accountButton.title = isAuth ? L10n.text("action.logout", lang) : L10n.text("action.qrLogin", lang)
        accountButton.isEnabled = running
        refreshShelfButton.isEnabled = running
        clearCacheButton.isEnabled = running

        if let m = snap?.mirror {
            mirrorStatusLabel.stringValue = m.available
                ? "media-control: \(m.version.isEmpty ? "ready" : m.version)"
                : "\(m.status) \(m.reason)"
        } else {
            mirrorStatusLabel.stringValue = "-"
        }
        if let cache = snap?.cache {
            let mb = Double(cache.total_bytes) / (1024.0 * 1024.0)
            cacheUsageLabel.stringValue = String(format: L10n.text("prefs.cacheUsage", lang), mb, cache.cover_files, cache.audio_files)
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

    // MARK: - Layout Builders

    private func makePaneStack(in container: NSView) -> NSStackView {
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 8
        stack.translatesAutoresizingMaskIntoConstraints = false
        container.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: container.topAnchor),
            stack.leadingAnchor.constraint(equalTo: container.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: container.trailingAnchor)
        ])
        return stack
    }

    private func addFullWidth(_ view: NSView, to stack: NSStackView) {
        stack.addArrangedSubview(view)
        view.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        stack.setCustomSpacing(16, after: view)
    }

    private func makeSectionTitle(_ key: String, _ lang: AppLanguage) -> NSTextField {
        let lbl = NSTextField(labelWithString: L10n.text(key, lang))
        lbl.font = NSFont.systemFont(ofSize: 12, weight: .semibold)
        lbl.textColor = .secondaryLabelColor
        localizedLabels.append((lbl, key))
        return lbl
    }

    private func makeCard(rows: [NSView]) -> NSView {
        let card = SettingsCardView()
        card.translatesAutoresizingMaskIntoConstraints = false
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 0
        stack.translatesAutoresizingMaskIntoConstraints = false
        card.addSubview(stack)

        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: card.topAnchor),
            stack.leadingAnchor.constraint(equalTo: card.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: card.trailingAnchor),
            stack.bottomAnchor.constraint(equalTo: card.bottomAnchor)
        ])

        for (index, row) in rows.enumerated() {
            stack.addArrangedSubview(row)
            row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
            if index < rows.count - 1 {
                let sepWrap = NSView()
                sepWrap.translatesAutoresizingMaskIntoConstraints = false
                let sep = NSBox()
                sep.boxType = .separator
                sep.translatesAutoresizingMaskIntoConstraints = false
                sepWrap.addSubview(sep)
                NSLayoutConstraint.activate([
                    sepWrap.heightAnchor.constraint(equalToConstant: 1),
                    sep.leadingAnchor.constraint(equalTo: sepWrap.leadingAnchor, constant: 14),
                    sep.trailingAnchor.constraint(equalTo: sepWrap.trailingAnchor, constant: -14),
                    sep.topAnchor.constraint(equalTo: sepWrap.topAnchor),
                    sep.bottomAnchor.constraint(equalTo: sepWrap.bottomAnchor)
                ])
                stack.addArrangedSubview(sepWrap)
                sepWrap.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
            }
        }
        return card
    }

    private func wrapRow(_ content: NSView) -> NSView {
        let wrapper = NSView()
        wrapper.translatesAutoresizingMaskIntoConstraints = false
        content.translatesAutoresizingMaskIntoConstraints = false
        wrapper.addSubview(content)
        NSLayoutConstraint.activate([
            wrapper.heightAnchor.constraint(greaterThanOrEqualToConstant: 40),
            content.topAnchor.constraint(equalTo: wrapper.topAnchor, constant: 9),
            content.bottomAnchor.constraint(equalTo: wrapper.bottomAnchor, constant: -9),
            content.leadingAnchor.constraint(equalTo: wrapper.leadingAnchor, constant: 14),
            content.trailingAnchor.constraint(equalTo: wrapper.trailingAnchor, constant: -14)
        ])
        return wrapper
    }

    private func makeLabelColumn(titleKey: String? = nil, titleLabel: NSTextField? = nil, subtitleLabel: NSTextField? = nil, lang: AppLanguage) -> NSStackView {
        let col = NSStackView()
        col.orientation = .vertical
        col.alignment = .leading
        col.spacing = 2
        if let titleLabel {
            col.addArrangedSubview(titleLabel)
        } else if let titleKey {
            let lbl = NSTextField(labelWithString: L10n.text(titleKey, lang))
            lbl.font = NSFont.systemFont(ofSize: 13, weight: .regular)
            localizedLabels.append((lbl, titleKey))
            col.addArrangedSubview(lbl)
        }
        if let subtitleLabel {
            col.addArrangedSubview(subtitleLabel)
        }
        col.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        return col
    }

    private func makeToggleRow(titleKey: String, subtitleLabel: NSTextField? = nil, toggle: NSSwitch, lang: AppLanguage) -> NSView {
        let row = NSStackView()
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 12
        let col = makeLabelColumn(titleKey: titleKey, subtitleLabel: subtitleLabel, lang: lang)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        toggle.setContentHuggingPriority(.required, for: .horizontal)
        row.addArrangedSubview(col)
        row.addArrangedSubview(spacer)
        row.addArrangedSubview(toggle)
        return wrapRow(row)
    }

    private func makeControlRow(titleKey: String, subtitleLabel: NSTextField? = nil, control: NSView, width: CGFloat, lang: AppLanguage) -> NSView {
        let row = NSStackView()
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 12
        let col = makeLabelColumn(titleKey: titleKey, subtitleLabel: subtitleLabel, lang: lang)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        control.translatesAutoresizingMaskIntoConstraints = false
        control.widthAnchor.constraint(equalToConstant: width).isActive = true
        row.addArrangedSubview(col)
        row.addArrangedSubview(spacer)
        row.addArrangedSubview(control)
        return wrapRow(row)
    }

    private func makeActionRow(dot: NSView? = nil, titleKey: String? = nil, titleLabel: NSTextField? = nil, subtitleLabel: NSTextField? = nil, buttons: [NSButton], lang: AppLanguage = .system) -> NSView {
        let row = NSStackView()
        row.orientation = .horizontal
        row.alignment = .centerY
        row.spacing = 8
        if let dot {
            row.addArrangedSubview(dot)
        }
        let col = makeLabelColumn(titleKey: titleKey, titleLabel: titleLabel, subtitleLabel: subtitleLabel, lang: lang)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)
        row.addArrangedSubview(col)
        row.addArrangedSubview(spacer)
        for btn in buttons {
            btn.setContentHuggingPriority(.required, for: .horizontal)
            row.addArrangedSubview(btn)
        }
        return wrapRow(row)
    }

    private func makeInfoRow(titleKey: String, subtitleLabel: NSTextField, lang: AppLanguage) -> NSView {
        let col = makeLabelColumn(titleKey: titleKey, subtitleLabel: subtitleLabel, lang: lang)
        return wrapRow(col)
    }

    private func configureDot(_ dot: NSView) {
        dot.wantsLayer = true
        dot.layer?.cornerRadius = 4
        dot.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            dot.widthAnchor.constraint(equalToConstant: 8),
            dot.heightAnchor.constraint(equalToConstant: 8)
        ])
    }

    private func configureNumericField(_ field: NSTextField) {
        field.bezelStyle = .roundedBezel
        field.alignment = .right
    }

    private func selectedLanguageFromPopup() -> AppLanguage {
        switch languagePopup.indexOfSelectedItem {
        case 1: return .zhHans
        case 2: return .en
        default: return .system
        }
    }

    @objc private func languagePopupChanged() {
        let previewLang = selectedLanguageFromPopup()
        applyLocalization(previewLang)
        refreshDynamicLabels(lang: previewLang)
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
                self.refreshStatus()
            }
        } else {
            onOpenQRLogin()
        }
    }

    @objc private func refreshShelfClicked() {
        Task { @MainActor in
            try? await serviceManager.apiClient.refreshShelf()
            self.refreshStatus()
        }
    }

    @objc private func clearCacheClicked() {
        Task { @MainActor in
            try? await serviceManager.apiClient.clearCache()
            self.refreshStatus()
        }
    }

    @objc private func viewLogsClicked() { onOpenLogs() }
    @objc private func exportDiagClicked() { onExportDiagnostics() }

    @objc private func checkUpdatesClicked() {
        let lang = selectedLanguageFromPopup()
        let ver = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.1.0"
        let alert = NSAlert()
        alert.messageText = L10n.text("update.title", lang)
        alert.informativeText = String(format: L10n.text("update.body", lang), ver)
        alert.addButton(withTitle: L10n.text("common.ok", lang))
        alert.runModal()
    }

    @objc private func cancelClicked() {
        close()
    }

    @objc private func saveClicked() {
        let oldBridgePort = settings.bridgePort
        let oldNcmPort = settings.ncmApiPort

        let loginWanted = (launchAtLoginSwitch.state == .on)
        settings.launchAtLogin = loginWanted
        _ = loginManager.setEnabled(loginWanted)

        settings.autoStartBridge = (autoStartSwitch.state == .on)
        settings.autoRestartBridge = (autoRestartSwitch.state == .on)
        settings.mirrorEnabled = (mirrorSwitch.state == .on)
        settings.language = selectedLanguageFromPopup()

        settings.preferredInterface = selectedInterface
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
                    "log_level": settings.logLevel,
                    "language": settings.language.bridgeCode
                ])
            }
        }
        close()
    }
}
