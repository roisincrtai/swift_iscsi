import SwiftUI
#if canImport(AppKit)
import AppKit
#endif

// ============================================================================
// BonjourNodeView — sidebar subtree for the "Bonjour" branch in the
// MainWindow tree.  Renders the live list from BonjourBrowser and
// greys-out / hides entries whose IQN is already present in
// MainWindowController.discoveredTargets (already-discovered targets are
// skipped).
//
// Hierarchy:
//   Bonjour             (.bonjour)
//     ├─ <instance>     (.bonjourTarget(id:))
//     ├─ <instance>     (.bonjourTarget(id:))
//     └─ …
//
// Interaction:
//   • single click in the sidebar         → select, show detail pane
//   • double click                        → Discover immediately
//   • right click / secondary tap         → context menu with Discover,
//                                           Show Details, Copy Endpoint,
//                                           Copy IQN
//   The overview table shares the same right-click menu via
//   `bonjourRowMenu(for:controller:)` below.
// ============================================================================

// Shared right-click menu for any Bonjour row (sidebar + overview table).
// Factored out so both call sites stay in sync.
@ViewBuilder
fileprivate func bonjourRowMenu(for t: BonjourTarget,
                                controller: MainWindowController) -> some View {
    let alreadyDiscovered = controller.discoveredTargets
        .contains(where: { $0.targetName == t.iqn })

    Button {
        controller.discoverFromBonjour(t)
    } label: {
        Label("Discover", systemImage: "scope")
    }
    .disabled(controller.isBusy || alreadyDiscovered)

    Button {
        controller.selectedTreeItem = .bonjourTarget(id: t.id)
    } label: {
        Label("Show Details", systemImage: "info.circle")
    }

    Divider()

    Button {
#if canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(t.endpoint, forType: .string)
#endif
    } label: {
        Label("Copy Endpoint (\(t.endpoint))", systemImage: "doc.on.doc")
    }

    Button {
#if canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(t.iqn, forType: .string)
#endif
    } label: {
        Label("Copy IQN", systemImage: "doc.on.doc")
    }
    .disabled(t.iqn.isEmpty)

    if alreadyDiscovered {
        Divider()
        Text("Already discovered").foregroundStyle(.secondary)
    }
}

struct BonjourSidebarSubtree: View {
    @EnvironmentObject var controller: MainWindowController
    @ObservedObject var browser: BonjourBrowser

    var body: some View {
        DisclosureGroup(isExpanded: $controller.bonjourNodeExpanded) {
            if browser.targets.isEmpty {
                Label(browser.statusMessage, systemImage: "ellipsis.circle")
                    .foregroundStyle(.secondary)
                    .font(cetusiscsiUnifiedListFont)
            } else {
                ForEach(visibleTargets) { t in
                    // Single-click selection + double-click Discover.
                    // SwiftUI's `.onTapGesture(count: 2)` defers the
                    // first click while it waits to see if a second
                    // arrives, which prevents `List(selection:)` from
                    // ever receiving the click as a selection event —
                    // rows can't be highlighted on single click.  We
                    // use `BonjourDoubleClickCatcher` instead: an
                    // AppKit NSEvent monitor that observes
                    // `clickCount == 2` events without consuming them,
                    // so the underlying List selection still receives
                    // every click as expected.
                    Label {
                        VStack(alignment: .leading, spacing: 1) {
                            Text(t.displayLabel)
                            Text(t.endpoint)
                                .font(.caption)
                                .foregroundStyle(.secondary)
                        }
                    } icon: {
                        Image(systemName: t.authRequired ? "lock.badge.person.crop" : "dot.radiowaves.left.and.right")
                    }
                    .tag(MainWindowTreeItem.bonjourTarget(id: t.id))
                    .background(
                        BonjourDoubleClickCatcher {
                            controller.discoverFromBonjour(t)
                        }
                    )
                    .contextMenu {
                        bonjourRowMenu(for: t, controller: controller)
                    }
                }
            }
        } label: {
            HStack(spacing: 4) {
                Label("Bonjour", systemImage: "antenna.radiowaves.left.and.right")
                if !visibleTargets.isEmpty {
                    Text("(\(visibleTargets.count))")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                }
            }
            .tag(MainWindowTreeItem.bonjour)
            .contextMenu {
                Button("Refresh Bonjour browsing") { controller.bonjourBrowser.restart() }
                Divider()
                if controller.bonjourEnabled {
                    Button("Disable Bonjour browsing") { controller.setBonjourEnabled(false) }
                } else {
                    Button("Enable Bonjour browsing") { controller.setBonjourEnabled(true) }
                }
            }
        }
    }

