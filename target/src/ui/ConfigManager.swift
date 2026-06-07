import Foundation
import Combine
import Darwin   // getpwuid / getuid — real login home inside sandbox

// ============================================================================
// AppConfig — Global singleton configuration
// ============================================================================
// Architecture:
//   - AppConfig is the ONLY source of truth for the global iSCSI settings.
//   - The config panel binds directly to AppConfig's @Published properties.
//   - The entire app reads from AppConfig (ViewModel, bridge, etc.).
//   - Any @Published property change auto-saves to disk (debounced).
//
// On-disk file (iscsi_target.json, located at ~/Documents/swiftiscsi/config/)
// is REAL nested JSON written with Foundation's JSONSerialization — the same
// engine the C++ core uses via NSJSONSerialization in
// target/src/config/target_config_manager_json.mm.  Both writers produce
// byte-for-byte identical output for the same state (.prettyPrinted +
// .sortedKeys), which is how the Swift UI and the C++ TargetConfigManager
// share the file safely.  Schema matches examples/iscsi_target.json:
//
//   {
//     "configVersion": 3,
//     "iscsi":   { portal{...}, session{...}, digest{...}, errorRecovery{...},
//                  timers{...}, auth{...}, bonjour{...}, storageDefaults{...} },
//     "disks":   [ ... ],
//     "targets": [ ... ]
//   }
//
// On any load failure (missing file, parse error, malformed shape) we reset
// to defaults.

let ISCSI_CONFIG_VERSION = 3

// ── Real home directory (sandbox-safe) ──────────────────────────────────────
//
// In a sandboxed macOS app both `NSHomeDirectory()` and
// `FileManager.default.homeDirectoryForCurrentUser` return the **container
// path** (~/Library/Containers/<bundle-id>/Data), not /Users/<user>.
// With the `com.apple.security.files.documents.read-write` entitlement
// (which SwiftISCSI-Target ships with) the sandbox *does* grant access to the
// real /Users/<user>/Documents — but we still have to compute the path from
// the real home, which `getpwuid(getuid())->pw_dir` returns even from inside
// the container.  This is the same trick used by `platform::getHomeDirectory()`
// in `shared/platform/macos/platform_paths.mm`, so the Swift UI and the C++
// core resolve to the *same* `/Users/<user>/Documents/swiftiscsi/…` and keep
// writing to the *same* `iscsi_target.json`.
//
// Declared at file scope so every type in this file (AppConfig, ConfigFileIO,
// …) sees the same helper without having to qualify it.
fileprivate var realHomeDirectory: String {
    if let pw = getpwuid(getuid()),
       let cstr = pw.pointee.pw_dir {
        let s = String(cString: cstr)
        if !s.isEmpty { return s }
    }
    // Fallback — only hit if the passwd lookup fails, which shouldn't
    // happen on a normal macOS user session.
    return FileManager.default.homeDirectoryForCurrentUser.path
}

// MARK: - AppConfig (Global ObservableObject Singleton)

class AppConfig: ObservableObject {

    static let shared = AppConfig()

    private static func normalizeRefreshIntervalMs(_ value: Int) -> Int {
        // 2026-04-25: range widened from [100, 1000] to [100, 2000] ms,
        // step 100 ms.  Default is 1000 ms (1 sec).
        let clamped = max(100, min(2000, value))
        let rounded = Int((Double(clamped) / 100.0).rounded()) * 100
        return max(100, min(2000, rounded))
    }

    // ── Config file path (matches C++ platform::getConfigFilePath()) ────────
    static var configFilePath: String {
        return "\(realHomeDirectory)/Documents/swiftiscsi/config/iscsi_target.json"
    }

    private static var defaultVirtualDiskPath: String {
        return "\(realHomeDirectory)/Documents/swiftiscsi/virtual_disk"
    }

    static var defaultLoggingPath: String {
        return "\(realHomeDirectory)/Documents/swiftiscsi/logs/run.log"
    }

    // ── Portal Config ───────────────────────────────────────────────────────
    @Published var portalAddress: String = "0.0.0.0"
    @Published var portalPort: UInt16 = 3260
    @Published var autoStartPortal: Bool = true
    @Published var maxConnections: Int = 128
    @Published var maxSessions: Int = 128
    @Published var refreshIntervalMs: Int = 1000 {
        didSet {
            let normalized = Self.normalizeRefreshIntervalMs(refreshIntervalMs)
            if refreshIntervalMs != normalized {
                refreshIntervalMs = normalized
            }
        }
    }

