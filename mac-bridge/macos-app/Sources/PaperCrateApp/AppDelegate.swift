import AppKit
import Foundation
import PaperCrateCore

public final class AppDelegate: NSObject, NSApplicationDelegate {
    private let paths = AppPaths.standard()
    private lazy var settings = AppSettings()
    private lazy var logger = AppLogger(logFile: paths.appLogFile)
    private lazy var serviceManager = BridgeServiceManager(settings: settings, paths: paths, logger: logger)

    private var statusItem: NSStatusItem!
    private var popover: NSPopover!
    private var popoverVC: StatusPopoverViewController!
    private var networkMonitor: NetworkAndPowerMonitor?

    private var qrWindow: QRLoginWindowController?
    private var prefsWindow: PreferencesWindowController?
    private var logsWindow: LogViewerWindowController?
    private var aboutWindow: AboutWindowController?
    private var signalSources: [DispatchSourceSignal] = []
    private lazy var lastAppliedLanguageCode: String = settings.language.resolvedCode
    private var lastSyncedBridgeLanguage: String?

    public func applicationDidFinishLaunching(_ notification: Notification) {
        if !serviceManager.acquireSingleInstanceLock() {
            logger.warn("Another PaperCrate instance is already running; exiting duplicate instance")
            NSApp.terminate(nil)
            return
        }

        installSignalHandlers()
        setupStatusItem()
        setupPopover()

        serviceManager.onStateChanged = { [weak self] state, snapshot, error in
            if let snapLang = snapshot?.language {
                if self?.lastSyncedBridgeLanguage == nil {
                    self?.lastSyncedBridgeLanguage = snapLang
                } else if snapLang != self?.lastSyncedBridgeLanguage {
                    self?.lastSyncedBridgeLanguage = snapLang
                    if let self, snapLang != self.settings.language.bridgeCode {
                        self.settings.language = (snapLang == "en") ? .en : .zhHans
                        self.lastAppliedLanguageCode = self.settings.language.resolvedCode
                        self.aboutWindow?.close()
                        self.aboutWindow = nil
                        self.logsWindow?.close()
                        self.logsWindow = nil
                        self.qrWindow?.close()
                        self.qrWindow = nil
                    }
                }
            }
            self?.updateStatusIcon(state: state)
            self?.popoverVC.update(state: state, snapshot: snapshot, error: error)
            if self?.prefsWindow?.window?.isVisible == true {
                self?.prefsWindow?.refreshStatus()
            }
        }

        networkMonitor = NetworkAndPowerMonitor { [weak self] in
            self?.serviceManager.notifyNetworkChanged()
        }
        networkMonitor?.start()

        if settings.autoStartBridge {
            serviceManager.start()
        }
    }

    public func applicationWillTerminate(_ notification: Notification) {
        networkMonitor?.stop()
        serviceManager.stopSync()
        serviceManager.releaseSingleInstanceLock()
    }

    private func installSignalHandlers() {
        for sig in [SIGTERM, SIGINT] {
            signal(sig, SIG_IGN)
            let src = DispatchSource.makeSignalSource(signal: sig, queue: .main)
            src.setEventHandler {
                NSApp.terminate(nil)
            }
            src.resume()
            signalSources.append(src)
        }
    }