    // Dedup at the view layer so the browser's internal list stays
    // stable; already-discovered IQNs are hidden from the Bonjour
    // node.
    private var visibleTargets: [BonjourTarget] {
        let discovered = Set(controller.discoveredTargets.map(\.targetName))
        return browser.targets.filter { discovered.contains($0.iqn) == false }
    }
}

private extension BonjourTarget {
    /// Prefer a human alias when the target advertises one, otherwise
    /// fall back to the service instance name.
    var displayLabel: String {
        alias.isEmpty ? instanceName : "\(alias) (\(instanceName))"
    }
}

// ----------------------------------------------------------------------------
// Detail pane — shown when the user selects a specific .bonjourTarget(id:).
// Surfaces every TXT field and a one-click "Discover" button that seeds the
// DiscoverDialogView with host / port / auth from the Bonjour record.
// ----------------------------------------------------------------------------

struct BonjourTargetDetailView: View {
    @EnvironmentObject var controller: MainWindowController
    @ObservedObject var browser: BonjourBrowser
    let targetId: String

    var body: some View {
        if let target = browser.targets.first(where: { $0.id == targetId }) {
            Form {
                Section("Bonjour Service") {
                    Text("Instance: \(target.instanceName)")
                    if !target.alias.isEmpty {
                        Text("Alias: \(target.alias)")
                    }
                    Text("Interface Index: \(target.interfaceIndex)")
                }

                Section("Endpoint") {
                    Text("Host: \(target.host)")
                    Text("Port: \(target.port)")
                    Text("TPGT: \(target.tpgt)")
                }

                Section("Target") {
                    Text("IQN: \(target.iqn)")
                    Text("Authentication: \(target.authRequired ? "CHAP required" : "None")")
                    if controller.discoveredTargets.contains(where: { $0.targetName == target.iqn }) {
                        Label("Already discovered", systemImage: "checkmark.seal")
                            .foregroundStyle(.secondary)
                    }
                }

                Section("Actions") {
                    HStack {
                        Button("Discover via Bonjour") {
                            controller.discoverFromBonjour(target)
                        }
                        .disabled(controller.isBusy)

                        Button("Copy Endpoint") {
                            copyToClipboard(target.endpoint)
                        }
                    }
                }
            }
            .font(cetusiscsiUnifiedListFont)
            .formStyle(.grouped)
        } else {
            ContentUnavailableView(
                "Bonjour target unavailable",
                systemImage: "antenna.radiowaves.left.and.right.slash"
            )
        }
    }

    private func copyToClipboard(_ text: String) {
#if canImport(AppKit)
        NSPasteboard.general.clearContents()
        NSPasteboard.general.setString(text, forType: .string)
#endif
    }
}

// ----------------------------------------------------------------------------
// Overview pane — shown when the user selects the "Bonjour" parent node.
// Summarises browser state and lists each discovered instance as a clickable
// row that jumps the sidebar selection to the corresponding subtree item.
// ----------------------------------------------------------------------------

struct BonjourOverviewView: View {
    @EnvironmentObject var controller: MainWindowController
    @ObservedObject var browser: BonjourBrowser

    // Selection state for the overview table — required so the right-click
    // context menu can target a specific row (SwiftUI routes contextMenu
    // clicks through Table's selection system on macOS).
    @State private var tableSelection: Set<String> = []

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            GroupBox("Status") {
                HStack {
                    Image(systemName: browser.isBrowsing
                          ? "antenna.radiowaves.left.and.right"
                          : "antenna.radiowaves.left.and.right.slash")
                    Text(browser.statusMessage)
                    Spacer()
                    Toggle("Enabled", isOn: Binding(
                        get: { controller.bonjourEnabled },
                        set: { controller.setBonjourEnabled($0) }
                    ))
                    .toggleStyle(.switch)
                    .labelsHidden()
                }
                .font(cetusiscsiUnifiedListFont)
                .padding(6)
            }