    // ── Session Config (RFC 3720) ───────────────────────────────────────────
    @Published var maxRecvDataSegmentLength: UInt32 = 1048576  // bytes (UI shows KB)
    @Published var maxBurstLength: UInt32 = 1048576              // bytes (UI shows KB)
    @Published var firstBurstLength: UInt32 = 262144             // bytes (UI shows KB)
    @Published var initialR2T: Bool = false
    @Published var immediateData: Bool = true
    @Published var maxOutstandingR2T: UInt32 = 64
    @Published var maxConnPerSession: Int = 1
    @Published var commandWindowSize: Int = 64
    @Published var dataPDUInOrder: Bool = true
    @Published var dataSeqInOrder: Bool = true

    // ── Digest Config ───────────────────────────────────────────────────────
    @Published var headerDigestEnabled: Bool = true
    @Published var dataDigestEnabled: Bool = false

    // ── Error Recovery Config ───────────────────────────────────────────────
    @Published var errorRecoveryLevel: UInt32 = 0
    @Published var defaultTime2Wait: Int = 2
    @Published var defaultTime2Retain: Int = 0

    // ── Timer Config ────────────────────────────────────────────────────────
    @Published var nopInterval: Int = 30
    @Published var nopTimeout: Int = 30
    @Published var loginTimeout: Int = 30
    @Published var logoutTimeout: Int = 15

    // ── Auth Config ─────────────────────────────────────────────────────────
    @Published var chapRequired: Bool = false
    @Published var mutualChap: Bool = false

    // ── Bonjour / mDNS Config ───────────────────────────────────────────────
    // Controls whether the target publishes each IQN as an _iscsi._tcp.local.
    // service instance.  Initiators can then discover targets by browsing
    // instead of typing addresses.  Mirrored into the C++ BonjourPublisher
    // through the swiftiscsi_runtime_set_bonjour_* bridge entry points and
    // persisted as iscsi.bonjour.{enabled,servicePrefix} in the JSON file.
    @Published var bonjourEnabled: Bool = true
    @Published var bonjourServicePrefix: String = "iSCSI Target"

    // ── Storage Defaults ────────────────────────────────────────────────────
    @Published var defaultDiskPath: String = AppConfig.defaultVirtualDiskPath
    @Published var defaultDiskSize: Int = 256
    @Published var defaultDiskSizeUnit: String = "MB"
    @Published var vendorID: String = "HPiSCSI"
    @Published var productID: String = "iSCSI Device"

    // ── Logging Config ──────────────────────────────────────────────────────
    @Published var loggingPath: String = AppConfig.defaultLoggingPath
    @Published var maxLoggingFileSizeMB: Double = 2.0   // 1–16 MB
    @Published var maxLoggingEntries: Int = 20000

    // ── Auto-save machinery ─────────────────────────────────────────────────
    private var cancellables = Set<AnyCancellable>()
    private var suppressAutoSave = false

    private init() {
        // Load from disk first (suppressing auto-save during load)
        suppressAutoSave = true
        loadFromDisk()
        suppressAutoSave = false

        // Subscribe to any @Published change → debounced auto-save
        objectWillChange
            .debounce(for: .milliseconds(500), scheduler: DispatchQueue.main)
            .sink { [weak self] _ in
                guard let self, !self.suppressAutoSave else { return }
                self.saveToDisk()
            }
            .store(in: &cancellables)
    }

    // MARK: - Disk Persistence

    func saveToDisk() {
        // Preserve any disks/targets that the C++ TargetConfigManager wrote —
        // they live in the same file.  Rewriting only the iscsi section keeps
        // the dual-writer handoff safe.
        let preserved = ConfigFileIO.load(from: Self.configFilePath)
        let root = buildRoot(preserving: preserved)
        _ = ConfigFileIO.save(root, to: Self.configFilePath)
    }

    func loadFromDisk() {
        guard let root = ConfigFileIO.load(from: Self.configFilePath) else {
            // A config that fails to load is reset to defaults.
            // Fresh @Published defaults remain in place; nothing to do.
            return
        }
        applyIscsi(root.iscsi)
    }

    // MARK: - Export / Import

    func exportToFile(_ path: String) -> Bool {
        let preserved = ConfigFileIO.load(from: Self.configFilePath)
        let root = buildRoot(preserving: preserved)
        return ConfigFileIO.save(root, to: path)
    }

    func importFromFile(_ path: String) -> Bool {
        guard let root = ConfigFileIO.load(from: path) else { return false }
        suppressAutoSave = true
        applyIscsi(root.iscsi)
        suppressAutoSave = false
        saveToDisk()
        return true
    }

