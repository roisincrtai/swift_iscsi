import SwiftUI
import AppKit

struct LogWidgetView: View {
    @EnvironmentObject var controller: MainWindowController
    @State private var autoScroll = true
    @State private var selectedLevel: InitiatorLogLevel = .trace

    private var filteredEntries: [InitiatorLogEntry] {
        let levelOrder: [InitiatorLogLevel] = [.trace, .debug, .info, .warning, .error]
        let selectedIndex = levelOrder.firstIndex(of: selectedLevel) ?? 0

        return controller.logs.filter { entry in
            let entryLevel = logLevel(from: entry.level)
            let entryIndex = levelOrder.firstIndex(of: entryLevel) ?? 0
            return entryIndex >= selectedIndex
        }
        .suffix(10_000)
        .map { $0 }
    }

    var body: some View {
        VStack(spacing: 0) {
            HStack(spacing: 6) {
                Button(action: { controller.closeProtocolLog() }) {
                    Image(systemName: "xmark")
                        .foregroundColor(.secondary)
                }
                .buttonStyle(.borderless)
                .frame(width: 16, height: 16)

                Spacer()

                Text("Protocol Log")
                    .foregroundStyle(.secondary)

                Spacer()
            }
            .padding(.horizontal, 6)
            .padding(.vertical, 3)

            Divider()

            HStack(spacing: 12) {
                Text("Level:")

                Picker("", selection: $selectedLevel) {
                    ForEach(InitiatorLogLevel.allCases, id: \.self) { level in
                        Text(level.rawValue).tag(level)
                    }
                }
                .pickerStyle(.menu)
                .frame(maxWidth: 150)

                Spacer()

                Toggle(isOn: $autoScroll) {
                    Text("Auto-scroll")
                }

                Button(action: { controller.clearProtocolLog() }) {
                    Text("Clear")
                }
                .buttonStyle(.bordered)

                Button(action: saveLog) {
                    Text("Save...")
                }
                .buttonStyle(.bordered)
            }
            .padding(.vertical, 8)
            .padding(.horizontal, 8)

            Divider()

            ScrollViewReader { proxy in
                ScrollView {
                    LazyVStack(alignment: .leading, spacing: 0) {
                        ForEach(filteredEntries) { entry in
                            InitiatorLogEntryView(entry: entry)
                                .id(entry.id)
                        }
                    }
                    .padding(.horizontal, 8)
                    .padding(.vertical, 8)
                    .onChange(of: filteredEntries) {
                        if autoScroll, let lastId = filteredEntries.last?.id {
                            withAnimation {
                                proxy.scrollTo(lastId, anchor: .bottom)
                            }
                        }
                    }
                }
            }
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity)
        .background(.background)
    }

    private func logLevel(from raw: String) -> InitiatorLogLevel {
        switch raw.uppercased() {
        case "TRACE":
            return .trace
        case "DEBUG":
            return .debug
        case "INFO":
            return .info
        case "WARN", "WARNING":
            return .warning
        case "ERROR":
            return .error
        default:
            return .info
        }
    }

    private func saveLog() {
        let panel = NSSavePanel()
        panel.allowedContentTypes = [.plainText]
        panel.nameFieldStringValue = "cetusiscsi_initiator_log_\(ISO8601DateFormatter().string(from: Date())).txt"
        panel.directoryURL = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Downloads")

        if panel.runModal() == .OK, let url = panel.url {
            let logText = controller.exportProtocolLog()
            do {
                try logText.write(to: url, atomically: true, encoding: .utf8)
            } catch {
                print("Failed to save initiator log: \(error)")
            }
        }
    }
}

private struct InitiatorLogEntryView: View {
    let entry: InitiatorLogEntry

    private var entryLevel: InitiatorLogLevel {
        switch entry.level.uppercased() {
        case "TRACE":
            return .trace
        case "DEBUG":
            return .debug
        case "INFO":
            return .info
        case "WARN", "WARNING":
            return .warning
        case "ERROR":
            return .error
        default:
            return .info
        }
    }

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

        result = result + Text(" [\(entry.level)]")
            .foregroundColor(entryLevel.color)
            .bold()

        let messageColor: Color = {
            switch entryLevel {
            case .error:
                return .red
            case .warning:
                return .yellow
            default:
                return .primary
            }
        }()

        result = result + Text(" \(entry.message)")
            .foregroundColor(messageColor)

        return result
    }
}