            GroupBox("Discovered via mDNS") {
                if browser.targets.isEmpty {
                    Text(browser.isBrowsing ? "No _iscsi._tcp targets on the local network yet."
                                            : "Bonjour browsing is disabled.")
                        .foregroundStyle(.secondary)
                        .font(cetusiscsiUnifiedListFont)
                        .padding(6)
                } else {
                    Table(browser.targets, selection: $tableSelection) {
                        TableColumn("Name") { t in Text(t.instanceName) }
                        TableColumn("IQN")  { t in Text(t.iqn).font(.system(.body, design: .monospaced)) }
                        TableColumn("Endpoint") { t in Text(t.endpoint) }
                        TableColumn("Auth") { t in Text(t.authRequired ? "CHAP" : "none") }
                        TableColumn("Status") { t in
                            if controller.discoveredTargets.contains(where: { $0.targetName == t.iqn }) {
                                Label("Discovered", systemImage: "checkmark.seal")
                                    .foregroundStyle(.secondary)
                            } else {
                                Text("New")
                            }
                        }
                    }
                    .frame(minHeight: 180)
                    // Right-click → same Discover menu as the sidebar.
                    // Double-click (primaryAction) launches Discover directly.
                    .contextMenu(forSelectionType: String.self) { ids in
                        if let id = ids.first,
                           let t = browser.targets.first(where: { $0.id == id }) {
                            bonjourRowMenu(for: t, controller: controller)
                        }
                    } primaryAction: { ids in
                        if let id = ids.first,
                           let t = browser.targets.first(where: { $0.id == id }) {
                            controller.discoverFromBonjour(t)
                        }
                    }
                }
            }

            Spacer()
        }
    }
}

// ============================================================================
// BonjourDoubleClickCatcher — invisible AppKit overlay that fires `action`
// when the user double-clicks anywhere inside its bounds, WITHOUT consuming
// the event.  This is the only reliable way to retrofit double-click on a
// SwiftUI sidebar row whose single-click selection is owned by
// `List(selection:)`: any SwiftUI gesture (including `.onTapGesture(count:2)`
// and `.simultaneousGesture(TapGesture(count:2))`) defers the first click
// while it waits to see if a second one will arrive, which prevents the
// row from highlighting.  An `NSEvent` local monitor runs ahead of SwiftUI's
// dispatch and lets us peek at `clickCount` without interfering with the
// underlying selection path.
// ============================================================================
#if canImport(AppKit)
fileprivate struct BonjourDoubleClickCatcher: NSViewRepresentable {
    let action: () -> Void

    func makeNSView(context: Context) -> NSView {
        let v = MonitorView()
        v.action = action
        return v
    }

    func updateNSView(_ nsView: NSView, context: Context) {
        (nsView as? MonitorView)?.action = action
    }

    final class MonitorView: NSView {
        var action: (() -> Void)?
        private var monitor: Any?

        override var isFlipped: Bool { true }

        override func viewDidMoveToWindow() {
            super.viewDidMoveToWindow()
            removeMonitor()
            guard window != nil else { return }
            // Local monitor: receives left-mouse-down events delivered to
            // any window of this app.  We ONLY act when clickCount == 2
            // and the event point falls inside our own bounds.  We
            // always return the event unchanged — single clicks reach
            // List's selection logic exactly as they would without us.
            monitor = NSEvent.addLocalMonitorForEvents(matching: .leftMouseDown) { [weak self] event in
                guard let self,
                      event.clickCount == 2,
                      let win = self.window,
                      event.window === win else {
                    return event
                }
                let pointInWindow = event.locationInWindow
                let pointInView = self.convert(pointInWindow, from: nil)
                if self.bounds.contains(pointInView) {
                    // Defer to the next runloop turn so SwiftUI has
                    // already routed the underlying click for selection
                    // before Discover starts its (potentially slow) work.
                    DispatchQueue.main.async { [weak self] in
                        self?.action?()
                    }
                }
                return event
            }
        }

        deinit { removeMonitor() }

        private func removeMonitor() {
            if let m = monitor {
                NSEvent.removeMonitor(m)
                monitor = nil
            }
        }
    }
}
#else
fileprivate struct BonjourDoubleClickCatcher: View {
    let action: () -> Void
    var body: some View { Color.clear }   // no-op off macOS
}
#endif
