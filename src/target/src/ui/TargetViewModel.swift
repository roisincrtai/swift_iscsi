import SwiftUI
import Foundation
import Combine

@_silgen_name("cetusiscsi_runtime_create")
private func cetusiscsi_runtime_create() -> UnsafeMutableRawPointer?
@_silgen_name("cetusiscsi_runtime_destroy")
private func cetusiscsi_runtime_destroy(_ handle: UnsafeMutableRawPointer?)
@_silgen_name("cetusiscsi_runtime_start_portal")
private func cetusiscsi_runtime_start_portal(
    _ handle: UnsafeMutableRawPointer?,
    _ address: UnsafePointer<CChar>?,
    _ port: UInt16
) -> Bool
@_silgen_name("cetusiscsi_runtime_stop_portal")
private func cetusiscsi_runtime_stop_portal(_ handle: UnsafeMutableRawPointer?)
@_silgen_name("cetusiscsi_runtime_is_portal_running")
private func cetusiscsi_runtime_is_portal_running(_ handle: UnsafeMutableRawPointer?) -> Bool
@_silgen_name("cetusiscsi_runtime_add_target")
private func cetusiscsi_runtime_add_target(
    _ handle: UnsafeMutableRawPointer?,
    _ iqn: UnsafePointer<CChar>?,
    _ alias: UnsafePointer<CChar>?,
    _ listenAddress: UnsafePointer<CChar>?,
    _ listenPort: UInt16,
    _ chapRequired: Bool,
    _ chapUsername: UnsafePointer<CChar>?,
    _ chapSecret: UnsafePointer<CChar>?,
    _ mutualChapEnabled: Bool,
    _ mutualChapUsername: UnsafePointer<CChar>?,
    _ mutualChapSecret: UnsafePointer<CChar>?
) -> Bool
@_silgen_name("cetusiscsi_runtime_reload_iscsi_config")
private func cetusiscsi_runtime_reload_iscsi_config(_ handle: UnsafeMutableRawPointer?) -> Bool
@_silgen_name("cetusiscsi_runtime_remove_target")
private func cetusiscsi_runtime_remove_target(
    _ handle: UnsafeMutableRawPointer?,
    _ iqn: UnsafePointer<CChar>?
) -> Bool

// Disk management
@_silgen_name("cetusiscsi_runtime_add_disk")
private func cetusiscsi_runtime_add_disk(
    _ handle: UnsafeMutableRawPointer?,
    _ diskId: UnsafePointer<CChar>?,
    _ diskType: Int32,
    _ filePath: UnsafePointer<CChar>?,
    _ sizeBytes: UInt64,
    _ blockSize: UInt32,
    _ alias: UnsafePointer<CChar>?
) -> Bool
@_silgen_name("cetusiscsi_runtime_remove_disk")
private func cetusiscsi_runtime_remove_disk(
    _ handle: UnsafeMutableRawPointer?,
    _ diskId: UnsafePointer<CChar>?
) -> Bool

// LUN management
@_silgen_name("cetusiscsi_runtime_map_lun")
private func cetusiscsi_runtime_map_lun(
    _ handle: UnsafeMutableRawPointer?,
    _ targetIqn: UnsafePointer<CChar>?,
    _ lunId: UInt64,
    _ diskId: UnsafePointer<CChar>?,
    _ readOnly: Bool,
    _ alias: UnsafePointer<CChar>?
) -> Bool
@_silgen_name("cetusiscsi_runtime_unmap_lun")
private func cetusiscsi_runtime_unmap_lun(
    _ handle: UnsafeMutableRawPointer?,
    _ targetIqn: UnsafePointer<CChar>?,
    _ lunId: UInt64
) -> Bool

// Config restore and query
@_silgen_name("cetusiscsi_runtime_restore_config")
private func cetusiscsi_runtime_restore_config(_ handle: UnsafeMutableRawPointer?)
@_silgen_name("cetusiscsi_runtime_get_target_count")
private func cetusiscsi_runtime_get_target_count(_ handle: UnsafeMutableRawPointer?) -> Int32
@_silgen_name("cetusiscsi_runtime_get_target_info")
private func cetusiscsi_runtime_get_target_info(
    _ handle: UnsafeMutableRawPointer?, _ index: Int32,
    _ iqnBuf: UnsafeMutablePointer<CChar>?, _ iqnBufLen: Int32,
    _ aliasBuf: UnsafeMutablePointer<CChar>?, _ aliasBufLen: Int32,
    _ listenAddrBuf: UnsafeMutablePointer<CChar>?, _ listenAddrBufLen: Int32,
    _ listenPort: UnsafeMutablePointer<UInt16>?,
    _ chapRequired: UnsafeMutablePointer<Bool>?
) -> Bool
@_silgen_name("cetusiscsi_runtime_get_target_auth")
private func cetusiscsi_runtime_get_target_auth(
    _ handle: UnsafeMutableRawPointer?, _ index: Int32,
    _ chapUser: UnsafeMutablePointer<CChar>?, _ chapUserLen: Int32,
    _ chapSecret: UnsafeMutablePointer<CChar>?, _ chapSecretLen: Int32,
    _ mutualEnabled: UnsafeMutablePointer<Bool>?,
    _ mutualUser: UnsafeMutablePointer<CChar>?, _ mutualUserLen: Int32,
    _ mutualSecret: UnsafeMutablePointer<CChar>?, _ mutualSecretLen: Int32
) -> Bool
@_silgen_name("cetusiscsi_runtime_get_disk_count")
private func cetusiscsi_runtime_get_disk_count(_ handle: UnsafeMutableRawPointer?) -> Int32
@_silgen_name("cetusiscsi_runtime_get_disk_info")
private func cetusiscsi_runtime_get_disk_info(
    _ handle: UnsafeMutableRawPointer?, _ index: Int32,
    _ diskIdBuf: UnsafeMutablePointer<CChar>?, _ diskIdBufLen: Int32,
    _ diskType: UnsafeMutablePointer<Int32>?,
    _ filePathBuf: UnsafeMutablePointer<CChar>?, _ filePathBufLen: Int32,
    _ sizeBytes: UnsafeMutablePointer<UInt64>?,
    _ blockSize: UnsafeMutablePointer<UInt32>?,
    _ aliasBuf: UnsafeMutablePointer<CChar>?, _ aliasBufLen: Int32
) -> Bool
@_silgen_name("cetusiscsi_runtime_get_lun_count")
private func cetusiscsi_runtime_get_lun_count(_ handle: UnsafeMutableRawPointer?, _ targetIqn: UnsafePointer<CChar>?) -> Int32
@_silgen_name("cetusiscsi_runtime_get_lun_info")
private func cetusiscsi_runtime_get_lun_info(
    _ handle: UnsafeMutableRawPointer?, _ targetIqn: UnsafePointer<CChar>?, _ index: Int32,
    _ lunId: UnsafeMutablePointer<UInt64>?,
    _ diskIdBuf: UnsafeMutablePointer<CChar>?, _ diskIdBufLen: Int32,
    _ readOnly: UnsafeMutablePointer<Bool>?,
    _ aliasBuf: UnsafeMutablePointer<CChar>?, _ aliasBufLen: Int32
) -> Bool

