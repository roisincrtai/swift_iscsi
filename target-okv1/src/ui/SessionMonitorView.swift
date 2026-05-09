import SwiftUI

/// Port of Qt's session_monitor_widget — shows a comprehensive session monitoring table
/// with detailed metrics, auto-refresh capability, and session disconnect actions.
struct SessionMonitorView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @ObservedObject private var appConfig = AppConfig.shared
    @State private var selectedSessionId: String?
    @State private var refreshTimer: Timer?

    var body: some View {
        VStack(spacing: 0) {
            // Header: Title + Statistics + Action Buttons
            HStack(spacing: 12) {
                Text("Total Sessions: \(viewModel.activeSessions.count)")
                    .font(.title3)
                    .fontWeight(.bold)

                Spacer()

                Button(action: refreshSessions) {
                    Text("Refresh")
                        .font(.caption)
                }
                .buttonStyle(.bordered)

                Button(action: disconnectSelected) {
                    Text("Disconnect Selected")
                        .font(.caption)
                }
                .buttonStyle(.bordered)
                .disabled(selectedSessionId == nil)
            }
            .padding()

            Divider()

            // Session Table — comprehensive session details
            // SwiftUI Table limited to 10 columns; related fields combined
            Table(viewModel.activeSessions, selection: $selectedSessionId) {
                TableColumn("Initiator IQN") { session in
                    Text(session.initiatorName)
                        .font(.caption)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }

                TableColumn("Target") { session in
                    Text(session.targetName)
                        .font(.caption)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }

                TableColumn("IP:Port") { session in
                    Text("\(session.initiatorIP):\(session.initiatorPort)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("State") { session in
                    Text(session.status)
                        .font(.caption)
                        .foregroundColor(statusColor(for: session.status))
                }

                TableColumn("ISID/TSIH") { session in
                    Text("\(session.isidHex)/\(session.tsih)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("StatSN") { session in
                    Text("\(session.statSN)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Exp/MaxCmdSN") { session in
                    Text("\(session.expCmdSN)/\(session.maxCmdSN)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Outstanding") { session in
                    Text("\(session.outstandingCommandCount)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("R/W MB/s") { session in
                    Text("\(String(format: "%.1f", session.readThroughputMBps))/\(String(format: "%.1f", session.writeThroughputMBps))")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Connected") { session in
                    Text(formatConnectedTime(session.connectedSeconds))
                        .font(.caption)
                        .monospacedDigit()
                }
            }
            .padding(0)
            .frame(minHeight: 200, idealHeight: 280, maxHeight: 400)

            // Detail strip: negotiated params for selected session
            if let selectedId = selectedSessionId,
               let session = viewModel.activeSessions.first(where: { $0.id == selectedId }) {
                Divider()
                negotiatedParamsBar(session)
            }
        }
        .onAppear {
            startAutoRefresh()
        }
        .onDisappear {
            stopAutoRefresh()
        }
        .onChange(of: appConfig.refreshIntervalMs) {
            startAutoRefresh()
        }
    }

    // MARK: - Negotiated Parameters Detail Bar (shown when a session is selected)

    @ViewBuilder
    private func negotiatedParamsBar(_ session: ActiveSession) -> some View {
        HStack(spacing: 16) {
            paramLabel("MaxRecvDSL", formatBytes32(session.maxRecvDataSegmentLength))
            paramLabel("MaxBurst", formatBytes32(session.maxBurstLength))
            paramLabel("FirstBurst", formatBytes32(session.firstBurstLength))
            paramLabel("InitialR2T", session.initialR2T ? "Yes" : "No")
            paramLabel("ImmData", session.immediateData ? "Yes" : "No")
            paramLabel("MaxR2T", "\(session.maxOutstandingR2T)")
            paramLabel("HDigest", session.headerDigest ? "CRC32C" : "None")
            paramLabel("DDigest", session.dataDigest ? "CRC32C" : "None")
            paramLabel("CmdWin", "\(session.commandWindowSize)")
            paramLabel("ERL", "\(session.errorRecoveryLevel)")
            paramLabel("R IOPS", formatIOPS(session.readIOPS))
            paramLabel("W IOPS", formatIOPS(session.writeIOPS))
            Spacer()
        }
        .padding(.horizontal)
        .padding(.vertical, 4)
        .background(Color(nsColor: .controlBackgroundColor))
    }

    private func paramLabel(_ label: String, _ value: String) -> some View {
        VStack(spacing: 1) {
            Text(label)
                .font(.system(size: 9))
                .foregroundColor(.secondary)
            Text(value)
                .font(.system(size: 10, design: .monospaced))
        }
    }

    // MARK: - Private Methods

    private func statusColor(for status: String) -> Color {
        switch status.lowercased() {
        case "loggedin", "active":
            return .green
        case "free", "loggedout":
            return .secondary
        case "failed":
            return .red
        default:
            return .primary
        }
    }

    private func refreshSessions() {
        viewModel.objectWillChange.send()
    }

    private func disconnectSelected() {
        guard let sessionId = selectedSessionId else { return }
        viewModel.disconnectSession(id: sessionId)
        selectedSessionId = nil
    }

    private func startAutoRefresh() {
        stopAutoRefresh()
        let refreshMs = max(100, min(1000, appConfig.refreshIntervalMs))
        refreshTimer = Timer.scheduledTimer(withTimeInterval: Double(refreshMs) / 1000.0, repeats: true) { _ in
            refreshSessions()
        }
    }

    private func stopAutoRefresh() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    private func formatIOPS(_ iops: Double) -> String {
        if iops < 1 { return "0" }
        if iops < 1000 { return String(format: "%.0f", iops) }
        return String(format: "%.1fK", iops / 1000.0)
    }

    private func formatBytes32(_ bytes: UInt32) -> String {
        if bytes >= 1048576 {
            return String(format: "%.0fM", Double(bytes) / 1048576.0)
        } else if bytes >= 1024 {
            return String(format: "%.0fK", Double(bytes) / 1024.0)
        }
        return "\(bytes)"
    }

    private func formatConnectedTime(_ totalSeconds: Double) -> String {
        let total = Int(totalSeconds)
        let days = total / 86400
        let hours = (total % 86400) / 3600
        let minutes = (total % 3600) / 60
        let seconds = total % 60
        return String(format: "%05d:%02d:%02d:%02d", days, hours, minutes, seconds)
    }
}

#Preview {
    SessionMonitorView()
        .environmentObject(TargetViewModel())
}
