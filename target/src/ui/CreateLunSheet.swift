import SwiftUI

struct CreateLunSheet: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss

    let targetId: String

    @State private var lunNumber: String = "0"
    @State private var alias: String = ""
    @State private var selectedDiskId: String = ""
    @State private var readOnly: Bool = false

    private var lunInUse: Bool {
        guard let n = UInt64(lunNumber.trimmingCharacters(in: .whitespaces)),
              let target = viewModel.targets.first(where: { $0.id == targetId }) else { return false }
        return target.luns.contains { UInt64($0.id) == n }
    }

    var validationMessage: String? {
        guard let n = UInt64(lunNumber.trimmingCharacters(in: .whitespaces)), n <= 255 else {
            return "The LUN ID must be a number from 0 to 255."
        }
        _ = n
        if lunInUse { return "LUN \(lunNumber) is already in use on this target." }
        if selectedDiskId.isEmpty { return "Choose a disk." }
        return nil
    }

    var isValid: Bool { validationMessage == nil }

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
                        TextField("LUN ID", text: $lunNumber, prompt: Text("0"))
                            .labelsHidden()
                            .textFieldStyle(.roundedBorder)
                            .monospacedDigit()
                            .frame(width: 96)
                    }

                    LabeledContent("Alias") {
                        TextField("Alias", text: $alias, prompt: Text("Optional friendly name"))
                            .labelsHidden()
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
                            .labelsHidden()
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
                if let message = validationMessage {
                    Text(message)
                        .font(.caption)
                        .foregroundStyle(.red)
                }
                Spacer()
                Button("Cancel") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("Add LUN") {
                    guard isValid else { return }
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