// I/O statistics — per-disk
@_silgen_name("cetusiscsi_runtime_get_disk_stats")
private func cetusiscsi_runtime_get_disk_stats(
    _ handle: UnsafeMutableRawPointer?,
    _ diskId: UnsafePointer<CChar>?,
    _ bytesRead: UnsafeMutablePointer<UInt64>?,
    _ bytesWritten: UnsafeMutablePointer<UInt64>?,
    _ readOps: UnsafeMutablePointer<UInt64>?,
    _ writeOps: UnsafeMutablePointer<UInt64>?
) -> Bool

// Session count for a specific target
@_silgen_name("cetusiscsi_runtime_get_session_count")
private func cetusiscsi_runtime_get_session_count(
    _ handle: UnsafeMutableRawPointer?,
    _ targetIqn: UnsafePointer<CChar>?
) -> Int32

// Session info for a specific target (index-based)
@_silgen_name("cetusiscsi_runtime_get_session_info")
private func cetusiscsi_runtime_get_session_info(
    _ handle: UnsafeMutableRawPointer?,
    _ targetIqn: UnsafePointer<CChar>?,
    _ index: Int32,
    _ initiatorNameBuf: UnsafeMutablePointer<CChar>?,
    _ initiatorNameBufLen: Int32,
    _ initiatorAddrBuf: UnsafeMutablePointer<CChar>?,
    _ initiatorAddrBufLen: Int32,
    _ initiatorPort: UnsafeMutablePointer<UInt16>?,
    _ bytesRead: UnsafeMutablePointer<UInt64>?,
    _ bytesWritten: UnsafeMutablePointer<UInt64>?,
    _ commandCount: UnsafeMutablePointer<UInt32>?,
    _ outstandingCommandCount: UnsafeMutablePointer<UInt32>?,
    _ isidHexBuf: UnsafeMutablePointer<CChar>?,
    _ isidHexBufLen: Int32,
    _ tsih: UnsafeMutablePointer<UInt16>?,
    _ sessionState: UnsafeMutablePointer<UInt8>?,
    _ statSN: UnsafeMutablePointer<UInt32>?,
    _ expCmdSN: UnsafeMutablePointer<UInt32>?,
    _ maxCmdSN: UnsafeMutablePointer<UInt32>?,
    _ maxRecvDataSegmentLength: UnsafeMutablePointer<UInt32>?,
    _ maxBurstLength: UnsafeMutablePointer<UInt32>?,
    _ firstBurstLength: UnsafeMutablePointer<UInt32>?,
    _ initialR2T: UnsafeMutablePointer<Bool>?,
    _ immediateData: UnsafeMutablePointer<Bool>?,
    _ maxOutstandingR2T: UnsafeMutablePointer<Int32>?,
    _ errorRecoveryLevel: UnsafeMutablePointer<Int32>?,
    _ headerDigest: UnsafeMutablePointer<Bool>?,
    _ dataDigest: UnsafeMutablePointer<Bool>?,
    _ commandWindowSize: UnsafeMutablePointer<Int32>?,
    _ defaultTime2Wait: UnsafeMutablePointer<Int32>?,
    _ defaultTime2Retain: UnsafeMutablePointer<Int32>?,
    _ maxConnPerSession: UnsafeMutablePointer<Int32>?,
    _ connectedSeconds: UnsafeMutablePointer<Double>?
) -> Bool

// Log callback type: (level, category, direction, message) all C strings
private typealias LogCallbackFn = @convention(c) (
    UnsafePointer<CChar>?,
    UnsafePointer<CChar>?,
    UnsafePointer<CChar>?,
    UnsafePointer<CChar>?
) -> Void

@_silgen_name("cetusiscsi_runtime_set_log_callback")
private func cetusiscsi_runtime_set_log_callback(
    _ handle: UnsafeMutableRawPointer?,
    _ callback: LogCallbackFn?
)

// ---- Bonjour / mDNS target advertisement ----
// Mirrors the C API declared in target/src/bridge/target_bridge.h.  Updates
// take effect immediately in the C++ BonjourPublisher, which re-registers
// every currently-known IQN as required.
@_silgen_name("cetusiscsi_runtime_get_bonjour_enabled")
private func cetusiscsi_runtime_get_bonjour_enabled(_ handle: UnsafeMutableRawPointer?) -> Bool
@_silgen_name("cetusiscsi_runtime_set_bonjour_enabled")
private func cetusiscsi_runtime_set_bonjour_enabled(
    _ handle: UnsafeMutableRawPointer?,
    _ enabled: Bool
)
@_silgen_name("cetusiscsi_runtime_get_bonjour_service_prefix")
private func cetusiscsi_runtime_get_bonjour_service_prefix(
    _ handle: UnsafeMutableRawPointer?,
    _ buf: UnsafeMutablePointer<CChar>?,
    _ bufLen: Int32
) -> Bool
@_silgen_name("cetusiscsi_runtime_set_bonjour_service_prefix")
private func cetusiscsi_runtime_set_bonjour_service_prefix(
    _ handle: UnsafeMutableRawPointer?,
    _ prefix: UnsafePointer<CChar>?
)
@_silgen_name("cetusiscsi_runtime_get_bonjour_active_count")
private func cetusiscsi_runtime_get_bonjour_active_count(_ handle: UnsafeMutableRawPointer?) -> Int32

