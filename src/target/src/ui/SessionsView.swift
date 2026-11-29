import SwiftUI

/// Port of Qt's m_sessionsWidget — shows connected initiators table for a specific target.
/// Qt: QTableWidget(0, 4) with columns: Initiator IQN, IP Address, ISID, Connected Since
struct SessionsView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    let targetId: String
    @State private var selectedSessionId: String?

    private var sessions: [ActiveSession] {
        viewModel.sessionsForTarget(targetId)
    }

    var body: some View {
        VStack(spacing: 0) {
            // Title
            HStack {
                Text("Active Sessions (\(sessions.count))")
                    .font(.title3)
                    .fontWeight(.bold)
                Spacer()
            }
            .padding(.horizontal)
            .padding(.vertical, 8)
            .background(Color(nsColor: .controlBackgroundColor))

            Divider()

            Table(sessions, selection: $selectedSessionId) {
                TableColumn("Initiator IQN") { session in
                    Text(session.initiatorName)
                        .font(.caption)
                        .lineLimit(1)
                        .truncationMode(.middle)
                }

                TableColumn("IP:Port") { session in
                    Text("\(session.initiatorIP):\(session.initiatorPort)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("State") { session in
                    Text(session.status)
                        .font(.caption)
                }

                TableColumn("ISID/TSIH") { session in
                    Text("\(session.isidHex)/\(session.tsih)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("StatSN") { session in
                    Text("\(session.statSN)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Exp/MaxCmdSN") { session in
                    Text("\(session.expCmdSN)/\(session.maxCmdSN)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Outstanding") { session in
                    Text("\(session.outstandingCommandCount)")
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Read MB/s") { session in
                    Text(String(format: "%.2f", session.readThroughputMBps))
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Write MB/s") { session in
                    Text(String(format: "%.2f", session.writeThroughputMBps))
                        .font(.caption)
                        .monospacedDigit()
                }

                TableColumn("Connected") { session in
                    Text(formatConnectedTime(session.connectedSeconds))
                        .font(.caption)
                        .monospacedDigit()
                }
            }
            .frame(maxHeight: .infinity)

            Spacer(minLength: 0)
        }
        .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .top)
    }

    private func formatConnectedTime(_ totalSeconds: Double) -> String {
        let total = Int(totalSeconds)
        let days = total / 86400
        let hours = (total % 86400) / 3600
        let minutes = (total % 3600) / 60
        let seconds = total % 60
        return String(format: "%05d:%02d:%02d:%02d", days, hours, minutes, seconds)
    }
}

#Preview {
    SessionsView(targetId: "iqn.example:target1")
        .environmentObject(TargetViewModel())
}
