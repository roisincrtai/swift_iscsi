import SwiftUI

struct SessionFieldRow: View {
    let key: String
    let value: String

    var body: some View {
        GridRow {
            Text(key)
            Text(value)
        }
    }
}
import SwiftUI

struct SessionListView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text("Initiator Sessions")
                .font(.title3)
                .fontWeight(.semibold)

            List(controller.sessions) { session in
                HStack(spacing: 10) {
                    Text(session.targetName)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    Text(session.state)
                        .frame(width: 120, alignment: .leading)
                    Text(session.endpoint)
                        .frame(width: 170, alignment: .leading)
                    Text(formatBytes(session.bytesRead))
                        .frame(width: 110, alignment: .trailing)
                    Text(formatBytes(session.bytesWritten))
                        .frame(width: 110, alignment: .trailing)
                }
                .font(swiftiscsiUnifiedListFont)
                .contentShape(Rectangle())
                .onTapGesture {
                    controller.selectedTreeItem = .session(id: session.id)
                }
            }
            .listStyle(.inset)
        }
    }
}

struct SessionWidgetView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        if let session = controller.selectedSession {
            ScrollView {
                VStack(alignment: .leading, spacing: 12) {
                    GroupBox("Session Information") {
                        Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 6) {
                            SessionFieldRow(key: "Target", value: session.targetName)
                            SessionFieldRow(key: "Portal", value: session.endpoint)
                            SessionFieldRow(key: "State", value: session.state)
                            SessionFieldRow(key: "TSIH", value: String(format: "0x%04X", session.tsih))
                            SessionFieldRow(key: "Active Tasks", value: "\(session.activeTaskCount)")
                        }
                        .font(swiftiscsiUnifiedListFont)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }

                    GroupBox("iSCSI Statistics") {
                        Grid(alignment: .leading, horizontalSpacing: 18, verticalSpacing: 6) {
                            // PDU counts — every iSCSI message that crosses the
                            // connection.  TX vs RX should track each other
                            // closely under healthy I/O.
                            SessionFieldRow(key: "PDUs Transmitted",
                                            value: "\(session.pdusTransmitted)")
                            SessionFieldRow(key: "PDUs Received",
                                            value: "\(session.pdusReceived)")
                            // SCSI-level operation counts — high-level work
                            // dispatched through the session.  Useful for
                            // confirming the framework is actually issuing
                            // I/O when the GUI looks idle.
                            SessionFieldRow(key: "Read Ops",
                                            value: "\(session.readOps)")
                            SessionFieldRow(key: "Write Ops",
                                            value: "\(session.writeOps)")
                            // Throughput totals.  Cumulative since session
                            // start; the dashboard plots derive rates from
                            // successive samples.
                            SessionFieldRow(key: "Bytes Read",
                                            value: formatBytes(session.bytesRead))
                            SessionFieldRow(key: "Bytes Written",
                                            value: formatBytes(session.bytesWritten))
                        }
                        .font(swiftiscsiUnifiedListFont)
                        .frame(maxWidth: .infinity, alignment: .leading)
                    }

                    HStack(spacing: 12) {
                        Button("Disconnect") {
                            controller.disconnectTarget(named: session.targetName)
                        }
                        .disabled(!controller.connectedSessions.contains(where: { $0.targetName == session.targetName }))

                        Button("Refresh") {
                            controller.refreshSessions()
                        }
                    }
                }
            }
        } else {
            SessionListView()
        }
    }
}