// MARK: - Tree Navigation Enum

enum TreeSelection: Hashable {
    case dashboard
    case configuration
    case storageFolder
    case disk(id: String)
    case targetsFolder
    case target(id: String)
    case targetSessions(targetId: String)
    case targetLuns(targetId: String)
    case lun(targetId: String, lunId: String)
}

// MARK: - Mapped LUN Row (for Dashboard table)

struct MappedLUNRow: Identifiable {
    let id: String  // targetId-lunId
    let lunId: String
    let targetIQN: String
    let diskName: String
    let size: UInt64
    let activeSessions: Int
    let bytesRead: UInt64
    let bytesWritten: UInt64
    let readIOPS: UInt64
    let writeIOPS: UInt64
}

// MARK: - Data Models

struct IscsiTarget: Identifiable, Equatable {
    let id: String  // IQN
    var alias: String
    var listenAddress: String
    var listenPort: UInt16
    var enabled: Bool = true
    var chapRequired: Bool
    var chapUsername: String
    var chapSecret: String
    var mutualChapEnabled: Bool
    var mutualChapUsername: String
    var mutualChapSecret: String
    var luns: [IscsiLUN] = []
    var activeSessions: Int = 0
    var bytesRead: UInt64 = 0
    var bytesWritten: UInt64 = 0
    var readIOPS: UInt64 = 0
    var writeIOPS: UInt64 = 0
}

extension IscsiTarget {
    /// The user-editable settings the iSCSI engine needs to know about.
    struct Settings: Equatable {
        var alias: String
        var listenAddress: String
        var listenPort: UInt16
        var chapRequired: Bool
        var chapUsername: String
        var chapSecret: String
        var mutualChapEnabled: Bool
        var mutualChapUsername: String
        var mutualChapSecret: String
    }

    var settings: Settings {
        Settings(alias: alias, listenAddress: listenAddress, listenPort: listenPort,
                 chapRequired: chapRequired, chapUsername: chapUsername, chapSecret: chapSecret,
                 mutualChapEnabled: mutualChapEnabled, mutualChapUsername: mutualChapUsername,
                 mutualChapSecret: mutualChapSecret)
    }
}

struct IscsiLUN: Identifiable, Equatable {
    let id: String  // LUN number as string
    let diskId: String
    var alias: String = ""
    var diskName: String
    var readOnly: Bool
    var size: UInt64
    var blockSize: UInt32
    var bytesRead: UInt64 = 0
    var bytesWritten: UInt64 = 0
    var readIOPS: UInt64 = 0
    var writeIOPS: UInt64 = 0
}

struct IscsiDisk: Identifiable, Equatable {
    let id: String
    var name: String
    var type: DiskType
    var size: UInt64
    var blockSize: UInt32
    var filePath: String
    var bytesRead: UInt64 = 0
    var bytesWritten: UInt64 = 0
    var readIOPS: UInt64 = 0
    var writeIOPS: UInt64 = 0
}

enum DiskType: String, CaseIterable, Hashable {
    case ram = "RAM Disk"
    case virtual = "Virtual Disk"
    case physical = "Physical Disk"
    case cdrom = "CD-ROM"
    case tape = "Virtual Tape"
}

struct ActiveSession: Identifiable, Equatable {
    let id: String  // Unique key (composite)
    var initiatorName: String  // IQN of the initiator
    var targetName: String
    var initiatorIP: String
    var initiatorPort: UInt16
    var tsih: UInt16 = 0
    var isidHex: String = ""
    var status: String
    var bytesRead: UInt64
    var bytesWritten: UInt64
    var commandCount: UInt32 = 0
    var outstandingCommandCount: UInt32 = 0
    var readThroughputMBps: Double = 0
    var writeThroughputMBps: Double = 0
    var readIOPS: Double = 0
    var writeIOPS: Double = 0
    var pdusTransmitted: UInt32
    var pdusReceived: UInt32

    // Sequence numbers
    var statSN: UInt32 = 0
    var expCmdSN: UInt32 = 0
    var maxCmdSN: UInt32 = 0

    // Negotiated parameters
    var maxRecvDataSegmentLength: UInt32 = 0
    var maxBurstLength: UInt32 = 0
    var firstBurstLength: UInt32 = 0
    var initialR2T: Bool = false
    var immediateData: Bool = true
    var maxOutstandingR2T: Int32 = 0
    var errorRecoveryLevel: Int32 = 0
    var headerDigest: Bool = false
    var dataDigest: Bool = false
    var commandWindowSize: Int32 = 0
    var defaultTime2Wait: Int32 = 0
    var defaultTime2Retain: Int32 = 0
    var maxConnPerSession: Int32 = 0

    // Connected time in seconds
    var connectedSeconds: Double = 0
}

struct LogEntry: Identifiable, Equatable {
    let id: UUID
    let timestamp: Date
    let level: LogLevel
    let category: String    // e.g., "PDU", "Login", "SCSI", "Connection", "Session"
    let message: String
    let direction: String   // "TX", "RX", or "" for internal events
}

enum LogLevel: String, CaseIterable {
    case trace = "TRACE"
    case debug = "DEBUG"
    case info = "INFO"
    case warning = "WARNING"
    case error = "ERROR"

    // Use semantic macOS colors instead of fixed custom palette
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

// MARK: - Thread-Safe Global Log Callback Trampoline

// C function pointers cannot capture context, so we use a global weak reference
// to the active TargetViewModel to forward logs from C++ to SwiftUI.
// Access is serialised via a lock because the C++ callback fires from
// arbitrary iSCSI session / I/O threads.
private let _globalLogLock = NSLock()
private weak var _globalLogTarget: TargetViewModel?

private func _globalLogCallback(
    levelPtr: UnsafePointer<CChar>?,
    categoryPtr: UnsafePointer<CChar>?,
    directionPtr: UnsafePointer<CChar>?,
    messagePtr: UnsafePointer<CChar>?
) {
    // Copy C strings immediately — they may be stack-allocated in the C++ caller
    let level = levelPtr.map(String.init(cString:)) ?? "INFO"
    let category = categoryPtr.map(String.init(cString:)) ?? ""
    let direction = directionPtr.map(String.init(cString:)) ?? ""
    let message = messagePtr.map(String.init(cString:)) ?? ""

    let logLevel: LogLevel
    switch level {
    case "TRACE": logLevel = .trace
    case "DEBUG": logLevel = .debug
    case "INFO":  logLevel = .info
    case "WARN":  logLevel = .warning
    case "ERROR": logLevel = .error
    default:      logLevel = .info
    }

    // Thread-safe read of the weak target reference
    _globalLogLock.lock()
    let target = _globalLogTarget
    _globalLogLock.unlock()

    guard let target else { return }

    // Dispatch to main thread for SwiftUI @Published updates
    DispatchQueue.main.async {
        target.addLog(message, level: logLevel, category: category, direction: direction)
    }
}

// MARK: - TargetViewModel

class TargetViewModel: ObservableObject {

