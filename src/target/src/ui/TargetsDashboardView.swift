import SwiftUI

struct TargetsDashboardView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    @StateObject var readIopsPlot = RealtimePlotViewModel(
        title: "Read IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotRead
    )
    @StateObject var readThroughputPlot = RealtimePlotViewModel(
        title: "Read Throughput",
        yAxisLabel: "MB/s",
        lineColor: .plotRead
    )
    @StateObject var writeIopsPlot = RealtimePlotViewModel(
        title: "Write IOPS",
        yAxisLabel: "ops/s",
        lineColor: .plotWrite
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
                // Aggregate Performance Plots - 2x2 grid (Qt: GroupBox "Performance", grid spacing = 4)
                GroupBox(label: Text("Performance")) {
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

                // Targets Table (Qt: GroupBox with table)
                GroupBox(label: Text("Targets")) {
                    Table(viewModel.targets) {
                            TableColumn("Target") { target in
                                Text(target.id)
                                    .font(.caption)
                                    .lineLimit(1)
                            }

                            TableColumn("Sessions") { target in
                                Text("\(target.activeSessions)")
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("LUNs") { target in
                                Text("\(target.luns.count)")
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("IOPS") { target in
                                let totalIOPS = target.readIOPS + target.writeIOPS
                                Text("\(totalIOPS)")
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("MB/s") { target in
                                let throughputMB = Double(target.bytesRead + target.bytesWritten) / (1024 * 1024)
                                Text(String(format: "%.2f", throughputMB))
                                    .font(.caption)
                                    .monospacedDigit()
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

    private func refreshPerformance() {
        let normFactor = 1000.0 / Double(max(AppConfig.shared.refreshIntervalMs, 1))

        // Read IOPS
        let readOPSDelta = viewModel.totalReadIOPS >= prevTotalReadOps ? viewModel.totalReadIOPS - prevTotalReadOps : 0
        let readIOPSRate = Double(readOPSDelta) * normFactor
        readIopsPlot.addDataPoint(readIOPSRate)
        prevTotalReadOps = viewModel.totalReadIOPS

        // Write IOPS
        let writeOPSDelta = viewModel.totalWriteIOPS >= prevTotalWriteOps ? viewModel.totalWriteIOPS - prevTotalWriteOps : 0
        let writeIOPSRate = Double(writeOPSDelta) * normFactor
        writeIopsPlot.addDataPoint(writeIOPSRate)
        prevTotalWriteOps = viewModel.totalWriteIOPS

        // Read Throughput (in MB/s)
        let readByteDelta = viewModel.totalBytesRead >= prevTotalRead ? viewModel.totalBytesRead - prevTotalRead : 0
        let readThroughputMBs = Double(readByteDelta) * normFactor / (1024 * 1024)
        readThroughputPlot.addDataPoint(readThroughputMBs)
        prevTotalRead = viewModel.totalBytesRead

        // Write Throughput (in MB/s)
        let writeByteDelta = viewModel.totalBytesWritten >= prevTotalWrite ? viewModel.totalBytesWritten - prevTotalWrite : 0
        let writeThroughputMBs = Double(writeByteDelta) * normFactor / (1024 * 1024)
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
    TargetsDashboardView()
        .environmentObject(TargetViewModel())
}
