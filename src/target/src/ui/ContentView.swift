import SwiftUI
import UniformTypeIdentifiers

struct ContentView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @ObservedObject private var appConfig = AppConfig.shared

    var body: some View {
        VStack(spacing: 0) {
            // Toolbar — matches Qt's QToolBar "Main Toolbar"
            ToolbarView()

            Divider()

            VSplitView {
                // Main content: tree (left) + detail panel (right)
                HSplitView {
                    // Left: Tree navigation (QTreeWidget)
                    TreeNavigationView()
                        .frame(minWidth: 200, idealWidth: 250, maxWidth: 320)

                    // Right: Stacked detail panel
                    DetailPanelView()
                        .frame(maxWidth: .infinity, maxHeight: .infinity)
                }
                .layoutPriority(1)

                // Bottom: Protocol Log dock (QDockWidget)
                if viewModel.showProtocolLog && !viewModel.isProtocolLogFloating {
                    LogView(mode: .docked)
                        .frame(minHeight: 163, idealHeight: 286, maxHeight: 488)
                }
            }

            // Status bar (QStatusBar)
            StatusBarView()
        }
        .onAppear {
            syncProtocolLogWindow()
        }
        .onChange(of: viewModel.showProtocolLog) {
            syncProtocolLogWindow()
        }
        .onChange(of: viewModel.isProtocolLogFloating) {
            syncProtocolLogWindow()
        }
        .onChange(of: viewModel.selectedTreeItem) {
            // Sync selectedDiskId and selectedTargetId from tree selection
            switch viewModel.selectedTreeItem {
            case .disk(let id):
                viewModel.selectedDiskId = id
                viewModel.selectedTargetId = nil
            case .target(let id):
                viewModel.selectedTargetId = id
                viewModel.selectedDiskId = nil
            case .targetSessions(let id), .targetLuns(let id):
                viewModel.selectedTargetId = id
                viewModel.selectedDiskId = nil
            case .lun(let targetId, _):
                viewModel.selectedTargetId = targetId
                viewModel.selectedDiskId = nil
            case .storageFolder:
                viewModel.selectedDiskId = nil
                viewModel.selectedTargetId = nil
            case .targetsFolder:
                viewModel.selectedDiskId = nil
                viewModel.selectedTargetId = nil
            default:
                viewModel.selectedDiskId = nil
                viewModel.selectedTargetId = nil
            }
        }
        .sheet(isPresented: $viewModel.showSettingsSheet) {
            SettingsView()
                .frame(minWidth: 500, minHeight: 480)
        }
        .sheet(isPresented: $viewModel.showCreateDiskSheet) {
            CreateDiskSheet()
        }
        .sheet(isPresented: $viewModel.showCreateTargetSheet) {
            CreateTargetSheet()
                .frame(minWidth: 560, minHeight: 380)
        }
        .sheet(isPresented: $viewModel.showCreateLunSheet) {
            if let targetId = viewModel.selectedTargetId {
                CreateLunSheet(targetId: targetId)
                    .frame(minWidth: 560, minHeight: 320)
            }
        }
    }

    private func syncProtocolLogWindow() {
        if viewModel.showProtocolLog && viewModel.isProtocolLogFloating {
            ProtocolLogWindowController.shared.show(viewModel: viewModel)
        } else {
            ProtocolLogWindowController.shared.close(programmatic: true)
        }
    }
}

// MARK: - Toolbar View (port of Qt's QToolBar "Main Toolbar")

