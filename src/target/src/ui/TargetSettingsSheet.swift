import SwiftUI

struct TargetSettingsSheet: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss

    // Portal Settings Tab
    @State private var portalAddress: String = ""
    @State private var portalPort: String = ""
    @State private var autoStartPortal: Bool = false
    @State private var maxConnections: String = ""
    @State private var maxSessions: String = ""

    // Advanced Tab (displayed in KB, stored as bytes)
    @State private var maxRecvDataSegmentLengthKB: String = ""
    @State private var maxBurstLengthKB: String = ""
    @State private var firstBurstLengthKB: String = ""
    @State private var headerDigestEnabled: Bool = false
    @State private var dataDigestEnabled: Bool = false
    @State private var nopInterval: String = ""
    @State private var maxOutstandingR2T: String = ""
    @State private var commandWindowSize: String = ""

    // Storage Tab
    @State private var defaultDiskPath: String = ""
    @State private var defaultDiskSize: String = ""
    @State private var defaultDiskSizeUnit: String = "MB"

    // Bonjour (lives on the Portal Settings tab — it's a portal-level
    // advertising toggle, not a per-target knob)
    @State private var bonjourEnabled: Bool = true
    @State private var bonjourServicePrefix: String = "iSCSI Target"

    @State private var selectedTab: Int = 0

    var body: some View {
        VStack(spacing: 0) {
            // Title bar
            Text("Target Settings")
                .font(.headline)
                .padding(.top, 16)
                .padding(.bottom, 8)

            Divider()

            // Tab view content
            TabView(selection: $selectedTab) {
                portalSettingsTab
                    .tag(0)
                    .tabItem { Text("Portal Settings") }

                advancedTab
                    .tag(1)
                    .tabItem { Text("Advanced") }

                storageTab
                    .tag(2)
                    .tabItem { Text("Storage") }
            }
            .padding(.horizontal, 16)
            .padding(.top, 8)

            Divider()

            // Button bar
            HStack {
                Spacer()
                Button("Cancel") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("OK") {
                    saveSettings()
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
            }
            .padding(16)
        }
        .frame(width: 500, height: 500)
        .onAppear { loadCurrentValues() }
    }

    // MARK: - Portal Settings Tab

    var portalSettingsTab: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                // Top-level portal fields (Qt: no groupbox for these)
                VStack(alignment: .leading, spacing: 8) {
                    settingsField("Listen Address:") {
                        TextField("0.0.0.0", text: $portalAddress)
                            .textFieldStyle(.roundedBorder)
                    }
                    settingsField("Listen Port:") {
                        TextField("3260", text: $portalPort)
                            .textFieldStyle(.roundedBorder)
                            .monospacedDigit()
                            .frame(maxWidth: 100)
                    }
                    Toggle("Auto-start portal on startup", isOn: $autoStartPortal)
                        .padding(.leading, 140)
                }

                // Connection Limits (Qt: QGroupBox "Connection Limits")
                GroupBox("Connection Limits") {
                    VStack(alignment: .leading, spacing: 8) {
                        settingsField("Max Connections:") {
                            TextField("100", text: $maxConnections)
                                .textFieldStyle(.roundedBorder)
                                .monospacedDigit()
                                .frame(maxWidth: 100)
                        }
                        settingsField("Max Sessions:") {
                            TextField("50", text: $maxSessions)
                                .textFieldStyle(.roundedBorder)
                                .monospacedDigit()
                                .frame(maxWidth: 100)
                        }
                    }
                    .padding(8)
                }

                // Bonjour / mDNS — each published target is registered as
                // an _iscsi._tcp.local. service so initiators can discover
                // them without typing an IP.  Disable to keep the target
                // private to callers who already know its address.
                GroupBox("Bonjour Advertisement") {
                    VStack(alignment: .leading, spacing: 8) {
                        Toggle("Publish targets via Bonjour (_iscsi._tcp)",
                               isOn: $bonjourEnabled)
                        settingsField("Service Name Prefix:") {
                            TextField("iSCSI Target", text: $bonjourServicePrefix)
                                .textFieldStyle(.roundedBorder)
                                .disabled(!bonjourEnabled)
                        }
                        Text("Shown in Finder / network browsers as ")
                            .foregroundColor(.secondary)
                            .font(.caption)
                        + Text("\"\(bonjourServicePrefix.isEmpty ? "iSCSI Target" : bonjourServicePrefix) — <target alias or IQN>\"")
                            .foregroundColor(.secondary)
                            .font(.caption.italic())
                    }
                    .padding(8)
                }
            }
            .padding(12)
        }
    }

    // MARK: - Advanced Tab

    var advancedTab: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                // Data Transfer (Qt: QGroupBox "Data Transfer")
                GroupBox("Data Transfer") {
                    VStack(alignment: .leading, spacing: 8) {
                        settingsField("Max Recv Data Segment Length:") {
                            HStack(spacing: 4) {
                                TextField("1024", text: $maxRecvDataSegmentLengthKB)
                                    .textFieldStyle(.roundedBorder)
                                    .monospacedDigit()
                                    .frame(maxWidth: 100)
                                Text("KB")
                                    .foregroundColor(.secondary)
                            }
                        }
                        settingsField("Max Burst Length:") {
                            HStack(spacing: 4) {
                                TextField("1024", text: $maxBurstLengthKB)
                                    .textFieldStyle(.roundedBorder)
                                    .monospacedDigit()
                                    .frame(maxWidth: 100)
                                Text("KB")
                                    .foregroundColor(.secondary)
                            }
                        }
                        settingsField("First Burst Length:") {
                            HStack(spacing: 4) {
                                TextField("256", text: $firstBurstLengthKB)
                                    .textFieldStyle(.roundedBorder)
                                    .monospacedDigit()
                                    .frame(maxWidth: 100)
                                Text("KB")
                                    .foregroundColor(.secondary)
                            }
                        }
                        settingsField("Max Outstanding R2T:") {
                            TextField("64", text: $maxOutstandingR2T)
                                .textFieldStyle(.roundedBorder)
                                .monospacedDigit()
                                .frame(maxWidth: 100)
                        }
                        settingsField("Command Window Size:") {
                            TextField("64", text: $commandWindowSize)
                                .textFieldStyle(.roundedBorder)
                                .monospacedDigit()
                                .frame(maxWidth: 100)
                        }
                    }
                    .padding(8)
                }

                // Digest Settings (Qt: QGroupBox "Digest Settings")
                GroupBox("Digest Settings") {
                    VStack(alignment: .leading, spacing: 8) {
                        Toggle("Enable Header Digest", isOn: $headerDigestEnabled)
                        Toggle("Enable Data Digest", isOn: $dataDigestEnabled)
                    }
                    .padding(8)
                }

                // Keep-Alive (Qt: QGroupBox "Keep-Alive")
                GroupBox("Keep-Alive") {
                    VStack(alignment: .leading, spacing: 8) {
                        settingsField("NOP Interval:") {
                            HStack(spacing: 4) {
                                TextField("30", text: $nopInterval)
                                    .textFieldStyle(.roundedBorder)
                                    .monospacedDigit()
                                    .frame(maxWidth: 80)
                                Text("seconds")
                                    .foregroundColor(.secondary)
                            }
                        }
                    }
                    .padding(8)
                }
            }
            .padding(12)
        }
    }

    // MARK: - Storage Tab

    var storageTab: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 12) {
                settingsField("Default Virtual Disk Path:") {
                    HStack(spacing: 4) {
                        TextField("/var/iscsi/disks/", text: $defaultDiskPath)
                            .textFieldStyle(.roundedBorder)
                            .font(.system(.body, design: .monospaced))
                        Button("Browse...") {
                            let panel = NSOpenPanel()
                            panel.canChooseFiles = false
                            panel.canChooseDirectories = true
                            panel.canCreateDirectories = true
                            panel.allowsMultipleSelection = false
                            if panel.runModal() == .OK, let url = panel.url {
                                defaultDiskPath = url.path
                            }
                        }
                        .frame(maxWidth: 100)
                    }
                }

                settingsField("Default Disk Size:") {
                    HStack(spacing: 4) {
                        TextField("10", text: $defaultDiskSize)
                            .textFieldStyle(.roundedBorder)
                            .monospacedDigit()
                            .frame(maxWidth: 80)
                        Picker("", selection: $defaultDiskSizeUnit) {
                            Text("MB").tag("MB")
                            Text("GB").tag("GB")
                        }
                        .pickerStyle(.menu)
                        .frame(maxWidth: 80)
                        Spacer()
                    }
                }
            }
            .padding(12)
        }
    }

    // MARK: - Helper: form field row
    private func settingsField<Content: View>(_ label: String, @ViewBuilder content: () -> Content) -> some View {
        HStack(alignment: .firstTextBaseline) {
            Text(label)
                .frame(minWidth: 130, alignment: .trailing)
            content()
        }
    }

    // MARK: - Load / Save

    private func loadCurrentValues() {
        let cfg = AppConfig.shared
        portalAddress = cfg.portalAddress
        portalPort = String(cfg.portalPort)
        autoStartPortal = cfg.autoStartPortal
        maxConnections = String(cfg.maxConnections)
        maxSessions = String(cfg.maxSessions)

        maxRecvDataSegmentLengthKB = String(cfg.maxRecvDataSegmentLength / 1024)
        maxBurstLengthKB = String(cfg.maxBurstLength / 1024)
        firstBurstLengthKB = String(cfg.firstBurstLength / 1024)
        headerDigestEnabled = cfg.headerDigestEnabled
        dataDigestEnabled = cfg.dataDigestEnabled
        nopInterval = String(cfg.nopInterval)
        maxOutstandingR2T = String(cfg.maxOutstandingR2T)
        commandWindowSize = String(cfg.commandWindowSize)

        defaultDiskPath = cfg.defaultDiskPath
        defaultDiskSize = String(cfg.defaultDiskSize)
        defaultDiskSizeUnit = cfg.defaultDiskSizeUnit

        bonjourEnabled = cfg.bonjourEnabled
        bonjourServicePrefix = cfg.bonjourServicePrefix
    }

    private func saveSettings() {
        let cfg = AppConfig.shared
        cfg.portalAddress = portalAddress
        if let port = UInt16(portalPort) { cfg.portalPort = port }
        cfg.autoStartPortal = autoStartPortal
        if let connections = Int(maxConnections) { cfg.maxConnections = connections }
        if let sessions = Int(maxSessions) { cfg.maxSessions = sessions }

        if let kb = UInt32(maxRecvDataSegmentLengthKB) { cfg.maxRecvDataSegmentLength = kb * 1024 }
        if let kb = UInt32(maxBurstLengthKB) { cfg.maxBurstLength = kb * 1024 }
        if let kb = UInt32(firstBurstLengthKB) { cfg.firstBurstLength = kb * 1024 }
        cfg.headerDigestEnabled = headerDigestEnabled
        cfg.dataDigestEnabled = dataDigestEnabled
        if let nop = Int(nopInterval) { cfg.nopInterval = nop }
        if let r2t = UInt32(maxOutstandingR2T) { cfg.maxOutstandingR2T = r2t }
        if let ws = Int(commandWindowSize) { cfg.commandWindowSize = ws }

        cfg.defaultDiskPath = defaultDiskPath
        if let size = Int(defaultDiskSize) { cfg.defaultDiskSize = size }
        cfg.defaultDiskSizeUnit = defaultDiskSizeUnit

        // Bonjour — route through the view model so the live
        // BonjourPublisher is informed immediately (re-registration of all
        // remembered targets happens under the hood).
        if cfg.bonjourServicePrefix != bonjourServicePrefix {
            viewModel.setBonjourServicePrefix(bonjourServicePrefix)
        }
        if cfg.bonjourEnabled != bonjourEnabled {
            viewModel.setBonjourEnabled(bonjourEnabled)
        }

        viewModel.addLog("Target settings saved", level: .info)
    }
}

#Preview {
    TargetSettingsSheet()
        .environmentObject(TargetViewModel())
}
