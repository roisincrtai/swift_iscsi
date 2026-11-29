import SwiftUI
import Foundation
import Combine
import Darwin

@_silgen_name("cetusiscsi_initiator_runtime_create")
private func cetusiscsi_initiator_runtime_create() -> UnsafeMutableRawPointer?
@_silgen_name("cetusiscsi_initiator_runtime_destroy")
private func cetusiscsi_initiator_runtime_destroy(_ handle: UnsafeMutableRawPointer?)

@_silgen_name("cetusiscsi_initiator_set_initiator_name")
private func cetusiscsi_initiator_set_initiator_name(
    _ handle: UnsafeMutableRawPointer?,
    _ iqn: UnsafePointer<CChar>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_get_initiator_name")
private func cetusiscsi_initiator_get_initiator_name(
    _ handle: UnsafeMutableRawPointer?,
    _ iqnBuf: UnsafeMutablePointer<CChar>?,
    _ iqnBufLen: Int32
) -> Bool

@_silgen_name("cetusiscsi_initiator_get_settings")
private func cetusiscsi_initiator_get_settings(
    _ handle: UnsafeMutableRawPointer?,
    _ iqnBuf: UnsafeMutablePointer<CChar>?,
    _ iqnBufLen: Int32,
    _ maxRecvDataSegmentLength: UnsafeMutablePointer<UInt32>?,
    _ maxBurstLength: UnsafeMutablePointer<UInt32>?,
    _ firstBurstLength: UnsafeMutablePointer<UInt32>?,
    _ errorRecoveryLevel: UnsafeMutablePointer<Int32>?,
    _ headerDigest: UnsafeMutablePointer<Bool>?,
    _ dataDigest: UnsafeMutablePointer<Bool>?,
    _ nopInterval: UnsafeMutablePointer<Int32>?,
    _ loginTimeout: UnsafeMutablePointer<Int32>?,
    _ immediateData: UnsafeMutablePointer<Bool>?,
    _ initialR2T: UnsafeMutablePointer<Bool>?,
    _ maxRetries: UnsafeMutablePointer<Int32>?,
    _ retryInterval: UnsafeMutablePointer<Int32>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_set_settings")
private func cetusiscsi_initiator_set_settings(
    _ handle: UnsafeMutableRawPointer?,
    _ iqn: UnsafePointer<CChar>?,
    _ maxRecvDataSegmentLength: UInt32,
    _ maxBurstLength: UInt32,
    _ firstBurstLength: UInt32,
    _ errorRecoveryLevel: Int32,
    _ headerDigest: Bool,
    _ dataDigest: Bool,
    _ nopInterval: Int32,
    _ loginTimeout: Int32,
    _ immediateData: Bool,
    _ initialR2T: Bool,
    _ maxRetries: Int32,
    _ retryInterval: Int32
) -> Bool

@_silgen_name("cetusiscsi_initiator_discover_targets")
private func cetusiscsi_initiator_discover_targets(
    _ handle: UnsafeMutableRawPointer?,
    _ host: UnsafePointer<CChar>?,
    _ port: UInt16,
    _ timeoutMs: Int32,
    _ chapEnabled: Bool,
    _ chapUsername: UnsafePointer<CChar>?,
    _ chapSecret: UnsafePointer<CChar>?,
    _ mutualChapEnabled: Bool,
    _ mutualChapUsername: UnsafePointer<CChar>?,
    _ mutualChapSecret: UnsafePointer<CChar>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_get_discovered_target_count")
private func cetusiscsi_initiator_get_discovered_target_count(
    _ handle: UnsafeMutableRawPointer?
) -> Int32

@_silgen_name("cetusiscsi_initiator_get_discovered_target_info")
private func cetusiscsi_initiator_get_discovered_target_info(
    _ handle: UnsafeMutableRawPointer?,
    _ index: Int32,
    _ targetNameBuf: UnsafeMutablePointer<CChar>?,
    _ targetNameBufLen: Int32,
    _ portalAddressBuf: UnsafeMutablePointer<CChar>?,
    _ portalAddressBufLen: Int32,
    _ portalPort: UnsafeMutablePointer<UInt16>?,
    _ portalGroupBuf: UnsafeMutablePointer<CChar>?,
    _ portalGroupBufLen: Int32
) -> Bool

@_silgen_name("cetusiscsi_initiator_connect_target")
private func cetusiscsi_initiator_connect_target(
    _ handle: UnsafeMutableRawPointer?,
    _ targetName: UnsafePointer<CChar>?,
    _ portalAddress: UnsafePointer<CChar>?,
    _ portalPort: UInt16,
    _ timeoutMs: Int32,
    _ chapEnabled: Bool,
    _ chapUsername: UnsafePointer<CChar>?,
    _ chapSecret: UnsafePointer<CChar>?,
    _ mutualChapEnabled: Bool,
    _ mutualChapUsername: UnsafePointer<CChar>?,
    _ mutualChapSecret: UnsafePointer<CChar>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_disconnect_target")
private func cetusiscsi_initiator_disconnect_target(
    _ handle: UnsafeMutableRawPointer?,
    _ targetName: UnsafePointer<CChar>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_cleanup_for_driver_uninstall")
private func cetusiscsi_initiator_cleanup_for_driver_uninstall(
    _ handle: UnsafeMutableRawPointer?
) -> Bool

@_silgen_name("cetusiscsi_initiator_clear_discovered_targets")
private func cetusiscsi_initiator_clear_discovered_targets(
    _ handle: UnsafeMutableRawPointer?
) -> Bool

@_silgen_name("cetusiscsi_initiator_reset_to_defaults")
private func cetusiscsi_initiator_reset_to_defaults(
    _ handle: UnsafeMutableRawPointer?
) -> Bool

@_silgen_name("cetusiscsi_initiator_get_session_count")
private func cetusiscsi_initiator_get_session_count(
    _ handle: UnsafeMutableRawPointer?
) -> Int32

@_silgen_name("cetusiscsi_initiator_get_session_info")
private func cetusiscsi_initiator_get_session_info(
    _ handle: UnsafeMutableRawPointer?,
    _ index: Int32,
    _ targetNameBuf: UnsafeMutablePointer<CChar>?,
    _ targetNameBufLen: Int32,
    _ portalAddressBuf: UnsafeMutablePointer<CChar>?,
    _ portalAddressBufLen: Int32,
    _ portalPort: UnsafeMutablePointer<UInt16>?,
    _ stateBuf: UnsafeMutablePointer<CChar>?,
    _ stateBufLen: Int32,
    _ tsih: UnsafeMutablePointer<UInt16>?,
    _ activeTaskCount: UnsafeMutablePointer<Int32>?,
    _ bytesRead: UnsafeMutablePointer<UInt64>?,
    _ bytesWritten: UnsafeMutablePointer<UInt64>?,
    _ pdusTransmitted: UnsafeMutablePointer<UInt64>?,
    _ pdusReceived: UnsafeMutablePointer<UInt64>?,
    _ readOps: UnsafeMutablePointer<UInt64>?,
    _ writeOps: UnsafeMutablePointer<UInt64>?
) -> Bool

@_silgen_name("cetusiscsi_initiator_get_last_error")
private func cetusiscsi_initiator_get_last_error(
    _ handle: UnsafeMutableRawPointer?,
    _ errorBuf: UnsafeMutablePointer<CChar>?,
    _ errorBufLen: Int32
) -> Bool

@_silgen_name("cetusiscsi_initiator_set_log_callback")
private func cetusiscsi_initiator_set_log_callback(
    _ handle: UnsafeMutableRawPointer?,
    _ callback: (@convention(c) (UnsafePointer<CChar>?, UnsafePointer<CChar>?, UnsafePointer<CChar>?, UnsafePointer<CChar>?) -> Void)?
)

@_silgen_name("cetusiscsi_initiator_get_vhba_stats")
private func cetusiscsi_initiator_get_vhba_stats(
    _ handle: UnsafeMutableRawPointer?,
    /* identity / capacity */
    _ outVersion: UnsafeMutablePointer<UInt32>?,
    _ outSubmissionCapacity: UnsafeMutablePointer<UInt32>?,
    _ outCompletionCapacity: UnsafeMutablePointer<UInt32>?,
    _ outTargetCount: UnsafeMutablePointer<UInt32>?,
    /* SCSI counters */
    _ outScsiFromFramework: UnsafeMutablePointer<UInt64>?,
    _ outScsiCompleted: UnsafeMutablePointer<UInt64>?,
    _ outScsiRejected: UnsafeMutablePointer<UInt64>?,
    _ outScsiDropped: UnsafeMutablePointer<UInt64>?,
    _ outScsiPending: UnsafeMutablePointer<UInt32>?,
    /* mgmt counters */
    _ outMgmtFromFramework: UnsafeMutablePointer<UInt64>?,
    _ outMgmtCompleted: UnsafeMutablePointer<UInt64>?,
    _ outMgmtPending: UnsafeMutablePointer<UInt32>?,
    /* submission ring */
    _ outSubHead: UnsafeMutablePointer<UInt32>?,
    _ outSubTail: UnsafeMutablePointer<UInt32>?,
    _ outSubDrainerRunning: UnsafeMutablePointer<UInt32>?,
    _ outSubWaiters: UnsafeMutablePointer<UInt32>?,
    _ outSubProducerEpoch: UnsafeMutablePointer<UInt32>?,
    /* completion ring */
    _ outCmpHead: UnsafeMutablePointer<UInt32>?,
    _ outCmpTail: UnsafeMutablePointer<UInt32>?,
    _ outCmpDrainerRunning: UnsafeMutablePointer<UInt32>?,
    _ outCmpWaiters: UnsafeMutablePointer<UInt32>?,
    _ outCmpProducerEpoch: UnsafeMutablePointer<UInt32>?
) -> Bool

/// Single snapshot of the DEXT VHBA stats block.  Mirrors the C
/// struct CetusISCSIDextVhbaStatsSnapshot field-by-field.  Read
/// atomically on the DEXT side via the kCetusISCSIDextGetVhbaStats
/// selector — UI sampling does NOT block the I/O hot path.
///
/// `connected = false` means no DEXT bridge is currently connected;
/// the UI shows "—" placeholders for every field.
struct DextDriverStats: Equatable {
    var connected: Bool = false
    var version: UInt32 = 0

    // capacity / topology
    var submissionCapacity: UInt32 = 0
    var completionCapacity: UInt32 = 0
    var targetCount: UInt32 = 0

    // monotonic SCSI counters
    var scsiFromFramework: UInt64 = 0
    var scsiCompleted: UInt64 = 0
    var scsiRejected: UInt64 = 0
    var scsiDropped: UInt64 = 0
    var scsiPending: UInt32 = 0     // live gauge

    // monotonic management counters
    var mgmtFromFramework: UInt64 = 0
    var mgmtCompleted: UInt64 = 0
    var mgmtPending: UInt32 = 0     // live gauge

    // submission ring producer/consumer
    var submissionHead: UInt32 = 0
    var submissionTail: UInt32 = 0
    var submissionDrainerRunning: UInt32 = 0
    var submissionWaiters: UInt32 = 0
    var submissionProducerEpoch: UInt32 = 0

    // completion ring producer/consumer
    var completionHead: UInt32 = 0
    var completionTail: UInt32 = 0
    var completionDrainerRunning: UInt32 = 0
    var completionWaiters: UInt32 = 0
    var completionProducerEpoch: UInt32 = 0

    /// Submission ring "pending" — head minus tail (wraps OK at uint32).
    var submissionPending: UInt32 {
        submissionHead &- submissionTail
    }
    /// Completion ring "pending" — head minus tail.
    var completionPending: UInt32 {
        completionHead &- completionTail
    }
}

let cetusiscsiUnifiedListFont = Font.system(size: 12)

func cetusiscsiIsValidIPAddress(_ text: String) -> Bool {
    let host = text.trimmingCharacters(in: .whitespacesAndNewlines)
    if host.isEmpty {
        return false
    }

    var ipv4 = in_addr()
    if host.withCString({ inet_pton(AF_INET, $0, &ipv4) }) == 1 {
        return true
    }

    var ipv6 = in6_addr()
    return host.withCString({ inet_pton(AF_INET6, $0, &ipv6) }) == 1
}

enum MainWindowTreeItem: Hashable {
    case root
    case configuration
    /// "Virtual HBA" branch — hosts driver install/uninstall and live
    /// driver statistics.  Distinct from Configuration because these
    /// are runtime / lifecycle controls, not persisted settings.
    case virtualHBA
    case discoveredTargets
    case portal(endpoint: String)
    case discoveredTarget(id: String)
    case session(id: String)
    case protocolLog
    case dashboard
    // Bonjour (mDNS / DNS-SD) auto-discovery branch.
    //
    //   .bonjour              — parent node, shows the overview pane
    //   .bonjourTarget(id:)   — a single resolved _iscsi._tcp instance,
    //                           id matches BonjourTarget.id
    //
    // The tree exposes a "Bonjour" node below
    // "Configuration"; selecting an entry opens a Discover action that
    // bypasses manual host/port entry.
    case bonjour
    case bonjourTarget(id: String)
}

struct InitiatorDiscoveredTarget: Identifiable, Equatable {
    let id: String
    let targetName: String
    let portalAddress: String
    let portalPort: UInt16
    let portalGroup: String

    var endpoint: String {
        "\(portalAddress):\(portalPort)"
    }
}

struct InitiatorSession: Identifiable, Equatable {
    let id: String
    let targetName: String
    let portalAddress: String
    let portalPort: UInt16
    let state: String
    let tsih: UInt16
    let activeTaskCount: Int
    let bytesRead: UInt64
    let bytesWritten: UInt64
    let pdusTransmitted: UInt64
    let pdusReceived: UInt64
    let readOps: UInt64
    let writeOps: UInt64

    var endpoint: String {
        "\(portalAddress):\(portalPort)"
    }
}

struct InitiatorLogEntry: Identifiable, Equatable {
    let id = UUID()
    let timestamp: Date
    let level: String
    let message: String
}

enum InitiatorLogLevel: String, CaseIterable {
    case trace = "TRACE"
    case debug = "DEBUG"
    case info = "INFO"
    case warning = "WARN"
    case error = "ERROR"

    var color: Color {
        switch self {
        case .trace:
            return .secondary
        case .debug:
            return .blue
        case .info:
            return .primary
        case .warning:
            return .yellow
        case .error:
            return .red
        }
    }
}

private struct AggregateSample {
    let timestamp: Date
    let bytesRead: UInt64
    let bytesWritten: UInt64
    let pdusTx: UInt64
    let pdusRx: UInt64
    let readOps: UInt64
    let writeOps: UInt64
}

final class MainWindowController: ObservableObject {
    // Static log callback for C bridge → Swift routing
    static var sharedLogCallback: ((String, String) -> Void)?

    @Published var selectedTreeItem: MainWindowTreeItem? = .root
    @Published var rootNodeExpanded = true
    @Published var discoveredNodeExpanded = true
    // Bonjour sidebar expansion state — default open so the user sees
    // discovered targets as soon as the app starts browsing.
    @Published var bonjourNodeExpanded = true

    // Master enable/disable for initiator-side Bonjour browsing.  Persisted
    // in UserDefaults (same pattern as refreshIntervalMs).  Default on,
    // mirroring the target-side default.
    @Published var bonjourEnabled: Bool = MainWindowController.loadPersistedBonjourEnabled() {
        didSet {
            UserDefaults.standard.set(bonjourEnabled,
                                      forKey: MainWindowController.bonjourEnabledDefaultsKey)
            bonjourBrowser.setEnabled(bonjourEnabled)
        }
    }

    // The live browser.  Owned by the controller so there is one per app.
    let bonjourBrowser = BonjourBrowser()

    static let bonjourEnabledDefaultsKey = "cetusiscsi.initiator.bonjourEnabled"

    private static func loadPersistedBonjourEnabled() -> Bool {
        if UserDefaults.standard.object(forKey: bonjourEnabledDefaultsKey) == nil {
            return true
        }
        return UserDefaults.standard.bool(forKey: bonjourEnabledDefaultsKey)
    }

    @Published var discoveredTargets: [InitiatorDiscoveredTarget] = []
    @Published var sessions: [InitiatorSession] = []
    @Published var logs: [InitiatorLogEntry] = []

    @Published var statusText = "Ready"
    @Published var lastErrorText = ""
    @Published var isBusy = false

    @Published var initiatorIQN = ""
    @Published var maxRecvDataSegmentLengthKB = 256
    @Published var maxBurstLengthKB = 1024
    @Published var firstBurstLengthKB = 64
    @Published var errorRecoveryLevel = 0
    @Published var headerDigestEnabled = false
    @Published var dataDigestEnabled = false
    @Published var immediateDataEnabled = true
    @Published var initialR2TEnabled = false
    @Published var nopIntervalSeconds = 30
    @Published var loginTimeoutSeconds = 10
    @Published var maxRetries = 3
    @Published var retryIntervalSeconds = 5

    // UI dashboard / session list refresh interval (ms). This is a pure UI
    // concern — it does not flow into the iSCSI runtime, DEXT, or the C++
    // ConfigManager. Allowed range 100..2000 ms in 100 ms steps; default
    // 1000 ms (1 s), matching the target app's refresh-interval UX.
    // Persisted via UserDefaults under MainWindowController.refreshIntervalDefaultsKey.
    // Changing this triggers a timer restart via didSet.
    @Published var refreshIntervalMs: Int = MainWindowController.loadPersistedRefreshIntervalMs() {
        didSet {
            let normalized = MainWindowController.normalizeRefreshIntervalMs(refreshIntervalMs)
            if refreshIntervalMs != normalized {
                refreshIntervalMs = normalized
                return
            }
            UserDefaults.standard.set(refreshIntervalMs,
                                      forKey: MainWindowController.refreshIntervalDefaultsKey)
            // Restart the refresh timer with the new cadence (no-op during
            // shutdown / driver uninstall — startRefreshTimer() checks those).
            if refreshTimer != nil {
                startRefreshTimer()
            }
        }
    }

    static let refreshIntervalDefaultsKey = "cetusiscsi.initiator.refreshIntervalMs"

    static func normalizeRefreshIntervalMs(_ value: Int) -> Int {
        // Range [100, 2000] ms, step 100 ms.  Default is 1000 ms (1 sec).
        let clamped = max(100, min(2000, value))
        let rounded = Int((Double(clamped) / 100.0).rounded()) * 100
        return max(100, min(2000, rounded))
    }

    private static func loadPersistedRefreshIntervalMs() -> Int {
        let stored = UserDefaults.standard.object(forKey: refreshIntervalDefaultsKey) as? Int
        return normalizeRefreshIntervalMs(stored ?? 1000)
    }

    @Published var discoveryHost = ""
    @Published var discoveryPortText = "3260"
    @Published var chapEnabled = false
    @Published var chapUsername = ""
    @Published var chapSecret = ""
    @Published var mutualChapEnabled = false
    @Published var mutualChapUsername = ""
    @Published var mutualChapSecret = ""

    @Published var showProtocolLog = true
    @Published var showSettingsSheet = false
    @Published var showDiscoverDialog = false

    @Published var driverLoaded = false
    @Published var driverBundleIdentifier = ""

    /// Live driver statistics displayed in the Settings driver section.
    /// Refreshed on the same cadence as session info (refreshIntervalMs).
    /// Reads are lock-free atomic snapshots from shared-memory ring
    /// headers + atomic counters in the bridge — the I/O hot path is
    /// unaffected by UI sampling.
    @Published var driverStats: DextDriverStats = DextDriverStats()

    /*
     * Aggregate performance plots (target-parity dashboard).
     *
     * Mirrors target/src/ui/TargetsDashboardView.swift — four plots driving
     * a 2x2 grid (Read IOPS | Read Throughput / Write IOPS | Write Throughput)
     * on the initiator's root "iSCSI Initiator" node.  Units match the target
     * app (ops/s + MB/s).
     */
    let readIopsPlot = RealtimePlotViewModel(
        title: "Read IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotRead
    )

    let readThroughputPlot = RealtimePlotViewModel(
        title: "Read Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotRead
    )

    let writeIopsPlot = RealtimePlotViewModel(
        title: "Write IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotWrite
    )

    let writeThroughputPlot = RealtimePlotViewModel(
        title: "Write Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotWrite
    )

    /*
     * PDU-rate plots — retained so the protocol-log side of the UI can still
     * surface them, but no longer rendered on the aggregate dashboard (which
     * now mirrors the target's 2x2 IOPS/Throughput layout).  Kept lazy so
     * they stay cheap when unused.
     */
    let rxPduPlot = RealtimePlotViewModel(
        title: "RX PDUs",
        yAxisLabel: "pdu/s",
        lineColor: .blue
    )

    let txPduPlot = RealtimePlotViewModel(
        title: "TX PDUs",
        yAxisLabel: "pdu/s",
        lineColor: .orange
    )

    var selectedDiscoveredTarget: InitiatorDiscoveredTarget? {
        guard case .discoveredTarget(let id)? = selectedTreeItem else {
            return nil
        }
        return discoveredTargets.first(where: { $0.id == id })
    }

    var selectedSession: InitiatorSession? {
        guard case .session(let id)? = selectedTreeItem else {
            return nil
        }
        return sessions.first(where: { $0.id == id })
    }

    var groupedPortals: [String] {
        Set(discoveredTargets.map(\.endpoint)).sorted {
            $0.localizedCaseInsensitiveCompare($1) == .orderedAscending
        }
    }

    var connectedSessions: [InitiatorSession] {
        sessions.filter { isSessionConnected($0) }
    }

    var hasConnectedSession: Bool {
        !connectedSessions.isEmpty
    }

    var canInstallDriver: Bool {
        !driverLoaded && !shutdownInProgress && !uninstallInProgress
    }

    var canUninstallDriver: Bool {
        driverLoaded && !shutdownInProgress && !uninstallInProgress
    }

    private let runtime: UnsafeMutableRawPointer?
    private let runtimeQueue = DispatchQueue(label: "com.cetuslab.cetusiscsi.initiator.runtime")
    private let dextLoader = DextLoader()
    private var refreshTimer: Timer?
    private var previousSample: AggregateSample?
    private var shutdownInProgress = false
    private var uninstallInProgress = false

    // ── Auto-save machinery ─────────────────────────────────────────────────
    //
    // Every settings @Published change debounces for 500 ms and then
    // silently calls `cetusiscsi_initiator_set_settings` (the same C entry
    // point the old Apply Changes button used).
    //
    // Subscription is installed lazily INSIDE
    // `loadSettingsFromRuntime()`'s main-queue completion (after the 13
    // settings have been seeded from the C++ runtime) so a stray sink
    // can never fire with a default-initialised IQN at startup — that
    // would race with discover/login and clobber the runtime IQN.
    private var autoSaveCancellables = Set<AnyCancellable>()
    private var suppressAutoSave = true
    private var autoSaveInstalled = false

    /// Destructive-action confirmation flag bound to `.alert(...)` in
    /// `SettingsDialogView`.  The alert wires `.destructive` → `resetToDefaults()`.
    @Published var confirmResetToDefaults: Bool = false

    init() {
        runtime = cetusiscsi_initiator_runtime_create()
        driverBundleIdentifier = DextLoader.bundleIdentifier()

        MainWindowController.sharedLogCallback = { [weak self] level, text in
            self?.appendLog(level: level, message: text)
        }

        cetusiscsi_initiator_set_log_callback(runtime) { level, category, direction, message in
            let lvl = level.flatMap({ String(cString: $0) }) ?? "INFO"
            let cat = category.flatMap({ String(cString: $0) }) ?? ""
            let dir = direction.flatMap({ String(cString: $0) }) ?? ""
            let msg = message.flatMap({ String(cString: $0) }) ?? ""
            let prefix = dir.isEmpty ? "[\(cat)]" : "[\(cat)] [\(dir)]"
            let text = "\(prefix) \(msg)"
            DispatchQueue.main.async {
                MainWindowController.sharedLogCallback?(lvl, text)
            }
        }

        configureDextLoaderCallbacks()
        loadSettingsFromRuntime()
        syncDriverStatus()
        startRefreshTimer()

        // Kick off Bonjour browsing if the user hasn't disabled it.  The
        // browser is cheap when idle — one select() loop, no sockets until
        // DNSServiceBrowse returns at least one hit.  Start only after the
        // UI / runtime are up to avoid racing against driver load.
        if bonjourEnabled {
            bonjourBrowser.start()
        }

        appendLog(level: "INFO", message: "SwiftUI initiator UI initialized")
    }

    deinit {
        refreshTimer?.invalidate()
        bonjourBrowser.stop()
        MainWindowController.sharedLogCallback = nil
        runtimeQueue.sync {
            cetusiscsi_initiator_set_log_callback(runtime, nil)
            _ = cetusiscsi_initiator_cleanup_for_driver_uninstall(runtime)
            cetusiscsi_initiator_runtime_destroy(runtime)
        }
    }

    func targets(for portal: String) -> [InitiatorDiscoveredTarget] {
        discoveredTargets
            .filter { $0.endpoint == portal }
            .sorted { lhs, rhs in
                lhs.targetName.localizedCaseInsensitiveCompare(rhs.targetName) == .orderedAscending
            }
    }

    func onAppear() {
        refreshDiscoveredTargets()
        refreshSessions()

        // Deferred startup: load driver after 100ms to let UI render first
        // (mirrors Qt's QTimer::singleShot(100, this, &MainWindow::loadDriver))
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { [weak self] in
            self?.loadDriver()
        }
    }

    func onTerminate() {
        shutdownInProgress = true
        uninstallInProgress = true
        refreshTimer?.invalidate()
        refreshTimer = nil
        runtimeQueue.sync {
            _ = cetusiscsi_initiator_cleanup_for_driver_uninstall(runtime)
        }
        clearRuntimeStateForDriverRemoval()
    }

    func onDiscover() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        showDiscoverDialog = true
    }

    // ----- Bonjour bridge ----------------------------------------------------

    /// Toggle the initiator-side browser.  Persisted automatically via the
    /// `bonjourEnabled` didSet; this wrapper exists so views (and the
    /// settings dialog) can call it without binding directly to the
    /// @Published property.
    func setBonjourEnabled(_ enabled: Bool) {
        bonjourEnabled = enabled
    }

    /// Kick off a discovery session using a Bonjour target instead of
    /// manual host/port entry.  The dialog is bypassed
    /// entirely when the TXT record already gives us everything we need
    /// (no CHAP).  If CHAP is advertised as required we pop the dialog
    /// pre-filled so the user only has to enter credentials.
    func discoverFromBonjour(_ target: BonjourTarget) {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        // Short-circuit if the IQN is already in the discovered list —
        // already-discovered targets are skipped.
        if discoveredTargets.contains(where: { $0.targetName == target.iqn }) {
            statusText = "Target \(target.iqn) already discovered"
            return
        }

        discoveryHost = target.host
        discoveryPortText = String(target.port)

        if target.authRequired {
            chapEnabled = true
            // Leave username/secret blank — the dialog will surface them.
            showDiscoverDialog = true
            return
        }

        chapEnabled = false
        mutualChapEnabled = false
        discoverTargets()
    }

    func onLogin() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        connectSelectedTarget()
    }

    func onLogout() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        disconnectSelectedTarget()
    }

    func applyInitiatorName() {
        applyConfigurationChanges()
    }

    func applyConfigurationChanges() {
        let iqn = initiatorIQN.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !iqn.isEmpty else {
            lastErrorText = "Initiator IQN must not be empty"
            appendLog(level: "WARN", message: lastErrorText)
            return
        }

        let maxRecvKB = max(1, min(maxRecvDataSegmentLengthKB, 16_384))
        let maxBurstKB = max(1, min(maxBurstLengthKB, 16_384))
        let firstBurstKB = max(1, min(firstBurstLengthKB, 16_384))
        let errRecovery = max(0, min(errorRecoveryLevel, 2))
        let nopSec = max(0, min(nopIntervalSeconds, 3600))
        let loginSec = max(1, min(loginTimeoutSeconds, 300))
        let retries = max(0, min(maxRetries, 100))
        let retrySec = max(1, min(retryIntervalSeconds, 300))

        isBusy = true
        statusText = "Saving initiator configuration..."

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let ok: Bool = iqn.withCString { ptr in
                cetusiscsi_initiator_set_settings(
                    self.runtime,
                    ptr,
                    UInt32(maxRecvKB * 1024),
                    UInt32(maxBurstKB * 1024),
                    UInt32(firstBurstKB * 1024),
                    Int32(errRecovery),
                    self.headerDigestEnabled,
                    self.dataDigestEnabled,
                    Int32(nopSec),
                    Int32(loginSec),
                    self.immediateDataEnabled,
                    self.initialR2TEnabled,
                    Int32(retries),
                    Int32(retrySec)
                )
            }

            DispatchQueue.main.async {
                self.isBusy = false
                if ok {
                    self.maxRecvDataSegmentLengthKB = maxRecvKB
                    self.maxBurstLengthKB = maxBurstKB
                    self.firstBurstLengthKB = firstBurstKB
                    self.errorRecoveryLevel = errRecovery
                    self.nopIntervalSeconds = nopSec
                    self.loginTimeoutSeconds = loginSec
                    self.maxRetries = retries
                    self.retryIntervalSeconds = retrySec
                    self.statusText = "Configuration saved"
                    self.lastErrorText = ""
                    self.appendLog(level: "INFO", message: "Initiator configuration saved")
                } else {
                    self.lastErrorText = self.readLastErrorOrDefault("Failed to save initiator settings")
                    self.statusText = "Configuration save failed"
                    self.appendLog(level: "ERROR", message: self.lastErrorText)
                }
            }
        }
    }

    func discoverTargets() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        let host = discoveryHost.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !host.isEmpty else {
            lastErrorText = "Discovery host is required"
            appendLog(level: "WARN", message: lastErrorText)
            return
        }
        guard cetusiscsiIsValidIPAddress(host) else {
            lastErrorText = "Discovery host must be a valid IPv4 or IPv6 address"
            appendLog(level: "WARN", message: lastErrorText)
            return
        }

        let port = UInt16(discoveryPortText) ?? 3260
        isBusy = true
        statusText = "Discovering targets at \(host):\(port)..."
        let previouslyKnown = Set(discoveredTargets.map(\.targetName))
        appendLog(level: "INFO", message: statusText)

        let chapOn = chapEnabled
        let chapUser = chapUsername
        let chapPass = chapSecret
        let mutualOn = mutualChapEnabled
        let mutualUser = mutualChapUsername
        let mutualPass = mutualChapSecret

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let success: Bool = host.withCString { hostPtr in
                chapUser.withCString { chapUserPtr in
                    chapPass.withCString { chapPassPtr in
                        mutualUser.withCString { mutualUserPtr in
                            mutualPass.withCString { mutualPassPtr in
                                cetusiscsi_initiator_discover_targets(
                                    self.runtime,
                                    hostPtr,
                                    port,
                                    15000,
                                    chapOn,
                                    chapOn ? chapUserPtr : nil,
                                    chapOn ? chapPassPtr : nil,
                                    mutualOn,
                                    mutualOn ? mutualUserPtr : nil,
                                    mutualOn ? mutualPassPtr : nil
                                )
                            }
                        }
                    }
                }
            }

            let discovered = self.readDiscoveredTargetsUnsafe()
            let errorText = success ? "" : self.readLastErrorUnsafe()

            DispatchQueue.main.async {
                self.isBusy = false
                if success {
                    // The credentials given for discovery are the ones to log
                    // in to the targets it found; keep them per target.
                    if chapOn {
                        let creds = ChapCredentials(username: chapUser, secret: chapPass,
                                                    mutualEnabled: mutualOn,
                                                    mutualUsername: mutualUser,
                                                    mutualSecret: mutualPass)
                        // Targets this discovery found: new ones, or ones at this portal.
                        for t in discovered where t.portalAddress == host
                            || !previouslyKnown.contains(t.targetName) {
                            ChapKeychain.save(creds, for: t.targetName)
                        }
                    }
                    self.discoveredTargets = discovered
                    self.selectedTreeItem = .discoveredTargets
                    self.statusText = "Discovery complete: \(discovered.count) target(s)"
                    self.lastErrorText = ""
                    self.appendLog(level: "INFO", message: self.statusText)
                } else {
                    let msg = errorText.isEmpty ? "Discovery failed" : errorText
                    self.lastErrorText = msg
                    self.statusText = "Discovery failed"
                    self.appendLog(level: "ERROR", message: msg)
                }
            }
        }
    }

    func connectSelectedTarget() {
        guard let target = selectedDiscoveredTarget else {
            lastErrorText = "Select a discovered target first"
            appendLog(level: "WARN", message: lastErrorText)
            return
        }
        connect(target)
    }

    func disconnectSelectedTarget() {
        if let session = selectedSession, isSessionConnected(session) {
            disconnectTarget(named: session.targetName)
            return
        }

        if let target = selectedDiscoveredTarget,
           connectedSessions.contains(where: { $0.targetName == target.targetName }) {
            disconnectTarget(named: target.targetName)
            return
        }

        if let connected = connectedSessions.first {
            disconnectTarget(named: connected.targetName)
            return
        }

        lastErrorText = "No connected session to disconnect"
        appendLog(level: "WARN", message: lastErrorText)
    }

    func connect(_ target: InitiatorDiscoveredTarget) {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        isBusy = true
        statusText = "Connecting to \(target.targetName)..."
        appendLog(level: "INFO", message: statusText)

        // Credentials saved for this target win; otherwise those last entered.
        let stored = ChapKeychain.load(for: target.targetName)
        let chapOn = stored != nil || chapEnabled
        let chapUser = stored?.username ?? chapUsername
        let chapPass = stored?.secret ?? chapSecret
        let mutualOn = stored?.mutualEnabled ?? mutualChapEnabled
        let mutualUser = stored?.mutualUsername ?? mutualChapUsername
        let mutualPass = stored?.mutualSecret ?? mutualChapSecret

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let success = target.targetName.withCString { targetPtr in
                target.portalAddress.withCString { addrPtr in
                    chapUser.withCString { chapUserPtr in
                        chapPass.withCString { chapPassPtr in
                            mutualUser.withCString { mutualUserPtr in
                                mutualPass.withCString { mutualPassPtr in
                                    cetusiscsi_initiator_connect_target(
                                        self.runtime,
                                        targetPtr,
                                        addrPtr,
                                        target.portalPort,
                                        15000,
                                        chapOn,
                                        chapOn ? chapUserPtr : nil,
                                        chapOn ? chapPassPtr : nil,
                                        mutualOn,
                                        mutualOn ? mutualUserPtr : nil,
                                        mutualOn ? mutualPassPtr : nil
                                    )
                                }
                            }
                        }
                    }
                }
            }

            let updatedSessions = self.readSessionsUnsafe()
            let errorText = success ? "" : self.readLastErrorUnsafe()

            DispatchQueue.main.async {
                self.isBusy = false
                if success {
                    self.sessions = updatedSessions
                    if let connected = updatedSessions.first(where: { $0.targetName == target.targetName }) {
                        self.selectedTreeItem = .session(id: connected.id)
                    }
                    self.statusText = "Connected to \(target.targetName)"
                    self.lastErrorText = ""
                    self.appendLog(level: "INFO", message: self.statusText)
                } else {
                    let msg = errorText.isEmpty ? "Connect failed" : errorText
                    // Say why in the status bar too: the protocol log can be
                    // hidden, and "Connect failed" alone does not help.
                    self.statusText = errorText.isEmpty ? "Connect failed" : "Connect failed — \(Self.reason(errorText))"
                    self.lastErrorText = msg
                    self.appendLog(level: "ERROR", message: "\(target.targetName): \(msg)")
                    // Also on stderr, for whoever runs the app from a terminal or a script.
                    FileHandle.standardError.write("[ERROR] Connect to \(target.targetName) failed: \(msg)\n".data(using: .utf8)!)
                }
            }
        }
    }

    /// The part of an engine error that tells the user what went wrong:
    /// "Login failed: status 2.1 (authentication failed: check the CHAP
    /// credentials)" → "authentication failed: check the CHAP credentials".
    static func reason(_ error: String) -> String {
        if let open = error.lastIndex(of: "("), let close = error.lastIndex(of: ")"), open < close {
            return String(error[error.index(after: open)..<close])
        }
        return error
    }

    func disconnectTarget(named targetName: String) {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        if !connectedSessions.contains(where: { $0.targetName == targetName }) {
            lastErrorText = "No connected session for target \(targetName)"
            appendLog(level: "WARN", message: lastErrorText)
            return
        }
        isBusy = true
        statusText = "Disconnecting \(targetName) (aborting in-flight I/O)..."
        appendLog(level: "INFO", message: statusText)

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let ok: Bool = targetName.withCString { ptr in
                cetusiscsi_initiator_disconnect_target(self.runtime, ptr)
            }

            let updatedSessions = self.readSessionsUnsafe()
            let errorText = ok ? "" : self.readLastErrorUnsafe()

            DispatchQueue.main.async {
                self.isBusy = false
                self.sessions = updatedSessions
                if ok {
                    self.statusText = "Disconnected \(targetName)"
                    self.lastErrorText = ""
                    self.selectedTreeItem = .discoveredTargets
                    self.appendLog(level: "INFO", message: self.statusText)
                } else {
                    let msg = errorText.isEmpty ? "Disconnect failed" : errorText
                    self.statusText = "Disconnect failed"
                    self.lastErrorText = msg
                    self.appendLog(level: "ERROR", message: msg)
                }
            }
        }
    }

    func refreshSessions() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        runtimeQueue.async { [weak self] in
            guard let self else { return }
            let sessions = self.readSessionsUnsafe()
            DispatchQueue.main.async {
                self.updateThroughputPlots(with: sessions)
                self.sessions = sessions
                self.updateStatusForSessionChanges()
            }
        }
    }

    /// Keeps the status bar honest when a session drops on its own
    /// (target restart, network loss) rather than through Disconnect.
    private func updateStatusForSessionChanges() {
        guard statusText.hasPrefix("Connected to "), !isBusy else { return }
        let name = String(statusText.dropFirst("Connected to ".count))
        let stillConnected = connectedSessions.contains { $0.targetName == name }
        if !stillConnected {
            statusText = "Session to \(name) ended"
        }
    }

    func refreshDiscoveredTargets() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        runtimeQueue.async { [weak self] in
            guard let self else { return }
            let discovered = self.readDiscoveredTargetsUnsafe()
            DispatchQueue.main.async {
                self.discoveredTargets = discovered
            }
        }
    }

    func refreshAll() {
        refreshSessions()
        syncDriverStatus()
        refreshDriverStats()
    }

    /// Sample the DEXT VHBA stats snapshot.  Atomic loads on the DEXT
    /// side — the I/O hot path is unaffected.  Safe to call from any
    /// thread; result is published on the main queue.
    func refreshDriverStats() {
        if shutdownInProgress || uninstallInProgress {
            return
        }
        runtimeQueue.async { [weak self] in
            guard let self else { return }
            guard let runtime = self.runtime else {
                DispatchQueue.main.async { [weak self] in
                    self?.driverStats = DextDriverStats()
                }
                return
            }

            var version: UInt32 = 0
            var subCap: UInt32 = 0
            var cmpCap: UInt32 = 0
            var tgtCount: UInt32 = 0

            var scsiFromFw: UInt64 = 0
            var scsiCompleted: UInt64 = 0
            var scsiRejected: UInt64 = 0
            var scsiDropped: UInt64 = 0
            var scsiPending: UInt32 = 0

            var mgmtFromFw: UInt64 = 0
            var mgmtCompleted: UInt64 = 0
            var mgmtPending: UInt32 = 0

            var subHead: UInt32 = 0
            var subTail: UInt32 = 0
            var subDr: UInt32 = 0
            var subWaiters: UInt32 = 0
            var subEpoch: UInt32 = 0

            var cmpHead: UInt32 = 0
            var cmpTail: UInt32 = 0
            var cmpDr: UInt32 = 0
            var cmpWaiters: UInt32 = 0
            var cmpEpoch: UInt32 = 0

            let ok = cetusiscsi_initiator_get_vhba_stats(
                runtime,
                &version, &subCap, &cmpCap, &tgtCount,
                &scsiFromFw, &scsiCompleted, &scsiRejected,
                &scsiDropped, &scsiPending,
                &mgmtFromFw, &mgmtCompleted, &mgmtPending,
                &subHead, &subTail, &subDr, &subWaiters, &subEpoch,
                &cmpHead, &cmpTail, &cmpDr, &cmpWaiters, &cmpEpoch
            )

            var stats = DextDriverStats()
            // `connected` is true only when we got non-zero capacity
            // back from the DEXT — both rings are sized at init, so
            // a positive submissionCapacity is the cleanest signal
            // that the snapshot reflects a live VHBA.
            stats.connected = ok && (subCap > 0 || cmpCap > 0 || version > 0)
            stats.version = version
            stats.submissionCapacity = subCap
            stats.completionCapacity = cmpCap
            stats.targetCount = tgtCount
            stats.scsiFromFramework = scsiFromFw
            stats.scsiCompleted = scsiCompleted
            stats.scsiRejected = scsiRejected
            stats.scsiDropped = scsiDropped
            stats.scsiPending = scsiPending
            stats.mgmtFromFramework = mgmtFromFw
            stats.mgmtCompleted = mgmtCompleted
            stats.mgmtPending = mgmtPending
            stats.submissionHead = subHead
            stats.submissionTail = subTail
            stats.submissionDrainerRunning = subDr
            stats.submissionWaiters = subWaiters
            stats.submissionProducerEpoch = subEpoch
            stats.completionHead = cmpHead
            stats.completionTail = cmpTail
            stats.completionDrainerRunning = cmpDr
            stats.completionWaiters = cmpWaiters
            stats.completionProducerEpoch = cmpEpoch

            DispatchQueue.main.async { [weak self] in
                self?.driverStats = stats
            }
        }
    }

    func removeAllTargets() {
        if isBusy || shutdownInProgress || uninstallInProgress {
            return
        }

        isBusy = true
        statusText = "Removing persisted discovered targets..."
        appendLog(level: "INFO", message: statusText)

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let before = self.readDiscoveredTargetsUnsafe()
            let ok = cetusiscsi_initiator_clear_discovered_targets(self.runtime)
            let errorText = ok ? "" : self.readLastErrorUnsafe()
            let discovered = self.readDiscoveredTargetsUnsafe()
            if ok {
                for t in before where !discovered.contains(where: { $0.targetName == t.targetName }) {
                    ChapKeychain.delete(for: t.targetName)
                }
            }

            DispatchQueue.main.async {
                self.isBusy = false
                self.discoveredTargets = discovered
                if ok {
                    self.statusText = "All persisted targets removed"
                    self.lastErrorText = ""
                    if case .discoveredTarget = self.selectedTreeItem {
                        self.selectedTreeItem = .discoveredTargets
                    } else if case .portal = self.selectedTreeItem {
                        self.selectedTreeItem = .discoveredTargets
                    }
                    self.appendLog(level: "INFO", message: self.statusText)
                } else {
                    let msg = errorText.isEmpty ? "Failed to remove persisted targets" : errorText
                    self.statusText = "Remove targets failed"
                    self.lastErrorText = msg
                    self.appendLog(level: "ERROR", message: msg)
                }
            }
        }
    }

    func clearProtocolLog() {
        logs.removeAll()
    }

    func closeProtocolLog() {
        showProtocolLog = false
        if case .protocolLog? = selectedTreeItem {
            selectedTreeItem = .root
        }
    }

    func exportProtocolLog() -> String {
        logs.map { entry in
            let timeString = cetusiscsiFormatExportLogTimestamp(entry.timestamp)
            return "[\(timeString)] [\(entry.level)] \(entry.message)"
        }.joined(separator: "\n")
    }

    func syncDriverStatus() {
        if shutdownInProgress {
            return
        }

        let wasLoaded = driverLoaded
        let nowLoaded = dextLoader.isDextLoaded()
        driverLoaded = nowLoaded

        if wasLoaded && !nowLoaded {
            uninstallInProgress = true
            runtimeQueue.async { [weak self] in
                guard let self else { return }
                let cleanupOK = cetusiscsi_initiator_cleanup_for_driver_uninstall(self.runtime)
                let cleanupError = cleanupOK ? "" : self.readLastErrorUnsafe()
                DispatchQueue.main.async {
                    self.clearRuntimeStateForDriverRemoval()
                    self.uninstallInProgress = false
                    if cleanupOK {
                        self.statusText = "Driver unloaded"
                    } else {
                        let msg = cleanupError.isEmpty ? "Cleanup after driver unload failed" : cleanupError
                        self.lastErrorText = msg
                        self.statusText = "Cleanup failed"
                        self.appendLog(level: "ERROR", message: msg)
                    }
                }
            }
        }
    }

    /// Automatic driver load at startup — mirrors Qt's `MainWindow::loadDriver()`.
    /// Called from `onAppear()` after a short delay to let the UI render first.
    private func loadDriver() {
        if shutdownInProgress || uninstallInProgress {
            return
        }

        // Check if the app needs to be moved to /Applications for DEXT support.
        // sysextd (macOS daemon) requires apps with system extensions to be
        // in /Applications — this is an Apple security policy.
        if AppRelocator.needsRelocation() {
            appendLog(level: "WARN",
                message: "App is not in /Applications — DEXT installation requires it. Offering to relocate...")
            if AppRelocator.offerRelocation() {
                // App was copied to /Applications and relaunched — we're exiting
                return
            }
            appendLog(level: "WARN",
                message: "User declined relocation. DEXT install will likely fail. "
                       + "iSCSI sessions will still work but without native block devices.")
        }

        appendLog(level: "INFO", message: "Initializing macOS DEXT HBA driver...")

        if dextLoader.isDextLoaded() {
            driverLoaded = true
            isBusy = false
            appendLog(level: "INFO",
                message: "DEXT HBA driver already loaded — iSCSI disks will appear as native macOS SCSI devices.")
            statusText = "DEXT HBA driver loaded"
            // Ask for activation anyway: when this app bundles a newer driver
            // (after an app update) macOS replaces the running one; when the
            // versions match the request completes without changes.
            dextLoader.installDext()
        } else {
            appendLog(level: "INFO", message: "DEXT not loaded yet, requesting installation...")
            isBusy = true
            statusText = "Installing DEXT HBA driver..."
            dextLoader.installDext()
        }
    }

    func installDriver() {
        if !canInstallDriver {
            return
        }

        if AppRelocator.needsRelocation() {
            _ = AppRelocator.offerRelocation()
        }

        isBusy = true
        appendLog(level: "INFO", message: "Submitting DEXT activation request")
        statusText = "Installing DriverKit extension..."
        dextLoader.installDext()
    }

    func uninstallDriver() {
        if !canUninstallDriver {
            return
        }

        uninstallInProgress = true
        isBusy = true
        statusText = "Cleaning up sessions and DEXT resources (aborting in-flight I/O)..."
        appendLog(level: "INFO", message: statusText)

        refreshTimer?.invalidate()
        refreshTimer = nil

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let cleanupOK = cetusiscsi_initiator_cleanup_for_driver_uninstall(self.runtime)
            let cleanupError = cleanupOK ? "" : self.readLastErrorUnsafe()

            DispatchQueue.main.async {
                self.clearRuntimeStateForDriverRemoval()

                if !cleanupOK {
                    let msg = cleanupError.isEmpty
                        ? "Failed to cleanup sessions before driver uninstall"
                        : cleanupError
                    self.lastErrorText = msg
                    self.statusText = "Cleanup failed"
                    self.appendLog(level: "ERROR", message: msg)
                    self.uninstallInProgress = false
                    self.isBusy = false
                    self.startRefreshTimer()
                    return
                }

                self.appendLog(level: "INFO", message: "Cleanup complete, submitting DEXT deactivation request")
                self.statusText = "Uninstalling DriverKit extension..."
                self.dextLoader.uninstallDext()
            }
        }
    }

    private func configureDextLoaderCallbacks() {
        dextLoader.onInstalled = { [weak self] in
            DispatchQueue.main.async {
                guard let self else { return }
                self.driverLoaded = true
                self.uninstallInProgress = false
                self.statusText = "DriverKit extension installed and up to date"
                self.appendLog(level: "INFO", message: self.statusText)
                self.isBusy = false
                if self.refreshTimer == nil {
                    self.startRefreshTimer()
                }
            }
        }

        dextLoader.onUninstalled = { [weak self] in
            DispatchQueue.main.async {
                guard let self else { return }
                self.driverLoaded = false
                self.clearRuntimeStateForDriverRemoval()
                self.uninstallInProgress = false
                self.statusText = "DriverKit extension uninstalled"
                self.appendLog(level: "INFO", message: self.statusText)
                self.isBusy = false
                if self.refreshTimer == nil {
                    self.startRefreshTimer()
                }
            }
        }

        dextLoader.onNeedsUserApproval = { [weak self] in
            DispatchQueue.main.async {
                guard let self else { return }
                self.statusText = "Driver install needs user approval in System Settings"
                self.appendLog(level: "WARN", message: self.statusText)
                self.isBusy = false
            }
        }

        dextLoader.onInstallFailed = { [weak self] error in
            DispatchQueue.main.async {
                guard let self else { return }
                self.lastErrorText = error
                self.statusText = "Driver operation failed"
                self.appendLog(level: "ERROR", message: error)
                self.uninstallInProgress = false
                self.isBusy = false
                if self.refreshTimer == nil && !self.shutdownInProgress {
                    self.startRefreshTimer()
                }
            }
        }
    }

    private func startRefreshTimer() {
        if shutdownInProgress {
            return
        }
        refreshTimer?.invalidate()
        // refreshIntervalMs is clamped to [100, 2000] ms via its didSet hook,
        // but guard here as well in case a stray value sneaks in.
        let ms = max(100, min(2000, refreshIntervalMs))
        let interval = Double(ms) / 1000.0
        refreshTimer = Timer.scheduledTimer(withTimeInterval: interval, repeats: true) { [weak self] _ in
            self?.refreshSessions()
            self?.refreshDriverStats()
        }
    }

    private func loadSettingsFromRuntime() {
        runtimeQueue.sync {
            var iqnBuf = [CChar](repeating: 0, count: 512)
            var maxRecv: UInt32 = 262_144
            var maxBurst: UInt32 = 1_048_576
            var firstBurst: UInt32 = 65_536
            var errorRecovery: Int32 = 0
            var headerDigest = false
            var dataDigest = false
            var nopInterval: Int32 = 30
            var loginTimeout: Int32 = 10
            var immediateData = true
            var initialR2T = false
            var maxRetries: Int32 = 3
            var retryInterval: Int32 = 5

            let ok = iqnBuf.withUnsafeMutableBufferPointer { iqnPtr in
                cetusiscsi_initiator_get_settings(
                    runtime,
                    iqnPtr.baseAddress,
                    Int32(iqnPtr.count),
                    &maxRecv,
                    &maxBurst,
                    &firstBurst,
                    &errorRecovery,
                    &headerDigest,
                    &dataDigest,
                    &nopInterval,
                    &loginTimeout,
                    &immediateData,
                    &initialR2T,
                    &maxRetries,
                    &retryInterval
                )
            }

            if !ok {
                guard let name = readCStringUnsafe(maxLen: 512, invoke: { ptr, len in
                    cetusiscsi_initiator_get_initiator_name(runtime, ptr, len)
                }) else {
                    return
                }
                DispatchQueue.main.async { [weak self] in
                    self?.initiatorIQN = name
                }
                return
            }

            let name = String(cString: iqnBuf)
            DispatchQueue.main.async { [weak self] in
                guard let self else { return }
                self.initiatorIQN = name
                self.maxRecvDataSegmentLengthKB = max(1, Int(maxRecv / 1024))
                self.maxBurstLengthKB = max(1, Int(maxBurst / 1024))
                self.firstBurstLengthKB = max(1, Int(firstBurst / 1024))
                self.errorRecoveryLevel = max(0, min(Int(errorRecovery), 2))
                self.headerDigestEnabled = headerDigest
                self.dataDigestEnabled = dataDigest
                self.immediateDataEnabled = immediateData
                self.initialR2TEnabled = initialR2T
                self.nopIntervalSeconds = max(0, Int(nopInterval))
                self.loginTimeoutSeconds = max(1, Int(loginTimeout))
                self.maxRetries = max(0, Int(maxRetries))
                self.retryIntervalSeconds = max(1, Int(retryInterval))
                // Install the auto-save pipeline AFTER the 13 settings
                // are seeded from the runtime, so each per-publisher
                // dropFirst() swallows the (correct) loaded value and
                // only subsequent USER edits trigger a save.
                self.installAutoSaveIfNeeded()
                // Then arm a debounce-window release — settings drained
                // by these assignments don't round-trip back to disk.
                self.releaseAutoSaveSuppressionAfterDebounce()
            }
        }
    }

    /// Clears `suppressAutoSave` after one debounce window has elapsed,
    /// so every @Published change caused by the preceding load drains
    /// through the merge → debounce → sink pipeline while suppression is
    /// still in effect.  Used by `loadSettingsFromRuntime()` and
    /// `resetToDefaults()`.
    private func releaseAutoSaveSuppressionAfterDebounce() {
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { [weak self] in
            self?.suppressAutoSave = false
        }
    }

    /// Idempotent installer.  Calling a second time (e.g. from
    /// `resetToDefaults()` which also goes through the load path) is a
    /// no-op.
    private func installAutoSaveIfNeeded() {
        guard !autoSaveInstalled else { return }
        autoSaveInstalled = true
        installAutoSave()
    }

    /// Wires the 13 settings-related @Published properties through a
    /// single merged publisher; any change debounces for 500 ms and
    /// then calls `autoSaveSettings()`.
    private func installAutoSave() {
        let streams: [AnyPublisher<Void, Never>] = [
            $initiatorIQN.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $maxRecvDataSegmentLengthKB.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $maxBurstLengthKB.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $firstBurstLengthKB.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $errorRecoveryLevel.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $headerDigestEnabled.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $dataDigestEnabled.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $immediateDataEnabled.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $initialR2TEnabled.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $nopIntervalSeconds.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $loginTimeoutSeconds.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $maxRetries.dropFirst().map { _ in () }.eraseToAnyPublisher(),
            $retryIntervalSeconds.dropFirst().map { _ in () }.eraseToAnyPublisher(),
        ]

        Publishers.MergeMany(streams)
            .debounce(for: .milliseconds(500), scheduler: DispatchQueue.main)
            .sink { [weak self] _ in
                guard let self else { return }
                if self.suppressAutoSave { return }
                if self.shutdownInProgress || self.uninstallInProgress { return }
                self.autoSaveSettings()
            }
            .store(in: &autoSaveCancellables)
    }

    /// Silent debounced save — pushes the current @Published settings
    /// to the C++ runtime (which calls `ConfigManager::save()`) without
    /// touching `isBusy`, `statusText`, `lastErrorText`, or the log.
    /// Clamps every value to the same protocol-valid ranges
    /// `applyConfigurationChanges()` used to apply.
    private func autoSaveSettings() {
        let iqn = initiatorIQN.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !iqn.isEmpty else { return }   // empty IQN is invalid per iSCSI

        let maxRecvKB = max(1, min(maxRecvDataSegmentLengthKB, 16_384))
        let maxBurstKB = max(1, min(maxBurstLengthKB, 16_384))
        let firstBurstKB = max(1, min(firstBurstLengthKB, 16_384))
        let errRecovery = max(0, min(errorRecoveryLevel, 2))
        let nopSec = max(0, min(nopIntervalSeconds, 3600))
        let loginSec = max(1, min(loginTimeoutSeconds, 300))
        let retries = max(0, min(maxRetries, 100))
        let retrySec = max(1, min(retryIntervalSeconds, 300))

        let headerDigest = headerDigestEnabled
        let dataDigest = dataDigestEnabled
        let immediateData = immediateDataEnabled
        let initialR2T = initialR2TEnabled

        runtimeQueue.async { [weak self] in
            guard let self else { return }
            _ = iqn.withCString { ptr in
                cetusiscsi_initiator_set_settings(
                    self.runtime,
                    ptr,
                    UInt32(maxRecvKB * 1024),
                    UInt32(maxBurstKB * 1024),
                    UInt32(firstBurstKB * 1024),
                    Int32(errRecovery),
                    headerDigest, dataDigest,
                    Int32(nopSec), Int32(loginSec),
                    immediateData, initialR2T,
                    Int32(retries), Int32(retrySec)
                )
            }
            // No UI side-effects — fires whenever the user stops editing.
        }
    }

    /// Reset to Defaults — destructive.  Mirrors target-side
    /// `AppConfig.resetToDefaults` in spirit, but the initiator's reset
    /// also tears down every connected session via
    /// `cetusiscsi_initiator_reset_to_defaults` (disconnect-all +
    /// remove-all targets).  After the C++ side rebuilds the in-memory
    /// config we re-seed the @Published surface via
    /// `loadSettingsFromRuntime()`, which in turn re-arms the auto-save
    /// pipeline through its existing main-async completion.
    func resetToDefaults() {
        if shutdownInProgress || uninstallInProgress {
            return
        }

        suppressAutoSave = true
        isBusy = true
        statusText = "Resetting initiator to defaults (disconnecting all targets)..."
        appendLog(level: "INFO", message: statusText)
        lastErrorText = ""

        runtimeQueue.async { [weak self] in
            guard let self else { return }

            let ok = cetusiscsi_initiator_reset_to_defaults(self.runtime)
            let errorText = ok ? "" : self.readLastErrorUnsafe()

            DispatchQueue.main.async {
                self.isBusy = false
                if ok {
                    self.statusText = "Initiator reset to defaults"
                    self.appendLog(level: "INFO",
                                   message: "Initiator reset to defaults: all targets disconnected and removed")
                    // Re-pull the freshly defaulted values from the C++
                    // runtime; this also clears suppressAutoSave after
                    // one debounce window.
                    self.loadSettingsFromRuntime()
                    self.refreshSessions()
                    self.refreshDiscoveredTargets()
                } else {
                    let msg = errorText.isEmpty ? "Reset to defaults failed" : errorText
                    self.lastErrorText = msg
                    self.statusText = msg
                    self.appendLog(level: "ERROR", message: msg)
                    // No load path will release suppression; do it manually.
                    self.suppressAutoSave = false
                }
            }
        }
    }

    private func readDiscoveredTargetsUnsafe() -> [InitiatorDiscoveredTarget] {
        guard runtime != nil else {
            return []
        }

        let count = max(0, Int(cetusiscsi_initiator_get_discovered_target_count(runtime)))
        var result: [InitiatorDiscoveredTarget] = []
        result.reserveCapacity(count)

        for idx in 0..<count {
            var targetNameBuf = [CChar](repeating: 0, count: 512)
            var portalAddressBuf = [CChar](repeating: 0, count: 256)
            var portalGroupBuf = [CChar](repeating: 0, count: 128)
            var portalPort: UInt16 = 0

            let ok = targetNameBuf.withUnsafeMutableBufferPointer { targetPtr in
                portalAddressBuf.withUnsafeMutableBufferPointer { addressPtr in
                    portalGroupBuf.withUnsafeMutableBufferPointer { groupPtr in
                        cetusiscsi_initiator_get_discovered_target_info(
                            runtime,
                            Int32(idx),
                            targetPtr.baseAddress,
                            Int32(targetPtr.count),
                            addressPtr.baseAddress,
                            Int32(addressPtr.count),
                            &portalPort,
                            groupPtr.baseAddress,
                            Int32(groupPtr.count)
                        )
                    }
                }
            }

            if !ok {
                continue
            }

            let targetName = String(cString: targetNameBuf)
            let portalAddress = String(cString: portalAddressBuf)
            let portalGroup = String(cString: portalGroupBuf)
            let id = "\(targetName)|\(portalAddress)|\(portalPort)"

            result.append(
                InitiatorDiscoveredTarget(
                    id: id,
                    targetName: targetName,
                    portalAddress: portalAddress,
                    portalPort: portalPort,
                    portalGroup: portalGroup
                )
            )
        }

        return result
    }

    private func readSessionsUnsafe() -> [InitiatorSession] {
        guard runtime != nil else {
            return []
        }

        let count = max(0, Int(cetusiscsi_initiator_get_session_count(runtime)))
        var result: [InitiatorSession] = []
        result.reserveCapacity(count)

        for idx in 0..<count {
            var targetNameBuf = [CChar](repeating: 0, count: 512)
            var portalAddressBuf = [CChar](repeating: 0, count: 256)
            var stateBuf = [CChar](repeating: 0, count: 64)

            var portalPort: UInt16 = 0
            var tsih: UInt16 = 0
            var activeTaskCount: Int32 = 0
            var bytesRead: UInt64 = 0
            var bytesWritten: UInt64 = 0
            var pdusTx: UInt64 = 0
            var pdusRx: UInt64 = 0
            var readOps: UInt64 = 0
            var writeOps: UInt64 = 0

            let ok = targetNameBuf.withUnsafeMutableBufferPointer { targetPtr in
                portalAddressBuf.withUnsafeMutableBufferPointer { addressPtr in
                    stateBuf.withUnsafeMutableBufferPointer { statePtr in
                        cetusiscsi_initiator_get_session_info(
                            runtime,
                            Int32(idx),
                            targetPtr.baseAddress,
                            Int32(targetPtr.count),
                            addressPtr.baseAddress,
                            Int32(addressPtr.count),
                            &portalPort,
                            statePtr.baseAddress,
                            Int32(statePtr.count),
                            &tsih,
                            &activeTaskCount,
                            &bytesRead,
                            &bytesWritten,
                            &pdusTx,
                            &pdusRx,
                            &readOps,
                            &writeOps
                        )
                    }
                }
            }

            if !ok {
                continue
            }

            let targetName = String(cString: targetNameBuf)
            let portalAddress = String(cString: portalAddressBuf)
            let state = String(cString: stateBuf)
            let id = "\(targetName)|\(portalAddress)|\(portalPort)"

            result.append(
                InitiatorSession(
                    id: id,
                    targetName: targetName,
                    portalAddress: portalAddress,
                    portalPort: portalPort,
                    state: state,
                    tsih: tsih,
                    activeTaskCount: Int(activeTaskCount),
                    bytesRead: bytesRead,
                    bytesWritten: bytesWritten,
                    pdusTransmitted: pdusTx,
                    pdusReceived: pdusRx,
                    readOps: readOps,
                    writeOps: writeOps
                )
            )
        }

        return result.sorted { lhs, rhs in
            lhs.targetName.localizedCaseInsensitiveCompare(rhs.targetName) == .orderedAscending
        }
    }

    private func readLastErrorOrDefault(_ fallback: String) -> String {
        var error = ""
        runtimeQueue.sync {
            error = readLastErrorUnsafe()
        }
        return error.isEmpty ? fallback : error
    }

    private func readLastErrorUnsafe() -> String {
        guard let s = readCStringUnsafe(maxLen: 512, invoke: { ptr, len in
            cetusiscsi_initiator_get_last_error(runtime, ptr, len)
        }) else {
            return ""
        }
        return s
    }

    private func readCStringUnsafe(
        maxLen: Int,
        invoke: (_ ptr: UnsafeMutablePointer<CChar>?, _ len: Int32) -> Bool
    ) -> String? {
        var buffer = [CChar](repeating: 0, count: maxLen)
        let ok = buffer.withUnsafeMutableBufferPointer { ptr in
            invoke(ptr.baseAddress, Int32(ptr.count))
        }
        if !ok {
            return nil
        }
        return String(cString: buffer)
    }

    private func clearRuntimeStateForDriverRemoval() {
        sessions.removeAll()
        if case .session = selectedTreeItem {
            selectedTreeItem = .discoveredTargets
        }
        previousSample = nil
        readIopsPlot.clear()
        readThroughputPlot.clear()
        writeIopsPlot.clear()
        writeThroughputPlot.clear()
        rxPduPlot.clear()
        txPduPlot.clear()
    }

    private func updateThroughputPlots(with sessions: [InitiatorSession]) {
        let now = Date()
        let aggregate = AggregateSample(
            timestamp: now,
            bytesRead: sessions.reduce(0) { $0 + $1.bytesRead },
            bytesWritten: sessions.reduce(0) { $0 + $1.bytesWritten },
            pdusTx: sessions.reduce(0) { $0 + $1.pdusTransmitted },
            pdusRx: sessions.reduce(0) { $0 + $1.pdusReceived },
            readOps: sessions.reduce(0) { $0 + $1.readOps },
            writeOps: sessions.reduce(0) { $0 + $1.writeOps }
        )

        guard let prev = previousSample else {
            previousSample = aggregate
            return
        }

        let dt = now.timeIntervalSince(prev.timestamp)
        if dt <= 0 {
            previousSample = aggregate
            return
        }

        let readBytesDelta  = aggregate.bytesRead    >= prev.bytesRead    ? (aggregate.bytesRead    - prev.bytesRead)    : 0
        let writeBytesDelta = aggregate.bytesWritten >= prev.bytesWritten ? (aggregate.bytesWritten - prev.bytesWritten) : 0
        let txDelta         = aggregate.pdusTx       >= prev.pdusTx       ? (aggregate.pdusTx       - prev.pdusTx)       : 0
        let rxDelta         = aggregate.pdusRx       >= prev.pdusRx       ? (aggregate.pdusRx       - prev.pdusRx)       : 0
        let readOpsDelta    = aggregate.readOps      >= prev.readOps      ? (aggregate.readOps      - prev.readOps)      : 0
        let writeOpsDelta   = aggregate.writeOps     >= prev.writeOps     ? (aggregate.writeOps     - prev.writeOps)     : 0

        // Throughput: bytes/sec → MB/sec (matches target dashboard unit)
        let mbPerSecond: Double = 1.0 / (1024.0 * 1024.0)
        readThroughputPlot.addDataPoint(Double(readBytesDelta)  / dt * mbPerSecond)
        writeThroughputPlot.addDataPoint(Double(writeBytesDelta) / dt * mbPerSecond)

        // IOPS: SCSI commands/sec (one increment per executeScsiCommand dispatch)
        readIopsPlot.addDataPoint(Double(readOpsDelta)   / dt)
        writeIopsPlot.addDataPoint(Double(writeOpsDelta) / dt)

        // PDU plots — fed so the protocol-log side can still show them, but no
        // longer rendered on the aggregate dashboard.
        txPduPlot.addDataPoint(Double(txDelta) / dt)
        rxPduPlot.addDataPoint(Double(rxDelta) / dt)

        previousSample = aggregate
    }

    private func appendLog(level: String, message: String) {
        let normalizedLevel: String = {
            let upper = level.uppercased()
            if upper == "WARNING" {
                return "WARN"
            }
            return upper
        }()

        logs.append(InitiatorLogEntry(timestamp: Date(), level: normalizedLevel, message: message))
        if logs.count > 2000 {
            logs.removeFirst(logs.count - 2000)
        }
    }

    private func isSessionConnected(_ session: InitiatorSession) -> Bool {
        let normalized = session.state.trimmingCharacters(in: .whitespacesAndNewlines).lowercased()
        return normalized == "loggedin" || normalized == "active"
    }
}