    /// Global config singleton — all settings live here, auto-saved on change
    let config = AppConfig.shared

    // MARK: Portal State

    @Published var portalListening: Bool = false

    // MARK: Targets & Storage

    @Published var targets: [IscsiTarget] = []
    @Published var disks: [IscsiDisk] = []
    @Published var activeSessions: [ActiveSession] = []
    @Published var logEntries: [LogEntry] = []

    // MARK: Statistics

    @Published var totalBytesRead: UInt64 = 0
    @Published var totalBytesWritten: UInt64 = 0
    @Published var totalReadIOPS: UInt64 = 0
    @Published var totalWriteIOPS: UInt64 = 0
    @Published var sessionCount: Int = 0

    // MARK: UI-only State (not persisted to config)

    @Published var logLevel: LogLevel = .info

    // MARK: UI State

    @Published var showSettingsSheet: Bool = false
    @Published var showCreateTargetSheet: Bool = false
    @Published var showCreateDiskSheet: Bool = false
    @Published var showCreateLunSheet: Bool = false
    @Published var selectedTargetId: String?
    @Published var selectedDiskId: String?
    @Published var logFilterLevel: LogLevel = .info
    @Published var selectedTreeItem: TreeSelection? = .dashboard
    @Published var showProtocolLog: Bool = true
    @Published var isProtocolLogFloating: Bool = false
    @Published var rootNodeExpanded: Bool = true
    @Published var storageNodeExpanded: Bool = true
    @Published var targetsNodeExpanded: Bool = true

    // MARK: Private State

    private var refreshTimer: Timer?
    private var logUpdateTimer: Timer?
    private var runtimeHandle: UnsafeMutableRawPointer?
    private var configCancellables = Set<AnyCancellable>()
    private var previousSessionCounters: [String: (bytesRead: UInt64, bytesWritten: UInt64, commandCount: UInt32, timestamp: Date)] = [:]

    // MARK: Initialization

    init() {
        runtimeHandle = cetusiscsi_runtime_create()
        // Settings edited in the app apply to the next sessions.
        AppConfig.shared.onSaved = { [weak self] in
            guard let handle = self?.runtimeHandle else { return }
            _ = cetusiscsi_runtime_reload_iscsi_config(handle)
        }

        // Register C++ → Swift log callback via thread-safe global trampoline
        _globalLogLock.lock()
        _globalLogTarget = self
        _globalLogLock.unlock()
        cetusiscsi_runtime_set_log_callback(runtimeHandle, _globalLogCallback)

        // Restore persisted disks, targets, and LUN mappings from config file
        cetusiscsi_runtime_restore_config(runtimeHandle)
        loadPersistedConfigIntoUI()

        // AppConfig.shared already loaded from disk in its init — no extra load needed

        config.$refreshIntervalMs
            .removeDuplicates()
            .sink { [weak self] _ in
                self?.restartRefreshTimer()
            }
            .store(in: &configCancellables)

        startRefreshTimer()
        updateStatistics()
        addLog("Application started", level: .info)

        // Auto-start portal if configured (default: true)
        if config.autoStartPortal {
            startPortal()
        }
    }

    deinit {
        // Unregister log callback before destroying runtime
        if let handle = runtimeHandle {
            cetusiscsi_runtime_set_log_callback(handle, nil)
        }
        _globalLogLock.lock()
        _globalLogTarget = nil
        _globalLogLock.unlock()

        if let handle = runtimeHandle {
            cetusiscsi_runtime_stop_portal(handle)
            cetusiscsi_runtime_destroy(handle)
            runtimeHandle = nil
        }
        stopRefreshTimer()
        configCancellables.removeAll()
    }

    // MARK: Config Restore

