import SwiftUI

struct DashboardView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    // Performance plot view models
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

    // Previous counter values for rate calculation
    @State private var prevTotalRead: UInt64 = 0
    @State private var prevTotalWrite: UInt64 = 0
    @State private var prevTotalReadOps: UInt64 = 0
    @State private var prevTotalWriteOps: UInt64 = 0
    @State private var refreshTimer: Timer?

    var body: some View {
        ScrollView {
            VStack(spacing: 8) {
                // System Performance - 2x2 grid of plots (Qt: grid spacing = 4)
                GroupBox(label: Text("System Performance")) {
                    VStack(spacing: 4) {
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: readIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: readThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }

                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: writeIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: writeThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }
                    }
                }

                // Sessions Table (Qt: GroupBox "Sessions", maxHeight 160)
                GroupBox(label: Text("Sessions")) {
                    Table(viewModel.activeSessions) {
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
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }

                // Storage Table (Qt: GroupBox "Storage", maxHeight 160)
                GroupBox(label: Text("Storage")) {
                    Table(viewModel.disks) {
                        TableColumn("Disk ID") { disk in
                            Text(disk.id)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("Type") { disk in
                            Text(disk.type.rawValue)
                                .font(.caption)
                        }

                        TableColumn("Path") { disk in
                            Text(disk.filePath.isEmpty ? "(in-memory)" : disk.filePath)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("Size") { disk in
                            Text(formatBytes(disk.size))
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("Block Size") { disk in
                            Text("\(disk.blockSize) B")
                                .font(.caption)
                                .monospacedDigit()
                        }
                    }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }

                // Targets Table (Qt: GroupBox "Targets", maxHeight 160)
                GroupBox(label: Text("Targets")) {
                    Table(viewModel.targets) {
                        TableColumn("Target IQN") { target in
                            Text(target.id)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("Alias") { target in
                            Text(target.alias)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("LUNs") { target in
                            Text("\(target.luns.count)")
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("Sessions") { target in
                            Text("\(viewModel.activeSessions.filter { $0.targetName == target.id }.count)")
                                .font(.caption)
                                .monospacedDigit()
                        }
                    }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }

                // Mapped LUNs Table (Qt: GroupBox "Mapped LUNs", maxHeight 200)
                GroupBox(label: Text("Mapped LUNs")) {
                    Table(getAllMappedLUNs()) {
                        TableColumn("LUN ID") { lun in
                            Text(lun.lunId)
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("Target") { lun in
                            Text(lun.targetIQN)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("Storage") { lun in
                            Text(lun.diskName)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("Size") { lun in
                            Text(formatBytes(lun.size))
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("Sessions") { lun in
                            Text("\(lun.activeSessions)")
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("IOPS") { lun in
                            Text("\(lun.readIOPS + lun.writeIOPS)")
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("MB/s") { lun in
                            Text(String(format: "%.2f", Double(lun.bytesRead + lun.bytesWritten) / 1_048_576.0))
                                .font(.caption)
                                .monospacedDigit()
                        }
                    }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }
            }
            .padding(8)
        }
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

    private func formatConnectedTime(_ totalSeconds: Double) -> String {
        let total = Int(totalSeconds)
        let days = total / 86400
        let hours = (total % 86400) / 3600
        let minutes = (total % 3600) / 60
        let seconds = total % 60
        return String(format: "%05d:%02d:%02d:%02d", days, hours, minutes, seconds)
    }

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

    private func refreshPerformance() {
        let refreshSeconds = self.refreshSeconds
        let currentTotalRead = viewModel.totalBytesRead
        let currentTotalWrite = viewModel.totalBytesWritten
        let currentTotalReadOps = viewModel.totalReadIOPS
        let currentTotalWriteOps = viewModel.totalWriteIOPS

        // Calculate read throughput in MB/s
        let readBytes = currentTotalRead >= prevTotalRead ? currentTotalRead - prevTotalRead : 0
        let readMBps = Double(readBytes) / (1024.0 * 1024.0) / refreshSeconds
        readThroughputPlot.addDataPoint(readMBps)

        // Calculate write throughput in MB/s
        let writeBytes = currentTotalWrite >= prevTotalWrite ? currentTotalWrite - prevTotalWrite : 0
        let writeMBps = Double(writeBytes) / (1024.0 * 1024.0) / refreshSeconds
        writeThroughputPlot.addDataPoint(writeMBps)

        // Calculate read IOPS
        let readOpsCount = currentTotalReadOps >= prevTotalReadOps ? currentTotalReadOps - prevTotalReadOps : 0
        let readIops = Double(readOpsCount) / refreshSeconds
        readIopsPlot.addDataPoint(readIops)

        // Calculate write IOPS
        let writeOpsCount = currentTotalWriteOps >= prevTotalWriteOps ? currentTotalWriteOps - prevTotalWriteOps : 0
        let writeIops = Double(writeOpsCount) / refreshSeconds
        writeIopsPlot.addDataPoint(writeIops)

        // Update previous values for next interval
        prevTotalRead = currentTotalRead
        prevTotalWrite = currentTotalWrite
        prevTotalReadOps = currentTotalReadOps
        prevTotalWriteOps = currentTotalWriteOps
    }

    private var refreshSeconds: TimeInterval {
        let ms = max(AppConfig.shared.refreshIntervalMs, 1)
        return Double(ms) / 1000.0
    }

    private func startRefreshTimer() {
        stopRefreshTimer()
        primePerformanceSampling()
        refreshTimer = Timer.scheduledTimer(withTimeInterval: refreshSeconds, repeats: true) { _ in
            refreshPerformance()
        }
    }

    private func stopRefreshTimer() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    private func primePerformanceSampling() {
        prevTotalRead = viewModel.totalBytesRead
        prevTotalWrite = viewModel.totalBytesWritten
        prevTotalReadOps = viewModel.totalReadIOPS
        prevTotalWriteOps = viewModel.totalWriteIOPS
    }

    private func configurePlotWindows() {
        let maxPoints = max(1, 60_000 / max(AppConfig.shared.refreshIntervalMs, 1))
        readIopsPlot.setMaxDataPoints(maxPoints)
        readThroughputPlot.setMaxDataPoints(maxPoints)
        writeIopsPlot.setMaxDataPoints(maxPoints)
        writeThroughputPlot.setMaxDataPoints(maxPoints)
    }

    private func getAllMappedLUNs() -> [MappedLUNRow] {
        var rows: [MappedLUNRow] = []
        for target in viewModel.targets {
            for lun in target.luns {
                let sessions = viewModel.activeSessions.filter { $0.targetName == target.id }.count
                rows.append(MappedLUNRow(
                    id: "\(target.id)-\(lun.id)",
                    lunId: lun.id,
                    targetIQN: target.id,
                    diskName: lun.diskName,
                    size: lun.size,
                    activeSessions: sessions,
                    bytesRead: lun.bytesRead,
                    bytesWritten: lun.bytesWritten,
                    readIOPS: lun.readIOPS,
                    writeIOPS: lun.writeIOPS
                ))
            }
        }
        return rows
    }

}

#Preview {
    DashboardView()
        .environmentObject(TargetViewModel())
}
