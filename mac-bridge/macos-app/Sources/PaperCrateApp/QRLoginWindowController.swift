import AppKit
import Foundation
import PaperCrateCore

public final class QRLoginWindowController: NSWindowController {
    private let apiClient: BridgeAPIClient
    private let settings: AppSettings
    private let onLoginSuccess: () -> Void

    private let qrImageView = NSImageView()
    private let statusLabel = NSTextField(labelWithString: "")
    private let refreshButton = NSButton(title: "", target: nil, action: nil)
    private var pollTimer: Timer?
    private var currentKey: String = ""

    public init(apiClient: BridgeAPIClient, settings: AppSettings, onLoginSuccess: @escaping () -> Void) {
        self.apiClient = apiClient
        self.settings = settings
        self.onLoginSuccess = onLoginSuccess

        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 320, height: 360),
            styleMask: [.titled, .closable],
            backing: .buffered,
            defer: false
        )
        window.title = L10n.text("qr.title", settings.language)
        window.center()
        super.init(window: window)
        setupUI()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    deinit {
        pollTimer?.invalidate()
    }

    private func setupUI() {
        guard let content = window?.contentView else { return }
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = 12
        stack.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(stack)

        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: content.centerYAnchor),
            stack.widthAnchor.constraint(lessThanOrEqualTo: content.widthAnchor, constant: -32)
        ])

        let header = NSTextField(labelWithString: L10n.text("qr.instruction", settings.language))
        header.font = NSFont.systemFont(ofSize: 13, weight: .medium)

        qrImageView.wantsLayer = true
        qrImageView.layer?.backgroundColor = NSColor.white.cgColor
        qrImageView.layer?.cornerRadius = 8
        qrImageView.imageScaling = .scaleProportionallyUpOrDown
        qrImageView.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            qrImageView.widthAnchor.constraint(equalToConstant: 200),
            qrImageView.heightAnchor.constraint(equalToConstant: 200)
        ])

        statusLabel.font = NSFont.systemFont(ofSize: 12)
        statusLabel.textColor = .secondaryLabelColor
        statusLabel.alignment = .center

        refreshButton.title = L10n.text("qr.refresh", settings.language)
        refreshButton.bezelStyle = .rounded
        refreshButton.target = self
        refreshButton.action = #selector(startQRFlow)

        stack.addArrangedSubview(header)
        stack.addArrangedSubview(qrImageView)
        stack.addArrangedSubview(statusLabel)
        stack.addArrangedSubview(refreshButton)
    }

    public func beginFlow() {
        showWindow(nil)
        NSApp.activate(ignoringOtherApps: true)
        startQRFlow()
    }

    @objc private func startQRFlow() {
        pollTimer?.invalidate()
        statusLabel.stringValue = L10n.text("qr.loading", settings.language)
        qrImageView.image = nil

        Task { @MainActor in
            do {
                let start = try await apiClient.startQRLogin()
                self.currentKey = start.key
                self.qrImageView.image = self.decodeDataURIImage(start.qrimg)
                self.statusLabel.stringValue = L10n.text("qr.waiting", self.settings.language)
                self.startPolling()
            } catch {
                self.statusLabel.stringValue = error.localizedDescription
            }
        }
    }

    private func startPolling() {
        pollTimer?.invalidate()
        pollTimer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
            guard let self, !self.currentKey.isEmpty else { return }
            let key = self.currentKey
            Task { @MainActor in
                guard let chk = try? await self.apiClient.checkQRLogin(key: key) else { return }
                switch chk.code {
                case 800:
                    self.pollTimer?.invalidate()
                    self.statusLabel.stringValue = L10n.text("qr.expired", self.settings.language)
                case 801:
                    self.statusLabel.stringValue = L10n.text("qr.waiting", self.settings.language)
                case 802:
                    self.statusLabel.stringValue = L10n.text("qr.scanned", self.settings.language)
                case 803:
                    self.pollTimer?.invalidate()
                    self.statusLabel.stringValue = L10n.text("qr.success", self.settings.language)
                    self.onLoginSuccess()
                    DispatchQueue.main.asyncAfter(deadline: .now() + 1.0) {
                        self.close()
                    }
                default:
                    if !chk.message.isEmpty {
                        self.statusLabel.stringValue = chk.message
                    }
                }
            }
        }
    }

    private func decodeDataURIImage(_ dataURI: String) -> NSImage? {
        guard let comma = dataURI.firstIndex(of: ",") else { return nil }
        let b64 = String(dataURI[dataURI.index(after: comma)...])
        guard let data = Data(base64Encoded: b64) else { return nil }
        return NSImage(data: data)
    }
}
