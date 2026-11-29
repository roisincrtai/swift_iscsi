import Foundation
import Combine

// ============================================================================
// BonjourBrowser — discover _iscsi._tcp.local. service instances via Bonjour
// and publish them as `[BonjourTarget]` for MainWindowController / the sidebar.
//
// Implementation: Foundation's `NetServiceBrowser` + `NetService`.
//   • NetServiceBrowser publishes add/remove events for matching services.
//   • Each NetService is resolved (address + port + TXT record) with a
//     5-second timeout, and the result is parsed into a BonjourTarget.
//
// Why not `<dns_sd.h>` directly?  The pure-C API needs a Swift modulemap
// to be visible.  NetServiceBrowser is a thin wrapper around exactly the
// same dns_sd runloop machinery and is usable from pure Swift without any
// bridging setup.  The class is marked deprecated in favor of
// NWBrowser in the abstract, but remains fully functional on macOS 14+
// (our deployment target) and is the simplest path here.
//
// Sandbox: on the initiator side the browser needs
//   • com.apple.security.network.client  entitlement
//   • NSBonjourServices = [ "_iscsi._tcp" ]  in Info.plist
//   • NSLocalNetworkUsageDescription       in Info.plist  (macOS 15+ prompt)
// All three are already present in initiator/CetusISCSI-Initiator.entitlements
// and initiator/Info.plist.
//
// Targets that are already discovered are skipped in the UI.
// The browser keeps every resolved entry
// internally; the sidebar/overview view layer dedups against
// MainWindowController.discoveredTargets by IQN so toggling the
// "discovered" state doesn't re-order the browser's list.
// `setAlreadyDiscoveredIQNs(_:)` is available for consumers that want the
// filter baked into `targets`.
// ============================================================================

final class BonjourBrowser: NSObject, ObservableObject {

    // Published list of resolved targets — always mutated on the main
    // thread (see `resolveLock` + `publish...`).
    @Published private(set) var targets: [BonjourTarget] = []

    // True between `start()` and `stop()`.
    @Published private(set) var isBrowsing: Bool = false

    // Set to true after the first resolved target — used by the sidebar
    // to pick between "Searching…" and "No targets found" placeholders.
    @Published private(set) var hasEverResolved: Bool = false

    // Empty-state message for the UI.
    @Published private(set) var statusMessage: String = "Idle"

    // MARK: - Control

    override init() {
        super.init()
        self.netBrowser.delegate = self
    }

    deinit {
        stop()
    }

    /// Master enable toggle.  false→true starts a fresh browse; true→false
    /// stops browsing and clears `targets`.
    func setEnabled(_ enabled: Bool) {
        let wasEnabled = wantEnabled
        wantEnabled = enabled
        if enabled && !wasEnabled {
            start()
        } else if !enabled && wasEnabled {
            stop()
        }
    }

    var enabled: Bool { wantEnabled }

    /// Begin browsing.  Idempotent — a second call while already running
    /// is a no-op.
    func start() {
        if !wantEnabled {
            publishStatus("Bonjour disabled")
            return
        }
        if isBrowsing { return }

        // NetServiceBrowser callbacks must run on a runloop — use main so
        // we don't need to hop for @Published updates.
        netBrowser.schedule(in: .main, forMode: .default)
        netBrowser.searchForServices(ofType: "_iscsi._tcp", inDomain: "")

        publishBrowsing(true)
        publishStatus("Searching for Bonjour targets…")
    }

    /// Stop browsing and tear down every in-flight resolve.
    func stop() {
        if !isBrowsing && pendingServices.isEmpty {
            publishStatus(wantEnabled ? "Stopped" : "Bonjour disabled")
            return
        }

        netBrowser.stop()
        for (_, svc) in pendingServices {
            svc.stop()
            svc.delegate = nil
        }
        pendingServices.removeAll()
        resolvedEntries.removeAll()

        publishTargets([])
        publishBrowsing(false)
        publishStatus(wantEnabled ? "Stopped" : "Bonjour disabled")
    }

    /// Force-restart the browser (e.g. after a network change or after a
    /// permission prompt finally returned true).
    func restart() {
        stop()
        start()
    }

