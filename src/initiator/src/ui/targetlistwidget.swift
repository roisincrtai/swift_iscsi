import SwiftUI

enum TreeNodeType {
    case root
    case configuration
    /// "Virtual HBA" branch — driver lifecycle + live VHBA stats.
    /// Sibling of .configuration, distinct kind so callers that
    /// branch on node kind can react accordingly.
    case virtualHBA
    case targetsRoot
    case portal
    case target
    case session
    // Bonjour branch — mirrors the .bonjour / .bonjourTarget tree items so
    // callers that need to branch on the node *kind* (not identity) can do
    // so without switching on the full enum.
    case bonjour
    case bonjourTarget
}

extension MainWindowController {
    func selectedNodeType() -> TreeNodeType {
        switch selectedTreeItem ?? .root {
        case .root:
            return .root
        case .configuration:
            return .configuration
        case .virtualHBA:
            return .virtualHBA
        case .discoveredTargets:
            return .targetsRoot
        case .portal:
            return .portal
        case .discoveredTarget:
            return .target
        case .session:
            return .session
        case .protocolLog, .dashboard:
            return .root
        case .bonjour:
            return .bonjour
        case .bonjourTarget:
            return .bonjourTarget
        }
    }
}
import SwiftUI

struct TargetListWidgetView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        List(selection: $controller.selectedTreeItem) {
            DisclosureGroup(isExpanded: $controller.rootNodeExpanded) {
                Label("Configuration", systemImage: "gearshape")
                    .tag(MainWindowTreeItem.configuration)

                // Virtual HBA node — sibling of Configuration.  Houses
                // driver install / uninstall controls and live VHBA
                // statistics (rings, atomic counters).  Kept separate
                // from Configuration because these are lifecycle /
                // runtime controls, not persisted settings.
                Label("Virtual HBA", systemImage: "cpu")
                    .tag(MainWindowTreeItem.virtualHBA)

                // Bonjour node — inserted between Virtual HBA and
                // Discovered Targets.  It shows the published targets;
                // clicking one starts discovery without manual entry.
                BonjourSidebarSubtree(browser: controller.bonjourBrowser)

                DisclosureGroup(isExpanded: $controller.discoveredNodeExpanded) {
                    ForEach(controller.groupedPortals, id: \.self) { portal in
                        DisclosureGroup {
                            ForEach(controller.targets(for: portal)) { target in
                                Label(target.targetName, systemImage: "externaldrive")
                                    .tag(MainWindowTreeItem.discoveredTarget(id: target.id))
                            }
                        } label: {
                            Label(portal, systemImage: "network")
                                .tag(MainWindowTreeItem.portal(endpoint: portal))
                        }
                    }
                } label: {
                    Label("Discovered Targets", systemImage: "scope")
                        .tag(MainWindowTreeItem.discoveredTargets)
                }
            } label: {
                Label("iSCSI Initiator", systemImage: "externaldrive.connected.to.line.below")
                    .tag(MainWindowTreeItem.root)
            }
        }
        .listStyle(.sidebar)
        .font(cetusiscsiUnifiedListFont)
    }
}