    /// Populate SwiftUI model from persisted C++ config (called once at init)
    private func loadPersistedConfigIntoUI() {
        let bufLen: Int32 = 512

        // 1. Load disks
        let diskCount = cetusiscsi_runtime_get_disk_count(runtimeHandle)
        for i in 0..<diskCount {
            var diskIdBuf = [CChar](repeating: 0, count: Int(bufLen))
            var filePathBuf = [CChar](repeating: 0, count: Int(bufLen))
            var aliasBuf = [CChar](repeating: 0, count: Int(bufLen))
            var diskType: Int32 = 0
            var sizeBytes: UInt64 = 0
            var blockSize: UInt32 = 512

            guard cetusiscsi_runtime_get_disk_info(runtimeHandle, i,
                &diskIdBuf, bufLen, &diskType, &filePathBuf, bufLen,
                &sizeBytes, &blockSize, &aliasBuf, bufLen) else { continue }

            let diskId = String(cString: diskIdBuf)
            let filePath = String(cString: filePathBuf)
            let alias = String(cString: aliasBuf)

            let swiftType: DiskType = {
                switch diskType {
                case 0: return .virtual   // DiskType_VirtualDisk
                case 1: return .ram       // DiskType_RamDisk
                case 2: return .physical  // DiskType_PhysicalDisk
                case 3: return .cdrom     // DiskType_CDROM
                case 4: return .tape      // DiskType_Tape
                default: return .virtual
                }
            }()

            let name = alias.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? diskId : alias
            disks.append(IscsiDisk(
                id: diskId, name: name, type: swiftType,
                size: sizeBytes, blockSize: blockSize, filePath: filePath
            ))
        }

        // 2. Load targets and their LUNs
        let targetCount = cetusiscsi_runtime_get_target_count(runtimeHandle)
        for i in 0..<targetCount {
            var iqnBuf = [CChar](repeating: 0, count: Int(bufLen))
            var aliasBuf = [CChar](repeating: 0, count: Int(bufLen))
            var listenAddrBuf = [CChar](repeating: 0, count: Int(bufLen))
            var listenPort: UInt16 = 3260
            var chapRequired: Bool = false

            guard cetusiscsi_runtime_get_target_info(runtimeHandle, i,
                &iqnBuf, bufLen, &aliasBuf, bufLen, &listenAddrBuf, bufLen,
                &listenPort, &chapRequired) else { continue }

            let iqn = String(cString: iqnBuf)
            let alias = String(cString: aliasBuf)
            let listenAddr = String(cString: listenAddrBuf)

            // CHAP settings, so the detail view shows (and re-saves) the
            // real values rather than blanks.
            var userBuf = [CChar](repeating: 0, count: 512), secretBuf = [CChar](repeating: 0, count: 512)
            var mUserBuf = [CChar](repeating: 0, count: 512), mSecretBuf = [CChar](repeating: 0, count: 512)
            var mutualEnabled = false
            _ = cetusiscsi_runtime_get_target_auth(runtimeHandle, i, &userBuf, 512, &secretBuf, 512,
                                                   &mutualEnabled, &mUserBuf, 512, &mSecretBuf, 512)

            var target = IscsiTarget(
                id: iqn, alias: alias,
                listenAddress: listenAddr, listenPort: listenPort,
                chapRequired: chapRequired,
                chapUsername: String(cString: userBuf), chapSecret: String(cString: secretBuf),
                mutualChapEnabled: mutualEnabled,
                mutualChapUsername: String(cString: mUserBuf), mutualChapSecret: String(cString: mSecretBuf)
            )

            // Load LUNs for this target
            let lunCount = cetusiscsi_runtime_get_lun_count(runtimeHandle, iqn)
            for j in 0..<lunCount {
                var lunId: UInt64 = 0
                var diskIdBuf = [CChar](repeating: 0, count: Int(bufLen))
                var lunAliasBuf = [CChar](repeating: 0, count: Int(bufLen))
                var readOnly: Bool = false

                guard cetusiscsi_runtime_get_lun_info(runtimeHandle, iqn, j,
                    &lunId, &diskIdBuf, bufLen, &readOnly, &lunAliasBuf, bufLen) else { continue }

                let diskId = String(cString: diskIdBuf)
                let lunAlias = String(cString: lunAliasBuf)

                // Find disk info for display
                let disk = disks.first(where: { $0.id == diskId })
                target.luns.append(IscsiLUN(
                    id: String(lunId),
                    diskId: diskId,
                    alias: lunAlias,
                    diskName: disk?.name ?? diskId,
                    readOnly: readOnly,
                    size: disk?.size ?? 0,
                    blockSize: disk?.blockSize ?? 512
                ))
            }

            targets.append(target)
        }
    }

    // MARK: Computed Properties

    /// Returns sessions for a specific target (matching Qt's m_target->sessionsForTarget)
    func sessionsForTarget(_ targetId: String) -> [ActiveSession] {
        activeSessions.filter { $0.targetName == targetId }
    }

    var mappedLUNRows: [MappedLUNRow] {
        targets.flatMap { target in
            target.luns.map { lun in
                MappedLUNRow(
                    id: "\(target.id)-\(lun.id)",
                    lunId: lun.id,
                    targetIQN: target.id,
                    diskName: lun.diskName,
                    size: lun.size,
                    activeSessions: target.activeSessions,
                    bytesRead: lun.bytesRead,
                    bytesWritten: lun.bytesWritten,
                    readIOPS: lun.readIOPS,
                    writeIOPS: lun.writeIOPS
                )
            }
        }
    }

    // MARK: Portal Control

    func startPortal() {
        guard let handle = runtimeHandle else {
            addLog("Failed to start portal: runtime not initialized", level: .error)
            return
        }

        let addr = config.portalAddress
        let port = config.portalPort
        let started = addr.withCString { cAddr in
            cetusiscsi_runtime_start_portal(handle, cAddr, port)
        }

        portalListening = cetusiscsi_runtime_is_portal_running(handle)
        if started && portalListening {
            addLog("Portal listening on \(addr):\(port)", level: .info)
        } else {
            addLog("Failed to start portal on \(addr):\(port)", level: .error)
        }
    }

    func stopPortal() {
        guard let handle = runtimeHandle else {
            portalListening = false
            return
        }
        cetusiscsi_runtime_stop_portal(handle)
        portalListening = cetusiscsi_runtime_is_portal_running(handle)
        addLog("Portal stopped", level: .info)
    }

    // MARK: Bonjour / mDNS

    /// Toggle whether the target advertises each IQN as an _iscsi._tcp.local.
    /// service instance.  The publisher internally registers / withdraws all
    /// remembered targets so the state change is visible on the network
    /// immediately.  Also persists the setting into the on-disk config so it
    /// survives restart.
    func setBonjourEnabled(_ enabled: Bool) {
        config.bonjourEnabled = enabled
        guard let handle = runtimeHandle else { return }
        cetusiscsi_runtime_set_bonjour_enabled(handle, enabled)
        addLog("Bonjour \(enabled ? "enabled" : "disabled")", level: .info)
    }

    /// Change the display-name prefix used in the Bonjour service instance
    /// name.  The publisher re-registers every remembered target under the
    /// new prefix because DNS-SD has no rename primitive.
    func setBonjourServicePrefix(_ prefix: String) {
        config.bonjourServicePrefix = prefix
        guard let handle = runtimeHandle else { return }
        prefix.withCString { cPrefix in
            cetusiscsi_runtime_set_bonjour_service_prefix(handle, cPrefix)
        }
        addLog("Bonjour service prefix set to '\(prefix)'", level: .info)
    }

    /// Current count of registered Bonjour instances — for the diagnostics
    /// strip in the settings panel / dashboard.
    func bonjourActiveCount() -> Int {
        guard let handle = runtimeHandle else { return 0 }
        return Int(cetusiscsi_runtime_get_bonjour_active_count(handle))
    }

    // MARK: Target Management

