import SwiftUI
import AppKit

enum LogViewMode {
    case docked
    case floating
}

final class ProtocolLogWindowController: NSObject, NSWindowDelegate {
    static let shared = ProtocolLogWindowController()

    private weak var viewModel: TargetViewModel?
    private var window: NSWindow?
    private var suppressStateSync = false

    func show(viewModel: TargetViewModel) {
        self.viewModel = viewModel

        if window == nil {
            let host = NSHostingController(
                rootView: AnyView(
                    LogView(mode: .floating)
                        .environmentObject(viewModel)
                        .frame(minWidth: 760, minHeight: 364)
                )
            )

            let logWindow = NSWindow(contentViewController: host)
            logWindow.title = "Protocol Log"
            logWindow.minSize = NSSize(width: 760, height: 364)
            logWindow.setContentSize(NSSize(width: 960, height: 449))
            logWindow.delegate = self
            logWindow.identifier = NSUserInterfaceItemIdentifier("ProtocolLogWindow")
            window = logWindow
        } else if let host = window?.contentViewController as? NSHostingController<AnyView> {
            host.rootView = AnyView(
                LogView(mode: .floating)
                    .environmentObject(viewModel)
                    .frame(minWidth: 760, minHeight: 364)
            )
        }

        window?.makeKeyAndOrderFront(nil)
        NSApplication.shared.activate(ignoringOtherApps: true)
    }

    func repositionNearMouse() {
        guard let window else { return }
        let mouse = NSEvent.mouseLocation
        let frame = window.frame
        let origin = NSPoint(
            x: mouse.x - (frame.width * 0.5),
            y: mouse.y - 18
        )
        window.setFrameOrigin(origin)
    }

    func close(programmatic: Bool) {
        guard let window else { return }
        suppressStateSync = programmatic
        window.close()
        suppressStateSync = false
    }

    func windowWillClose(_ notification: Notification) {
        defer { window = nil }
        guard !suppressStateSync else { return }
        viewModel?.showProtocolLog = false
        viewModel?.isProtocolLogFloating = false
    }
}

