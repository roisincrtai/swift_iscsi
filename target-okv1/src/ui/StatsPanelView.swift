import SwiftUI

/// A faithful SwiftUI port of the Qt StatsPanelWidget
/// Shows sessions table, real-time performance plots (4-grid), and stats summary boxes
struct StatsPanelView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @State private var selectedSessionId: String?
    @State private var refreshTimer: Timer?

    // MARK: - Performance Plot ViewModels
    @StateObject private var readIopsPlot = RealtimePlotViewModel(
        title: "Read IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotRead
    )
    @StateObject private var readThroughputPlot = RealtimePlotViewModel(
        title: "Read Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotRead
    )
    @StateObject private var writeIopsPlot = RealtimePlotViewModel(
        title: "Write IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotWrite
    )
    @StateObject private var writeThroughputPlot = RealtimePlotViewModel(
        title: "Write Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotWrite
    )

    // MARK: - Previous values for rate calculation
    @State private var prevTotalRead: UInt64 = 0
    @State private var prevTotalWrite: UInt64 = 0
    @State private var prevTotalCommands: UInt64 = 0

    var body: some View {
        VStack(spacing: 10) {
            // MARK: - Sessions Group (Top)
            GroupBox(label: Text("Sessions")) {
                VStack(spacing: 10) {
                    // Header with session count and disconnect button
                    HStack {
                        Text("Total Sessions: \(viewModel.sessionCount)")
                            .font(.system(.body, design: .default).weight(.bold))

                        Spacer()

                        Button(action: disconnectSelected) {
                            Text("Disconnect Selected")
                                .font(.system(.body, design: .default))
                        }
                        .buttonStyle(.bordered)
                    }

                    // Sessions table
                    Table(viewModel.activeSessions, selection: $selectedSessionId) {
                        TableColumn("Initiator") { session in
                            Text(session.initiatorName)
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("Target") { session in
                            Text(session.targetName)
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("IP:Port") { session in
                            Text("\(session.initiatorIP):\(session.initiatorPort)")
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("State") { session in
                            Text(session.status)
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("TSIH") { session in
                            Text("\(session.tsih)")
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("Cmds") { session in
                            Text("\(session.commandCount)")
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("Read MB/s") { session in
                            Text(formatThroughput(session.readThroughputMBps))
                                .font(.system(.caption, design: .monospaced))
                        }

                        TableColumn("Write MB/s") { session in
                            Text(formatThroughput(session.writeThroughputMBps))
                                .font(.system(.caption, design: .monospaced))
                        }
                    }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }
            }

            // MARK: - Performance Group (Middle) — 2x2 grid of plots
            GroupBox(label: Text("Performance")) {
                VStack(spacing: 4) {
                    // Read row
                    HStack(spacing: 4) {
                        RealtimePlotView(viewModel: readIopsPlot)
                            .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                        RealtimePlotView(viewModel: readThroughputPlot)
                            .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                    }

                    // Write row
                    HStack(spacing: 4) {
                        RealtimePlotView(viewModel: writeIopsPlot)
                            .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                        RealtimePlotView(viewModel: writeThroughputPlot)
                            .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                    }
                }
            }

            // MARK: - Stats Row (Bottom) — 4 summary boxes
            HStack(spacing: 15) {
                // Total Read (Cyan)
                statBox(
                    label: "Total Read",
                    value: formatBytes(viewModel.totalBytesRead)
                )

                // Total Write (Green)
                statBox(
                    label: "Total Write",
                    value: formatBytes(viewModel.totalBytesWritten)
                )

                // Total Commands (Orange)
                statBox(
                    label: "Total Commands",
                    value: "\(viewModel.activeSessions.reduce(0) { acc, session in acc + UInt64(session.commandCount) })"
                )

                // Active Sessions (Purple)
                statBox(
                    label: "Active Sessions",
                    value: "\(viewModel.sessionCount)"
                )
            }

            Spacer()
        }
        .padding(5)
        .onAppear {
            configurePlotWindows()
            startRefreshTimer()
        }
        .onChange(of: AppConfig.shared.refreshIntervalMs) {
            configurePlotWindows()
            startRefreshTimer()
        }
        .onDisappear(perform: stopRefreshTimer)
    }

    // MARK: - Helper Views

    /// Renders a colored stat box with label and formatted value
    private func statBox(label: String, value: String) -> some View {
        GroupBox(label: Text(label).font(.system(.caption, design: .default))) {
            Text(value)
                .font(.system(.body, design: .default).weight(.bold))
                .frame(maxWidth: .infinity, alignment: .center)
        }
    }

    // MARK: - Helpers

    private func formatBytes(_ bytes: UInt64) -> String {
        let units = ["B", "KB", "MB", "GB", "TB"]
        var size = Double(bytes)
        var unitIndex = 0
        while size >= 1024 && unitIndex < units.count - 1 {
            size /= 1024
            unitIndex += 1
        }
        if unitIndex == 0 {
            return "\(Int(size)) \(units[unitIndex])"
        } else {
            return String(format: "%.2f %@", size, units[unitIndex])
        }
    }

    private func formatThroughput(_ mbps: Double) -> String {
        String(format: "%.2f MB/s", mbps)
    }

    // MARK: - Actions

    private func disconnectSelected() {
        guard let sessionId = selectedSessionId else { return }
        viewModel.disconnectSession(id: sessionId)
        selectedSessionId = nil
    }

    // MARK: - Timer Management

    private func startRefreshTimer() {
        stopRefreshTimer()
        let refreshInterval = Double(max(AppConfig.shared.refreshIntervalMs, 1)) / 1000.0
        refreshTimer = Timer.scheduledTimer(withTimeInterval: refreshInterval, repeats: true) { _ in
            updatePlots()
        }
    }

    private func stopRefreshTimer() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    // MARK: - Plot Updates

    /// Updates all 4 plots with new data points calculated from session deltas
    private func updatePlots() {
        var totalRead: UInt64 = 0
        var totalWrite: UInt64 = 0
        var totalCommands: UInt64 = 0

        for session in viewModel.activeSessions {
            if session.status != "Logged Out" && session.status != "Failed" {
                totalRead += session.bytesRead
                totalWrite += session.bytesWritten
                totalCommands += UInt64(session.pdusTransmitted + session.pdusReceived)
            }
        }

        // Calculate rates normalized to per-second using configured refresh interval
        let normFactor = 1000.0 / Double(max(AppConfig.shared.refreshIntervalMs, 1))
        let readDelta = (totalRead >= prevTotalRead) ? totalRead - prevTotalRead : 0
        let writeDelta = (totalWrite >= prevTotalWrite) ? totalWrite - prevTotalWrite : 0
        let cmdDelta = (totalCommands >= prevTotalCommands) ? totalCommands - prevTotalCommands : 0

        prevTotalRead = totalRead
        prevTotalWrite = totalWrite
        prevTotalCommands = totalCommands

        let readMBps = Double(readDelta) / (1024.0 * 1024.0) * normFactor
        let writeMBps = Double(writeDelta) / (1024.0 * 1024.0) * normFactor
        let cmdPerSec = Double(cmdDelta) * normFactor

        // Add data points to plots
        readIopsPlot.addDataPoint(cmdPerSec)
        readThroughputPlot.addDataPoint(readMBps)
        writeIopsPlot.addDataPoint(0)  // No per-direction IOPS split available
        writeThroughputPlot.addDataPoint(writeMBps)
    }

    private func configurePlotWindows() {
        let maxPoints = max(1, 60_000 / max(AppConfig.shared.refreshIntervalMs, 1))
        readIopsPlot.setMaxDataPoints(maxPoints)
        readThroughputPlot.setMaxDataPoints(maxPoints)
        writeIopsPlot.setMaxDataPoints(maxPoints)
        writeThroughputPlot.setMaxDataPoints(maxPoints)
    }
}

// MARK: - Preview

#Preview {
    let viewModel = TargetViewModel()

    // Add sample sessions
    viewModel.activeSessions = [
        ActiveSession(
            id: "iqn.1991-05.com.example:initiator1-target1-0",
            initiatorName: "iqn.1991-05.com.example:initiator1",
            targetName: "iqn.2024-04.local.server:disk1",
            initiatorIP: "192.168.1.100",
            initiatorPort: 12345,
            status: "Active",
            bytesRead: 1_048_576,
            bytesWritten: 2_097_152,
            pdusTransmitted: 1500,
            pdusReceived: 1200
        ),
        ActiveSession(
            id: "iqn.1991-05.com.example:initiator2-target1-1",
            initiatorName: "iqn.1991-05.com.example:initiator2",
            targetName: "iqn.2024-04.local.server:disk1",
            initiatorIP: "192.168.1.101",
            initiatorPort: 12346,
            status: "Active",
            bytesRead: 524_288,
            bytesWritten: 1_048_576,
            pdusTransmitted: 800,
            pdusReceived: 700
        ),
    ]

    viewModel.totalBytesRead = 1_572_864
    viewModel.totalBytesWritten = 3_145_728
    viewModel.sessionCount = 2

    return StatsPanelView()
        .environmentObject(viewModel)
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(Color(nsColor: .windowBackgroundColor))
}
