import SwiftUI
import AppKit

final class MainWindowCloseDelegate: NSObject, NSWindowDelegate {
    func windowShouldClose(_ sender: NSWindow) -> Bool {
        sender.miniaturize(nil)
        return false
    }
}

struct WindowAccessor: NSViewRepresentable {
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

final class CetusISCSIMenuController: NSObject, NSApplicationDelegate {
    weak var viewModel: TargetViewModel?
    private let mainWindowCloseDelegate = MainWindowCloseDelegate()

    func applicationDidFinishLaunching(_ notification: Notification) {
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool {
        false
    }

    func configureMainWindow(_ window: NSWindow) {
        window.identifier = NSUserInterfaceItemIdentifier("CetusISCSIMainWindow")
        if window.delegate !== mainWindowCloseDelegate {
            window.delegate = mainWindowCloseDelegate
        }
    }


    @objc func showAboutPanel() {
        // Read version from bundle (falls back to hardcoded if missing)
        let version = Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? "0.3.0"
        let build = Bundle.main.object(forInfoDictionaryKey: "CFBundleVersion") as? String ?? "1"

        var options: [NSApplication.AboutPanelOptionKey: Any] = [
            .applicationName: "Cetus iSCSI Target",
            .applicationVersion: version,
            .version: build,
        ]

        // Load license text from bundled license.txt with styled formatting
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

    @objc func openPreferences() {
        viewModel?.showSettingsSheet = true
    }
}

@main
struct CetusISCSITargetApp: App {
    @NSApplicationDelegateAdaptor(CetusISCSIMenuController.self) private var menuController
    @StateObject private var viewModel = TargetViewModel()

    var body: some Scene {
        Window("Cetus iSCSI Target v0.3.0", id: "main") {
            ZStack {
                ContentView()
                    .environmentObject(viewModel)
                    .frame(minWidth: 860, minHeight: 540)
                    .onAppear {
                        menuController.viewModel = viewModel
                    }

                WindowAccessor { window in
                    menuController.configureMainWindow(window)
                }
                .frame(width: 0, height: 0)
            }
        }
        .defaultSize(width: 1197, height: 757)
        .commands {
            CetusStandardCommands(appName: "Cetus iSCSI Target",
                                  about: { menuController.showAboutPanel() },
                                  settings: { menuController.openPreferences() })
        }
    }
}
