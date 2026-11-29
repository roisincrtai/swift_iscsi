import SwiftUI

struct AddTargetDialogState {
    var targetName: String = ""
    var portalAddress: String = "127.0.0.1"
    var portalPort: String = "3260"
    var autoConnect = false
}
import SwiftUI

struct AddTargetDialogView: View {
    @EnvironmentObject var controller: MainWindowController
    @Binding var isPresented: Bool
    @State private var state = AddTargetDialogState()

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Grid(alignment: .leading, horizontalSpacing: 12, verticalSpacing: 8) {
                GridRow {
                    Text("Target IQN:")
                    TextField("iqn.2026-03.com.example:target", text: $state.targetName)
                }
                GridRow {
                    Text("Portal Address:")
                    TextField("127.0.0.1", text: $state.portalAddress)
                }
                GridRow {
                    Text("Portal Port:")
                    TextField("3260", text: $state.portalPort)
                        .frame(width: 90)
                }
            }
            .font(swiftiscsiUnifiedListFont)

            Toggle("Auto connect", isOn: $state.autoConnect)
                .font(swiftiscsiUnifiedListFont)

            HStack {
                Spacer()
                Button("Cancel") { isPresented = false }
                Button("Add") {
                    let host = state.portalAddress.trimmingCharacters(in: .whitespacesAndNewlines)
                    let iqn = state.targetName.trimmingCharacters(in: .whitespacesAndNewlines)
                    let port = UInt16(state.portalPort) ?? 3260
                    let id = "\(iqn)|\(host)|\(port)"

                    if !controller.discoveredTargets.contains(where: { $0.id == id }) {
                        controller.discoveredTargets.append(
                            InitiatorDiscoveredTarget(
                                id: id,
                                targetName: iqn,
                                portalAddress: host,
                                portalPort: port,
                                portalGroup: ""
                            )
                        )
                    }

                    controller.selectedTreeItem = .discoveredTarget(id: id)
                    if state.autoConnect,
                       let target = controller.discoveredTargets.first(where: { $0.id == id }) {
                        controller.connect(target)
                    }
                    isPresented = false
                }
                .keyboardShortcut(.defaultAction)
                .disabled(
                    state.targetName.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty ||
                    state.portalAddress.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
                )
            }
        }
        .padding(14)
        .frame(minWidth: 470)
    }
}
