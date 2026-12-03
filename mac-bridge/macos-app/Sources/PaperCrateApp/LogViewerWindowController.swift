import AppKit
import Foundation
import PaperCrateCore

public final class LogViewerWindowController: NSWindowController {
    private let paths: AppPaths
    private let settings: AppSettings
    private let sourceSelector = NSSegmentedControl(labels: ["app.log", "bridge.log", "ncm-api.log"], trackingMode: .selectOne, target: nil, action: nil)
    private let textView = NSTextView()

    public init(paths: AppPaths, settings: AppSettings) {
        self.paths = paths
        self.settings = settings
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 700, height: 460),
            styleMask: [.titled, .closable, .resizable],
            backing: .buffered,
            defer: false
        )
        window.title = L10n.text("logs.title", settings.language)
        window.center()
        super.init(window: window)
        setupUI()
        reloadLog()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func setupUI() {
        guard let content = window?.contentView else { return }
        let toolbar = NSStackView()
        toolbar.orientation = .horizontal
        toolbar.spacing = 8
        toolbar.translatesAutoresizingMaskIntoConstraints = false

        sourceSelector.selectedSegment = 1
        sourceSelector.target = self
        sourceSelector.action = #selector(reloadLog)

        let refreshBtn = NSButton(title: L10n.text("logs.refresh", settings.language), target: self, action: #selector(reloadLog))
        refreshBtn.bezelStyle = .rounded
        let openBtn = NSButton(title: L10n.text("logs.openFolder", settings.language), target: self, action: #selector(openLogDir))
        openBtn.bezelStyle = .rounded

        toolbar.addArrangedSubview(sourceSelector)
        toolbar.addArrangedSubview(NSView())
        toolbar.addArrangedSubview(refreshBtn)
        toolbar.addArrangedSubview(openBtn)

        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.translatesAutoresizingMaskIntoConstraints = false
        textView.isEditable = false
        textView.font = NSFont.monospacedSystemFont(ofSize: 11, weight: .regular)
        scroll.documentView = textView

        content.addSubview(toolbar)
        content.addSubview(scroll)

        NSLayoutConstraint.activate([
            toolbar.topAnchor.constraint(equalTo: content.topAnchor, constant: 10),
            toolbar.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            toolbar.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            scroll.topAnchor.constraint(equalTo: toolbar.bottomAnchor, constant: 8),
            scroll.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 12),
            scroll.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -12),
            scroll.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -12)
        ])
    }

    @objc public func reloadLog() {
        let target: URL
        switch sourceSelector.selectedSegment {
        case 0: target = paths.appLogFile
        case 2: target = paths.ncmLogFile
        default: target = paths.bridgeLogFile
        }
        let raw = (try? String(contentsOf: target, encoding: .utf8)) ?? ""
        let trimmed = raw.count > 64_000 ? String(raw.suffix(64_000)) : raw
        textView.string = AppLogger.redact(trimmed)
        textView.scrollToEndOfDocument(nil)
    }

    @objc private func openLogDir() {
        NSWorkspace.shared.open(paths.logsDir)
    }
}
