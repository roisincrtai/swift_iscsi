import SwiftUI

struct DiskDetailView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Binding var disk: IscsiDisk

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

    @State private var prevBytesRead: UInt64 = 0
    @State private var prevBytesWritten: UInt64 = 0
    @State private var prevReadOps: UInt64 = 0
    @State private var prevWriteOps: UInt64 = 0
    @State private var refreshTimer: Timer?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                // Performance Plots - 2x2 grid (Qt: grid spacing = 4)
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

                // Disk Information Section
                VStack(alignment: .leading, spacing: 12) {
                    Text("Disk Information")
                        .font(.headline)

                    Form {
                        Section("Properties") {
                            LabeledContent("Disk ID") {
                                Text(disk.id)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Type") {
                                Text(disk.type.rawValue)
                                    .textSelection(.enabled)
                            }

                            LabeledContent("Path") {
                                Text(disk.filePath.isEmpty ? "(in-memory)" : disk.filePath)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                                    .lineLimit(2)
                            }

                            LabeledContent("Size") {
                                Text(formatBytes(disk.size))
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Block Size") {
                                Text("\(disk.blockSize) bytes")
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Serial") {
                                Text(disk.id)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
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
        let readOpsDelta = disk.readIOPS >= prevReadOps ? disk.readIOPS - prevReadOps : 0
        let readIopsRate = Double(readOpsDelta) * normFactor
        readIopsPlot.addDataPoint(readIopsRate)
        prevReadOps = disk.readIOPS

        // Calculate write IOPS rate
        let writeOpsDelta = disk.writeIOPS >= prevWriteOps ? disk.writeIOPS - prevWriteOps : 0
        let writeIopsRate = Double(writeOpsDelta) * normFactor
        writeIopsPlot.addDataPoint(writeIopsRate)
        prevWriteOps = disk.writeIOPS

        // Calculate read throughput rate (in MB/s)
        let bytesReadDelta = disk.bytesRead >= prevBytesRead ? disk.bytesRead - prevBytesRead : 0
        let readThroughputRate = (Double(bytesReadDelta) * normFactor) / (1024 * 1024)
        readThroughputPlot.addDataPoint(readThroughputRate)
        prevBytesRead = disk.bytesRead

        // Calculate write throughput rate (in MB/s)
        let bytesWrittenDelta = disk.bytesWritten >= prevBytesWritten ? disk.bytesWritten - prevBytesWritten : 0
        let writeThroughputRate = (Double(bytesWrittenDelta) * normFactor) / (1024 * 1024)
        writeThroughputPlot.addDataPoint(writeThroughputRate)
        prevBytesWritten = disk.bytesWritten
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
        prevBytesRead = disk.bytesRead
        prevBytesWritten = disk.bytesWritten
        prevReadOps = disk.readIOPS
        prevWriteOps = disk.writeIOPS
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
    @Previewable @State var mockDisk = IscsiDisk(
        id: "disk-1",
        name: "RAM Disk 1",
        type: .ram,
        size: 1024 * 1024 * 1024,
        blockSize: 512,
        filePath: "memory://disk-1",
        bytesRead: 1024 * 512,
        bytesWritten: 512 * 256,
        readIOPS: 1000,
        writeIOPS: 800
    )

    DiskDetailView(disk: $mockDisk)
        .environmentObject(TargetViewModel())
}
