import SwiftUI

struct CreateTargetSheet: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss

    @State private var iqn: String = ""
    @State private var alias: String = ""
    @State private var listenAddress: String = "0.0.0.0"
    @State private var listenPort: String = "3260"
    @State private var chapRequired: Bool = false
    @State private var chapUsername: String = ""
    @State private var chapSecret: String = ""
    @State private var mutualChapEnabled: Bool = false
    @State private var mutualChapUsername: String = ""
    @State private var mutualChapSecret: String = ""

    var isValid: Bool {
        !iqn.trimmingCharacters(in: .whitespaces).isEmpty &&
            !listenAddress.trimmingCharacters(in: .whitespaces).isEmpty &&
            UInt16(listenPort) != nil &&
            (!chapRequired || (!chapUsername.isEmpty && !chapSecret.isEmpty))
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Form {
                Section("Target Information") {
                    LabeledContent("Target IQN") {
                        VStack(alignment: .leading, spacing: 2) {
                            HStack(spacing: 4) {
                                TextField("", text: $iqn)
                                    .textFieldStyle(.roundedBorder)
                                    .font(.system(.body, design: .monospaced))
                                Button("Generate") { generateIQN() }
                                    .frame(maxWidth: 80)
                            }
                            Text("e.g. iqn.2026-04.com.example:target-name")
                                .font(.caption)
                                .foregroundColor(.secondary)
                        }
                    }

                    LabeledContent("Alias") {
                        TextField("Optional friendly name", text: $alias)
                            .textFieldStyle(.roundedBorder)
                            .frame(maxWidth: .infinity)
                    }
                }

                Section("Portal") {
                    LabeledContent("Listen Address") {
                        TextField("0.0.0.0 = all interfaces", text: $listenAddress)
                            .textFieldStyle(.roundedBorder)
                            .frame(maxWidth: .infinity)
                    }

                    LabeledContent("Listen Port") {
                        TextField("3260", text: $listenPort)
                            .textFieldStyle(.roundedBorder)
                            .monospacedDigit()
                            .frame(width: 96)
                    }
                }

                Section("CHAP Authentication") {
                    Toggle("Require CHAP Authentication", isOn: $chapRequired)

                    if chapRequired {
                        LabeledContent("CHAP Username") {
                            TextField("Enter username", text: $chapUsername)
                                .textFieldStyle(.roundedBorder)
                                .frame(maxWidth: .infinity)
                        }

                        LabeledContent("CHAP Secret") {
                            SecureField("Enter secret (min 12 chars)", text: $chapSecret)
                                .textFieldStyle(.roundedBorder)
                                .frame(maxWidth: .infinity)
                        }

                        Toggle("Enable Mutual CHAP", isOn: $mutualChapEnabled)

                        if mutualChapEnabled {
                            LabeledContent("Mutual Username") {
                                TextField("Enter mutual CHAP username", text: $mutualChapUsername)
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: .infinity)
                            }

                            LabeledContent("Mutual Secret") {
                                SecureField("Enter mutual CHAP secret (min 12 chars)", text: $mutualChapSecret)
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: .infinity)
                            }
                        }
                    }
                }
            }

            HStack {
                Spacer()
                Button("Cancel") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("Add Target") {
                    viewModel.addTarget(
                        iqn: iqn,
                        alias: alias,
                        listenAddress: listenAddress,
                        listenPort: UInt16(listenPort) ?? 3260,
                        chapRequired: chapRequired,
                        chapUsername: chapUsername,
                        chapSecret: chapSecret,
                        mutualChapEnabled: mutualChapEnabled,
                        mutualChapUsername: mutualChapUsername,
                        mutualChapSecret: mutualChapSecret
                    )
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!isValid)
            }
        }
        .padding(20)
        .frame(minWidth: 560, idealWidth: 620, minHeight: 380)
        .onAppear { generateIQN() }
    }

    private func generateIQN() {
        let now = Date()

        let yearMonthFormatter = DateFormatter()
        yearMonthFormatter.dateFormat = "yyyy-MM"
        let yearMonth = yearMonthFormatter.string(from: now)

        let timestampFormatter = DateFormatter()
        timestampFormatter.dateFormat = "yyyyMMddHHmmss"
        let timestamp = timestampFormatter.string(from: now)

        let sanitizedHost = ProcessInfo.processInfo.hostName
            .lowercased()
            .replacingOccurrences(of: " ", with: "-")
            .components(separatedBy: CharacterSet.alphanumerics.union(CharacterSet(charactersIn: "-")).inverted)
            .joined()
            .trimmingCharacters(in: CharacterSet(charactersIn: "-"))

        let uniqueName = sanitizedHost.isEmpty ? "target-\(timestamp)" : "\(sanitizedHost)-\(timestamp)"
        iqn = "iqn.\(yearMonth).com.swiftiscsi:\(uniqueName)"
    }
}

#Preview {
    CreateTargetSheet()
        .environmentObject(TargetViewModel())
}