struct ToolbarView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    private var addLunTargetId: String? {
        switch viewModel.selectedTreeItem {
        case .target(let id)?:
            return id
        case .targetSessions(let id)?:
            return id
        case .targetLuns(let id)?:
            return id
        case .lun(let targetId, _)?:
            return targetId
        default:
            return viewModel.selectedTargetId
        }
    }

    /// Returns true if the given disk is mapped to any LUN across all targets
    private func isDiskMappedToAnyLun(_ diskId: String) -> Bool {
        viewModel.targets.contains { target in
            target.luns.contains { lun in lun.diskId == diskId }
        }
    }

    private var selectedLunContext: (targetId: String, lunId: String)? {
        guard case let .lun(targetId, lunId)? = viewModel.selectedTreeItem else {
            return nil
        }
        return (targetId, lunId)
    }

    var body: some View {
        // On a narrow window the row scrolls instead of widening the window.
        ViewThatFits(in: .horizontal) {
            buttonRow
            ScrollView(.horizontal, showsIndicators: false) { buttonRow }
        }
        .padding(.horizontal, 8)
        .padding(.vertical, 6)
    }

    private var buttonRow: some View {
        HStack(spacing: 8) {
            // Start/Stop Portal (single toggle button)
            Button {
                if viewModel.portalListening {
                    viewModel.stopPortal()
                } else {
                    viewModel.startPortal()
                }
            } label: {
                if viewModel.portalListening {
                    Label("Stop Portal", systemImage: "stop.fill")
                } else {
                    Label("Start Portal", systemImage: "play.fill")
                }
            }

            Divider()
                .frame(height: 20)
                .padding(.horizontal, 4)

            // Add Storage
            Button {
                viewModel.showCreateDiskSheet = true
            } label: {
                Label("Add Storage", systemImage: "plus")
            }

            // Delete Storage — enabled only when a disk is selected AND not mapped to any LUN
            Button {
                if let diskId = viewModel.selectedDiskId {
                    viewModel.removeDisk(id: diskId)
                    viewModel.selectedDiskId = nil
                    viewModel.selectedTreeItem = .storageFolder
                }
            } label: {
                Label("Delete Storage", systemImage: "minus")
            }
            .disabled(viewModel.selectedDiskId == nil || isDiskMappedToAnyLun(viewModel.selectedDiskId ?? ""))
            .help(viewModel.selectedDiskId != nil && isDiskMappedToAnyLun(viewModel.selectedDiskId!)
                ? "Unmap all LUNs using this disk before deleting"
                : "Delete the selected storage")

            Divider()
                .frame(height: 20)
                .padding(.horizontal, 4)

            // Add Target
            Button {
                viewModel.showCreateTargetSheet = true
            } label: {
                Label("Add Target", systemImage: "plus")
            }

            // Delete Target
            Button {
                if let targetId = viewModel.selectedTargetId {
                    viewModel.removeTarget(id: targetId)
                    viewModel.selectedTargetId = nil
                    viewModel.selectedTreeItem = .targetsFolder
                }
            } label: {
                Label("Delete Target", systemImage: "minus")
            }
            .disabled(viewModel.selectedTargetId == nil)

            Divider()
                .frame(height: 20)
                .padding(.horizontal, 4)

            // Add LUN
            Button {
                if let targetId = addLunTargetId {
                    viewModel.selectedTargetId = targetId
                    viewModel.showCreateLunSheet = true
                }
            } label: {
                Label("Add LUN", systemImage: "plus")
            }
            .disabled(addLunTargetId == nil)

            // Delete LUN
            Button {
                if let ctx = selectedLunContext {
                    viewModel.removeLUN(targetId: ctx.targetId, lunId: ctx.lunId)
                    viewModel.selectedTreeItem = .target(id: ctx.targetId)
                }
            } label: {
                Label("Delete LUN", systemImage: "minus")
            }
            .disabled(selectedLunContext == nil)

            Divider()
                .frame(height: 20)
                .padding(.horizontal, 4)

            Toggle(
                "Protocol log",
                isOn: Binding(
                    get: { viewModel.showProtocolLog },
                    set: { isShown in
                        if isShown {
                            viewModel.showProtocolLog = true
                        } else {
                            viewModel.showProtocolLog = false
                            viewModel.isProtocolLogFloating = false
                        }
                    }
                )
            )
            .toggleStyle(.checkbox)
            .help("Show or hide the protocol log")

            Spacer(minLength: 0)
        }
        .fixedSize(horizontal: false, vertical: true)
    }
}

// MARK: - Tree Navigation View (port of QTreeWidget)