    // MARK: - Reset to Defaults

    func resetToDefaults() {
        suppressAutoSave = true

        portalAddress = "0.0.0.0"
        portalPort = 3260
        autoStartPortal = true
        maxConnections = 128
        maxSessions = 128
        refreshIntervalMs = 1000

        maxRecvDataSegmentLength = 1048576
        maxBurstLength = 1048576
        firstBurstLength = 262144
        initialR2T = false
        immediateData = true
        maxOutstandingR2T = 64
        maxConnPerSession = 1
        commandWindowSize = 64
        dataPDUInOrder = true
        dataSeqInOrder = true

        headerDigestEnabled = true
        dataDigestEnabled = false

        errorRecoveryLevel = 0
        defaultTime2Wait = 2
        defaultTime2Retain = 0

        nopInterval = 30
        nopTimeout = 30
        loginTimeout = 30
        logoutTimeout = 15

        chapRequired = false
        mutualChap = false

        bonjourEnabled = true
        bonjourServicePrefix = "iSCSI Target"

        defaultDiskPath = Self.defaultVirtualDiskPath
        defaultDiskSize = 256
        defaultDiskSizeUnit = "MB"
        vendorID = "HPiSCSI"
        productID = "iSCSI Device"

        loggingPath = Self.defaultLoggingPath
        maxLoggingFileSizeMB = 2.0
        maxLoggingEntries = 20000

        suppressAutoSave = false
        saveToDisk()
    }

    // MARK: - Build root dict from @Published properties

    private func buildRoot(preserving existing: ConfigRoot?) -> ConfigRoot {
        ConfigRoot(
            configVersion: ISCSI_CONFIG_VERSION,
            iscsi: IscsiSection(
                portal: PortalSection(
                    listenPort: portalPort,
                    listenAddress: portalAddress,
                    autoStart: autoStartPortal,
                    maxConnections: maxConnections,
                    maxSessions: maxSessions,
                    refreshIntervalMs: refreshIntervalMs
                ),
                session: SessionSection(
                    maxRecvDataSegmentLength: maxRecvDataSegmentLength,
                    maxBurstLength: maxBurstLength,
                    firstBurstLength: firstBurstLength,
                    initialR2T: initialR2T,
                    immediateData: immediateData,
                    maxOutstandingR2T: Int(maxOutstandingR2T),
                    maxConnPerSession: maxConnPerSession,
                    commandWindowSize: commandWindowSize,
                    dataPDUInOrder: dataPDUInOrder,
                    dataSequenceInOrder: dataSeqInOrder
                ),
                digest: DigestSection(
                    headerDigest: headerDigestEnabled,
                    dataDigest: dataDigestEnabled
                ),
                errorRecovery: ErrorRecoverySection(
                    errorRecoveryLevel: Int(errorRecoveryLevel),
                    defaultTime2Wait: defaultTime2Wait,
                    defaultTime2Retain: defaultTime2Retain
                ),
                timers: TimerSection(
                    nopInterval: nopInterval,
                    nopTimeout: nopTimeout,
                    loginTimeout: loginTimeout,
                    logoutTimeout: logoutTimeout
                ),
                auth: AuthSection(
                    chapRequired: chapRequired,
                    mutualChapEnabled: mutualChap
                ),
                bonjour: BonjourSection(
                    enabled: bonjourEnabled,
                    servicePrefix: bonjourServicePrefix
                ),
                storageDefaults: StorageDefaultsSection(
                    defaultVirtualDiskPath: defaultDiskPath,
                    defaultDiskSizeMB: UInt64(defaultDiskSize),
                    defaultVendorId: vendorID,
                    defaultProductId: productID
                )
            ),
            disks:   existing?.disks   ?? [],
            targets: existing?.targets ?? []
        )
    }

    // MARK: - Apply iscsi section to @Published properties

