import SwiftUI

struct DiscoverDialogState {
    var host: String = ""
    var port: String = "3260"
    var chapEnabled = false
    var chapUsername = ""
    var chapSecret = ""
}

struct DiscoverDialogView: View {
    @EnvironmentObject var controller: MainWindowController
    @Binding var isPresented: Bool
    @State private var state = DiscoverDialogState()

    var body: some View {
        let trimmedHost = state.host.trimmingCharacters(in: .whitespacesAndNewlines)
        let isValidHost = cetusiscsiIsValidIPAddress(trimmedHost)

        VStack(alignment: .leading, spacing: 14) {
            GroupBox("Portal Address") {
                Grid(alignment: .leading, horizontalSpacing: 10, verticalSpacing: 8) {
                    GridRow {
                        Text("Host:")
                        TextField("IPv4 or IPv6 address", text: $state.host)
                    }
                    GridRow {
                        Text("Port:")
                        TextField("3260", text: $state.port)
                            .frame(width: 100)
                    }
                }
                .font(cetusiscsiUnifiedListFont)

                if !trimmedHost.isEmpty && !isValidHost {
                    Text("Enter a valid IPv4 or IPv6 address.")
                        .font(.caption)
                        .foregroundStyle(.red)
                }
            }

            GroupBox("CHAP Authentication") {
                VStack(alignment: .leading, spacing: 8) {
                    Toggle("Enable CHAP", isOn: $state.chapEnabled)
                    if state.chapEnabled {
                        TextField("CHAP username", text: $state.chapUsername)
                        SecureField("CHAP secret", text: $state.chapSecret)
                    }
                }
                .font(cetusiscsiUnifiedListFont)
            }

            HStack {
                Spacer()
                Button("Cancel") { isPresented = false }
                Button("Discover") {
                    controller.discoveryHost = state.host
                    controller.discoveryPortText = state.port
                    controller.chapEnabled = state.chapEnabled
                    controller.chapUsername = state.chapUsername
                    controller.chapSecret = state.chapSecret
                    controller.discoverTargets()
                    isPresented = false
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!isValidHost)
            }
        }
        .padding(14)
        .frame(minWidth: 420)
        .onAppear {
            state.host = controller.discoveryHost
            state.port = controller.discoveryPortText
            state.chapEnabled = controller.chapEnabled
            state.chapUsername = controller.chapUsername
            state.chapSecret = controller.chapSecret
        }
    }
}