struct TreeNavigationView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.controlActiveState) private var controlActiveState

    var body: some View {
        List {
            // Root node: "iSCSI Targets" — matches Qt QTreeWidget root item
            // All other items are children of this root node
            DisclosureGroup(isExpanded: $viewModel.rootNodeExpanded) {
                // Configuration (leaf node — gear icon)
                treeSelectionRow(
                    "Configuration",
                    systemImage: "gearshape",
                    selection: .configuration
                )

                // Storage (expandable)
                DisclosureGroup(isExpanded: $viewModel.storageNodeExpanded) {
                    ForEach(viewModel.disks) { disk in
                        treeSelectionRow(
                            storageDisplayName(for: disk),
                            systemImage: "internaldrive",
                            selection: .disk(id: disk.id)
                        )
                            .contextMenu {
                                Button("Remove Storage") {
                                    viewModel.removeDisk(id: disk.id)
                                }
                            }
                    }
                } label: {
                    disclosureSelectionLabel(
                        "Storage",
                        systemImage: "externaldrive",
                        selection: .storageFolder
                    )
                        .contextMenu {
                            Button("Add Storage...") {
                                viewModel.showCreateDiskSheet = true
                            }
                        }
                }

                // Targets (expandable)
                DisclosureGroup(isExpanded: $viewModel.targetsNodeExpanded) {
                    ForEach(viewModel.targets) { target in
                        DisclosureGroup {
                            // Sessions leaf
                            treeSelectionRow(
                                "Sessions (\(viewModel.sessionsForTarget(target.id).count))",
                                systemImage: "person.2",
                                selection: .targetSessions(targetId: target.id)
                            )

                            // LUNs (expandable)
                            DisclosureGroup {
                                ForEach(target.luns) { lun in
                                    treeSelectionRow(
                                        lunDisplayName(lun),
                                        systemImage: "internaldrive",
                                        selection: .lun(targetId: target.id, lunId: lun.id)
                                    )
                                        .contextMenu {
                                            Button("Remove LUN") {
                                                viewModel.removeLUN(targetId: target.id, lunId: lun.id)
                                            }
                                        }
                                }
                            } label: {
                                disclosureSelectionLabel(
                                    "LUNs (\(target.luns.count))",
                                    systemImage: "externaldrive",
                                    selection: .targetLuns(targetId: target.id)
                                )
                                .contextMenu {
                                    Button("Add LUN...") {
                                        viewModel.selectedTargetId = target.id
                                        viewModel.showCreateLunSheet = true
                                    }
                                }
                            }
                        } label: {
                            disclosureSelectionLabel(
                                target.alias.isEmpty ? target.id : "\(target.id) (\(target.alias))",
                                systemImage: "network",
                                selection: .target(id: target.id)
                            )
                            .contextMenu {
                                Button("Add LUN...") {
                                    viewModel.selectedTargetId = target.id
                                    viewModel.showCreateLunSheet = true
                                }
                                Divider()
                                Button("Delete Target") {
                                    viewModel.removeTarget(id: target.id)
                                }
                            }
                        }
                    }
                } label: {
                    disclosureSelectionLabel(
                        "Targets",
                        systemImage: "network",
                        selection: .targetsFolder
                    )
                        .contextMenu {
                            Button("Add New Target...") {
                                viewModel.showCreateTargetSheet = true
                            }
                        }
                }
            } label: {
                disclosureSelectionLabel(
                    "iSCSI Targets",
                    systemImage: "server.rack",
                    selection: .dashboard
                )
            }
        }
        .listStyle(.sidebar)
    }

    private func treeSelectionRow(
        _ title: String,
        systemImage: String,
        selection: TreeSelection
    ) -> some View {
        let isSelected = viewModel.selectedTreeItem == selection
        return Button {
            viewModel.selectedTreeItem = selection
        } label: {
            Label(title, systemImage: systemImage)
                .foregroundColor(treeRowForegroundColor(isSelected: isSelected))
                .padding(.vertical, 4)
                .padding(.horizontal, 6)
                .frame(maxWidth: .infinity, alignment: .leading)
                .background(
                    RoundedRectangle(cornerRadius: 6, style: .continuous)
                        .fill(treeRowBackgroundColor(isSelected: isSelected))
                )
                .contentShape(RoundedRectangle(cornerRadius: 6, style: .continuous))
        }
        .buttonStyle(.plain)
    }

    private func disclosureSelectionLabel(
        _ title: String,
        systemImage: String,
        selection: TreeSelection
    ) -> some View {
        treeSelectionRow(title, systemImage: systemImage, selection: selection)
    }

    private func treeRowBackgroundColor(isSelected: Bool) -> Color {
        guard isSelected else { return .clear }
        if controlActiveState == .inactive {
            return Color.secondary.opacity(0.18)
        }
        return Color.accentColor.opacity(0.9)
    }

    private func treeRowForegroundColor(isSelected: Bool) -> Color {
        guard isSelected else { return .primary }
        return controlActiveState == .inactive ? .primary : .white
    }

    private func storageDisplayName(for disk: IscsiDisk) -> String {
        let trimmedName = disk.name.trimmingCharacters(in: .whitespacesAndNewlines)
        let typeText = treeDiskTypeString(disk.type)
        let sizeText = formatBytes(disk.size)
        if trimmedName.isEmpty || trimmedName == disk.id {
            return "\(disk.id) (\(typeText) - \(sizeText))"
        }
        return "\(disk.id) [\(trimmedName)] (\(typeText) - \(sizeText))"
    }

    private func lunDisplayName(_ lun: IscsiLUN) -> String {
        let trimmedAlias = lun.alias.trimmingCharacters(in: .whitespacesAndNewlines)
        let sizeText = formatBytes(lun.size)
        var text = "LUN \(lun.id)"
        if !trimmedAlias.isEmpty {
            text += " (\(trimmedAlias))"
        }
        text += " [\(lun.diskId)] - \(sizeText)"
        return text
    }

    private func treeDiskTypeString(_ type: DiskType) -> String {
        switch type {
        case .ram: return "RAM"
        case .virtual: return "Virtual"
        case .physical: return "Physical"
        case .cdrom: return "CD-ROM"
        case .tape: return "Tape"
        }
    }
}

