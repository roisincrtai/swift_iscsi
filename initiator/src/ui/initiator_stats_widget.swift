import SwiftUI

/*
 * Aggregate performance dashboard for the initiator's root "iSCSI Initiator"
 * tree node and for discovered-target / portal selections.
 *
 * Layout mirrors target/src/ui/TargetsDashboardView.swift (2026-04-23):
 *   Performance GroupBox (2x2 grid, Qt-style spacing = 4):
 *     Row 0: Read IOPS   (ops/s) | Read Throughput  (MB/s)
 *     Row 1: Write IOPS  (ops/s) | Write Throughput (MB/s)
 *   Sessions GroupBox (summary table):
 *     Columns: Target | State | IOPS | MB/s
 *
 * Plots are fed by MainWindowController.updateThroughputPlots from the
 * existing periodic session-info refresh; no view-local timer needed.
 */
struct InitiatorStatsWidgetView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        ScrollView {
            VStack(spacing: 8) {
                // Aggregate Performance Plots — 2x2 grid, matches target dashboard
                GroupBox(label: Text("Performance")) {
                    VStack(spacing: 4) {
                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: controller.readIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: controller.readThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }

                        HStack(spacing: 4) {
                            RealtimePlotView(viewModel: controller.writeIopsPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)

                            RealtimePlotView(viewModel: controller.writeThroughputPlot)
                                .frame(maxWidth: .infinity, minHeight: 120, idealHeight: 150)
                        }
                    }
                    .padding(.top, 8)
                }

                // Sessions Table — analogous to the target's "Targets" table
                GroupBox(label: Text("Sessions")) {
                    Table(controller.sessions) {
                        TableColumn("Target") { session in
                            Text(session.targetName)
                                .font(.caption)
                                .lineLimit(1)
                        }

                        TableColumn("State") { session in
                            Text(session.state)
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("IOPS") { session in
                            let totalOps = session.readOps + session.writeOps
                            Text("\(totalOps)")
                                .font(.caption)
                                .monospacedDigit()
                        }

                        TableColumn("MB/s") { session in
                            let totalMB = Double(session.bytesRead + session.bytesWritten)
                                          / (1024.0 * 1024.0)
                            Text(String(format: "%.2f", totalMB))
                                .font(.caption)
                                .monospacedDigit()
                        }
                    }
                    .frame(minHeight: 160, idealHeight: 160, maxHeight: 160)
                }

                Spacer()
            }
            .padding(8)
        }
    }
}
