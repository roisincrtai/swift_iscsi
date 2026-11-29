import SwiftUI

struct StorageDashboardView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    @StateObject var readIopsPlot = RealtimePlotViewModel(
        title: "Read IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotRead
    )
    @StateObject var writeIopsPlot = RealtimePlotViewModel(
        title: "Write IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotWrite
    )
    @StateObject var readThroughputPlot = RealtimePlotViewModel(
        title: "Read Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotRead
    )
    @StateObject var writeThroughputPlot = RealtimePlotViewModel(
        title: "Write Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotWrite
    )

    @State var prevTotalRead: UInt64 = 0
    @State var prevTotalWrite: UInt64 = 0
    @State var prevTotalReadOps: UInt64 = 0
    @State var prevTotalWriteOps: UInt64 = 0
    @State private var refreshTimer: Timer?

    var body: some View {
        ScrollView {
            VStack(spacing: 8) {
                // Aggregate Performance Plots - 2x2 grid (Qt: grid spacing = 4)
                GroupBox(label: Text("Storage Performance")) {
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

                // Storage Devices Table (Qt: GroupBox "Storage Devices")
                GroupBox(label: Text("Storage Devices")) {
                    Table(viewModel.disks) {
                            TableColumn("Name") { disk in
                                Text(disk.name)
                                    .font(.caption)
                                    .lineLimit(1)
                            }

                            TableColumn("Mapped LUNs") { disk in
                                let mappedCount = viewModel.targets.reduce(0) { count, target in
                                    count + target.luns.filter { $0.diskId == disk.id }.count
                                }
                                Text("\(mappedCount)")
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("Type") { disk in
                                Text(disk.type.rawValue)
                                    .font(.caption)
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

                            TableColumn("Backend") { disk in
                                Text(disk.filePath.isEmpty ? "(in-memory)" : disk.filePath)
                                    .font(.caption)
                                    .lineLimit(1)
                            }

                            TableColumn("Status") { disk in
                                Text("Online")
                                    .font(.caption)
                            }
                        }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }

                Spacer()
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
        let normFactor = 1000.0 / Double(max(AppConfig.shared.refreshIntervalMs, 1))

        // Calculate Read IOPS
        let readOpsDelta = viewModel.totalReadIOPS > prevTotalReadOps
            ? viewModel.totalReadIOPS - prevTotalReadOps
            : 0
        let readIopsRate = Double(readOpsDelta) * normFactor
        readIopsPlot.addDataPoint(readIopsRate)
        prevTotalReadOps = viewModel.totalReadIOPS

        // Calculate Write IOPS
        let writeOpsDelta = viewModel.totalWriteIOPS > prevTotalWriteOps
            ? viewModel.totalWriteIOPS - prevTotalWriteOps
            : 0
        let writeIopsRate = Double(writeOpsDelta) * normFactor
        writeIopsPlot.addDataPoint(writeIopsRate)
        prevTotalWriteOps = viewModel.totalWriteIOPS

        // Calculate Read Throughput (in MB/s)
        let readBytesDelta = viewModel.totalBytesRead > prevTotalRead
            ? viewModel.totalBytesRead - prevTotalRead
            : 0
        let readThroughputMBs = Double(readBytesDelta) * normFactor / (1024 * 1024)
        readThroughputPlot.addDataPoint(readThroughputMBs)
        prevTotalRead = viewModel.totalBytesRead

        // Calculate Write Throughput (in MB/s)
        let writeBytesDelta = viewModel.totalBytesWritten > prevTotalWrite
            ? viewModel.totalBytesWritten - prevTotalWrite
            : 0
        let writeThroughputMBs = Double(writeBytesDelta) * normFactor / (1024 * 1024)
        writeThroughputPlot.addDataPoint(writeThroughputMBs)
        prevTotalWrite = viewModel.totalBytesWritten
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

}

#Preview {
    StorageDashboardView()
        .environmentObject(TargetViewModel())
}
