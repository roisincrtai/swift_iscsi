import AppKit
import Darwin
import Foundation
import IOKit
import SystemExtensions

private enum DextOperation {
    case none
    case install
    case uninstall
}

private func runOnMainSync<T>(_ work: () -> T) -> T {
    if Thread.isMainThread {
        return work()
    }
    return DispatchQueue.main.sync(execute: work)
}

private func runOnMainAsync(_ work: @escaping () -> Void) {
    if Thread.isMainThread {
        work()
    } else {
        DispatchQueue.main.async(execute: work)
    }
}

private func detectDextBundleIdentifier() -> String {
    let mainBundle = Bundle.main
    let sysextURL = mainBundle.bundleURL
        .appendingPathComponent("Contents/Library/SystemExtensions", isDirectory: true)

    if let entries = try? FileManager.default.contentsOfDirectory(at: sysextURL,
                                                                  includingPropertiesForKeys: nil,
                                                                  options: [.skipsHiddenFiles]) {
        for entry in entries where entry.pathExtension == "dext" {
            if let bundle = Bundle(url: entry), let bundleID = bundle.bundleIdentifier, !bundleID.isEmpty {
                return bundleID
            }

            let derived = entry.deletingPathExtension().lastPathComponent
            if !derived.isEmpty {
                return derived
            }
        }
    }

    if let appBundleID = mainBundle.bundleIdentifier, !appBundleID.isEmpty {
        return "\(appBundleID).dext.vhba"
    }

    return "com.cetuslab.cetusiscsi.initiator.dext.vhba"
}

private func isDextLoadedService() -> Bool {
    let service = IOServiceGetMatchingService(kIOMainPortDefault, IOServiceNameMatching("CetusISCSIDextVHBA"))
    if service == IO_OBJECT_NULL {
        return false
    }
    IOObjectRelease(service)
    return true
}

public final class DextLoader: NSObject, OSSystemExtensionRequestDelegate {
    public typealias ErrorHandler = (String) -> Void

    public var onInstalled: (() -> Void)?
    public var onUninstalled: (() -> Void)?
    public var onInstallFailed: ErrorHandler?
    public var onNeedsUserApproval: (() -> Void)?

    private let lock = NSLock()
    private var pendingOperation: DextOperation = .none
    private let dextBundleID: String

    public override init() {
        self.dextBundleID = detectDextBundleIdentifier()
        super.init()
    }

    public static func bundleIdentifier() -> String {
        return detectDextBundleIdentifier()
    }

    public func bundleIdentifier() -> String {
        return dextBundleID
    }

    public func isDextLoaded() -> Bool {
        return isDextLoadedService()
    }

    private func beginOperation(_ operation: DextOperation) -> Bool {
        lock.lock()
        defer { lock.unlock() }
        if pendingOperation != .none {
            return false
        }
        pendingOperation = operation
        return true
    }

    public func installDext() {
        runOnMainAsync { [weak self] in
            guard let self else { return }

            if !self.beginOperation(.install) {
                self.onInstallFailed?("Another driver operation is already in progress")
                return
            }

            let request = OSSystemExtensionRequest.activationRequest(
                forExtensionWithIdentifier: self.dextBundleID,
                queue: .main
            )
            request.delegate = self
            OSSystemExtensionManager.shared.submitRequest(request)
        }
    }

    public func uninstallDext() {
        runOnMainAsync { [weak self] in
            guard let self else { return }

            if !self.beginOperation(.uninstall) {
                self.onInstallFailed?("Another driver operation is already in progress")
                return
            }

            let request = OSSystemExtensionRequest.deactivationRequest(
                forExtensionWithIdentifier: self.dextBundleID,
                queue: .main
            )
            request.delegate = self
            OSSystemExtensionManager.shared.submitRequest(request)
        }
    }

    /// Set when an activation found the same driver version already
    /// active and cancelled the replacement: the request then fails with
    /// "request canceled", which means "up to date".
    private var cancelledAsUpToDate = false

    public func request(_ request: OSSystemExtensionRequest,
                        actionForReplacingExtension existing: OSSystemExtensionProperties,
                        withExtension ext: OSSystemExtensionProperties) -> OSSystemExtensionRequest.ReplacementAction {
        // Replacing a driver with the same version tears down the running
        // one (and its disks) for nothing, and can leave it half-replaced.
        if existing.bundleVersion == ext.bundleVersion,
           existing.bundleShortVersion == ext.bundleShortVersion {
            lock.lock(); cancelledAsUpToDate = true; lock.unlock()
            return .cancel
        }
        return .replace
    }

    public func request(_ request: OSSystemExtensionRequest, didFinishWithResult result: OSSystemExtensionRequest.Result) {
        var operation: DextOperation = .none
        lock.lock()
        operation = pendingOperation
        pendingOperation = .none
        lock.unlock()

        switch operation {
        case .install:
            onInstalled?()
        case .uninstall:
            onUninstalled?()
        case .none:
            break
        }
    }

    public func request(_ request: OSSystemExtensionRequest, didFailWithError error: Error) {
        lock.lock()
        let operation = pendingOperation
        let upToDate = cancelledAsUpToDate
        pendingOperation = .none
        cancelledAsUpToDate = false
        lock.unlock()

        if upToDate, operation == .install,
           (error as NSError).domain == OSSystemExtensionErrorDomain,
           (error as NSError).code == OSSystemExtensionError.requestCanceled.rawValue {
            onInstalled?()          // the same version is already active
            return
        }
        onInstallFailed?(error.localizedDescription)
    }