struct MainWindowView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        VStack(spacing: 0) {
            MainToolbarView()

            Divider()

            VSplitView {
                HSplitView {
                    TargetListWidgetView()
                        .frame(minWidth: 230, idealWidth: 280, maxWidth: 360)

                    MainDetailPanelView()
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                .layoutPriority(1)

                if controller.showProtocolLog {
                    LogWidgetView()
                        .frame(minHeight: 140, idealHeight: 190, maxHeight: 330)
                }
            }

            MainStatusBarView()
        }
        .sheet(isPresented: $controller.showSettingsSheet) {
            LegacySettingsDialogView()
                .environmentObject(controller)
        }
        .sheet(isPresented: $controller.showDiscoverDialog) {
            DiscoverDialogView(isPresented: $controller.showDiscoverDialog)
                .environmentObject(controller)
        }
    }
}

private struct MainToolbarView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        HStack(spacing: 8) {
            Button {
                controller.onDiscover()
            } label: {
                Label("Discover", systemImage: "magnifyingglass")
            }
            .disabled(controller.isBusy)

            Button {
                controller.onLogin()
            } label: {
                Label("Connect", systemImage: "link")
            }
            .disabled(controller.isBusy || controller.selectedDiscoveredTarget == nil)

            Button {
                controller.onLogout()
            } label: {
                Label("Disconnect", systemImage: "link.badge.minus")
            }
            .disabled(!controller.hasConnectedSession)