    private func setupStatusItem() {
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.squareLength)
        if let button = statusItem.button {
            button.image = AppIconHelper.menuBarIcon()
            button.imageScaling = .scaleProportionallyDown
            button.toolTip = "PaperCrate"
            button.target = self
            button.action = #selector(statusItemClicked(_:))
            button.sendAction(on: [.leftMouseUp, .rightMouseUp])
        }
    }

    private func setupPopover() {
        popoverVC = StatusPopoverViewController(
            serviceManager: serviceManager,
            settings: settings,
            onOpenSettings: { [weak self] in self?.openPreferences() },
            onOpenAbout: { [weak self] in self?.openAbout() }
        )
        popover = NSPopover()
        popover.behavior = .transient
        popover.contentViewController = popoverVC
    }

    @objc private func statusItemClicked(_ sender: NSStatusBarButton) {
        let event = NSApp.currentEvent
        if event?.type == .rightMouseUp {
            let menu = buildContextMenu()
            statusItem.menu = menu
            statusItem.button?.performClick(nil)
            statusItem.menu = nil
            return
        }

        if popover.isShown {
            popover.performClose(sender)
        } else if let button = statusItem.button {
            popoverVC.update(
                state: serviceManager.lifecycleState,
                snapshot: serviceManager.latestSnapshot,
                error: serviceManager.lastError
            )
            popover.show(relativeTo: button.bounds, of: button, preferredEdge: .minY)
            NSApp.activate(ignoringOtherApps: true)
        }
    }

    private func buildContextMenu() -> NSMenu {
        let lang = settings.language
        let menu = NSMenu()
        menu.addItem(withTitle: L10n.text("action.openConsoleShort", lang), action: #selector(menuOpenConsole), keyEquivalent: "")
        menu.addItem(withTitle: L10n.text("action.settings", lang), action: #selector(menuPreferences), keyEquivalent: ",")
        menu.addItem(NSMenuItem.separator())
        menu.addItem(withTitle: L10n.text("action.about", lang), action: #selector(menuAbout), keyEquivalent: "")
        menu.addItem(withTitle: L10n.text("action.quit", lang), action: #selector(menuQuit), keyEquivalent: "q")
        for item in menu.items {
            item.target = self
        }
        return menu
    }

    @objc private func menuOpenConsole() {
        if let url = URL(string: "http://127.0.0.1:\(settings.bridgePort)/") {
            NSWorkspace.shared.open(url)
        }
    }

    @objc private func menuPreferences() { openPreferences() }
    @objc private func menuAbout() { openAbout() }
    @objc private func menuQuit() { NSApp.terminate(nil) }

    private func openQRLogin() {
        if qrWindow == nil {
            qrWindow = QRLoginWindowController(apiClient: serviceManager.apiClient, settings: settings) { [weak self] in
                guard let self else { return }
                Task {
                    try? await self.serviceManager.apiClient.refreshShelf()
                    await MainActor.run {
                        self.prefsWindow?.refreshStatus()
                    }
                }
            }
        }
        qrWindow?.beginFlow()
    }

    private func openPreferences() {
        popover.performClose(nil)
        if prefsWindow == nil {
            prefsWindow = PreferencesWindowController(
                settings: settings,
                serviceManager: serviceManager,
                onOpenQRLogin: { [weak self] in self?.openQRLogin() },
                onOpenLogs: { [weak self] in self?.openLogs() },
                onExportDiagnostics: { [weak self] in self?.exportDiagnostics() },
                onSettingsChanged: { [weak self] in
                    guard let self else { return }
                    self.lastSyncedBridgeLanguage = self.settings.language.bridgeCode
                    let newLangCode = self.settings.language.resolvedCode
                    if newLangCode != self.lastAppliedLanguageCode {
                        self.lastAppliedLanguageCode = newLangCode
                        self.aboutWindow?.close()
                        self.aboutWindow = nil
                        self.logsWindow?.close()
                        self.logsWindow = nil
                        self.qrWindow?.close()
                        self.qrWindow = nil
                        DispatchQueue.main.async { [weak self] in
                            self?.prefsWindow = nil
                        }
                    }
                    self.popoverVC.update(
                        state: self.serviceManager.lifecycleState,
                        snapshot: self.serviceManager.latestSnapshot,
                        error: self.serviceManager.lastError
                    )
                }
            )
        } else if prefsWindow?.window?.isVisible != true {
            prefsWindow?.loadValues()
        }
        prefsWindow?.showWindow(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    private func openLogs() {
        if logsWindow == nil {
            logsWindow = LogViewerWindowController(paths: paths, settings: settings)
        } else {
            logsWindow?.reloadLog()
        }
        logsWindow?.showWindow(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    private func openAbout() {
        popover.performClose(nil)
        if aboutWindow == nil {
            aboutWindow = AboutWindowController(settings: settings)
        }
        aboutWindow?.showWindow(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    private func exportDiagnostics() {
        let panel = NSSavePanel()
        panel.nameFieldStringValue = "PaperCrate-Diagnostics.zip"
        panel.allowedContentTypes = [.zip]
        NSApp.activate(ignoringOtherApps: true)
        if panel.runModal() == .OK, let dest = panel.url {
            do {
                try DiagnosticsExporter.exportDiagnostics(
                    to: dest,
                    paths: paths,
                    settings: settings,
                    snapshot: serviceManager.latestSnapshot
                )
            } catch {
                let alert = NSAlert(error: error)
                alert.runModal()
            }
        }
    }

    private func updateStatusIcon(state: ServiceLifecycleState) {
        guard let button = statusItem.button else { return }
        button.alphaValue = (state == .stopped || state == .error) ? 0.55 : 1.0
    }
}