// MARK: - Detail Panel View (port of QStackedWidget)

struct DetailPanelView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    var body: some View {
        Group {
            switch viewModel.selectedTreeItem {
            case .dashboard:
                DashboardView()
            case .configuration:
                ConfigurationPanelView()
            case .storageFolder:
                StorageDashboardView()
            case .disk(let diskId):
                if let index = viewModel.disks.firstIndex(where: { $0.id == diskId }) {
                    DiskDetailView(disk: $viewModel.disks[index])
                } else {
                    Text("Disk not found")
                }
            case .targetsFolder:
                TargetsDashboardView()
            case .target(let targetId):
                if let index = viewModel.targets.firstIndex(where: { $0.id == targetId }) {
                    TargetDetailView(target: $viewModel.targets[index])
                } else {
                    Text("Target not found")
                }
            case .targetSessions(let targetId):
                SessionsView(targetId: targetId)
            case .targetLuns(let targetId):
                if let index = viewModel.targets.firstIndex(where: { $0.id == targetId }) {
                    LunsDashboardView(target: $viewModel.targets[index])
                } else {
                    Text("Target not found")
                }
            case .lun(let targetId, let lunId):
                if let targetIndex = viewModel.targets.firstIndex(where: { $0.id == targetId }),
                   let lunIndex = viewModel.targets[targetIndex].luns.firstIndex(where: { $0.id == lunId }) {
                    LunDetailView(
                        lun: $viewModel.targets[targetIndex].luns[lunIndex],
                        targetId: viewModel.targets[targetIndex].id
                    )
                } else {
                    Text("LUN not found")
                }
            case .none:
                DashboardView()
            }
        }
    }
}

// MARK: - Configuration Panel View (port of createConfigPanel() in target_mainwindow.cpp)
// This is the iSCSI configuration shown when "Configuration" is selected in the tree.

