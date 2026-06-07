import SwiftUI
import AppKit
import Darwin   // for signal(), SIG_IGN, SIGINT, SIGTERM

final class InitiatorMainWindowCloseDelegate: NSObject, NSWindowDelegate {
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        sender.miniaturize(nil)
        return false
    }
}

struct InitiatorWindowAccessor: NSViewRepresentable {
    let onResolve: (NSWindow) -> Void

    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        DispatchQueue.main.async {
            if let window = view.window {
                onResolve(window)
            }
        }
        return view
    }

    func updateNSView(_ nsView: NSView, context: Context) {
        DispatchQueue.main.async {
            if let window = nsView.window {
                onResolve(window)
            }
        }
    }
}

final class SwiftISCSIInitiatorMenuController: NSObject, NSApplicationDelegate {
    weak var controller: MainWindowController?
    private let mainWindowCloseDelegate = InitiatorMainWindowCloseDelegate()
    private var configuredWindowNumbers: Set<Int> = []

    // 2026-04-25 — SIGINT/SIGTERM handlers (Option B+C in plan).
    // SwiftUI / NSApplication does NOT install a default trap for either
    // signal, so a Ctrl+C in the launching terminal (SIGINT) or a
    // `kill <pid>` from another shell (SIGTERM) would kill the process
    // before applicationWillTerminate runs — skipping iSCSI logout,
    // disconnect-all-targets, and DEXT-stop cleanup.
    //
    // We wire DispatchSourceSignal for both, ignore the default
    // disposition first (otherwise libc runs the default handler and
    // exits before DispatchSource gets a chance), then route into
    // NSApp.terminate(nil) on the main queue.  That flows through
    // applicationShouldTerminate → applicationWillTerminate exactly
    // as Cmd+Q does, so MainWindowController.onTerminate() runs and
    // performs the standard cleanup sequence.
    //
    // Held in instance properties to keep the dispatch sources alive
    // for the lifetime of the app — releasing them stops the handler.
    private var sigintSource: DispatchSourceSignal?
    private var sigtermSource: DispatchSourceSignal?

    func applicationDidFinishLaunching(_ notification: Notification) {
        installMainMenu()
        installSignalHandlers()
    }

    private func installSignalHandlers() {
        // Ignore the default disposition for SIGINT and SIGTERM so
        // DispatchSourceSignal can observe them.  Without SIG_IGN,
        // libc runs the default handler first (which terminates the
        // process immediately), and our setEventHandler block never
        // gets a chance to run.
        signal(SIGINT, SIG_IGN)
        signal(SIGTERM, SIG_IGN)

        let queue = DispatchQueue.main

        let sigint = DispatchSource.makeSignalSource(signal: SIGINT, queue: queue)
        sigint.setEventHandler {
            // Route through the standard AppKit terminate path so the
            // willTerminateNotification fires and onTerminate() runs.
            NSApplication.shared.terminate(nil)
        }
        sigint.resume()
        sigintSource = sigint

        let sigterm = DispatchSource.makeSignalSource(signal: SIGTERM, queue: queue)
        sigterm.setEventHandler {
            NSApplication.shared.terminate(nil)
        }
        sigterm.resume()
        sigtermSource = sigterm
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        false
    }

    func configureMainWindow(_ window: NSWindow) {
        if configuredWindowNumbers.contains(window.windowNumber) {
            return
        }
        configuredWindowNumbers.insert(window.windowNumber)

        window.identifier = NSUserInterfaceItemIdentifier("SwiftISCSIInitiatorMainWindow")
        window.styleMask.insert([.titled, .closable, .miniaturizable, .resizable])
        window.minSize = NSSize(width: 1100, height: 720)
        window.isMovable = true
        window.isMovableByWindowBackground = true
        window.level = .normal
        window.setFrameAutosaveName("SwiftISCSIInitiatorMainWindowFrame")
        if window.delegate !== mainWindowCloseDelegate {
            window.delegate = mainWindowCloseDelegate
        }
    }

    func installMainMenu() {
        let appName = "Swift iSCSI Initiator"

        let mainMenu = NSMenu(title: "MainMenu")
        let appMenuItem = NSMenuItem()
        mainMenu.addItem(appMenuItem)

        let appMenu = NSMenu(title: appName)

        let aboutItem = NSMenuItem(
            title: "About \(appName)",
            action: #selector(showAboutPanel),
            keyEquivalent: ""
        )
        aboutItem.target = self
        appMenu.addItem(aboutItem)

        let preferencesItem = NSMenuItem(
            title: "Preferences...",
            action: #selector(openPreferences),
            keyEquivalent: ","
        )
        preferencesItem.target = self
        appMenu.addItem(preferencesItem)

        appMenuItem.submenu = appMenu
        NSApplication.shared.mainMenu = mainMenu
    }

    @objc private func showAboutPanel() {
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.3.0"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "1"

        var options: [NSApplication.AboutPanelOptionKey: Any] = [
            .applicationName: "Swift iSCSI Initiator",
            .applicationVersion: version,
            .version: build,
        ]

        if let licenseURL = Bundle.main.url(forResource: "license", withExtension: "txt"),
           let licenseText = try? String(contentsOf: licenseURL, encoding: .utf8),
           !licenseText.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty {
            let paragraphStyle = NSMutableParagraphStyle()
            paragraphStyle.alignment = .center
            paragraphStyle.lineSpacing = 2

            let attributes: [NSAttributedString.Key: Any] = [
                .font: NSFont.systemFont(ofSize: 10),
                .foregroundColor: NSColor.secondaryLabelColor,
                .paragraphStyle: paragraphStyle,
            ]

            options[.credits] = NSAttributedString(string: licenseText, attributes: attributes)
        }

        NSApplication.shared.orderFrontStandardAboutPanel(options: options)
        NSApplication.shared.activate(ignoringOtherApps: true)
    }

    @objc private func openPreferences() {
        controller?.showSettingsSheet = true
    }
}

@main
struct SwiftISCSIInitiatorApp: App {
    @NSApplicationDelegateAdaptor(SwiftISCSIInitiatorMenuController.self) private var menuController
    @StateObject private var controller = MainWindowController()

    var body: some Scene {
        Window("Swift iSCSI Initiator v0.3.0", id: "main") {
            ZStack {
                MainWindowView()
                    .environmentObject(controller)
                    .frame(minWidth: 1100, minHeight: 720)
                    .onAppear {
                        menuController.controller = controller
                        menuController.installMainMenu()
                        controller.onAppear()
                    }
                    .onReceive(NotificationCenter.default.publisher(for: NSApplication.willTerminateNotification)) { _ in
                        controller.onTerminate()
                    }

                InitiatorWindowAccessor { window in
                    menuController.configureMainWindow(window)
                }
                .frame(width: 0, height: 0)
            }
        }
        .defaultSize(width: 1200, height: 780)
        .windowResizability(.contentMinSize)
    }
}