struct LogView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    let mode: LogViewMode

    @State private var autoScroll: Bool = true
    @State private var selectedLevel: LogLevel = .trace
    @State private var detachDragTriggered = false

    var filteredLogEntries: [LogEntry] {
        let levelOrder: [LogLevel] = [.trace, .debug, .info, .warning, .error]
        let selectedIndex = levelOrder.firstIndex(of: selectedLevel) ?? 0

        return viewModel.logEntries.filter { entry in
            let entryIndex = levelOrder.firstIndex(of: entry.level) ?? 0
            return entryIndex >= selectedIndex
        }
        .suffix(10000)  // Max 10,000 lines
        .map { $0 }
    }

    var body: some View {
        VStack(spacing: 0) {
            // Dock widget title bar (matches Qt QDockWidget "Protocol Log")
            HStack(spacing: 6) {
                Button(action: closeLogView) {
                    Image(systemName: "xmark")
                        .foregroundColor(.secondary)
                }
                .buttonStyle(.borderless)
                .frame(width: 16, height: 16)

                Button(action: toggleDockState) {
                    Image(systemName: mode == .docked
                        ? "arrow.up.left.and.arrow.down.right"
                        : "rectangle.bottomthird.inset.filled")
                    .foregroundColor(.secondary)
                }
                .buttonStyle(.borderless)
                .frame(width: 16, height: 16)

                Spacer()

                Text("Protocol Log")
                    .foregroundColor(.secondary)

                Spacer()
            }
            .padding(.horizontal, 6)
            .padding(.vertical, 3)
            .contentShape(Rectangle())
            .gesture(
                DragGesture(minimumDistance: 6)
                    .onChanged { _ in
                        handleTitleBarDrag()
                    }
                    .onEnded { _ in
                        detachDragTriggered = false
                    }
            )

            Divider()

            HStack(spacing: 12) {
                Text("Level:")

                Picker("", selection: $selectedLevel) {
                    ForEach(LogLevel.allCases, id: \.self) { level in
                        Text(level.rawValue).tag(level)
                    }
                }
                .pickerStyle(.menu)
                .frame(maxWidth: 150)

                Spacer()

                Toggle(isOn: $autoScroll) {
                    Text("Auto-scroll")
                }

                Button(action: { viewModel.clearLog() }) {
                    Text("Clear")
                }
                .buttonStyle(.bordered)

                Button(action: saveLog) {
                    Text("Save...")
                }
                .buttonStyle(.bordered)
            }
            .padding(8)

            Divider()

            VStack(alignment: .leading, spacing: 0) {
                ScrollViewReader { scrollProxy in
                    ScrollView(.vertical) {
                        VStack(alignment: .leading, spacing: 0) {
                            ForEach(filteredLogEntries) { entry in
                                LogEntryView(entry: entry)
                                    .id(entry.id)
                            }
                        }
                        .padding(8)
                        .onChange(of: filteredLogEntries) {
                            if autoScroll, let lastId = filteredLogEntries.last?.id {
                                withAnimation {
                                    scrollProxy.scrollTo(lastId, anchor: .bottom)
                                }
                            }
                        }
                    }
                }
            }
            .background(Color(nsColor: .textBackgroundColor))
        }
    }

    private func closeLogView() {
        viewModel.showProtocolLog = false
        viewModel.isProtocolLogFloating = false
        if mode == .floating {
            ProtocolLogWindowController.shared.close(programmatic: true)
        }
    }

    private func toggleDockState() {
        switch mode {
        case .docked:
            viewModel.floatProtocolLog()
        case .floating:
            viewModel.dockProtocolLog()
            ProtocolLogWindowController.shared.close(programmatic: true)
        }
    }

    private func saveLog() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.plainText]
        panel.nameFieldStringValue = "cetusiscsi_log_\(ISO8601DateFormatter().string(from: Date())).txt"
        panel.directoryURL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Downloads")

        if panel.runModal() == .OK, let url = panel.url {
            let logText = viewModel.exportLog()
            do {
                try logText.write(to: url, atomically: true, encoding: .utf8)
            } catch {
                print("Failed to save log: \(error)")
            }
        }
    }

    private func handleTitleBarDrag() {
        guard mode == .docked else { return }
        guard !detachDragTriggered else { return }
        detachDragTriggered = true
        viewModel.floatProtocolLog()
        ProtocolLogWindowController.shared.repositionNearMouse()
    }
}

// MARK: - Log Entry View

struct LogEntryView: View {
    let entry: LogEntry

    // Qt format: "%1 [%2] [%3] %4%5" = timestamp [level] [category] [direction] message
    // Build a single attributed Text so the entire line is selectable/copyable.
    var body: some View {
        logText
            .font(.system(.caption, design: .monospaced))
            .textSelection(.enabled)
            .padding(.vertical, 2)
            .padding(.horizontal, 6)
            .frame(maxWidth: .infinity, alignment: .leading)
    }

    private var logText: Text {
        var result = Text(cetusiscsiFormatProtocolLogTimeWithMilliseconds(entry.timestamp))
            .foregroundColor(.secondary)

        result = result + Text(" [\(entry.level.rawValue)]")
            .foregroundColor(entry.level.color)
            .bold()

        if !entry.category.isEmpty {
            result = result + Text(" [\(entry.category)]")
                .foregroundColor(.secondary)
        }

        if !entry.direction.isEmpty {
            result = result + Text(" \(entry.direction)")
                .foregroundColor(.accentColor)
        }

        // Color the whole message by log level for error/warning
        let messageColor: Color = {
            switch entry.level {
            case .error: return .red
            case .warning: return .yellow
            default: return .primary
            }
        }()

        result = result + Text(" \(entry.message)")
            .foregroundColor(messageColor)

        return result
    }
}

#Preview {
    LogView(mode: .docked)
        .environmentObject(TargetViewModel())
}
