import AppKit
import Foundation

enum AppIconHelper {
    /// Loads the bundled Concept B birch record crate artwork, falling back to repo assets when running via `swift run`.
    static func loadConceptBImage() -> NSImage? {
        if let url = Bundle.main.url(forResource: "papercrate-icon", withExtension: "png", subdirectory: "assets"),
           let image = NSImage(contentsOf: url) {
            return image
        }
        if let url = Bundle.main.url(forResource: "favicon", withExtension: "png", subdirectory: "assets"),
           let image = NSImage(contentsOf: url) {
            return image
        }

        var dir = URL(fileURLWithPath: FileManager.default.currentDirectoryPath, isDirectory: true)
        for _ in 0..<5 {
            let candidate = dir.appendingPathComponent("docs/assets/papercrate-icon.png")
            if FileManager.default.fileExists(atPath: candidate.path),
               let image = NSImage(contentsOf: candidate) {
                return image
            }
            let parent = dir.deletingLastPathComponent()
            if parent.path == dir.path {
                break
            }
            dir = parent
        }
        return nil
    }

    /// Returns a crisp 18x18 pt menu bar icon using the Concept B artwork (or a slatted crate template fallback).
    static func menuBarIcon() -> NSImage {
        let size = NSSize(width: 18, height: 18)
        if let source = loadConceptBImage() {
            let icon = NSImage(size: size, flipped: false) { _ in
                NSGraphicsContext.current?.imageInterpolation = .high
                source.draw(
                    in: NSRect(x: 0.5, y: 0.5, width: 17, height: 17),
                    from: .zero,
                    operation: .sourceOver,
                    fraction: 1.0
                )
                return true
            }
            icon.isTemplate = false
            return icon
        }

        let fallback = NSImage(size: size, flipped: false) { _ in
            NSColor.labelColor.setStroke()
            NSColor.labelColor.setFill()

            let crate = NSBezierPath(roundedRect: NSRect(x: 2.2, y: 2.0, width: 13.6, height: 8.5), xRadius: 1.4, yRadius: 1.4)
            crate.lineWidth = 1.4
            crate.stroke()

            for slatY in [4.8, 7.6] {
                let slat = NSBezierPath()
                slat.move(to: NSPoint(x: 2.4, y: slatY))
                slat.line(to: NSPoint(x: 15.6, y: slatY))
                slat.lineWidth = 1.1
                slat.stroke()
            }

            let sleeve = NSBezierPath(rect: NSRect(x: 5.0, y: 10.5, width: 8.0, height: 2.6))
            sleeve.fill()

            let disc = NSBezierPath()
            disc.appendArc(withCenter: NSPoint(x: 9.0, y: 13.1), radius: 3.1, startAngle: 0, endAngle: 180)
            disc.close()
            disc.fill()
            return true
        }
        fallback.isTemplate = true
        return fallback
    }

    /// Returns Concept B artwork sized to `pointSize` pt for popover headers and windows.
    static func appIcon(pointSize: CGFloat) -> NSImage {
        let size = NSSize(width: pointSize, height: pointSize)
        if let source = loadConceptBImage() {
            let rendered = NSImage(size: size, flipped: false) { rect in
                NSGraphicsContext.current?.imageInterpolation = .high
                source.draw(in: rect, from: .zero, operation: .sourceOver, fraction: 1.0)
                return true
            }
            return rendered
        }
        return NSApp.applicationIconImage
    }
}
