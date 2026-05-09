import SwiftUI

struct CreateLunSheet: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss

    let targetId: String

    @State private var lunNumber: String = "0"
    @State private var alias: String = ""
    @State private var selectedDiskId: String = ""
    @State private var readOnly: Bool = false

    var isValid: Bool {
        UInt64(lunNumber) != nil && !selectedDiskId.isEmpty
    }

    private var nextAvailableLunId: String {
        if let target = viewModel.targets.first(where: { $0.id == targetId }) {
            let usedIds = Set(target.luns.compactMap { UInt8($0.id) })
            for i in UInt8(0)...UInt8(255) {
                if !usedIds.contains(i) {
                    return String(i)
                }
            }
        }
        return "0"
    }

    /// Disks already mapped in this target (excluded from picker, matching Qt behavior)
    private var assignedDiskIds: Set<String> {
        guard let target = viewModel.targets.first(where: { $0.id == targetId }) else { return [] }
        return Set(target.luns.map { $0.diskId })
    }

    private var availableDisks: [IscsiDisk] {
        viewModel.disks.filter { !assignedDiskIds.contains($0.id) }
    }

    private var selectedDisk: IscsiDisk? {
        availableDisks.first(where: { $0.id == selectedDiskId })
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Form {
                Section("LUN Configuration") {
                    LabeledContent("LUN ID") {
                        TextField("0", text: $lunNumber)
                            .textFieldStyle(.roundedBorder)
                            .monospacedDigit()
                            .frame(width: 96)
                    }

                    LabeledContent("Alias") {
                        TextField("Optional friendly name", text: $alias)
                            .textFieldStyle(.roundedBorder)
                            .frame(maxWidth: .infinity)
                    }
                }

                Section("Disk Assignment") {
                    if availableDisks.isEmpty {
                        if viewModel.disks.isEmpty {
                            Text("No disks available. Create one first.")
                                .foregroundStyle(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                        } else {
                            Text("All disks are already mapped in this target.")
                                .foregroundStyle(.secondary)
                                .fixedSize(horizontal: false, vertical: true)
                        }
                    } else {
                        LabeledContent("Disk") {
                            Picker("Disk", selection: $selectedDiskId) {
                                Text("Select a disk").tag("")
                                ForEach(availableDisks) { disk in
                                    Text(diskDisplayName(disk))
                                        .tag(disk.id)
                                }
                            }
                            .pickerStyle(.menu)
                            .frame(minWidth: 320, maxWidth: .infinity, alignment: .leading)
                            .help(selectedDisk.map(diskDisplayName(_:)) ?? "")
                        }

                        if let disk = selectedDisk {
                            Text(diskDisplayName(disk))
                                .font(.caption)
                                .foregroundStyle(.secondary)
                                .lineLimit(2)
                                .fixedSize(horizontal: false, vertical: true)
                                .padding(.leading, 88)
                        }
                    }

                    Toggle("Read-Only LUN", isOn: $readOnly)
                }
            }

            HStack {
                Spacer()
                Button("Cancel") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("Add LUN") {
                    viewModel.addLUNToTarget(
                        targetId: targetId,
                        lunNumber: lunNumber,
                        diskId: selectedDiskId,
                        alias: alias,
                        readOnly: readOnly
                    )
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!isValid)
            }
        }
        .padding(20)
        .frame(minWidth: 560, idealWidth: 620, minHeight: 320)
        .onAppear {
            lunNumber = nextAvailableLunId
            if selectedDiskId.isEmpty {
                selectedDiskId = availableDisks.first?.id ?? ""
            }
        }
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

    private func diskDisplayName(_ disk: IscsiDisk) -> String {
        let trimmedAlias = disk.name.trimmingCharacters(in: .whitespacesAndNewlines)
        let typeText = disk.type.rawValue
        let sizeText = formatBytes(disk.size)
        if trimmedAlias.isEmpty || trimmedAlias == disk.id {
            return "\(disk.id) (\(typeText) - \(sizeText))"
        }
        return "\(disk.id) [\(trimmedAlias)] (\(typeText) - \(sizeText))"
    }
}

#Preview {
    CreateLunSheet(targetId: "iqn.example:target1")
        .environmentObject(TargetViewModel())
}