    /// Hide targets whose IQN is already in `iqns` from the published
    /// `targets` list.  Empty set restores full visibility.  Consumers can
    /// ignore this and filter at the view layer instead — both options are
    /// valid.
    func setAlreadyDiscoveredIQNs(_ iqns: Set<String>) {
        alreadyDiscoveredIQNs = iqns
        republishTargets()
    }

    // MARK: - Internal state

    private let netBrowser = NetServiceBrowser()

    // NetService instances currently being resolved, keyed by
    // "<name>#<domain>" so duplicates from rapid re-advertisements can't
    // stomp each other.
    private var pendingServices: [String: NetService] = [:]

    // Fully-resolved entries, keyed the same way as pendingServices.
    // Promoted to `targets` by `republishTargets()`.
    private var resolvedEntries: [String: BonjourTarget] = [:]

    private var alreadyDiscoveredIQNs: Set<String> = []
    private var wantEnabled: Bool = true

    // Shared key for pendingServices / resolvedEntries maps.
    fileprivate func serviceKey(for service: NetService) -> String {
        "\(service.name)#\(service.domain)"
    }

    // MARK: - Publishing helpers

    private func publishTargets(_ snapshot: [BonjourTarget]) {
        let dispatch: () -> Void = { [weak self] in
            guard let self = self else { return }
            self.targets = snapshot
            if !snapshot.isEmpty {
                self.hasEverResolved = true
                self.statusMessage = "\(snapshot.count) Bonjour target\(snapshot.count == 1 ? "" : "s")"
            } else if self.isBrowsing {
                self.statusMessage = self.hasEverResolved
                    ? "No Bonjour targets"
                    : "Searching for Bonjour targets…"
            }
        }
        if Thread.isMainThread { dispatch() } else { DispatchQueue.main.async(execute: dispatch) }
    }

    private func publishBrowsing(_ browsing: Bool) {
        let dispatch: () -> Void = { [weak self] in self?.isBrowsing = browsing }
        if Thread.isMainThread { dispatch() } else { DispatchQueue.main.async(execute: dispatch) }
    }

    private func publishStatus(_ text: String) {
        let dispatch: () -> Void = { [weak self] in self?.statusMessage = text }
        if Thread.isMainThread { dispatch() } else { DispatchQueue.main.async(execute: dispatch) }
    }

    private func republishTargets() {
        let exclude = alreadyDiscoveredIQNs
        let snapshot = resolvedEntries.values
            .filter { exclude.contains($0.iqn) == false }
            .sorted { lhs, rhs in
                if lhs.instanceName != rhs.instanceName { return lhs.instanceName < rhs.instanceName }
                return lhs.interfaceIndex < rhs.interfaceIndex
            }
        publishTargets(snapshot)
    }

    // MARK: - TXT record parsing

    /// Convert `NetService.txtRecordData()` into a case-insensitive string
    /// map with RFC 6763 / dns_sd semantics (single '=' split, no quoting).
    private static func parseTxtRecord(_ data: Data?) -> [String: String] {
        guard let data = data else { return [:] }
        var result: [String: String] = [:]
        let dict = NetService.dictionary(fromTXTRecord: data)
        for (key, valueData) in dict {
            let value = String(data: valueData, encoding: .utf8) ?? ""
            result[key.lowercased()] = value
        }
        return result
    }

    /// Pick the first numeric host from `NetService.addresses` (prefers IPv4).
    private static func firstHost(from addresses: [Data]?) -> String? {
        guard let addrs = addresses, !addrs.isEmpty else { return nil }

        func rendered(_ data: Data, family: Int32) -> String? {
            var buf = [CChar](repeating: 0, count: Int(NI_MAXHOST))
            var ok = false
            data.withUnsafeBytes { raw in
                guard let base = raw.bindMemory(to: sockaddr.self).baseAddress else { return }
                let rc = getnameinfo(base, socklen_t(data.count),
                                     &buf, socklen_t(buf.count),
                                     nil, 0,
                                     NI_NUMERICHOST)
                ok = (rc == 0)
            }
            return ok ? String(cString: buf) : nil
        }

        // IPv4 first.
        for data in addrs where data.count >= MemoryLayout<sockaddr_in>.size {
            let family: Int32 = data.withUnsafeBytes { raw in
                guard let p = raw.bindMemory(to: sockaddr.self).baseAddress else { return 0 }
                return Int32(p.pointee.sa_family)
            }
            if family == AF_INET, let s = rendered(data, family: family) { return s }
        }
        // Fallback to IPv6.
        for data in addrs {
            let family: Int32 = data.withUnsafeBytes { raw in
                guard let p = raw.bindMemory(to: sockaddr.self).baseAddress else { return 0 }
                return Int32(p.pointee.sa_family)
            }
            if family == AF_INET6, let s = rendered(data, family: family) { return s }
        }
        return nil
    }
}

