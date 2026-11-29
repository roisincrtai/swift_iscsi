import SwiftUI

struct CreateDiskSheet: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss

    @State private var storageId: String = ""
    @State private var alias: String = ""
    @State private var selectedType: DiskType = .ram
    @State private var size: Int = 256
    @State private var sizeUnit: SizeUnit = .mb
    @State private var blockSize: String = "512"

    // Type-specific options
    @State private var vdFilePath: String = ""
    @State private var pdDevice: String = ""
    @State private var cdImagePath: String = ""
    @State private var tapeBackend: Int = 0  // 0=RAM, 1=File, 2=Physical
    @State private var tapeFilePath: String = ""
    @State private var tapePdDevice: String = ""

    /// Storage IDs are unique; a size is needed for every type that creates
    /// its own backing (RAM, new virtual disk, RAM/file tape).
    private var idInUse: Bool {
        let id = storageId.trimmingCharacters(in: .whitespaces)
        return viewModel.disks.contains { $0.id == id }
    }
    private var needsSize: Bool {
        switch selectedType {
        case .ram, .virtual: return true
        case .tape: return tapeBackend != 2
        default: return false
        }
    }
    var validationMessage: String? {
        if storageId.trimmingCharacters(in: .whitespaces).isEmpty { return "Enter a storage ID." }
        if idInUse { return "A storage with this ID already exists." }
        if needsSize && size <= 0 { return "The size must be greater than zero." }
        return nil
    }

    var isValid: Bool {
        validationMessage == nil && validatePathsForType()
    }

    private func validatePathsForType() -> Bool {
        switch selectedType {
        case .ram:
            return true
        case .virtual:
            return !vdFilePath.trimmingCharacters(in: .whitespaces).isEmpty
        case .physical:
            return !pdDevice.trimmingCharacters(in: .whitespaces).isEmpty
        case .cdrom:
            return !cdImagePath.trimmingCharacters(in: .whitespaces).isEmpty
        case .tape:
            if tapeBackend == 0 { return true }
            if tapeBackend == 1 { return !tapeFilePath.trimmingCharacters(in: .whitespaces).isEmpty }
            if tapeBackend == 2 { return !tapePdDevice.trimmingCharacters(in: .whitespaces).isEmpty }
            return false
        }
    }

    var computedSize: UInt64 {
        let baseSize = UInt64(size) * sizeUnit.bytes
        // Round up to sector (block) size boundary
        let bs = UInt64(blockSize) ?? 512
        if bs > 0 && baseSize % bs != 0 {
            return ((baseSize + bs - 1) / bs) * bs
        }
        return baseSize
    }

    var body: some View {
        VStack(spacing: 0) {
            // Title bar
            Text("Create Storage")
                .font(.headline)
                .padding(.top, 16)
                .padding(.bottom, 8)

            Divider()

            // Scrollable content
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    // Storage Identity
                    GroupBox("Storage Identity") {
                        VStack(alignment: .leading, spacing: 8) {
                            dialogField("Storage ID:") {
                                TextField("e.g. ramdisk0, vdisk0, cdrom0, tape0", text: $storageId)
                                    .textFieldStyle(.roundedBorder)
                            }
                            dialogField("Alias:") {
                                TextField("Optional friendly name", text: $alias)
                                    .textFieldStyle(.roundedBorder)
                            }
                        }
                        .padding(8)
                    }

                    // Storage Type
                    GroupBox("Storage Type") {
                        VStack(alignment: .leading, spacing: 8) {
                            Picker("Storage Type", selection: $selectedType) {
                                Text("RAM Disk (in-memory, volatile)").tag(DiskType.ram)
                                Text("Virtual Disk (file-backed, persistent)").tag(DiskType.virtual)
                                Text("Physical Disk (USB drive or unmounted disk)").tag(DiskType.physical)
                                Text("CD-ROM (ISO/DMG image, read-only)").tag(DiskType.cdrom)
                                Text("Virtual Tape (sequential access, SSC)").tag(DiskType.tape)
                            }
                            .labelsHidden()
                            .pickerStyle(.radioGroup)
                        }
                        .padding(8)
                    }

                    // Type-Specific Options
                    if selectedType == .virtual {
                        GroupBox("Virtual Disk File") {
                            VStack(alignment: .leading, spacing: 8) {
                                dialogField("File Path:") {
                                    HStack(spacing: 4) {
                                        TextField("Path to new disk image file (will be created)", text: $vdFilePath)
                                            .textFieldStyle(.roundedBorder)
                                        Button("Browse...") {
                                            browseForFile(binding: $vdFilePath, fileTypes: false)
                                        }
                                        .frame(maxWidth: 100)
                                    }
                                }
                            }
                            .padding(8)
                        }
                    }

                    if selectedType == .physical {
                        GroupBox("Physical Disk Device") {
                            VStack(alignment: .leading, spacing: 8) {
                                dialogField("Device:") {
                                    HStack(spacing: 4) {
                                        Picker("", selection: $pdDevice) {
                                            Text("(No devices found)").tag("")
                                        }
                                        .frame(minWidth: 300)
                                        Button("Refresh") { }
                                            .frame(maxWidth: 80)
                                    }
                                }
                                Text("Only unmounted external disks (USB drives) are listed.\nSystem disks are excluded for safety.")
                                    .font(.caption)
                                    .foregroundColor(.secondary)
                            }
                            .padding(8)
                        }
                    }

                    if selectedType == .cdrom {
                        GroupBox("CD-ROM Image") {
                            VStack(alignment: .leading, spacing: 8) {
                                dialogField("Image File:") {
                                    HStack(spacing: 4) {
                                        TextField("Path to ISO or DMG image file", text: $cdImagePath)
                                            .textFieldStyle(.roundedBorder)
                                        Button("Browse...") {
                                            browseForFile(binding: $cdImagePath, fileTypes: true)
                                        }
                                        .frame(maxWidth: 100)
                                    }
                                }
                                Text("Select an ISO or DMG file to share as a read-only CD-ROM.\nThe initiator will see this as a SCSI CD-ROM device.")
                                    .font(.caption)
                                    .foregroundColor(.secondary)
                            }
                            .padding(8)
                        }
                    }

                    if selectedType == .tape {
                        GroupBox("Virtual Tape") {
                            VStack(alignment: .leading, spacing: 8) {
                                dialogField("Backend:") {
                                    Picker("", selection: $tapeBackend) {
                                        Text("RAM (in-memory, volatile)").tag(0)
                                        Text("File (persistent)").tag(1)
                                        Text("Physical Device").tag(2)
                                    }
                                    .pickerStyle(.menu)
                                }
                                if tapeBackend == 1 {
                                    dialogField("File Path:") {
                                        HStack(spacing: 4) {
                                            TextField("Path to tape image file", text: $tapeFilePath)
                                                .textFieldStyle(.roundedBorder)
                                            Button("Browse...") {
                                                browseForFile(binding: $tapeFilePath, fileTypes: false)
                                            }
                                            .frame(maxWidth: 100)
                                        }
                                    }
                                }
                                if tapeBackend == 2 {
                                    dialogField("Device:") {
                                        HStack(spacing: 4) {
                                            Picker("", selection: $tapePdDevice) {
                                                Text("(No devices found)").tag("")
                                            }
                                            .frame(minWidth: 250)
                                            Button("Refresh") { }
                                                .frame(maxWidth: 80)
                                        }
                                    }
                                }
                                Text("Virtual tape emulates a SCSI SSC (tape) device.\nChoose a backend: RAM for volatile, File for persistent,\nor Physical for a raw device.")
                                    .font(.caption)
                                    .foregroundColor(.secondary)
                            }
                            .padding(8)
                        }
                    }

                    // Storage Settings
                    if shouldShowSizeControls() {
                        GroupBox("Storage Settings") {
                            VStack(alignment: .leading, spacing: 8) {
                                dialogField("Size:") {
                                    HStack(spacing: 4) {
                                        TextField("", value: $size, format: .number)
                                            .textFieldStyle(.roundedBorder)
                                            .monospacedDigit()
                                            .frame(width: 100)
                                        Picker("", selection: $sizeUnit) {
                                            Text("MB").tag(SizeUnit.mb)
                                            Text("GB").tag(SizeUnit.gb)
                                            Text("TB").tag(SizeUnit.tb)
                                        }
                                        .pickerStyle(.menu)
                                        .frame(maxWidth: 80)
                                        Spacer()
                                    }
                                }
                                dialogField("Block Size:") {
                                    Picker("", selection: $blockSize) {
                                        Text("512").tag("512")
                                        Text("1024").tag("1024")
                                        Text("2048").tag("2048")
                                        Text("4096").tag("4096")
                                    }
                                    .pickerStyle(.menu)
                                    .frame(maxWidth: 120)
                                }
                            }
                            .padding(8)
                        }
                    }
                }
                .padding(16)
            }

            Divider()

            // Button bar (Qt: QDialogButtonBox Ok|Cancel)
            HStack {
                if let message = validationMessage {
                    Text(message)
                        .font(.caption)
                        .foregroundStyle(.red)
                }
                Spacer()
                Button("Cancel") { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button("OK") {
                    guard isValid else { return }
                    let filePath = getFilePathForType()
                    viewModel.addDisk(
                        id: storageId,
                        name: alias,
                        type: selectedType,
                        size: computedSize,
                        blockSize: UInt32(blockSize) ?? 512,
                        filePath: filePath
                    )
                    dismiss()
                }
                .keyboardShortcut(.defaultAction)
                .disabled(!isValid)
            }
            .padding(16)
        }
        // The form scrolls; keep the OK/Cancel row on screen on short displays.
        .frame(width: 520, height: min(580, (NSScreen.main?.visibleFrame.height ?? 800) - 140))
        .onAppear { initializeDefaults() }
    }

    // MARK: - Helper: form field row (label left, content right)
    private func dialogField<Content: View>(_ label: String, @ViewBuilder content: () -> Content) -> some View {
        HStack(alignment: .firstTextBaseline) {
            Text(label)
                .frame(width: 100, alignment: .trailing)
            content()
        }
    }

    private func shouldShowSizeControls() -> Bool {
        switch selectedType {
        case .ram, .virtual: return true
        case .physical, .cdrom: return false
        case .tape: return tapeBackend == 0 || tapeBackend == 1
        }
    }

    private func getFilePathForType() -> String {
        switch selectedType {
        case .ram: return ""
        case .virtual: return vdFilePath
        case .physical: return pdDevice
        case .cdrom: return cdImagePath
        case .tape:
            if tapeBackend == 0 { return "" }
            if tapeBackend == 1 { return tapeFilePath }
            if tapeBackend == 2 { return tapePdDevice }
            return ""
        }
    }

    private func initializeDefaults() {
        if storageId.isEmpty {
            let timestamp = UInt64(Date().timeIntervalSince1970 * 1000) % 10000
            storageId = "disk_\(timestamp)"
        }
        if vdFilePath.isEmpty {
            let timestamp = Int(Date().timeIntervalSince1970)
            let home = FileManager.default.homeDirectoryForCurrentUser.path
            vdFilePath = "\(home)/Documents/cetusiscsi/virtual_disk/vdisk_\(timestamp).img"
        }
        if selectedType == .cdrom {
            blockSize = "2048"
        }
    }

    private func browseForFile(binding: Binding<String>, fileTypes: Bool) {
        let panel = NSOpenPanel()
        panel.canChooseFiles = fileTypes
        panel.canChooseDirectories = !fileTypes
        panel.allowsMultipleSelection = false
        if panel.runModal() == .OK, let url = panel.url {
            binding.wrappedValue = url.path
        }
    }
}

// MARK: - Size Unit Enum

enum SizeUnit: Equatable, Hashable, CaseIterable {
    case mb, gb, tb

    var bytes: UInt64 {
        switch self {
        case .mb: return 1024 * 1024
        case .gb: return 1024 * 1024 * 1024
        case .tb: return 1024 * 1024 * 1024 * 1024
        }
    }
}

#Preview {
    CreateDiskSheet()
        .environmentObject(TargetViewModel())
}