    private func applyIscsi(_ cfg: IscsiSection) {
        let p = cfg.portal
        portalAddress = p.listenAddress
        portalPort = p.listenPort
        autoStartPortal = p.autoStart
        maxConnections = p.maxConnections
        maxSessions = p.maxSessions
        refreshIntervalMs = p.refreshIntervalMs

        let s = cfg.session
        maxRecvDataSegmentLength = s.maxRecvDataSegmentLength
        maxBurstLength = s.maxBurstLength
        firstBurstLength = s.firstBurstLength
        initialR2T = s.initialR2T
        immediateData = s.immediateData
        maxOutstandingR2T = UInt32(s.maxOutstandingR2T)
        maxConnPerSession = s.maxConnPerSession
        commandWindowSize = s.commandWindowSize
        dataPDUInOrder = s.dataPDUInOrder
        dataSeqInOrder = s.dataSequenceInOrder

        let d = cfg.digest
        headerDigestEnabled = d.headerDigest
        dataDigestEnabled = d.dataDigest

        let e = cfg.errorRecovery
        errorRecoveryLevel = UInt32(e.errorRecoveryLevel)
        defaultTime2Wait = e.defaultTime2Wait
        defaultTime2Retain = e.defaultTime2Retain

        let t = cfg.timers
        nopInterval = t.nopInterval
        nopTimeout = t.nopTimeout
        loginTimeout = t.loginTimeout
        logoutTimeout = t.logoutTimeout

        let a = cfg.auth
        chapRequired = a.chapRequired
        mutualChap = a.mutualChapEnabled

        let b = cfg.bonjour
        bonjourEnabled = b.enabled
        bonjourServicePrefix = b.servicePrefix

        let sd = cfg.storageDefaults
        defaultDiskPath = sd.defaultVirtualDiskPath
        defaultDiskSize = Int(sd.defaultDiskSizeMB)
        vendorID = sd.defaultVendorId
        productID = sd.defaultProductId
    }
}

// ============================================================================
// ConfigRoot — typed mirror of the on-disk JSON shape
// ============================================================================
// Kept plain (no Codable) so we round-trip through [String: Any] with
// JSONSerialization, which gives us .sortedKeys output that exactly matches
// NSJSONSerialization's output on the C++ side.

struct PortalSection {
    var listenPort: UInt16 = 3260
    var listenAddress: String = "0.0.0.0"
    var autoStart: Bool = true
    var maxConnections: Int = 128
    var maxSessions: Int = 128
    var refreshIntervalMs: Int = 1000
}

struct SessionSection {
    var maxRecvDataSegmentLength: UInt32 = 1048576
    var maxBurstLength: UInt32 = 1048576
    var firstBurstLength: UInt32 = 262144
    var initialR2T: Bool = false
    var immediateData: Bool = true
    var maxOutstandingR2T: Int = 64
    var maxConnPerSession: Int = 1
    var commandWindowSize: Int = 64
    var dataPDUInOrder: Bool = true
    var dataSequenceInOrder: Bool = true
}

struct DigestSection {
    var headerDigest: Bool = true
    var dataDigest: Bool = false
}

struct ErrorRecoverySection {
    var errorRecoveryLevel: Int = 0
    var defaultTime2Wait: Int = 2
    var defaultTime2Retain: Int = 0
}

struct TimerSection {
    var nopInterval: Int = 30
    var nopTimeout: Int = 30
    var loginTimeout: Int = 30
    var logoutTimeout: Int = 15
}

struct AuthSection {
    var chapRequired: Bool = false
    var mutualChapEnabled: Bool = false
}

struct BonjourSection {
    var enabled: Bool = true
    var servicePrefix: String = "iSCSI Target"
}

struct StorageDefaultsSection {
    var defaultVirtualDiskPath: String = ""
    var defaultDiskSizeMB: UInt64 = 256
    var defaultVendorId: String = "HPiSCSI"
    var defaultProductId: String = "iSCSI Device"
}

struct IscsiSection {
    var portal: PortalSection = PortalSection()
    var session: SessionSection = SessionSection()
    var digest: DigestSection = DigestSection()
    var errorRecovery: ErrorRecoverySection = ErrorRecoverySection()
    var timers: TimerSection = TimerSection()
    var auth: AuthSection = AuthSection()
    var bonjour: BonjourSection = BonjourSection()
    var storageDefaults: StorageDefaultsSection = StorageDefaultsSection()
}

struct TargetAuthSection {
    var chapRequired: Bool = false
    var chapUsername: String = ""
    var chapSecret: String = ""         // base64 on-disk; stored decoded
    var mutualChapEnabled: Bool = false
    var mutualChapUsername: String = ""
    var mutualChapSecret: String = ""   // base64 on-disk; stored decoded
}

struct LunSection {
    var lunId: UInt64 = 0
    var diskId: String = ""
    var readOnly: Bool = false
    var alias: String = ""
    var online: Bool = true
}

struct TargetSection {
    var targetName: String = ""
    var alias: String = ""
    var enabled: Bool = true
    var auth: TargetAuthSection = TargetAuthSection()
    var listenAddress: String = "0.0.0.0"
    var listenPort: UInt16 = 3260
    var luns: [LunSection] = []
}