            Button {
                controller.removeAllTargets()
            } label: {
                Label("Remove All Targets", systemImage: "trash")
            }
            .disabled(controller.isBusy || controller.discoveredTargets.isEmpty)

            Divider()
                .frame(height: 20)
                .padding(.horizontal, 4)

            Toggle("Protocol log", isOn: $controller.showProtocolLog)
                .toggleStyle(.checkbox)
                .padding(.leading, 6)

            Spacer()
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
    }
}

private struct MainDetailPanelView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        Group {
            switch controller.selectedTreeItem ?? .root {
            case .root:
                // Root shows the aggregated performance dashboard,
                // matching the target app's "click the root → dashboard" UX.
                InitiatorStatsWidgetView()
            case .configuration:
                SettingsDialogView()
            case .virtualHBA:
                VirtualHBAView()
            case .discoveredTargets, .portal:
                InitiatorStatsWidgetView()
            case .discoveredTarget:
                TargetDetailView()
            case .session:
                SessionWidgetView()
            case .protocolLog:
                LogWidgetView()
            case .dashboard:
                InitiatorStatsWidgetView()
            case .bonjour:
                BonjourOverviewView(browser: controller.bonjourBrowser)
            case .bonjourTarget(let id):
                BonjourTargetDetailView(browser: controller.bonjourBrowser, targetId: id)
            }
        }
        .padding(12)
    }
}

