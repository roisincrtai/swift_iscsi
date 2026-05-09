import SwiftUI

struct SettingsView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    // Bind directly to the persistent AppConfig so toggle/prefix edits are
    // reflected anywhere else that's watching the same singleton.  We still
    // route writes through viewModel.setBonjour*() so the C++ publisher sees
    // the change and re-registers the DNS-SD refs.
    @ObservedObject private var config = AppConfig.shared
    @Environment(\.dismiss) var dismiss

    @State private var backgroundColor = Color(nsColor: .textBackgroundColor)
    @State private var traceColor = Color(nsColor: .secondaryLabelColor)
    @State private var debugColor = Color(nsColor: .systemBlue)
    @State private var infoColor = Color(nsColor: .labelColor)
    @State private var warningColor = Color(nsColor: .systemOrange)
    @State private var errorColor = Color(nsColor: .systemRed)

    // Local edit state for the Bonjour service prefix so typing doesn't
    // re-register the DNS-SD refs on every keystroke — we only push to the
    // publisher on commit (Return / focus-out / OK).
    @State private var bonjourPrefixDraft: String = ""
    @State private var bonjourActiveCountSnapshot: Int = 0

    var body: some View {
        VStack(spacing: 0) {
            // Title
            VStack(alignment: .leading, spacing: 0) {
                Text("Settings")
                    .font(.title2)
                    .fontWeight(.semibold)
                    .padding(20)
                Divider()
            }

            // Content
            ScrollView {
                VStack(alignment: .leading, spacing: 20) {
                    GroupBox("Bonjour Discovery") {
                        bonjourSection
                            .padding(12)
                    }

                    GroupBox("Log Colors") {
                        VStack(alignment: .leading, spacing: 12) {
                            colorPickerRow("Background:", color: $backgroundColor)
                            colorPickerRow("Trace:", color: $traceColor)
                            colorPickerRow("Debug:", color: $debugColor)
                            colorPickerRow("Info:", color: $infoColor)
                            colorPickerRow("Warning:", color: $warningColor)
                            colorPickerRow("Error:", color: $errorColor)
                        }
                        .padding(12)
                    }

                    GroupBox("Preview") {
                        previewContent
                            .padding(12)
                    }
                }
                .padding(16)
            }

            Divider()

            // Bottom buttons
            HStack(spacing: 12) {
                Button(action: resetToDefaults) {
                    Text("Reset to Defaults")
                }
                .keyboardShortcut(KeyEquivalent("r"), modifiers: .option)

                Spacer()

                Button(action: { dismiss() }) {
                    Text("Cancel")
                }
                .keyboardShortcut(.cancelAction)

                Button(action: { dismiss() }) {
                    Text("OK")
                }
                .keyboardShortcut(.defaultAction)
            }
            .padding(16)
        }
        .frame(minWidth: 520, minHeight: 600)
        .onAppear {
            // Seed the prefix draft from the live config the first time the
            // sheet is shown, and pull the active-count snapshot so we don't
            // show a stale zero.
            bonjourPrefixDraft = config.bonjourServicePrefix
            bonjourActiveCountSnapshot = viewModel.bonjourActiveCount()
        }
    }

    // MARK: - Bonjour / mDNS section
    //
    // Toggle + service-prefix editor + diagnostics row.  The toggle and
    // prefix setters route through TargetViewModel so the C++ publisher
    // (DNS-SD registrations) is synchronised with the persisted config.
    private var bonjourSection: some View {
        VStack(alignment: .leading, spacing: 12) {
            Toggle(isOn: Binding(
                get: { config.bonjourEnabled },
                set: { newValue in viewModel.setBonjourEnabled(newValue) }
            )) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Advertise targets via Bonjour")
                    Text("Publishes each IQN as an _iscsi._tcp service on the local network so initiators can find it without typing an IP.")
                        .font(.caption)
                        .foregroundColor(.secondary)
                        .fixedSize(horizontal: false, vertical: true)
                }
            }
            .toggleStyle(.switch)

            Divider()

            HStack(spacing: 12) {
                Text("Service name prefix:")
                    .frame(width: 150, alignment: .leading)
                TextField("iSCSI Target", text: $bonjourPrefixDraft, onCommit: {
                    let trimmed = bonjourPrefixDraft.trimmingCharacters(in: .whitespaces)
                    if !trimmed.isEmpty && trimmed != config.bonjourServicePrefix {
                        viewModel.setBonjourServicePrefix(trimmed)
                    }
                    bonjourPrefixDraft = config.bonjourServicePrefix
                })
                .textFieldStyle(.roundedBorder)
                .disabled(!config.bonjourEnabled)
            }

            Text("Bonjour instance names appear as \"<prefix> — <iqn-or-alias>\" in Finder's Network browser and in initiator sidebars, trimmed to the 63-byte Bonjour limit.")
                .font(.caption)
                .foregroundColor(.secondary)
                .fixedSize(horizontal: false, vertical: true)

            Divider()

            HStack(spacing: 12) {
                Image(systemName: config.bonjourEnabled
                      ? "antenna.radiowaves.left.and.right"
                      : "antenna.radiowaves.left.and.right.slash")
                    .foregroundColor(config.bonjourEnabled ? .accentColor : .secondary)
                Text(config.bonjourEnabled
                     ? "Advertising \(bonjourActiveCountSnapshot) target\(bonjourActiveCountSnapshot == 1 ? "" : "s")"
                     : "Bonjour advertising is disabled")
                    .font(.callout)
                Spacer()
                Button {
                    bonjourActiveCountSnapshot = viewModel.bonjourActiveCount()
                } label: {
                    Label("Refresh", systemImage: "arrow.clockwise")
                }
                .buttonStyle(.borderless)
                .help("Recount currently registered Bonjour service instances")
            }
        }
    }

    // MARK: - Color Picker Row
    private func colorPickerRow(_ label: String, color: Binding<Color>) -> some View {
        HStack(spacing: 12) {
            Text(label)
                .frame(width: 90, alignment: .leading)

            ColorPicker("", selection: color)
                .labelsHidden()
                .frame(width: 100, height: 28)

            Text(colorToHex(color.wrappedValue))
                .font(.system(.caption, design: .monospaced))
                .foregroundColor(.secondary)
                .frame(width: 70, alignment: .leading)

            Spacer()
        }
    }

    // MARK: - Preview Content
    private var previewContent: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 4) {
                logLine("[TRACE]", "[SCSI      ]", "CDB parse: Read(10) LBA=0x1000 len=8", color: traceColor)
                logLine("[DEBUG]", "[iSCSI     ]", "DataIn PDU seq=1 offset=0 len=4096", color: debugColor)
                logLine("[INFO ]", "[Session   ]", "Login successful — Full Feature Phase", color: infoColor)
                logLine("[WARN ]", "[Connection]", "Nop-In timeout, retrying...", color: warningColor)
                logLine("[ERROR]", "[Portal    ]", "Connection refused: 10.0.0.1:3260", color: errorColor)
            }
            .padding(8)
        }
        .frame(height: 160)
        .background(backgroundColor)
        .clipShape(RoundedRectangle(cornerRadius: 6))
        .font(.system(.caption, design: .monospaced))
    }

    private func logLine(_ level: String, _ component: String, _ message: String, color: Color) -> some View {
        Text("\(level) \(component) \(message)")
            .foregroundColor(color)
            .lineLimit(1)
    }

    // MARK: - Helpers
    private func colorToHex(_ color: Color) -> String {
        let nsColor = NSColor(color)
        guard let rgbColor = nsColor.usingColorSpace(.sRGB) else {
            return "#000000"
        }

        let red = Int(rgbColor.redComponent * 255)
        let green = Int(rgbColor.greenComponent * 255)
        let blue = Int(rgbColor.blueComponent * 255)

        return String(format: "#%02X%02X%02X", red, green, blue)
    }

    private func resetToDefaults() {
        backgroundColor = Color(nsColor: .textBackgroundColor)
        traceColor = Color(nsColor: .secondaryLabelColor)
        debugColor = Color(nsColor: .systemBlue)
        infoColor = Color(nsColor: .labelColor)
        warningColor = Color(nsColor: .systemOrange)
        errorColor = Color(nsColor: .systemRed)
    }
}

#Preview {
    SettingsView()
        .environmentObject(TargetViewModel())
        .frame(minWidth: 500, minHeight: 480)
}