struct DiskSection {
    var diskId: String = ""
    var type: Int = 0
    var filePath: String = ""
    var sizeBytes: UInt64 = 0
    var blockSize: UInt32 = 512
    var alias: String = ""
    var serialNumber: String = ""
}

struct ConfigRoot {
    var configVersion: Int = ISCSI_CONFIG_VERSION
    var iscsi: IscsiSection = IscsiSection()
    var disks: [DiskSection] = []
    var targets: [TargetSection] = []
}

// ============================================================================
// ConfigFileIO — nested JSON read/write via JSONSerialization
// ============================================================================
//
// Produces output that matches NSJSONSerialization on the C++ side byte for
// byte: .prettyPrinted + .sortedKeys, UTF-8, atomic write.  No flat map, no
// fallback — if the file doesn't parse as a JSON object, load returns nil
// and AppConfig keeps its in-memory defaults.

enum ConfigFileIO {

    static func load(from path: String) -> ConfigRoot? {
        guard FileManager.default.fileExists(atPath: path),
              let data = FileManager.default.contents(atPath: path),
              let parsed = try? JSONSerialization.jsonObject(with: data),
              let dict = parsed as? [String: Any]
        else { return nil }
        return parseRoot(dict)
    }

    @discardableResult
    static func save(_ config: ConfigRoot, to path: String) -> Bool {
        let dir = (path as NSString).deletingLastPathComponent
        try? FileManager.default.createDirectory(atPath: dir, withIntermediateDirectories: true)

        let dict = buildDict(config)
        let options: JSONSerialization.WritingOptions = [.prettyPrinted, .sortedKeys]

        guard JSONSerialization.isValidJSONObject(dict),
              let data = try? JSONSerialization.data(withJSONObject: dict, options: options)
        else { return false }

        do {
            try data.write(to: URL(fileURLWithPath: path), options: .atomic)
            return true
        } catch {
            return false
        }
    }

    // MARK: - Build NSDictionary tree from typed sections

    private static func buildDict(_ c: ConfigRoot) -> [String: Any] {
        [
            "configVersion": c.configVersion,
            "iscsi":   buildIscsi(c.iscsi),
            "disks":   c.disks.map(buildDisk),
            "targets": c.targets.map(buildTarget),
        ]
    }

    private static func buildIscsi(_ s: IscsiSection) -> [String: Any] {
        [
            "portal":          buildPortal(s.portal),
            "session":         buildSession(s.session),
            "digest":          buildDigest(s.digest),
            "errorRecovery":   buildErrorRecovery(s.errorRecovery),
            "timers":          buildTimers(s.timers),
            "auth":            buildAuth(s.auth),
            "bonjour":         buildBonjour(s.bonjour),
            "storageDefaults": buildStorageDefaults(s.storageDefaults),
        ]
    }

    private static func buildPortal(_ p: PortalSection) -> [String: Any] {
        [
            "listenPort":        Int(p.listenPort),
            "listenAddress":     p.listenAddress,
            "autoStart":         p.autoStart,
            "maxConnections":    p.maxConnections,
            "maxSessions":       p.maxSessions,
            "refreshIntervalMs": p.refreshIntervalMs,
        ]
    }

    private static func buildSession(_ s: SessionSection) -> [String: Any] {
        [
            "maxRecvDataSegmentLength": NSNumber(value: s.maxRecvDataSegmentLength),
            "maxBurstLength":           NSNumber(value: s.maxBurstLength),
            "firstBurstLength":         NSNumber(value: s.firstBurstLength),
            "initialR2T":               s.initialR2T,
            "immediateData":            s.immediateData,
            "maxOutstandingR2T":        s.maxOutstandingR2T,
            "maxConnPerSession":        s.maxConnPerSession,
            "commandWindowSize":        s.commandWindowSize,
            "dataPDUInOrder":           s.dataPDUInOrder,
            "dataSequenceInOrder":      s.dataSequenceInOrder,
        ]
    }

    private static func buildDigest(_ d: DigestSection) -> [String: Any] {
        [
            "headerDigest": d.headerDigest,
            "dataDigest":   d.dataDigest,
        ]
    }

    private static func buildErrorRecovery(_ e: ErrorRecoverySection) -> [String: Any] {
        [
            "errorRecoveryLevel": e.errorRecoveryLevel,
            "defaultTime2Wait":   e.defaultTime2Wait,
            "defaultTime2Retain": e.defaultTime2Retain,
        ]
    }