struct ConfigurationPanelView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @ObservedObject private var appConfig = AppConfig.shared

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                // SCSI Device Identity
                GroupBox("SCSI Device Identity") {
                    Form {
                        // Empty TextField title strings.  When a
                        // TextField's title is non-empty, SwiftUI renders it as
                        // a prompt/placeholder ALONGSIDE the bound value, which
                        // produces a duplicated "CetusISCSI CetusISCSI" /
                        // "iSCSI Device iSCSI Device" rendering inside the
                        // already-labelled LabeledContent row.
                        LabeledContent("Vendor ID") {
                            TextField("", text: $appConfig.vendorID)
                                .frame(maxWidth: 320)
                                .disabled(true)
                        }
                        LabeledContent("Product ID") {
                            TextField("", text: $appConfig.productID)
                                .frame(maxWidth: 320)
                                .disabled(true)
                        }
                    }
                    .padding(4)
                }

                // Portal / Network
                GroupBox("Portal / Network") {
                    Form {
                        Toggle("Auto-start portal on launch", isOn: $appConfig.autoStartPortal)

                        LabeledContent("Max Connections") {
                            TextField("", value: $appConfig.maxConnections, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }

                        LabeledContent("Max Sessions") {
                            TextField("", value: $appConfig.maxSessions, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }

                        LabeledContent("Refresh Interval") {
                            HStack(spacing: 8) {
                                Button("-") {
                                    appConfig.refreshIntervalMs =
                                        max(100, appConfig.refreshIntervalMs - 100)
                                }
                                .frame(width: 28)

                                Text(String(format: "%.1f Sec", Double(appConfig.refreshIntervalMs) / 1000.0))
                                    .monospacedDigit()
                                    .frame(width: 90, alignment: .center)

                                Button("+") {
                                    appConfig.refreshIntervalMs =
                                        min(2000, appConfig.refreshIntervalMs + 100)
                                }
                                .frame(width: 28)
                            }
                        }
                    }
                    .padding(4)
                }

                // Bonjour / mDNS advertisement
                //
                // Each published target is advertised as an
                // _iscsi._tcp.local. service instance so initiators can
                // discover it via DNS-SD (Finder's Network browser,
                // `dns-sd -B _iscsi._tcp`, etc.) without typing an IP
                // address.  Changes here are pushed to the live C++
                // BonjourPublisher via `TargetViewModel.setBonjour*`
                // immediately so the effect is visible on the network
                // without restarting the portal.
                // Only the Service Name
                // Prefix field is non-editable in the Configuration
                // panel (the per-target Settings sheet remains the
                // canonical place to change the prefix).  The enable/
                // disable Toggle stays live so operators can turn
                // Bonjour advertising on and off from here without
                // opening a per-target sheet.  The prefix field is
                // kept as a `TextField` (not a `Text` label) so the
                // row visually matches the other input rows — it just
                // has `.disabled(true)` so it can't be typed into.
                GroupBox("Bonjour / mDNS Advertisement") {
                    Form {
                        Toggle("Publish targets via Bonjour (_iscsi._tcp)",
                               isOn: $appConfig.bonjourEnabled)
                            .onChange(of: appConfig.bonjourEnabled) { _, newValue in
                                viewModel.setBonjourEnabled(newValue)
                            }

                        LabeledContent("Service Name Prefix") {
                            TextField("iSCSI Target",
                                      text: $appConfig.bonjourServicePrefix)
                                .frame(maxWidth: 320)
                                .disabled(true)
                        }

                        // Surface the RFC 6763 TXT fields the publisher
                        // emits so an operator can sanity-check what
                        // initiators see.  These are derived per target
                        // (see buildTxtRecord() in bonjour_publisher.cpp)
                        // and aren't separately configurable here.
                        LabeledContent("Instance Name Format") {
                            Text("\"\(appConfig.bonjourServicePrefix.isEmpty ? "iSCSI Target" : appConfig.bonjourServicePrefix) — <target alias or IQN>\"")
                                .foregroundColor(.secondary)
                                .font(.caption)
                        }
                        LabeledContent("TXT Fields") {
                            Text("version=1, iqn=<iqn>, tpgt=<n>, auth=<none|chap>, alias=<alias>")
                                .foregroundColor(.secondary)
                                .font(.caption)
                        }

                        // Live-count diagnostic — mirrors
                        // cetusiscsi_runtime_get_bonjour_active_count().
                        // Not auto-refreshed here; the user can toggle
                        // off/on to force a refresh or visit the per-
                        // target Settings sheet for a live-updating view.
                        LabeledContent("Active Registrations") {
                            Text("\(viewModel.bonjourActiveCount())")
                                .monospacedDigit()
                                .foregroundColor(.secondary)
                        }
                    }
                    .padding(4)
                }

                // Session / Data Transfer RFC 3720
                GroupBox("Session / Data Transfer RFC 3720") {
                    Form {
                        LabeledContent("MaxRecvDataSegmentLength") {
                            HStack {
                                TextField("", value: kbBinding($appConfig.maxRecvDataSegmentLength), format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundColor(.secondary)
                                    .frame(width: 96, alignment: .leading)
                            }
                        }

                        LabeledContent("MaxBurstLength") {
                            HStack {
                                TextField("", value: kbBinding($appConfig.maxBurstLength), format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundColor(.secondary)
                                    .frame(width: 96, alignment: .leading)
                            }
                        }

                        LabeledContent("FirstBurstLength") {
                            HStack {
                                TextField("", value: kbBinding($appConfig.firstBurstLength), format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundColor(.secondary)
                                    .frame(width: 96, alignment: .leading)
                            }
                        }

                        Toggle("Initial R2T", isOn: $appConfig.initialR2T)
                        Toggle("Immediate Data", isOn: $appConfig.immediateData)

                        LabeledContent("Max Outstanding R2T") {
                            TextField("", value: $appConfig.maxOutstandingR2T, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }

                        LabeledContent("Max Connections Per Session") {
                            TextField("", value: $appConfig.maxConnPerSession, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }

                        LabeledContent("Command Window Size") {
                            TextField("", value: $appConfig.commandWindowSize, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }

                        Toggle("Data PDU In Order", isOn: $appConfig.dataPDUInOrder)
                            .disabled(true)
                        Toggle("Data Sequence In Order", isOn: $appConfig.dataSeqInOrder)
                            .disabled(true)
                    }
                    .padding(4)
                }

                // Data Integrity / Digests RFC 3720 §12.1
                GroupBox("Data Integrity / Digests RFC 3720 §12.1") {
                    Form {
                        Toggle("Header Digest CRC32C", isOn: $appConfig.headerDigestEnabled)
                        Toggle("Data Digest CRC32C", isOn: $appConfig.dataDigestEnabled)
                    }
                    .padding(4)
                }

                // Error Recovery RFC 3720 §12.16-18
                GroupBox("Error Recovery RFC 3720 §12.16-18") {
                    Form {
                        LabeledContent("Error Recovery Level") {
                            TextField("", value: $appConfig.errorRecoveryLevel, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                                .disabled(true)
                        }

                        LabeledContent("Default Time2Wait") {
                            HStack {
                                TextField("", value: $appConfig.defaultTime2Wait, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Default Time2Retain") {
                            HStack {
                                TextField("", value: $appConfig.defaultTime2Retain, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }
                    }
                    .padding(4)
                }

                // Timers / Keep-alive
                GroupBox("Timers / Keep-alive") {
                    Form {
                        LabeledContent("NOP Interval") {
                            HStack {
                                TextField("", value: $appConfig.nopInterval, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("NOP Response Timeout") {
                            HStack {
                                TextField("", value: $appConfig.nopTimeout, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Login Timeout") {
                            HStack {
                                TextField("", value: $appConfig.loginTimeout, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Logout Timeout") {
                            HStack {
                                TextField("", value: $appConfig.logoutTimeout, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("Seconds")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }
                    }
                    .padding(4)
                }

                // Authentication RFC 3720 §11
                GroupBox("Authentication RFC 3720 §11") {
                    Form {
                        Toggle("Require CHAP authentication (global default)", isOn: $appConfig.chapRequired)
                        Toggle("Enable mutual (bidirectional) CHAP", isOn: $appConfig.mutualChap)
                    }
                    .padding(4)
                }

                // Storage Defaults
                GroupBox("Storage Defaults") {
                    Form {
                        LabeledContent("Virtual Disk Path") {
                            HStack {
                                TextField("", text: $appConfig.defaultDiskPath)
                                    .frame(maxWidth: .infinity)
                                    .disabled(true)
                                Button("Browse...") {
                                    let panel = NSOpenPanel()
                                    panel.canChooseFiles = false
                                    panel.canChooseDirectories = true
                                    panel.canCreateDirectories = true
                                    panel.allowsMultipleSelection = false
                                    if panel.runModal() == .OK, let url = panel.url {
                                        appConfig.defaultDiskPath = url.path
                                    }
                                }
                            }
                        }

                        LabeledContent("Default Disk Size") {
                            HStack {
                                TextField("", value: $appConfig.defaultDiskSize, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Picker("", selection: $appConfig.defaultDiskSizeUnit) {
                                    Text("MB").tag("MB")
                                    Text("GB").tag("GB")
                                }
                                .pickerStyle(.menu)
                                .frame(width: 96)
                            }
                        }
                    }
                    .padding(4)
                }

                // Logging
                GroupBox("Logging") {
                    Form {
                        LabeledContent("Log File Path") {
                            TextField("", text: $appConfig.loggingPath)
                                .frame(maxWidth: .infinity)
                                .disabled(true)
                        }

                        LabeledContent("Max Log File Size") {
                            HStack {
                                TextField("", value: $appConfig.maxLoggingFileSizeMB, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                    .onChange(of: appConfig.maxLoggingFileSizeMB) {
                                        // Clamp to 1–16 MB
                                        if appConfig.maxLoggingFileSizeMB < 1 {
                                            appConfig.maxLoggingFileSizeMB = 1
                                        } else if appConfig.maxLoggingFileSizeMB > 16 {
                                            appConfig.maxLoggingFileSizeMB = 16
                                        }
                                    }
                                Text("MB (1–16)")
                                    .foregroundColor(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Max Log Entries") {
                            TextField("", value: $appConfig.maxLoggingEntries, format: .number)
                                .monospacedDigit()
                                .frame(width: 96)
                        }
                    }
                    .padding(4)
                }

                // Bottom buttons: Reset to Defaults, Export, Import
                HStack {
                    Button("Reset to Defaults") {
                        viewModel.resetConfigToDefaults()
                    }
                    .buttonStyle(.bordered)

                    Button("Export") {
                        let panel = NSSavePanel()
                        panel.allowedContentTypes = [.json]
                        panel.nameFieldStringValue = "iscsi_target.json"
                        panel.title = "Export Configuration"
                        if panel.runModal() == .OK, let url = panel.url {
                            if appConfig.exportToFile(url.path) {
                                viewModel.addLog("Configuration exported to \(url.path)", level: .info)
                            } else {
                                viewModel.addLog("Failed to export configuration", level: .error)
                            }
                        }
                    }
                    .buttonStyle(.bordered)

                    Button("Import") {
                        let panel = NSOpenPanel()
                        panel.allowedContentTypes = [.json]
                        panel.allowsMultipleSelection = false
                        panel.title = "Import Configuration"
                        if panel.runModal() == .OK, let url = panel.url {
                            if appConfig.importFromFile(url.path) {
                                viewModel.addLog("Configuration imported from \(url.path)", level: .info)
                            } else {
                                viewModel.addLog("Failed to import configuration", level: .error)
                            }
                        }
                    }
                    .buttonStyle(.bordered)

                    Spacer()
                }
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 16)
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
    }

    /// Binding that converts a UInt32 bytes value to/from KB for the text field.
    private func kbBinding(_ bytesBinding: Binding<UInt32>) -> Binding<UInt32> {
        Binding<UInt32>(
            get: { bytesBinding.wrappedValue / 1024 },
            set: { bytesBinding.wrappedValue = $0 * 1024 }
        )
    }
}

// MARK: - Status Bar View (port of QStatusBar)

struct StatusBarView: View {
    @EnvironmentObject var viewModel: TargetViewModel

    var body: some View {
        HStack(spacing: 16) {
            // Left: Portal status
            Text(viewModel.portalListening
                ? "Portal: Running"
                : "Portal: Stopped")

            Spacer()

            // Right: Session count
            Text("Sessions: \(viewModel.sessionCount)")
        }
        .padding(.horizontal, 12)
        .padding(.vertical, 6)
    }
}

#Preview {
    ContentView()
        .environmentObject(TargetViewModel())
}
