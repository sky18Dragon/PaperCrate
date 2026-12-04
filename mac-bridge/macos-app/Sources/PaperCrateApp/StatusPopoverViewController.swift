import AppKit
import Foundation
import PaperCrateCore

public final class StatusPopoverViewController: NSViewController {
    private let serviceManager: BridgeServiceManager
    private let settings: AppSettings
    private let onOpenSettings: () -> Void
    private let onOpenAbout: () -> Void

    private var lastCoverHash: String = ""
    private var currentSnapshot: DesktopStatusSnapshot?
    private var currentState: ServiceLifecycleState = .stopped
    private var currentError: String?

    private let statusDot = NSView()
    private let statusLabel = NSTextField(labelWithString: "")
    private let statusSubLabel = NSTextField(labelWithString: "")

    private let deviceStateLabel = NSTextField(labelWithString: "")
    private let addressLabel = NSTextField(labelWithString: "")
    private let copyAddressButton = NSButton(title: "", target: nil, action: nil)

    private let coverImageView = NSImageView()
    private let modeLabel = NSTextField(labelWithString: "")
    private let trackTitleLabel = NSTextField(labelWithString: "")
    private let artistAlbumLabel = NSTextField(labelWithString: "")
    private let authBadgeLabel = NSTextField(labelWithString: "")
    private let prevButton = NSButton()
    private let playPauseButton = NSButton()
    private let nextButton = NSButton()

    private let openConsoleButton = NSButton()
    private let settingsButton = NSButton()
    private let aboutButton = NSButton()
    private let quitButton = NSButton()

    public init(
        serviceManager: BridgeServiceManager,
        settings: AppSettings,
        onOpenSettings: @escaping () -> Void,
        onOpenAbout: @escaping () -> Void
    ) {
        self.serviceManager = serviceManager
        self.settings = settings
        self.onOpenSettings = onOpenSettings
        self.onOpenAbout = onOpenAbout
        super.init(nibName: nil, bundle: nil)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    public override func loadView() {
        let root = NSView(frame: NSRect(x: 0, y: 0, width: 336, height: 340))
        root.translatesAutoresizingMaskIntoConstraints = false
        self.view = root

        let mainStack = NSStackView()
        mainStack.orientation = .vertical
        mainStack.alignment = .leading
        mainStack.spacing = 10
        mainStack.translatesAutoresizingMaskIntoConstraints = false
        root.addSubview(mainStack)

        NSLayoutConstraint.activate([
            root.widthAnchor.constraint(equalToConstant: 336),
            mainStack.topAnchor.constraint(equalTo: root.topAnchor, constant: 14),
            mainStack.leadingAnchor.constraint(equalTo: root.leadingAnchor, constant: 14),
            mainStack.trailingAnchor.constraint(equalTo: root.trailingAnchor, constant: -14),
            mainStack.bottomAnchor.constraint(equalTo: root.bottomAnchor, constant: -14)
        ])

        // 1. Header + Connection / Service Status
        let headerRow = NSStackView()
        headerRow.orientation = .horizontal
        headerRow.alignment = .centerY
        headerRow.spacing = 8

        let appIconView = NSImageView()
        appIconView.image = AppIconHelper.appIcon(pointSize: 20)
        appIconView.imageScaling = .scaleProportionallyUpOrDown
        appIconView.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            appIconView.widthAnchor.constraint(equalToConstant: 20),
            appIconView.heightAnchor.constraint(equalToConstant: 20)
        ])

        let titleLbl = NSTextField(labelWithString: "PaperCrate")
        titleLbl.font = NSFont.systemFont(ofSize: 15, weight: .semibold)

