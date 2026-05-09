import SwiftUI

/// A faithful SwiftUI port of the Qt LunsDashboardWidget
/// Shows target-specific performance metrics (2x2 grid of RealtimePlotView instances)
/// and a table of mapped LUNs with their per-LUN statistics
struct LunsDashboardView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Binding var target: IscsiTarget

    // MARK: - State for Performance Plots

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

    // MARK: - State for Performance Tracking

    @State private var prevTotalRead: UInt64 = 0
    @State private var prevTotalWrite: UInt64 = 0
    @State private var prevTotalReadOps: UInt64 = 0
    @State private var prevTotalWriteOps: UInt64 = 0
    @State private var refreshTimer: Timer?

    // MARK: - Computed Properties

    var targetName: String {
        target.alias.isEmpty ? target.id : target.alias
    }

    var lunsForTarget: [IscsiLUN] {
        target.luns
    }

    // MARK: - Body

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                // Title: "LUNs — {targetName}" (Qt: 14pt bold)
                Text("LUNs \u{2014} \(targetName)")
                    .font(.system(size: 14, weight: .bold, design: .default))
                    .padding(.horizontal, 8)
                    .padding(.top, 8)

                // Target Performance Group Box (Qt: grid spacing = 4)
                GroupBox(label: Text("Target Performance")) {
                    VStack(spacing: 4) {
                        // Row 1: Read IOPS | Read Throughput
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: readIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: readThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }

                        // Row 2: Write IOPS | Write Throughput
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: writeIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: writeThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }
                    }
                }
                .padding(.horizontal, 8)

                // Mapped LUNs Group Box
                GroupBox(label: Text("Mapped LUNs")) {
                    ScrollView(.horizontal) {
                        Table(lunsForTarget) {
                            TableColumn("LUN ID") { lun in
                                Text(lun.id)
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("Sessions") { _ in
                                Text("\(target.activeSessions)")
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("IOPS") { lun in
                                let iops = lun.readIOPS + lun.writeIOPS
                                Text(String(format: "%.0f", Double(iops)))
                                    .font(.caption)
                                    .monospacedDigit()
                            }

                            TableColumn("MB/s") { lun in
                                let throughputBytes = lun.bytesRead + lun.bytesWritten
                                let throughputMB = Double(throughputBytes) / (1024.0 * 1024.0)
                                Text(String(format: "%.2f", throughputMB))
                                    .font(.caption)
                                    .monospacedDigit()
                            }
                        }
                        .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                    }
                }
                .padding(.horizontal, 8)
                .padding(.bottom, 8)

                Spacer()
            }
            .padding(.vertical, 8)
        }
        .onAppear {
            configurePlotWindows()
            resetPlots()
            startRefreshTimer()
        }
        .onChange(of: AppConfig.shared.refreshIntervalMs) {
            configurePlotWindows()
            startRefreshTimer()
        }
        .onDisappear(perform: stopRefreshTimer)
    }

    // MARK: - Performance Update Logic (matching Qt implementation)

    private func refreshPerformance() {
        let normFactor = 1000.0 / Double(max(AppConfig.shared.refreshIntervalMs, 1))

        var totalRead: UInt64 = 0
        var totalWrite: UInt64 = 0
        var totalReadOps: UInt64 = 0
        var totalWriteOps: UInt64 = 0

        // Aggregate statistics from all LUNs in this target
        for lun in target.luns {
            totalRead += lun.bytesRead
            totalWrite += lun.bytesWritten
            totalReadOps += lun.readIOPS
            totalWriteOps += lun.writeIOPS
        }

        // Calculate rates only if we have previous values
        if prevTotalReadOps > 0 || prevTotalWriteOps > 0 || prevTotalRead > 0 {
            let readOps = Double(totalReadOps &- prevTotalReadOps) * normFactor
            let writeOps = Double(totalWriteOps &- prevTotalWriteOps) * normFactor
            let readMBps = Double(totalRead &- prevTotalRead) / (1024.0 * 1024.0) * normFactor
            let writeMBps = Double(totalWrite &- prevTotalWrite) / (1024.0 * 1024.0) * normFactor

            readIopsPlot.addDataPoint(max(0, readOps))
            readThroughputPlot.addDataPoint(max(0, readMBps))
            writeIopsPlot.addDataPoint(max(0, writeOps))
            writeThroughputPlot.addDataPoint(max(0, writeMBps))
        }

        // Update previous values for next iteration
        prevTotalRead = totalRead
        prevTotalWrite = totalWrite
        prevTotalReadOps = totalReadOps
        prevTotalWriteOps = totalWriteOps
    }

    private func resetPlots() {
        prevTotalRead = 0
        prevTotalWrite = 0
        prevTotalReadOps = 0
        prevTotalWriteOps = 0

        readIopsPlot.clear()
        readThroughputPlot.clear()
        writeIopsPlot.clear()
        writeThroughputPlot.clear()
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
        prevTotalRead = 0
        prevTotalWrite = 0
        prevTotalReadOps = 0
        prevTotalWriteOps = 0
        for lun in target.luns {
            prevTotalRead += lun.bytesRead
            prevTotalWrite += lun.bytesWritten
            prevTotalReadOps += lun.readIOPS
            prevTotalWriteOps += lun.writeIOPS
        }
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
    @Previewable @State var sampleTarget = IscsiTarget(
        id: "iqn.2025-04.local:target.demo",
        alias: "Demo Target",
        listenAddress: "0.0.0.0",
        listenPort: 3260,
        chapRequired: false,
        chapUsername: "",
        chapSecret: "",
        mutualChapEnabled: false,
        mutualChapUsername: "",
        mutualChapSecret: "",
        luns: [
            IscsiLUN(
                id: "0",
                diskId: "disk-001",
                diskName: "VirtualDisk-1",
                readOnly: false,
                size: 10_737_418_240,  // 10 GB
                blockSize: 512,
                bytesRead: 1_073_741_824,
                bytesWritten: 536_870_912,
                readIOPS: 5000,
                writeIOPS: 2500
            ),
            IscsiLUN(
                id: "1",
                diskId: "disk-002",
                diskName: "VirtualDisk-2",
                readOnly: true,
                size: 5_368_709_120,  // 5 GB
                blockSize: 512,
                bytesRead: 2_147_483_648,
                bytesWritten: 0,
                readIOPS: 10000,
                writeIOPS: 0
            ),
        ],
        activeSessions: 2,
        bytesRead: 1_073_741_824,
        bytesWritten: 536_870_912,
        readIOPS: 5000,
        writeIOPS: 2500
    )

    let viewModel = TargetViewModel()
    viewModel.targets = [sampleTarget]

    return LunsDashboardView(target: $sampleTarget)
        .environmentObject(viewModel)
}
