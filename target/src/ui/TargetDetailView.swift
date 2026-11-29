import SwiftUI

struct TargetDetailView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Binding var target: IscsiTarget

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
                // 1. Performance GroupBox (2x2 grid, Qt: spacing = 4)
                GroupBox(label: Text("Performance")) {
                    VStack(spacing: 4) {
                        // Row 0: Read IOPS (green), Read Throughput (green)
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: readIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: readThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }

                        // Row 1: Write IOPS (amber), Write Throughput (amber)
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: writeIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: writeThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }
                    }
                    .padding(.top, 8)
                }

                // 2. Target Information GroupBox (read-only labels)
                GroupBox(label: Text("Target Information")) {
                    VStack(alignment: .leading, spacing: 12) {
                        HStack {
                            Text("Target Name:")
                                .frame(minWidth: 120, alignment: .leading)
                            Spacer()
                            Text(target.id)
                                .textSelection(.enabled)
                                .font(.system(.caption, design: .monospaced))
                        }

                        HStack {
                            Text("Active Sessions:")
                                .frame(minWidth: 120, alignment: .leading)
                            Spacer()
                            Text("\(target.activeSessions)")
                        }
                    }
                    .padding(.top, 8)
                }

                // 3. Target Settings GroupBox (editable)
                GroupBox(label: Text("Target Settings")) {
                    VStack(alignment: .leading, spacing: 12) {
                        // Enabled checkbox
                        Toggle("Enabled", isOn: $target.enabled)

                        // Alias text field
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Alias:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            TextField("Optional alias", text: $target.alias)
                                .textFieldStyle(.roundedBorder)
                        }

                        // Listen Address text field
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Listen Address:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            TextField("0.0.0.0", text: $target.listenAddress)
                                .textFieldStyle(.roundedBorder)
                        }

                        // Listen Port spinner
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Listen Port:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            HStack {
                                Stepper(
                                    "",
                                    value: $target.listenPort,
                                    in: 1...65535
                                )
                                TextField("3260", value: $target.listenPort, format: .number)
                                    .textFieldStyle(.roundedBorder)
                                    .frame(maxWidth: 100)
                            }
                        }
                    }
                    .padding(.top, 8)
                }

                // 4. CHAP Authentication GroupBox (editable with conditional fields)
                GroupBox(label: Text("CHAP Authentication")) {
                    VStack(alignment: .leading, spacing: 12) {
                        // Require CHAP Authentication checkbox
                        Toggle("Require CHAP Authentication", isOn: $target.chapRequired)

                        // Username field (enabled when CHAP required)
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Username:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            TextField("", text: $target.chapUsername)
                                .textFieldStyle(.roundedBorder)
                                .disabled(!target.chapRequired)
                        }

                        // Secret field (enabled when CHAP required)
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Secret:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            SecureField("", text: $target.chapSecret)
                                .textFieldStyle(.roundedBorder)
                                .disabled(!target.chapRequired)
                        }

                        Divider()

                        // Enable Mutual CHAP checkbox (enabled when CHAP required)
                        Toggle("Enable Mutual CHAP", isOn: $target.mutualChapEnabled)
                            .disabled(!target.chapRequired)

                        // Mutual Username field (enabled when mutual CHAP enabled)
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Mutual Username:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            TextField("", text: $target.mutualChapUsername)
                                .textFieldStyle(.roundedBorder)
                                .disabled(!target.mutualChapEnabled || !target.chapRequired)
                        }

                        // Mutual Secret field (enabled when mutual CHAP enabled)
                        VStack(alignment: .leading, spacing: 4) {
                            Text("Mutual Secret:")
                                .font(.caption)
                                .foregroundColor(.secondary)
                            SecureField("", text: $target.mutualChapSecret)
                                .textFieldStyle(.roundedBorder)
                                .disabled(!target.mutualChapEnabled || !target.chapRequired)
                        }
                    }
                    .padding(.top, 8)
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
        .onChange(of: target.settings) {
            viewModel.scheduleApplyTargetSettings(id: target.id)
        }
        .onDisappear(perform: stopRefreshTimer)
    }

    private func refreshPerformance() {
        let normFactor = 1000.0 / Double(max(AppConfig.shared.refreshIntervalMs, 1))

        // Read IOPS
        let readOpsDelta = target.readIOPS >= prevReadOps ? target.readIOPS - prevReadOps : 0
        let readIopsRate = Double(readOpsDelta) * normFactor
        readIopsPlot.addDataPoint(readIopsRate)
        prevReadOps = target.readIOPS

        // Write IOPS
        let writeOpsDelta = target.writeIOPS >= prevWriteOps ? target.writeIOPS - prevWriteOps : 0
        let writeIopsRate = Double(writeOpsDelta) * normFactor
        writeIopsPlot.addDataPoint(writeIopsRate)
        prevWriteOps = target.writeIOPS

        // Read Throughput (convert bytes to MB/s)
        let readBytesDelta = target.bytesRead >= prevBytesRead ? target.bytesRead - prevBytesRead : 0
        let readThroughputMB = Double(readBytesDelta) * normFactor / (1024.0 * 1024.0)
        readThroughputPlot.addDataPoint(readThroughputMB)
        prevBytesRead = target.bytesRead

        // Write Throughput (convert bytes to MB/s)
        let writeBytesDelta = target.bytesWritten >= prevBytesWritten ? target.bytesWritten - prevBytesWritten : 0
        let writeThroughputMB = Double(writeBytesDelta) * normFactor / (1024.0 * 1024.0)
        writeThroughputPlot.addDataPoint(writeThroughputMB)
        prevBytesWritten = target.bytesWritten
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
        prevBytesRead = target.bytesRead
        prevBytesWritten = target.bytesWritten
        prevReadOps = target.readIOPS
        prevWriteOps = target.writeIOPS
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
    @Previewable @State var mockTarget = IscsiTarget(
        id: "iqn.2024-01.com.example:target1",
        alias: "Production Target",
        listenAddress: "0.0.0.0",
        listenPort: 3260,
        enabled: true,
        chapRequired: true,
        chapUsername: "user1",
        chapSecret: "secret1",
        mutualChapEnabled: false,
        mutualChapUsername: "",
        mutualChapSecret: "",
        activeSessions: 2,
        bytesRead: 10 * 1024 * 1024,
        bytesWritten: 5 * 1024 * 1024,
        readIOPS: 1200,
        writeIOPS: 800
    )

    TargetDetailView(target: $mockTarget)
        .environmentObject(TargetViewModel())
}
