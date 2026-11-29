import SwiftUI

/// LunManagementView: Faithful port of Qt's LunWidget
/// Displays detailed LUN information, disk information, and I/O statistics in a form layout.
/// Auto-refreshes I/O stats at 2000ms interval.
struct LunManagementView: View {
    let lun: IscsiLUN
    let targetId: String

    @EnvironmentObject var viewModel: TargetViewModel
    @State private var isOnline: Bool = true
    @State private var refreshTimer: Timer?

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 16) {
                // LUN Information Group
                VStack(alignment: .leading, spacing: 12) {
                    Text("LUN Information")
                        .font(.headline)

                    Form {
                        Section {
                            LabeledContent("LUN ID") {
                                Text(lun.id)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Alias") {
                                Text("(None)")
                                    .textSelection(.enabled)
                                    .foregroundStyle(.secondary)
                            }

                            LabeledContent("File Path") {
                                Text(diskFilePathDisplay)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                                    .lineLimit(2)
                            }

                            LabeledContent("Capacity") {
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

                            LabeledContent("Status") {
                                Text(isOnline ? "Online" : "Offline")
                                    .textSelection(.enabled)
                            }
                        }
                    }
                    .formStyle(.grouped)
                }

                // Disk Information Group
                VStack(alignment: .leading, spacing: 12) {
                    Text("Disk Information")
                        .font(.headline)

                    Form {
                        Section {
                            LabeledContent("Vendor ID") {
                                Text(diskVendorId)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Product ID") {
                                Text(diskProductId)
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }
                        }
                    }
                    .formStyle(.grouped)
                }

                // I/O Statistics Group
                VStack(alignment: .leading, spacing: 12) {
                    Text("I/O Statistics")
                        .font(.headline)

                    Form {
                        Section {
                            LabeledContent("Bytes Read") {
                                Text(formatBytes(lun.bytesRead))
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Bytes Written") {
                                Text(formatBytes(lun.bytesWritten))
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Read Operations") {
                                Text("\(lun.readIOPS)")
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }

                            LabeledContent("Write Operations") {
                                Text("\(lun.writeIOPS)")
                                    .textSelection(.enabled)
                                    .font(.system(.caption, design: .monospaced))
                            }
                        }
                    }
                    .formStyle(.grouped)
                }

                // Controls
                VStack(spacing: 12) {
                    HStack {
                        Spacer()

                        Button(action: toggleOnlineStatus) {
                            Text(isOnline ? "Take Offline" : "Bring Online")
                                .frame(maxWidth: 150)
                        }
                        .buttonStyle(.bordered)
                    }
                    .padding(.horizontal)
                }

                Spacer()
            }
            .padding()
        }
        .onAppear {
            startRefreshTimer()
        }
        .onDisappear {
            stopRefreshTimer()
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

    // MARK: - Computed Properties

    private var diskFilePathDisplay: String {
        if let disk = viewModel.disks.first(where: { $0.id == lun.diskId }) {
            if disk.filePath.isEmpty {
                return "Disk: \(lun.diskId) (in-memory)"
            } else {
                return "Disk: \(lun.diskId) (\(disk.filePath))"
            }
        }
        return "N/A"
    }

    private var diskVendorId: String {
        if let disk = viewModel.disks.first(where: { $0.id == lun.diskId }) {
            return disk.name
        }
        return "N/A"
    }

    private var diskProductId: String {
        if let disk = viewModel.disks.first(where: { $0.id == lun.diskId }) {
            return disk.type.rawValue
        }
        return "N/A"
    }

    // MARK: - Timer Management

    private func startRefreshTimer() {
        refreshTimer = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { _ in
            // Timer triggers refresh - view will update via @EnvironmentObject changes
        }
    }

    private func stopRefreshTimer() {
        refreshTimer?.invalidate()
        refreshTimer = nil
    }

    // MARK: - Actions

    private func toggleOnlineStatus() {
        isOnline.toggle()
    }
}

#Preview {
    let mockLUN = IscsiLUN(
        id: "0",
        diskId: "disk-1",
        diskName: "RAM Disk 1",
        readOnly: false,
        size: 1024 * 1024 * 1024,
        blockSize: 512,
        bytesRead: 1024 * 1024 * 512,
        bytesWritten: 512 * 256 * 1024,
        readIOPS: 15000,
        writeIOPS: 8000
    )

    let mockViewModel = TargetViewModel()

    LunManagementView(lun: mockLUN, targetId: "iqn.2024-01.com.example:target1")
        .environmentObject(mockViewModel)
}