    func addTarget(
        iqn: String,
        alias: String,
        listenAddress: String,
        listenPort: UInt16,
        chapRequired: Bool,
        chapUsername: String,
        chapSecret: String,
        mutualChapEnabled: Bool,
        mutualChapUsername: String,
        mutualChapSecret: String
    ) {
        if let handle = runtimeHandle {
            let addOk = iqn.withCString { cIqn in
                alias.withCString { cAlias in
                    listenAddress.withCString { cAddr in
                        chapUsername.withCString { cChapUser in
                            chapSecret.withCString { cChapSecret in
                                mutualChapUsername.withCString { cMutualUser in
                                    mutualChapSecret.withCString { cMutualSecret in
                                        cetusiscsi_runtime_add_target(
                                            handle,
                                            cIqn,
                                            cAlias,
                                            cAddr,
                                            listenPort,
                                            chapRequired,
                                            cChapUser,
                                            cChapSecret,
                                            mutualChapEnabled,
                                            cMutualUser,
                                            cMutualSecret
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }
            if !addOk {
                addLog("Backend rejected target create: \(iqn)", level: .error)
            }
        } else {
            addLog("Backend unavailable for target create: \(iqn)", level: .warning)
        }

        let newTarget = IscsiTarget(
            id: iqn,
            alias: alias,
            listenAddress: listenAddress,
            listenPort: listenPort,
            chapRequired: chapRequired,
            chapUsername: chapUsername,
            chapSecret: chapSecret,
            mutualChapEnabled: mutualChapEnabled,
            mutualChapUsername: mutualChapUsername,
            mutualChapSecret: mutualChapSecret
        )
        targets.append(newTarget)
        addLog("Target created: \(iqn)", level: .info)
    }

    private var pendingSettingsApply: [String: DispatchWorkItem] = [:]

    /// Pushes a target's edited settings (alias, CHAP, ...) to the engine and
    /// the saved configuration shortly after the last edit, so typing in a
    /// field does not re-apply on every keystroke.  New logins use them.
    func scheduleApplyTargetSettings(id: String) {
        pendingSettingsApply[id]?.cancel()
        let work = DispatchWorkItem { [weak self] in self?.applyTargetSettings(id: id) }
        pendingSettingsApply[id] = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.6, execute: work)
    }

    func applyTargetSettings(id: String) {
        pendingSettingsApply[id] = nil
        guard let handle = runtimeHandle, let t = targets.first(where: { $0.id == id }) else { return }
        let ok = t.id.withCString { cIqn in
            t.alias.withCString { cAlias in
                t.listenAddress.withCString { cAddr in
                    t.chapUsername.withCString { cUser in
                        t.chapSecret.withCString { cSecret in
                            t.mutualChapUsername.withCString { cMutualUser in
                                t.mutualChapSecret.withCString { cMutualSecret in
                                    // add_target updates an existing target in place.
                                    cetusiscsi_runtime_add_target(
                                        handle, cIqn, cAlias, cAddr, t.listenPort,
                                        t.chapRequired, cUser, cSecret,
                                        t.mutualChapEnabled, cMutualUser, cMutualSecret)
                                }
                            }
                        }
                    }
                }
            }
        }
        addLog(ok ? "Target settings applied: \(id)" : "Backend rejected target settings: \(id)",
               level: ok ? .info : .error)
    }

    func removeTarget(id: String) {
        if let handle = runtimeHandle {
            let removed = id.withCString { cIqn in
                cetusiscsi_runtime_remove_target(handle, cIqn)
            }
            if !removed {
                addLog("Backend target removal failed: \(id)", level: .warning)
            }
        }
        targets.removeAll { $0.id == id }
        addLog("Target removed: \(id)", level: .info)
    }

    // MARK: Disk Management

    func addDisk(
        id: String,
        name: String,
        type: DiskType,
        size: UInt64,
        blockSize: UInt32,
        filePath: String
    ) {
        // Map DiskType to bridge integer code
        let typeCode: Int32 = {
            switch type {
            case .ram: return 0
            case .virtual: return filePath.isEmpty ? 1 : (size > 0 ? 1 : 2) // new vs existing
            case .physical: return 3
            case .cdrom: return 4
            case .tape: return filePath.isEmpty ? 6 : 5 // tape RAM vs tape file
            }
        }()

        let ok = cetusiscsi_runtime_add_disk(runtimeHandle, id, typeCode, filePath, size, blockSize, name)
        if !ok {
            addLog("Failed to create disk in backend: \(id)", level: .error)
        }

        let resolvedName = name.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ? id : name
        let newDisk = IscsiDisk(
            id: id,
            name: resolvedName,
            type: type,
            size: size,
            blockSize: blockSize,
            filePath: filePath
        )
        disks.append(newDisk)
        addLog("Disk created: \(id) (\(type.rawValue))", level: .info)
    }

    func removeDisk(id: String) {
        let _ = cetusiscsi_runtime_remove_disk(runtimeHandle, id)
        disks.removeAll { $0.id == id }
        addLog("Disk removed: \(id)", level: .info)
    }

    // MARK: LUN Management

    func addLUNToTarget(
        targetId: String,
        lunNumber: String,
        diskId: String,
        alias: String = "",
        readOnly: Bool
    ) {
        guard let targetIndex = targets.firstIndex(where: { $0.id == targetId }),
              let disk = disks.first(where: { $0.id == diskId })
        else {
            addLog("Failed to add LUN: target or disk not found", level: .error)
            return
        }
        if targets[targetIndex].luns.contains(where: { $0.id == lunNumber }) {
            addLog("Failed to add LUN: LUN \(lunNumber) already exists on \(targetId)", level: .error)
            return
        }

        // targetId is the IQN
        let targetIqn = targets[targetIndex].id
        let lunId = UInt64(lunNumber) ?? 0

        let ok = cetusiscsi_runtime_map_lun(runtimeHandle, targetIqn, lunId, diskId, readOnly, alias)
        if !ok {
            addLog("Failed to map LUN \(lunNumber) in backend for target \(targetIqn)", level: .error)
        }

        let newLUN = IscsiLUN(
            id: lunNumber,
            diskId: diskId,
            alias: alias,
            diskName: disk.name,
            readOnly: readOnly,
            size: disk.size,
            blockSize: disk.blockSize
        )
        targets[targetIndex].luns.append(newLUN)
        if alias.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            addLog("LUN \(lunNumber) added to target \(targetId)", level: .info)
        } else {
            addLog("LUN \(lunNumber) [\(alias)] added to target \(targetId)", level: .info)
        }
    }

    func removeLUNFromTarget(targetId: String, lunNumber: String) {
        guard let targetIndex = targets.firstIndex(where: { $0.id == targetId }) else { return }
        let targetIqn = targets[targetIndex].id
        let lunId = UInt64(lunNumber) ?? 0

        let _ = cetusiscsi_runtime_unmap_lun(runtimeHandle, targetIqn, lunId)
        targets[targetIndex].luns.removeAll { $0.id == lunNumber }
        addLog("LUN \(lunNumber) removed from target \(targetId)", level: .info)
    }

    // MARK: Session Management

    func disconnectSession(id: String) {
        // TODO: Bridge call - iscsi_session_disconnect(handle, id)
        activeSessions.removeAll { $0.id == id }
        sessionCount = activeSessions.count
        addLog("Session disconnected: \(id)", level: .info)
    }

    // MARK: Logging

    func addLog(_ message: String, level: LogLevel, category: String = "", direction: String = "") {
        let entry = LogEntry(
            id: UUID(),
            timestamp: Date(),
            level: level,
            category: category,
            message: message,
            direction: direction
        )
        logEntries.append(entry)

        // Keep only last N entries to avoid memory issues
        let maxEntries = config.maxLoggingEntries
        if logEntries.count > maxEntries {
            let excess = logEntries.count - maxEntries
            logEntries.removeFirst(excess)
        }

        // Session disconnect/logout should immediately reflect in the UI.
        if shouldRefreshSessionsFromLog(category: category, message: message) {
            updateStatistics()
        }
    }

    private func shouldRefreshSessionsFromLog(category: String, message: String) -> Bool {
        let c = category.lowercased()
        if c != "session" && c != "connection" {
            return false
        }
        let m = message.lowercased()
        return m.contains("connection lost")
            || m.contains("logout")
            || m.contains("session finished")
            || m.contains("disconnected")
            || m.contains("socket close")
            || m.contains("terminated")
    }

    func clearLog() {
        logEntries.removeAll()
        addLog("Log cleared", level: .info)
    }

    func removeLUN(targetId: String, lunId: String) {
        removeLUNFromTarget(targetId: targetId, lunNumber: lunId)
    }

    func toggleProtocolLogVisibility() {
        if showProtocolLog {
            showProtocolLog = false
            isProtocolLogFloating = false
        } else {
            showProtocolLog = true
        }
    }

    func floatProtocolLog() {
        showProtocolLog = true
        isProtocolLogFloating = true
    }

    func dockProtocolLog() {
        showProtocolLog = true
        isProtocolLogFloating = false
    }

    func resetConfigToDefaults() {
        config.resetToDefaults()
        addLog("Configuration reset to defaults", level: .info)
    }

    func exportLog() -> String {
        return logEntries.map { entry in
            let timeString = cetusiscsiFormatExportLogTimestamp(entry.timestamp)
            let cat = entry.category.isEmpty ? "" : " [\(entry.category)]"
            let dir = entry.direction.isEmpty ? "" : " \(entry.direction)"
            return "[\(timeString)] \(entry.level.rawValue)\(cat)\(dir) \(entry.message)"
        }.joined(separator: "\n")
    }

    // MARK: Statistics & Refresh

    private func restartRefreshTimer() {
        startRefreshTimer()
        updateStatistics()
    }

    private func startRefreshTimer() {
        stopRefreshTimer()
        let refreshMs = max(100, min(2000, config.refreshIntervalMs))
        let interval = Double(refreshMs) / 1000.0
        refreshTimer = Timer.scheduledTimer(withTimeInterval: interval, repeats: true) { [weak self] _ in
            self?.updateStatistics()
        }
    }

    private func stopRefreshTimer() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    private func updateStatistics() {
        guard let handle = runtimeHandle else { return }
        let bufLen: Int32 = 512

        var totalRead: UInt64 = 0
        var totalWrite: UInt64 = 0
        var totalReadOps: UInt64 = 0
        var totalWriteOps: UInt64 = 0

        // 1. Query per-disk I/O stats from C++ VirtualDiskStore atomic counters
        for i in 0..<disks.count {
            var bytesRead: UInt64 = 0
            var bytesWritten: UInt64 = 0
            var readOps: UInt64 = 0
            var writeOps: UInt64 = 0

            let ok = disks[i].id.withCString { cDiskId in
                cetusiscsi_runtime_get_disk_stats(handle, cDiskId,
                    &bytesRead, &bytesWritten, &readOps, &writeOps)
            }
            if ok {
                disks[i].bytesRead = bytesRead
                disks[i].bytesWritten = bytesWritten
                disks[i].readIOPS = readOps
                disks[i].writeIOPS = writeOps
            }
        }

        // 2. Query per-target session counts and aggregate LUN stats
        for i in 0..<targets.count {
            let targetIqn = targets[i].id

            // Session count
            let sessCount = targetIqn.withCString { cIqn in
                cetusiscsi_runtime_get_session_count(handle, cIqn)
            }
            targets[i].activeSessions = Int(sessCount)

            // Aggregate target-level I/O from its LUNs' disks
            var targetRead: UInt64 = 0
            var targetWrite: UInt64 = 0
            var targetReadOps: UInt64 = 0
            var targetWriteOps: UInt64 = 0

            for j in 0..<targets[i].luns.count {
                let diskId = targets[i].luns[j].diskId
                // Find disk stats (already fetched above)
                if let disk = disks.first(where: { $0.id == diskId }) {
                    targets[i].luns[j].bytesRead = disk.bytesRead
                    targets[i].luns[j].bytesWritten = disk.bytesWritten
                    targets[i].luns[j].readIOPS = disk.readIOPS
                    targets[i].luns[j].writeIOPS = disk.writeIOPS

                    targetRead += disk.bytesRead
                    targetWrite += disk.bytesWritten
                    targetReadOps += disk.readIOPS
                    targetWriteOps += disk.writeIOPS
                }
            }

            targets[i].bytesRead = targetRead
            targets[i].bytesWritten = targetWrite
            targets[i].readIOPS = targetReadOps
            targets[i].writeIOPS = targetWriteOps

            totalRead += targetRead
            totalWrite += targetWrite
            totalReadOps += targetReadOps
            totalWriteOps += targetWriteOps
        }

        // 3. Rebuild active sessions list from C++ runtime
        let now = Date()
        var newSessions: [ActiveSession] = []
        var currentCounters: [String: (bytesRead: UInt64, bytesWritten: UInt64, commandCount: UInt32, timestamp: Date)] = [:]

        let sessionStateNames: [UInt8: String] = [
            0: "Free", 1: "Active", 2: "LoggedIn", 3: "Failed",
            4: "LoggedOut", 5: "LoginInProgress", 6: "LogoutInProgress"
        ]

        for target in targets {
            let sessCount = target.id.withCString { cIqn in
                cetusiscsi_runtime_get_session_count(handle, cIqn)
            }
            for idx in 0..<sessCount {
                var nameBuf = [CChar](repeating: 0, count: Int(bufLen))
                var addrBuf = [CChar](repeating: 0, count: Int(bufLen))
                var isidBuf = [CChar](repeating: 0, count: 16)
                var port: UInt16 = 0
                var bytesRead: UInt64 = 0
                var bytesWritten: UInt64 = 0
                var cmdCount: UInt32 = 0
                var outstandingCmdCount: UInt32 = 0
                var tsih: UInt16 = 0
                var sessState: UInt8 = 0
                var statSN: UInt32 = 0
                var expCmdSN: UInt32 = 0
                var maxCmdSN: UInt32 = 0
                var maxRecvDSL: UInt32 = 0
                var maxBurst: UInt32 = 0
                var firstBurst: UInt32 = 0
                var initR2T: Bool = false
                var immData: Bool = true
                var maxR2T: Int32 = 0
                var erl: Int32 = 0
                var hDigest: Bool = false
                var dDigest: Bool = false
                var cmdWinSize: Int32 = 0
                var t2w: Int32 = 0
                var t2r: Int32 = 0
                var maxConn: Int32 = 0
                var connSec: Double = 0

                let ok = target.id.withCString { cIqn in
                    cetusiscsi_runtime_get_session_info(handle, cIqn, idx,
                        &nameBuf, bufLen, &addrBuf, bufLen,
                        &port, &bytesRead, &bytesWritten,
                        &cmdCount, &outstandingCmdCount, &isidBuf, 16, &tsih, &sessState,
                        &statSN, &expCmdSN, &maxCmdSN,
                        &maxRecvDSL, &maxBurst, &firstBurst,
                        &initR2T, &immData, &maxR2T, &erl,
                        &hDigest, &dDigest, &cmdWinSize,
                        &t2w, &t2r, &maxConn, &connSec)
                }
                if ok {
                    let initiatorName = String(cString: nameBuf)
                    let initiatorAddr = String(cString: addrBuf)
                    let isidHex = String(cString: isidBuf)
                    let sessionId = "\(initiatorName)-\(target.id)-\(idx)"

                    var readThroughputMBps = 0.0
                    var writeThroughputMBps = 0.0
                    var readIOPS = 0.0
                    var writeIOPS = 0.0
                    if let previous = previousSessionCounters[sessionId] {
                        let dt = now.timeIntervalSince(previous.timestamp)
                        if dt > 0 {
                            let readDelta = bytesRead >= previous.bytesRead
                                ? bytesRead - previous.bytesRead : 0
                            let writeDelta = bytesWritten >= previous.bytesWritten
                                ? bytesWritten - previous.bytesWritten : 0
                            readThroughputMBps = Double(readDelta) / (1024.0 * 1024.0) / dt
                            writeThroughputMBps = Double(writeDelta) / (1024.0 * 1024.0) / dt

                            let cmdDelta = cmdCount >= previous.commandCount
                                ? cmdCount - previous.commandCount : 0
                            // Approximate: split IOPS evenly between read/write based on byte ratio
                            let totalBytes = readDelta + writeDelta
                            if totalBytes > 0 {
                                let readFrac = Double(readDelta) / Double(totalBytes)
                                let totalIOPS = Double(cmdDelta) / dt
                                readIOPS = totalIOPS * readFrac
                                writeIOPS = totalIOPS * (1.0 - readFrac)
                            }
                        }
                    }

                    let statusStr = sessionStateNames[sessState] ?? "Unknown"

                    let session = ActiveSession(
                        id: sessionId,
                        initiatorName: initiatorName,
                        targetName: target.id,
                        initiatorIP: initiatorAddr,
                        initiatorPort: port,
                        tsih: tsih,
                        isidHex: isidHex,
                        status: statusStr,
                        bytesRead: bytesRead,
                        bytesWritten: bytesWritten,
                        commandCount: cmdCount,
                        outstandingCommandCount: outstandingCmdCount,
                        readThroughputMBps: readThroughputMBps,
                        writeThroughputMBps: writeThroughputMBps,
                        readIOPS: readIOPS,
                        writeIOPS: writeIOPS,
                        pdusTransmitted: 0,
                        pdusReceived: 0,
                        statSN: statSN,
                        expCmdSN: expCmdSN,
                        maxCmdSN: maxCmdSN,
                        maxRecvDataSegmentLength: maxRecvDSL,
                        maxBurstLength: maxBurst,
                        firstBurstLength: firstBurst,
                        initialR2T: initR2T,
                        immediateData: immData,
                        maxOutstandingR2T: maxR2T,
                        errorRecoveryLevel: erl,
                        headerDigest: hDigest,
                        dataDigest: dDigest,
                        commandWindowSize: cmdWinSize,
                        defaultTime2Wait: t2w,
                        defaultTime2Retain: t2r,
                        maxConnPerSession: maxConn,
                        connectedSeconds: connSec
                    )
                    newSessions.append(session)
                    currentCounters[sessionId] = (bytesRead, bytesWritten, cmdCount, now)
                }
            }
        }
        activeSessions = newSessions
        previousSessionCounters = currentCounters

        // 4. Update global totals
        totalBytesRead = totalRead
        totalBytesWritten = totalWrite
        totalReadIOPS = totalReadOps
        totalWriteIOPS = totalWriteOps
        sessionCount = activeSessions.count
    }
}