    private static func buildTimers(_ t: TimerSection) -> [String: Any] {
        [
            "nopInterval":   t.nopInterval,
            "nopTimeout":    t.nopTimeout,
            "loginTimeout":  t.loginTimeout,
            "logoutTimeout": t.logoutTimeout,
        ]
    }

    private static func buildAuth(_ a: AuthSection) -> [String: Any] {
        [
            "chapRequired":      a.chapRequired,
            "mutualChapEnabled": a.mutualChapEnabled,
        ]
    }

    private static func buildBonjour(_ b: BonjourSection) -> [String: Any] {
        [
            "enabled":       b.enabled,
            "servicePrefix": b.servicePrefix,
        ]
    }

    private static func buildStorageDefaults(_ sd: StorageDefaultsSection) -> [String: Any] {
        [
            "defaultVirtualDiskPath": sd.defaultVirtualDiskPath,
            "defaultDiskSizeMB":      NSNumber(value: sd.defaultDiskSizeMB),
            "defaultVendorId":        sd.defaultVendorId,
            "defaultProductId":       sd.defaultProductId,
        ]
    }

    private static func buildDisk(_ d: DiskSection) -> [String: Any] {
        [
            "diskId":       d.diskId,
            "type":         d.type,
            "filePath":     d.filePath,
            "sizeBytes":    NSNumber(value: d.sizeBytes),
            "blockSize":    NSNumber(value: d.blockSize),
            "alias":        d.alias,
            "serialNumber": d.serialNumber,
        ]
    }

    private static func buildLun(_ l: LunSection) -> [String: Any] {
        [
            "lunId":    NSNumber(value: l.lunId),
            "diskId":   l.diskId,
            "readOnly": l.readOnly,
            "alias":    l.alias,
            "online":   l.online,
        ]
    }

    private static func buildTargetAuth(_ a: TargetAuthSection) -> [String: Any] {
        [
            "chapRequired":        a.chapRequired,
            "chapUsername":        a.chapUsername,
            "chapSecret":          base64Encode(a.chapSecret),
            "mutualChapEnabled":   a.mutualChapEnabled,
            "mutualChapUsername":  a.mutualChapUsername,
            "mutualChapSecret":    base64Encode(a.mutualChapSecret),
        ]
    }

    private static func buildTarget(_ t: TargetSection) -> [String: Any] {
        [
            "targetName":    t.targetName,
            "alias":         t.alias,
            "enabled":       t.enabled,
            "auth":          buildTargetAuth(t.auth),
            "listenAddress": t.listenAddress,
            "listenPort":    Int(t.listenPort),
            "luns":          t.luns.map(buildLun),
        ]
    }

    // MARK: - Parse [String: Any] tree into typed sections

    static func parseRoot(_ d: [String: Any]) -> ConfigRoot {
        var c = ConfigRoot()
        c.configVersion = intValue(d["configVersion"], default: 1)
        if let iscsi = d["iscsi"] as? [String: Any] {
            c.iscsi = parseIscsi(iscsi)
            applyVersionUpgrades(to: &c.iscsi, savedVersion: c.configVersion)
        }
        if let disks = d["disks"] as? [[String: Any]] {
            c.disks = disks.map(parseDisk)
        }
        if let targets = d["targets"] as? [[String: Any]] {
            c.targets = targets.map(parseTarget)
        }
        return c
    }

    private static func parseIscsi(_ d: [String: Any]) -> IscsiSection {
        var c = IscsiSection()
        if let v = d["portal"]          as? [String: Any] { c.portal          = parsePortal(v) }
        if let v = d["session"]         as? [String: Any] { c.session         = parseSession(v) }
        if let v = d["digest"]          as? [String: Any] { c.digest          = parseDigest(v) }
        if let v = d["errorRecovery"]   as? [String: Any] { c.errorRecovery   = parseErrorRecovery(v) }
        if let v = d["timers"]          as? [String: Any] { c.timers          = parseTimers(v) }
        if let v = d["auth"]            as? [String: Any] { c.auth            = parseAuth(v) }
        if let v = d["bonjour"]         as? [String: Any] { c.bonjour         = parseBonjour(v) }
        if let v = d["storageDefaults"] as? [String: Any] { c.storageDefaults = parseStorageDefaults(v) }
        return c
    }