    public func requestNeedsUserApproval(_ request: OSSystemExtensionRequest) {
        onNeedsUserApproval?()
    }
}

private func appBundleURL() -> URL {
    let bundleURL = Bundle.main.bundleURL.standardizedFileURL
    if bundleURL.pathExtension == "app" {
        return bundleURL
    }

    if let executableURL = Bundle.main.executableURL {
        return executableURL
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .deletingLastPathComponent()
            .standardizedFileURL
    }

    return bundleURL
}

private func appBundleName() -> String {
    let name = appBundleURL().lastPathComponent
    if !name.isEmpty {
        return name
    }
    return "Cetus iSCSI Initiator.app"
}

private func appContainsDext() -> Bool {
    let sysextURL = appBundleURL().appendingPathComponent("Contents/Library/SystemExtensions", isDirectory: true)
    guard let entries = try? FileManager.default.contentsOfDirectory(at: sysextURL,
                                                                     includingPropertiesForKeys: nil,
                                                                     options: [.skipsHiddenFiles]) else {
        return false
    }

    return entries.contains { $0.pathExtension == "dext" }
}

private func appInApplications() -> Bool {
    let path = appBundleURL().path
    let homeApplications = (NSHomeDirectory() as NSString).appendingPathComponent("Applications")
    return path.hasPrefix("/Applications/") || path.hasPrefix(homeApplications + "/")
}

private func runCommand(arguments: [String], timeout: TimeInterval) -> String? {
    let process = Process()
    process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
    process.arguments = arguments

    let pipe = Pipe()
    process.standardOutput = pipe
    process.standardError = pipe

    do {
        try process.run()
    } catch {
        return nil
    }

    let deadline = Date().addingTimeInterval(timeout)
    while process.isRunning && Date() < deadline {
        Thread.sleep(forTimeInterval: 0.01)
    }

    if process.isRunning {
        process.terminate()
        return nil
    }

    let data = pipe.fileHandleForReading.readDataToEndOfFile()
    return String(data: data, encoding: .utf8)
}

private func developerModeEnabled() -> Bool {
    guard let output = runCommand(arguments: ["systemextensionsctl", "developer", "status"], timeout: 3.0) else {
        return false
    }
    return output.range(of: "enabled", options: .caseInsensitive) != nil
}

private func relocationNeeded() -> Bool {
    if !appContainsDext() {
        return false
    }
    if appInApplications() {
        return false
    }
    if developerModeEnabled() {
        return false
    }
    return true
}

private func relocationDestinationPath() -> String {
    return "/Applications/\(appBundleName())"
}

private func runPrivilegedScript(_ script: String) -> Bool {
    guard let appleScript = NSAppleScript(source: script) else {
        return false
    }

    var scriptError: NSDictionary?
    _ = appleScript.executeAndReturnError(&scriptError)
    return scriptError == nil
}

private func shellEscaped(_ path: String) -> String {
    return path.replacingOccurrences(of: "'", with: "'\"'\"'")
}

public enum AppRelocator {
    public static func needsRelocation() -> Bool {
        return relocationNeeded()
    }

    public static func isInApplications() -> Bool {
        return appInApplications()
    }

    public static func isDeveloperModeActive() -> Bool {
        return developerModeEnabled()
    }

    public static func destinationPath() -> String {
        return relocationDestinationPath()
    }

    @discardableResult
    public static func offerRelocation() -> Bool {
        return runOnMainSync {
            let srcPath = appBundleURL().path
            let dstPath = relocationDestinationPath()

            let alert = NSAlert()
            alert.alertStyle = .informational
            alert.messageText = "Move to Applications?"
            alert.informativeText =
                """
                Cetus iSCSI Initiator needs to be in /Applications to install the DriverKit extension (DEXT).

                This is a macOS security requirement for system extensions.
                """
            alert.addButton(withTitle: "Move to Applications")
            alert.addButton(withTitle: "Skip")

            let response = alert.runModal()
            if response != .alertFirstButtonReturn {
                return false
            }

            let fileManager = FileManager.default
            if fileManager.fileExists(atPath: dstPath) {
                do {
                    try fileManager.removeItem(atPath: dstPath)
                } catch {
                    let script = "do shell script \"rm -rf '\(shellEscaped(dstPath))'\" with administrator privileges"
                    if !runPrivilegedScript(script) {
                        return false
                    }
                }
            }

            do {
                try fileManager.copyItem(atPath: srcPath, toPath: dstPath)
            } catch {
                let script = "do shell script \"cp -pR '\(shellEscaped(srcPath))' '\(shellEscaped(dstPath))'\" with administrator privileges"
                if !runPrivilegedScript(script) {
                    return false
                }
            }

            _ = runPrivilegedScript("do shell script \"xattr -cr '\(shellEscaped(dstPath))'\" with administrator privileges")

            let dstURL = URL(fileURLWithPath: dstPath)
            let config = NSWorkspace.OpenConfiguration()
            config.createsNewApplicationInstance = true
            NSWorkspace.shared.openApplication(at: dstURL, configuration: config) { _, _ in }

            DispatchQueue.main.async {
                if let app = NSApp {
                    app.terminate(nil)
                } else {
                    Darwin.exit(0)
                }
            }

            return true
        }
    }
}
