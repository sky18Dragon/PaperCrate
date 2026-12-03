import Foundation
import ServiceManagement

public final class LaunchAtLoginManager {
    public init() {}

    public var isSupported: Bool {
        if #available(macOS 13.0, *) {
            return Bundle.main.bundleURL.pathExtension == "app"
        }
        return false
    }

    public func isEnabled() -> Bool {
        if #available(macOS 13.0, *) {
            return SMAppService.mainApp.status == .enabled
        }
        return false
    }

    @discardableResult
    public func setEnabled(_ enabled: Bool) -> Bool {
        if #available(macOS 13.0, *) {
            guard isSupported else { return false }
            do {
                if enabled {
                    try SMAppService.mainApp.register()
                } else {
                    try SMAppService.mainApp.unregister()
                }
                return true
            } catch {
                return false
            }
        }
        return false
    }
}
