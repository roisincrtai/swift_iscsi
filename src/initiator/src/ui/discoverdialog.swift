import SwiftUI

struct DiscoverDialogState {
    var host: String = ""
    var port: String = "3260"
    var chapEnabled = false
    var chapUsername = ""
    var chapSecret = ""
    var mutualChapEnabled = false
    var mutualChapUsername = ""
    var mutualChapSecret = ""

    /// CHAP needs a name and secret, and mutual CHAP a target secret.
    var credentialsComplete: Bool {
        guard chapEnabled else { return true }
        if chapUsername.isEmpty || chapSecret.isEmpty { return false }
        return !mutualChapEnabled || !mutualChapSecret.isEmpty
    }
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
                        Toggle("Mutual CHAP (the target proves its identity too)",
                               isOn: $state.mutualChapEnabled)
                        if state.mutualChapEnabled {
                            TextField("Target CHAP username (optional)", text: $state.mutualChapUsername)
                            SecureField("Target CHAP secret", text: $state.mutualChapSecret)
                        }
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
                    controller.mutualChapEnabled = state.chapEnabled && state.mutualChapEnabled
                    controller.mutualChapUsername = state.mutualChapUsername
                    controller.mutualChapSecret = state.mutualChapSecret
                    controller.discoverTargets()
                    isPresented = false
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!isValidHost || !state.credentialsComplete)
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
            state.mutualChapEnabled = controller.mutualChapEnabled
            state.mutualChapUsername = controller.mutualChapUsername
            state.mutualChapSecret = controller.mutualChapSecret
        }
    }
}