private struct MainWelcomeView: View {
    var body: some View {
        VStack {
            Spacer()
            Text("Select a target to view session details\nor click Configuration to edit settings")
                .multilineTextAlignment(.center)
                .font(.system(size: 13))
                .foregroundStyle(.secondary)
            Spacer()
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
    }
}

private struct TargetDetailView: View {
    @EnvironmentObject var controller: MainWindowController

    /// Active session for this target, if any.  Look up by targetName
    /// rather than tree id so the panel works whether the user
    /// arrived via a discovered-target click OR via the auto-selected
    /// .session(id:) item.
    private func sessionFor(_ target: InitiatorDiscoveredTarget) -> InitiatorSession? {
        controller.sessions.first(where: { $0.targetName == target.targetName })
    }

    var body: some View {
        if let target = controller.selectedDiscoveredTarget {
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    GroupBox("Target") {
                        Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 6) {
                            SessionFieldRow(key: "Name", value: target.targetName)
                            SessionFieldRow(key: "Portal", value: target.endpoint)
                            SessionFieldRow(key: "Portal Group",
                                            value: target.portalGroup.isEmpty ? "-" : target.portalGroup)
                        }
                        .font(cetusiscsiUnifiedListFont)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }

                    /* If we have an active session for this target, fold
                     * the same stats panel as SessionWidgetView in here.
                     * Avoids the surprise where navigating away from
                     * the auto-selected .session(id) item loses the
                     * stats — the user expects them to follow the
                     * target as well. */
                    if let session = sessionFor(target) {
                        GroupBox("Session Information") {
                            Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 6) {
                                SessionFieldRow(key: "State", value: session.state)
                                SessionFieldRow(key: "TSIH",
                                                value: String(format: "0x%04X", session.tsih))
                                SessionFieldRow(key: "Active Tasks",
                                                value: "\(session.activeTaskCount)")
                            }
                            .font(cetusiscsiUnifiedListFont)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        }

                        GroupBox("iSCSI Statistics") {
                            Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 6) {
                                SessionFieldRow(key: "PDUs Transmitted",
                                                value: "\(session.pdusTransmitted)")
                                SessionFieldRow(key: "PDUs Received",
                                                value: "\(session.pdusReceived)")
                                SessionFieldRow(key: "Read Ops",
                                                value: "\(session.readOps)")
                                SessionFieldRow(key: "Write Ops",
                                                value: "\(session.writeOps)")
                                SessionFieldRow(key: "Bytes Read",
                                                value: formatBytes(session.bytesRead))
                                SessionFieldRow(key: "Bytes Written",
                                                value: formatBytes(session.bytesWritten))
                            }
                            .font(cetusiscsiUnifiedListFont)
                            .frame(maxWidth: .infinity, alignment: .leading)
                        }
                    }

                    HStack(spacing: 12) {
                        let isConnected = controller.connectedSessions
                            .contains(where: { $0.targetName == target.targetName })

                        Button("Connect") {
                            controller.connect(target)
                        }
                        .disabled(controller.isBusy || isConnected)

                        Button("Disconnect") {
                            controller.disconnectTarget(named: target.targetName)
                        }
                        .disabled(!isConnected)
                    }
                }
                .padding(12)
            }
        } else {
            ContentUnavailableView("No target selected", systemImage: "network.slash")
        }
    }
}

private struct MainStatusBarView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        HStack {
            Text(controller.statusText)
                .font(cetusiscsiUnifiedListFont)
            Spacer()
            Text("Targets: \(controller.discoveredTargets.count)")
                .font(cetusiscsiUnifiedListFont)
            Text("Sessions: \(controller.sessions.count)")
                .font(cetusiscsiUnifiedListFont)
                .padding(.leading, 10)
        }
        .padding(.horizontal, 10)
        .padding(.vertical, 6)
        .background(.bar)
    }
}
