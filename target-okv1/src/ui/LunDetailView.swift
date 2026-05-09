import SwiftUI

struct LunDetailView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Binding var lun: IscsiLUN
    let targetId: String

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
    @State private var prevBytesRead: UInt64 = 0
    @State private var prevBytesWritten: UInt64 = 0
    @State private var prevReadOps: UInt64 = 0
    @State private var prevWriteOps: UInt64 = 0
    @State private var refreshTimer: Timer?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                // Performance Plots - 2x2 grid (Qt: spacing = 4)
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

                Divider()

                // LUN Information Section
                VStack(alignment: .leading, spacing: 12) {
                    Text("LUN Information")
                        .font(.headline)

                    Form {
                        Section("Properties") {
                            LabeledContent("LUN ID") {
                                Text(lun.id)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Disk ID") {
                                Text(lun.diskId)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Size") {
                                Text(formatBytes(lun.size))
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Block Size") {
                                Text("\(lun.blockSize) bytes")
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Read-Only") {
                                Text(lun.readOnly ? "Yes" : "No")
                                    .textSelection(.enabled)
                            }

                            LabeledContent("Serial") {
                                Text("\(targetId)-LUN-\(lun.id)")
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                                    .lineLimit(2)
                            }
                        }
                    }
                }

                Spacer()
            }
            .padding()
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

        // Calculate read IOPS rate
        let readOpsDelta = lun.readIOPS >= prevReadOps ? lun.readIOPS - prevReadOps : 0
        let readIopsRate = Double(readOpsDelta) * normFactor
        readIopsPlot.addDataPoint(readIopsRate)
        prevReadOps = lun.readIOPS

        // Calculate write IOPS rate
        let writeOpsDelta = lun.writeIOPS >= prevWriteOps ? lun.writeIOPS - prevWriteOps : 0
        let writeIopsRate = Double(writeOpsDelta) * normFactor
        writeIopsPlot.addDataPoint(writeIopsRate)
        prevWriteOps = lun.writeIOPS

        // Calculate read throughput (bytes to MB/s)
        let bytesReadDelta = lun.bytesRead >= prevBytesRead ? lun.bytesRead - prevBytesRead : 0
        let readThroughputMBps = (Double(bytesReadDelta) * normFactor) / (1024.0 * 1024.0)
        readThroughputPlot.addDataPoint(readThroughputMBps)
        prevBytesRead = lun.bytesRead

        // Calculate write throughput (bytes to MB/s)
        let bytesWrittenDelta = lun.bytesWritten >= prevBytesWritten ? lun.bytesWritten - prevBytesWritten : 0
        let writeThroughputMBps = (Double(bytesWrittenDelta) * normFactor) / (1024.0 * 1024.0)
        writeThroughputPlot.addDataPoint(writeThroughputMBps)
        prevBytesWritten = lun.bytesWritten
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
        prevBytesRead = lun.bytesRead
        prevBytesWritten = lun.bytesWritten
        prevReadOps = lun.readIOPS
        prevWriteOps = lun.writeIOPS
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
    @Previewable @State var mockLUN = IscsiLUN(
        id: "0",
        diskId: "disk-1",
        diskName: "RAM Disk 1",
        readOnly: false,
        size: 1024 * 1024 * 1024,
        blockSize: 512,
        bytesRead: 1024 * 512,
        bytesWritten: 512 * 256,
        readIOPS: 1000,
        writeIOPS: 800
    )

    LunDetailView(lun: $mockLUN, targetId: "iqn.2024-01.com.example:target1")
        .environmentObject(TargetViewModel())
}