    private static func parsePortal(_ d: [String: Any]) -> PortalSection {
        var c = PortalSection()
        c.listenPort        = uint16Value(d["listenPort"],        default: 3260)
        c.listenAddress     = stringValue(d["listenAddress"],     default: "0.0.0.0")
        c.autoStart         = boolValue  (d["autoStart"],         default: true)
        c.maxConnections    = intValue   (d["maxConnections"],    default: 128)
        c.maxSessions       = intValue   (d["maxSessions"],       default: 128)
        c.refreshIntervalMs = intValue   (d["refreshIntervalMs"], default: 1000)
        return c
    }

    private static func parseSession(_ d: [String: Any]) -> SessionSection {
        var c = SessionSection()
        c.maxRecvDataSegmentLength = uint32Value(d["maxRecvDataSegmentLength"], default: 1048576)
        c.maxBurstLength           = uint32Value(d["maxBurstLength"],           default: 1048576)
        c.firstBurstLength         = uint32Value(d["firstBurstLength"],         default: 262144)
        c.initialR2T               = boolValue  (d["initialR2T"],               default: false)
        c.immediateData            = boolValue  (d["immediateData"],            default: true)
        c.maxOutstandingR2T        = intValue   (d["maxOutstandingR2T"],        default: 64)
        c.maxConnPerSession        = intValue   (d["maxConnPerSession"],        default: 1)
        c.commandWindowSize        = intValue   (d["commandWindowSize"],        default: 64)
        c.dataPDUInOrder           = boolValue  (d["dataPDUInOrder"],           default: true)
        c.dataSequenceInOrder      = boolValue  (d["dataSequenceInOrder"],      default: true)
        return c
    }

    private static func parseDigest(_ d: [String: Any]) -> DigestSection {
        var c = DigestSection()
        c.headerDigest = boolValue(d["headerDigest"], default: true)
        c.dataDigest   = boolValue(d["dataDigest"],   default: false)
        return c
    }

    private static func parseErrorRecovery(_ d: [String: Any]) -> ErrorRecoverySection {
        var c = ErrorRecoverySection()
        c.errorRecoveryLevel = intValue(d["errorRecoveryLevel"], default: 0)
        c.defaultTime2Wait   = intValue(d["defaultTime2Wait"],   default: 2)
        c.defaultTime2Retain = intValue(d["defaultTime2Retain"], default: 0)
        return c
    }

    private static func parseTimers(_ d: [String: Any]) -> TimerSection {
        var c = TimerSection()
        c.nopInterval   = intValue(d["nopInterval"],   default: 30)
        c.nopTimeout    = intValue(d["nopTimeout"],    default: 30)
        c.loginTimeout  = intValue(d["loginTimeout"],  default: 30)
        c.logoutTimeout = intValue(d["logoutTimeout"], default: 15)
        return c
    }

    private static func parseAuth(_ d: [String: Any]) -> AuthSection {
        var c = AuthSection()
        c.chapRequired      = boolValue(d["chapRequired"],      default: false)
        c.mutualChapEnabled = boolValue(d["mutualChapEnabled"], default: false)
        return c
    }

    private static func parseBonjour(_ d: [String: Any]) -> BonjourSection {
        var c = BonjourSection()
        c.enabled       = boolValue(d["enabled"],              default: true)
        c.servicePrefix = stringValue(d["servicePrefix"],      default: "iSCSI Target")
        return c
    }

    private static func parseStorageDefaults(_ d: [String: Any]) -> StorageDefaultsSection {
        var c = StorageDefaultsSection()
        c.defaultVirtualDiskPath = stringValue(d["defaultVirtualDiskPath"], default: defaultVirtualDiskPath())
        c.defaultDiskSizeMB      = uint64Value(d["defaultDiskSizeMB"],      default: 256)
        c.defaultVendorId        = stringValue(d["defaultVendorId"],        default: "HPiSCSI")
        c.defaultProductId       = stringValue(d["defaultProductId"],       default: "iSCSI Device")
        return c
    }

    private static func parseDisk(_ d: [String: Any]) -> DiskSection {
        var c = DiskSection()
        c.diskId       = stringValue(d["diskId"],       default: "")
        c.type         = intValue   (d["type"],         default: 0)
        c.filePath     = stringValue(d["filePath"],     default: "")
        c.sizeBytes    = uint64Value(d["sizeBytes"],    default: 0)
        c.blockSize    = uint32Value(d["blockSize"],    default: 512)
        c.alias        = stringValue(d["alias"],        default: "")
        c.serialNumber = stringValue(d["serialNumber"], default: "")
        return c
    }

