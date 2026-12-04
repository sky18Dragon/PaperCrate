import AppKit
import Foundation
import PaperCrateCore

public final class AboutWindowController: NSWindowController {
    public init(settings: AppSettings) {
        let window = NSWindow(
            contentRect: NSRect(x: 0, y: 0, width: 360, height: 250),
            styleMask: [.titled, .closable],
            backing: .buffered,
            defer: false
        )
        window.title = L10n.text("about.title", settings.language)
        window.center()
        super.init(window: window)
        setupUI(settings: settings)
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    private func setupUI(settings: AppSettings) {
        guard let content = window?.contentView else { return }
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .centerX
        stack.spacing = 8
        stack.translatesAutoresizingMaskIntoConstraints = false
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.centerXAnchor.constraint(equalTo: content.centerXAnchor),
            stack.centerYAnchor.constraint(equalTo: content.centerYAnchor),
            stack.widthAnchor.constraint(lessThanOrEqualTo: content.widthAnchor, constant: -32)
        ])

        let icon = NSImageView()
        icon.image = AppIconHelper.appIcon(pointSize: 72)
        icon.imageScaling = .scaleProportionallyUpOrDown
        icon.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([
            icon.widthAnchor.constraint(equalToConstant: 72),
            icon.heightAnchor.constraint(equalToConstant: 72)
        ])

        let ver = Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "1.1.0"
        let title = NSTextField(labelWithString: "PaperCrate \(ver)")
        title.font = NSFont.systemFont(ofSize: 16, weight: .semibold)

        let subtitle = NSTextField(labelWithString: L10n.text("about.subtitle", settings.language))
        subtitle.font = NSFont.systemFont(ofSize: 12)
        subtitle.textColor = .secondaryLabelColor
        subtitle.alignment = .center

        let arch: String = {
            #if arch(arm64)
            return "Apple Silicon (arm64)"
            #elseif arch(x86_64)
            return "Intel (x86_64)"
            #else
            return "macOS"
            #endif
        }()
        let runtimeInfo = NSTextField(labelWithString: "\(arch) · Native AppKit + Python/Node Bridge")
        runtimeInfo.font = NSFont.systemFont(ofSize: 11)
        runtimeInfo.textColor = .tertiaryLabelColor

        let repoBtn = NSButton(title: "GitHub Repository", target: self, action: #selector(openRepo))
        repoBtn.bezelStyle = .rounded

        stack.addArrangedSubview(icon)
        stack.addArrangedSubview(title)
        stack.addArrangedSubview(subtitle)
        stack.addArrangedSubview(runtimeInfo)
        stack.addArrangedSubview(repoBtn)
    }

    @objc private func openRepo() {
        if let url = URL(string: "https://github.com/sky18Dragon/PaperCrate") {
            NSWorkspace.shared.open(url)
        }
    }
}