// ----------------------------------------------------------------------------
// NetServiceBrowserDelegate — browse-level events.
// ----------------------------------------------------------------------------

extension BonjourBrowser: NetServiceBrowserDelegate {

    func netServiceBrowserWillSearch(_ browser: NetServiceBrowser) {
        publishStatus("Searching for Bonjour targets…")
    }

    func netServiceBrowserDidStopSearch(_ browser: NetServiceBrowser) {
        publishBrowsing(false)
        publishStatus(wantEnabled ? "Stopped" : "Bonjour disabled")
    }

    func netServiceBrowser(_ browser: NetServiceBrowser,
                           didNotSearch errorDict: [String: NSNumber]) {
        publishBrowsing(false)
        let code = errorDict["NSNetServicesErrorCode"]?.intValue ?? 0
        publishStatus("Bonjour browse failed (\(code))")
    }

    func netServiceBrowser(_ browser: NetServiceBrowser,
                           didFind service: NetService,
                           moreComing: Bool) {
        let key = serviceKey(for: service)

        // Replace any previous pending resolve for the same key.
        if let existing = pendingServices.removeValue(forKey: key) {
            existing.stop()
            existing.delegate = nil
        }

        service.delegate = self
        service.schedule(in: .main, forMode: .default)
        pendingServices[key] = service
        service.resolve(withTimeout: 5.0)
    }

    func netServiceBrowser(_ browser: NetServiceBrowser,
                           didRemove service: NetService,
                           moreComing: Bool) {
        let key = serviceKey(for: service)
        if let pending = pendingServices.removeValue(forKey: key) {
            pending.stop()
            pending.delegate = nil
        }
        resolvedEntries.removeValue(forKey: key)
        if !moreComing {
            republishTargets()
        }
    }
}

// ----------------------------------------------------------------------------
// NetServiceDelegate — per-service resolve events.
// ----------------------------------------------------------------------------

extension BonjourBrowser: NetServiceDelegate {

    func netServiceDidResolveAddress(_ sender: NetService) {
        let key = serviceKey(for: sender)

        let txt = BonjourBrowser.parseTxtRecord(sender.txtRecordData())
        let iqn         = txt["iqn"] ?? ""
        let tpgt        = UInt16(txt["tpgt"] ?? "") ?? 1
        let authRequired = (txt["auth"]?.lowercased() == "chap")
        let alias       = txt["alias"] ?? ""

        let host = BonjourBrowser.firstHost(from: sender.addresses)
                   ?? sender.hostName
                   ?? ""
        let port = UInt16(clamping: max(0, sender.port))

        let target = BonjourTarget(
            id: key,
            instanceName: sender.name,
            host: host,
            port: port,
            iqn: iqn.isEmpty ? sender.name : iqn,
            tpgt: tpgt,
            authRequired: authRequired,
            alias: alias,
            // NetService doesn't expose the interface index that produced
            // this hit; the browse API does via a separate callback on
            // newer macOS versions, but for the simple per-IQN dedup the
            // UI cares about, a constant 0 here is fine — BonjourTarget.id
            // already uses name+domain as its stable identity.
            interfaceIndex: 0
        )

        resolvedEntries[key] = target

        // Resolve is one-shot — tear it down.
        sender.stop()
        sender.delegate = nil
        pendingServices.removeValue(forKey: key)

        republishTargets()
    }

    func netService(_ sender: NetService,
                    didNotResolve errorDict: [String: NSNumber]) {
        let key = serviceKey(for: sender)
        sender.stop()
        sender.delegate = nil
        pendingServices.removeValue(forKey: key)
        // Nothing to publish — the entry simply never materialises.
    }

    func netServiceDidStop(_ sender: NetService) {
        let key = serviceKey(for: sender)
        sender.delegate = nil
        pendingServices.removeValue(forKey: key)
    }
}