        statusDot.wantsLayer = true
        statusDot.layer?.cornerRadius = 4.5
        statusDot.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            statusDot.widthAnchor.constraint(equalToConstant: 9),
            statusDot.heightAnchor.constraint(equalToConstant: 9)
        ])

        statusLabel.font = NSFont.systemFont(ofSize: 12, weight: .medium)
        let spacer = NSView()
        spacer.setContentHuggingPriority(.defaultLow, for: .horizontal)

        headerRow.addArrangedSubview(appIconView)
        headerRow.addArrangedSubview(titleLbl)
        headerRow.addArrangedSubview(spacer)
        headerRow.addArrangedSubview(statusDot)
        headerRow.addArrangedSubview(statusLabel)
        mainStack.addArrangedSubview(headerRow)
        headerRow.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        statusSubLabel.font = NSFont.systemFont(ofSize: 11)
        statusSubLabel.textColor = .secondaryLabelColor
        statusSubLabel.maximumNumberOfLines = 2
        mainStack.addArrangedSubview(statusSubLabel)

        let sep1 = makeSeparator()
        mainStack.addArrangedSubview(sep1)
        sep1.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        // 2. Device Section
        let devBox = makeCardStack()
        deviceStateLabel.font = NSFont.systemFont(ofSize: 12, weight: .semibold)
        addressLabel.font = NSFont.monospacedSystemFont(ofSize: 12, weight: .regular)
        addressLabel.isSelectable = true

        let addrRow = NSStackView()
        addrRow.orientation = .horizontal
        addrRow.alignment = .centerY
        addrRow.spacing = 6
        copyAddressButton.bezelStyle = .rounded
        copyAddressButton.controlSize = .small
        copyAddressButton.target = self
        copyAddressButton.action = #selector(copyAddressClicked)
        addrRow.addArrangedSubview(addressLabel)
        addrRow.addArrangedSubview(NSView())
        addrRow.addArrangedSubview(copyAddressButton)

        devBox.addArrangedSubview(deviceStateLabel)
        devBox.addArrangedSubview(addrRow)
        addrRow.widthAnchor.constraint(equalTo: devBox.widthAnchor).isActive = true
        mainStack.addArrangedSubview(devBox)
        devBox.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        let sep2 = makeSeparator()
        mainStack.addArrangedSubview(sep2)
        sep2.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        // 3. Current Playing Album Section
        let musicRow = NSStackView()
        musicRow.orientation = .horizontal
        musicRow.alignment = .top
        musicRow.spacing = 10

        coverImageView.wantsLayer = true
        coverImageView.layer?.cornerRadius = 6
        coverImageView.layer?.masksToBounds = true
        coverImageView.layer?.backgroundColor = NSColor.quaternaryLabelColor.cgColor
        coverImageView.imageScaling = .scaleProportionallyUpOrDown
        coverImageView.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            coverImageView.widthAnchor.constraint(equalToConstant: 56),
            coverImageView.heightAnchor.constraint(equalToConstant: 56)
        ])

        let musicMeta = NSStackView()
        musicMeta.orientation = .vertical
        musicMeta.alignment = .leading
        musicMeta.spacing = 3

        modeLabel.font = NSFont.systemFont(ofSize: 10, weight: .medium)
        modeLabel.textColor = .secondaryLabelColor
        trackTitleLabel.font = NSFont.systemFont(ofSize: 13, weight: .semibold)
        trackTitleLabel.lineBreakMode = .byTruncatingTail
        artistAlbumLabel.font = NSFont.systemFont(ofSize: 11)
        artistAlbumLabel.textColor = .secondaryLabelColor
        artistAlbumLabel.lineBreakMode = .byTruncatingTail
        authBadgeLabel.font = NSFont.systemFont(ofSize: 10)
        authBadgeLabel.textColor = .secondaryLabelColor

        musicMeta.addArrangedSubview(modeLabel)
        musicMeta.addArrangedSubview(trackTitleLabel)
        musicMeta.addArrangedSubview(artistAlbumLabel)
        musicMeta.addArrangedSubview(authBadgeLabel)

        musicRow.addArrangedSubview(coverImageView)
        musicRow.addArrangedSubview(musicMeta)
        mainStack.addArrangedSubview(musicRow)
        musicRow.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        let transportRow = NSStackView()
        transportRow.orientation = .horizontal
        transportRow.distribution = .fillEqually
        transportRow.spacing = 8
        configureIconButton(prevButton, symbol: "backward.fill", fallbackTitle: "Prev", action: #selector(prevClicked))
        configureIconButton(playPauseButton, symbol: "play.fill", fallbackTitle: "Play", action: #selector(playPauseClicked))
        configureIconButton(nextButton, symbol: "forward.fill", fallbackTitle: "Next", action: #selector(nextClicked))
        transportRow.addArrangedSubview(prevButton)
        transportRow.addArrangedSubview(playPauseButton)
        transportRow.addArrangedSubview(nextButton)
        mainStack.addArrangedSubview(transportRow)
        transportRow.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        let sep3 = makeSeparator()
        mainStack.addArrangedSubview(sep3)
        sep3.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        // 4. Primary Console Button + Settings / About / Quit
        openConsoleButton.bezelStyle = .rounded
        openConsoleButton.controlSize = .regular
        openConsoleButton.font = NSFont.systemFont(ofSize: 12, weight: .medium)
        openConsoleButton.target = self
        openConsoleButton.action = #selector(openConsoleClicked)
        mainStack.addArrangedSubview(openConsoleButton)
        openConsoleButton.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        let menuStack = NSStackView()
        menuStack.orientation = .vertical
        menuStack.alignment = .leading
        menuStack.spacing = 4
        for (btn, act) in [
            (settingsButton, #selector(settingsClicked)),
            (aboutButton, #selector(aboutClicked)),
            (quitButton, #selector(quitClicked))
        ] {
            btn.bezelStyle = .inline
            btn.isBordered = false
            btn.alignment = .left
            btn.font = NSFont.systemFont(ofSize: 12)
            btn.target = self
            btn.action = act
            menuStack.addArrangedSubview(btn)
            btn.widthAnchor.constraint(equalTo: menuStack.widthAnchor).isActive = true
        }
        mainStack.addArrangedSubview(menuStack)
        menuStack.widthAnchor.constraint(equalTo: mainStack.widthAnchor).isActive = true

        update(state: serviceManager.lifecycleState, snapshot: serviceManager.latestSnapshot, error: serviceManager.lastError)
    }

    public func update(state: ServiceLifecycleState, snapshot: DesktopStatusSnapshot?, error: String?) {
        currentState = state
        currentSnapshot = snapshot
        currentError = error
        guard isViewLoaded else { return }

        let lang = settings.language
        switch state {
        case .starting:
            statusDot.layer?.backgroundColor = NSColor.systemOrange.cgColor
            statusLabel.stringValue = L10n.text("status.starting", lang)
        case .running:
            statusDot.layer?.backgroundColor = NSColor.systemGreen.cgColor
            statusLabel.stringValue = L10n.text("status.running", lang)
        case .waitingNetwork:
            statusDot.layer?.backgroundColor = NSColor.systemYellow.cgColor
            statusLabel.stringValue = L10n.text("status.waitingNetwork", lang)
        case .stopped:
            statusDot.layer?.backgroundColor = NSColor.systemGray.cgColor
            statusLabel.stringValue = L10n.text("status.stopped", lang)
        case .error:
            statusDot.layer?.backgroundColor = NSColor.systemRed.cgColor
            statusLabel.stringValue = L10n.text("status.error", lang)
        }
        statusSubLabel.stringValue = error ?? ""
        statusSubLabel.isHidden = (error == nil || error?.isEmpty == true)

        if let snap = snapshot {
            let connText = snap.device.connected ? L10n.text("device.connected", lang) : L10n.text("device.disconnected", lang)
            let connSuffix = snap.device.connected ? " (\(snap.device.active_connections))" : ""
            deviceStateLabel.stringValue = "\(L10n.text("section.device", lang)): \(connText)\(connSuffix)"
            addressLabel.stringValue = "http://\(snap.lan_ip):\(snap.port)"

            let st = snap.state
            let modeKey = st.mode == "album_player" ? "music.mode.album" : (st.mode == "netease_mirror" ? "music.mode.mirror" : "music.mode.idle")
            modeLabel.stringValue = L10n.text(modeKey, lang)
            trackTitleLabel.stringValue = st.track_title.isEmpty ? (st.album_name.isEmpty ? "PaperCrate" : st.album_name) : st.track_title
            artistAlbumLabel.stringValue = [st.artist, st.album_name].filter { !$0.isEmpty }.joined(separator: " · ")

            var authLine = snap.auth ? L10n.text("music.auth.loggedIn", lang) : L10n.text("music.auth.guest", lang)
            if snap.mirror.enabled && !snap.mirror.available {
                authLine += " · \(L10n.text("music.mirror.unavailable", lang))"
            }
            authBadgeLabel.stringValue = authLine

            let symbolName = st.playing ? "pause.fill" : "play.fill"
            playPauseButton.image = NSImage(systemSymbolName: symbolName, accessibilityDescription: nil)

            if st.cover_hash != lastCoverHash {
                lastCoverHash = st.cover_hash
                Task { @MainActor in
                    self.coverImageView.image = await self.serviceManager.apiClient.fetchCoverImage()
                }
            }
        } else {
            deviceStateLabel.stringValue = "\(L10n.text("section.device", lang)): \(L10n.text("device.disconnected", lang))"
            addressLabel.stringValue = "http://127.0.0.1:\(settings.bridgePort)"
            modeLabel.stringValue = L10n.text("music.mode.idle", lang)
            trackTitleLabel.stringValue = "PaperCrate"
            artistAlbumLabel.stringValue = "-"
            authBadgeLabel.stringValue = "-"
        }

        copyAddressButton.title = L10n.text("device.copyAddress", lang)
        openConsoleButton.title = L10n.text("action.openConsoleShort", lang)
        settingsButton.title = L10n.text("action.settings", lang)
        aboutButton.title = L10n.text("action.about", lang)
        quitButton.title = L10n.text("action.quit", lang)

        let controlsEnabled = (state == .running || state == .waitingNetwork)
        prevButton.isEnabled = controlsEnabled
        playPauseButton.isEnabled = controlsEnabled
        nextButton.isEnabled = controlsEnabled
        openConsoleButton.isEnabled = controlsEnabled
    }

    private func makeCardStack() -> NSStackView {
        let s = NSStackView()
        s.orientation = .vertical
        s.alignment = .leading
        s.spacing = 4
        return s
    }

    private func makeSeparator() -> NSBox {
        let sep = NSBox()
        sep.boxType = .separator
        return sep
    }

    private func configureIconButton(_ btn: NSButton, symbol: String, fallbackTitle: String, action: Selector) {
        btn.bezelStyle = .rounded
        if let img = NSImage(systemSymbolName: symbol, accessibilityDescription: fallbackTitle) {
            btn.image = img
        } else {
            btn.title = fallbackTitle
        }
        btn.target = self
        btn.action = action
    }

    @objc private func copyAddressClicked() {
        let addr = addressLabel.stringValue
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(addr, forType: .string)
        copyAddressButton.title = L10n.text("device.copied", settings.language)
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { [weak self] in
            guard let self else { return }
            self.copyAddressButton.title = L10n.text("device.copyAddress", self.settings.language)
        }
    }

    @objc private func prevClicked() {
        Task { try? await serviceManager.apiClient.sendCommand("prev_track") }
    }

    @objc private func playPauseClicked() {
        let action = (currentSnapshot?.state.playing == true) ? "pause" : "play"
        Task { try? await serviceManager.apiClient.sendCommand(action) }
    }

    @objc private func nextClicked() {
        Task { try? await serviceManager.apiClient.sendCommand("next_track") }
    }

    @objc private func openConsoleClicked() {
        if let url = URL(string: "http://127.0.0.1:\(settings.bridgePort)/") {
            NSWorkspace.shared.open(url)
        }
    }

    @objc private func settingsClicked() { onOpenSettings() }
    @objc private func aboutClicked() { onOpenAbout() }
    @objc private func quitClicked() { NSApplication.shared.terminate(nil) }
}
