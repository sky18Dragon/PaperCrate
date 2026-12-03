import AppKit
import Foundation
import Network

public final class NetworkAndPowerMonitor {
    private let monitor = NWPathMonitor()
    private let queue = DispatchQueue(label: "com.papercrate.netmonitor")
    private let onNetworkOrWakeEvent: () -> Void
    private var wakeObserver: NSObjectProtocol?
    private var lastSummary = ""

    public init(onEvent: @escaping () -> Void) {
        self.onNetworkOrWakeEvent = onEvent
    }

    public func start() {
        monitor.pathUpdateHandler = { [weak self] path in
            guard let self else { return }
            let ifaces = path.availableInterfaces.map { $0.name }.joined(separator: ",")
            let summary = "\(path.status):\(ifaces)"
            if summary != self.lastSummary {
                self.lastSummary = summary
                self.onNetworkOrWakeEvent()
            }
        }
        monitor.start(queue: queue)

        wakeObserver = NSWorkspace.shared.notificationCenter.addObserver(
            forName: NSWorkspace.didWakeNotification,
            object: nil,
            queue: .main
        ) { [weak self] _ in
            self?.onNetworkOrWakeEvent()
        }
    }

    public func stop() {
        monitor.cancel()
        if let wakeObserver {
            NSWorkspace.shared.notificationCenter.removeObserver(wakeObserver)
            self.wakeObserver = nil
        }
    }
}