    private static func parseLun(_ d: [String: Any]) -> LunSection {
        var c = LunSection()
        c.lunId    = uint64Value(d["lunId"],    default: 0)
        c.diskId   = stringValue(d["diskId"],   default: "")
        c.readOnly = boolValue  (d["readOnly"], default: false)
        c.alias    = stringValue(d["alias"],    default: "")
        c.online   = boolValue  (d["online"],   default: true)
        return c
    }

    private static func parseTargetAuth(_ d: [String: Any]) -> TargetAuthSection {
        var c = TargetAuthSection()
        c.chapRequired        = boolValue  (d["chapRequired"],        default: false)
        c.chapUsername        = stringValue(d["chapUsername"],        default: "")
        c.chapSecret          = base64Decode(d["chapSecret"] as? String)
        c.mutualChapEnabled   = boolValue  (d["mutualChapEnabled"],   default: false)
        c.mutualChapUsername  = stringValue(d["mutualChapUsername"],  default: "")
        c.mutualChapSecret    = base64Decode(d["mutualChapSecret"] as? String)
        return c
    }

    private static func parseTarget(_ d: [String: Any]) -> TargetSection {
        var c = TargetSection()
        c.targetName    = stringValue(d["targetName"],    default: "")
        c.alias         = stringValue(d["alias"],         default: "")
        c.enabled       = boolValue  (d["enabled"],       default: true)
        c.listenAddress = stringValue(d["listenAddress"], default: "0.0.0.0")
        c.listenPort    = uint16Value(d["listenPort"],    default: 3260)
        if let a = d["auth"] as? [String: Any] {
            c.auth = parseTargetAuth(a)
        }
        if let luns = d["luns"] as? [[String: Any]] {
            c.luns = luns.map(parseLun)
        }
        return c
    }

    // MARK: - Version upgrade rules (match target/src/config/iscsi_config.cpp defaults)

    private static func applyVersionUpgrades(to cfg: inout IscsiSection, savedVersion: Int) {
        if savedVersion < 2 {
            if cfg.session.maxRecvDataSegmentLength == 262144 { cfg.session.maxRecvDataSegmentLength = 1048576 }
            if cfg.session.maxBurstLength == 262144 { cfg.session.maxBurstLength = 1048576 }
            if cfg.session.firstBurstLength == 65536 { cfg.session.firstBurstLength = 262144 }
            if cfg.portal.maxConnections == 16 { cfg.portal.maxConnections = 128 }
            if cfg.portal.maxSessions == 64 { cfg.portal.maxSessions = 128 }
        }
        if savedVersion < 3 {
            cfg.session.immediateData = true
            cfg.session.initialR2T = false
            if cfg.session.maxOutstandingR2T <= 4 { cfg.session.maxOutstandingR2T = 64 }
            if cfg.session.maxRecvDataSegmentLength > 1048576 { cfg.session.maxRecvDataSegmentLength = 1048576 }
            if cfg.session.maxBurstLength > 1048576 { cfg.session.maxBurstLength = 1048576 }
        }
    }

    // MARK: - Value accessors

    private static func defaultVirtualDiskPath() -> String {
        // Uses the fileprivate `realHomeDirectory` declared near the top of
        // this file (sandbox-safe: getpwuid-based), so the path matches the
        // C++ side's `platform::getDefaultDiskPath()`.
        return "\(realHomeDirectory)/Documents/swiftiscsi/virtual_disk"
    }

    private static func boolValue(_ v: Any?, default def: Bool) -> Bool {
        if let n = v as? NSNumber { return n.boolValue }
        if let b = v as? Bool { return b }
        return def
    }

    private static func intValue(_ v: Any?, default def: Int) -> Int {
        if let n = v as? NSNumber { return n.intValue }
        return def
    }

    private static func uint16Value(_ v: Any?, default def: UInt16) -> UInt16 {
        if let n = v as? NSNumber { return UInt16(truncatingIfNeeded: n.intValue) }
        return def
    }

    private static func uint32Value(_ v: Any?, default def: UInt32) -> UInt32 {
        if let n = v as? NSNumber { return n.uint32Value }
        return def
    }

    private static func uint64Value(_ v: Any?, default def: UInt64) -> UInt64 {
        if let n = v as? NSNumber { return n.uint64Value }
        return def
    }

    private static func stringValue(_ v: Any?, default def: String) -> String {
        (v as? String) ?? def
    }

    private static func base64Encode(_ plain: String) -> String {
        Data(plain.utf8).base64EncodedString()
    }

    private static func base64Decode(_ b64: String?) -> String {
        guard let b64,
              let data = Data(base64Encoded: b64),
              let decoded = String(data: data, encoding: .utf8)
        else { return "" }
        return decoded
    }
}
