import SwiftUI

struct SettingsDialogHeader: View {
    var body: some View {
        Text("Initiator Configuration")
            .font(.title2)
            .fontWeight(.semibold)
    }
}

struct SettingsDialogView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                SettingsDialogHeader()
                    .padding(.bottom, 2)

                GroupBox("General") {
                    Form {
                        LabeledContent("Initiator IQN") {
                            HStack {
                                TextField("Initiator IQN", text: $controller.initiatorIQN,
                                          prompt: Text("iqn.yyyy-mm.domain:name"))
                                    .labelsHidden()
                                    .frame(minWidth: 300)

                                Button("Generate") {
                                    controller.initiatorIQN = generateInitiatorIQN()
                                }
                            }
                        }

                        // UI-only dashboard / session list refresh cadence.
                        // Mirrors target's ContentView refresh-interval picker:
                        // -/+ buttons, 100 ms step, range 0.1 s .. 2.0 s.
                        LabeledContent("Refresh Interval") {
                            HStack(spacing: 8) {
                                Button("-") {
                                    controller.refreshIntervalMs =
                                        max(100, controller.refreshIntervalMs - 100)
                                }
                                .frame(width: 28)
                                .disabled(controller.refreshIntervalMs <= 100)

                                Text(String(format: "%.1f Sec",
                                            Double(controller.refreshIntervalMs) / 1000.0))
                                    .monospacedDigit()
                                    .frame(width: 90, alignment: .center)

                                Button("+") {
                                    controller.refreshIntervalMs =
                                        min(2000, controller.refreshIntervalMs + 100)
                                }
                                .frame(width: 28)
                                .disabled(controller.refreshIntervalMs >= 2000)
                            }
                        }
                    }
                    .padding(4)
                }

                GroupBox("Buffer Sizes") {
                    Form {
                        LabeledContent("MaxRecvDataSegmentLength") {
                            HStack {
                                TextField("", value: $controller.maxRecvDataSegmentLengthKB, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("MaxBurstLength") {
                            HStack {
                                TextField("", value: $controller.maxBurstLengthKB, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("FirstBurstLength") {
                            HStack {
                                TextField("", value: $controller.firstBurstLengthKB, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("KB")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }
                    }
                    .padding(4)
                }

                GroupBox("Protocol Options") {
                    Form {
                        Toggle("Header Digest CRC32C", isOn: $controller.headerDigestEnabled)
                        Toggle("Data Digest CRC32C", isOn: $controller.dataDigestEnabled)
                        Toggle("Immediate Data", isOn: $controller.immediateDataEnabled)
                        Toggle("Initial R2T", isOn: $controller.initialR2TEnabled)

                        LabeledContent("Error Recovery Level") {
                            Picker("", selection: $controller.errorRecoveryLevel) {
                                Text("Level 0").tag(0)
                                Text("Level 1").tag(1)
                                Text("Level 2").tag(2)
                            }
                            .pickerStyle(.menu)
                            .frame(width: 120)
                        }
                    }
                    .padding(4)
                }

                GroupBox("Timeouts") {
                    Form {
                        LabeledContent("NOP Keep-Alive Interval") {
                            HStack {
                                TextField("", value: $controller.nopIntervalSeconds, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("sec")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Login Timeout") {
                            HStack {
                                TextField("", value: $controller.loginTimeoutSeconds, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("sec")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }
                    }
                    .padding(4)
                }

                GroupBox("Bonjour Discovery") {
                    Form {
                        // Initiator-side master switch for _iscsi._tcp browsing.
                        // Persisted via UserDefaults under
                        // MainWindowController.bonjourEnabledDefaultsKey; starts
                        // / stops the background browser on change.
                        Toggle("Browse Bonjour targets", isOn: Binding(
                            get: { controller.bonjourEnabled },
                            set: { controller.setBonjourEnabled($0) }
                        ))

                        LabeledContent("Status") {
                            Text(controller.bonjourBrowser.statusMessage)
                                .foregroundStyle(.secondary)
                                .font(.caption)
                        }

                        LabeledContent("Discovered") {
                            Text("\(controller.bonjourBrowser.targets.count) target" +
                                 (controller.bonjourBrowser.targets.count == 1 ? "" : "s"))
                                .monospacedDigit()
                        }
                    }
                    .padding(4)
                }

                GroupBox("Connection Retries") {
                    Form {
                        LabeledContent("Max Retries") {
                            HStack {
                                TextField("", value: $controller.maxRetries, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("retries")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }

                        LabeledContent("Retry Interval") {
                            HStack {
                                TextField("", value: $controller.retryIntervalSeconds, format: .number)
                                    .monospacedDigit()
                                    .frame(width: 96)
                                Text("sec")
                                    .foregroundStyle(.secondary)
                                    .font(.caption)
                            }
                        }
                    }
                    .padding(4)
                }

                // There is no "Apply Changes" button; the configuration is
                // auto-saved.  Every settings @Published property
                // routes through MainWindowController.installAutoSave()
                // → 500 ms debounce → autoSaveSettings() → bridge call
                // → ConfigManager::save().  The only manual button is
                // "Reset to Defaults" — destructive, gated by alert.
                HStack {
                    Button("Reset to Defaults") {
                        controller.confirmResetToDefaults = true
                    }
                    .disabled(controller.isBusy)

                    Spacer()
                }
                .alert("Reset to Defaults?",
                       isPresented: $controller.confirmResetToDefaults) {
                    Button("Reset", role: .destructive) {
                        controller.resetToDefaults()
                    }
                    Button("Cancel", role: .cancel) { }
                } message: {
                    Text("This will disconnect every connected target, remove all "
                       + "discovered and persistent targets, and reset every "
                       + "initiator setting (including the IQN) to its default "
                       + "value. This cannot be undone.")
                }

                if !controller.lastErrorText.isEmpty {
                    Text(controller.lastErrorText)
                        .foregroundStyle(.red)
                        .font(cetusiscsiUnifiedListFont)
                        .padding(.top, 2)
                }
            }
            .padding(.horizontal, 20)
            .padding(.vertical, 16)
            .frame(maxWidth: .infinity, alignment: .topLeading)
        }
    }

    private func generateInitiatorIQN() -> String {
        let now = Date()
        let calendar = Calendar.current
        let year = calendar.component(.year, from: now)
        let month = calendar.component(.month, from: now)
        let monthText = String(format: "%02d", month)
        let suffix = UUID().uuidString.replacingOccurrences(of: "-", with: "").prefix(8)
        return "iqn.\(year)-\(monthText).com.cetuslab:initiator-\(suffix)"
    }
}

// MARK: - Driver Statistics

/// Live diagnostics from the macOS DEXT VHBA atomic stats block,
/// refreshed on the same cadence as the dashboards (controlled by
/// `MainWindowController.refreshIntervalMs`).  When the bridge is not
/// connected to the DEXT, every value is zero and the rows display
/// "—".  Reads on the DEXT side are atomic loads — no IOLock taken,
/// no contention with the I/O hot path.
struct DriverStatsGroupBox: View {
    let stats: DextDriverStats

    var body: some View {
        GroupBox("Driver Statistics") {
            VStack(alignment: .leading, spacing: 4) {
                if !stats.connected {
                    Text("Connect a target to see live driver counters.")
                        .font(.caption)
                        .foregroundStyle(.secondary)
                        .padding(.bottom, 2)
                }

                Form {
                    LabeledContent("Active targets") {
                        Text(placeholder(stats.targetCount))
                            .monospacedDigit()
                    }

                    Divider()

                    // SCSI counters — what the framework hands us, what
                    // we deliver back, how many we reject/drop, and
                    // how many are currently outstanding (live gauge).
                    LabeledContent("SCSI from framework") {
                        Text(placeholder(stats.scsiFromFramework))
                            .monospacedDigit()
                    }
                    LabeledContent("SCSI completed") {
                        Text(placeholder(stats.scsiCompleted))
                            .monospacedDigit()
                    }
                    LabeledContent("SCSI rejected") {
                        Text(placeholder(stats.scsiRejected))
                            .monospacedDigit()
                    }
                    LabeledContent("SCSI dropped") {
                        Text(placeholder(stats.scsiDropped))
                            .monospacedDigit()
                    }
                    LabeledContent("SCSI pending (in-flight)") {
                        Text(placeholder(stats.scsiPending))
                            .monospacedDigit()
                    }

                    Divider()

                    // Task management counters.
                    LabeledContent("Mgmt from framework") {
                        Text(placeholder(stats.mgmtFromFramework))
                            .monospacedDigit()
                    }
                    LabeledContent("Mgmt completed") {
                        Text(placeholder(stats.mgmtCompleted))
                            .monospacedDigit()
                    }
                    LabeledContent("Mgmt pending") {
                        Text(placeholder(stats.mgmtPending))
                            .monospacedDigit()
                    }

                    Divider()

                    // Submission ring (DEXT → bridge) — head/tail
                    // delta is "pending submissions".
                    LabeledContent("Submission ring") {
                        Text(ringSummary(
                            head: stats.submissionHead,
                            tail: stats.submissionTail,
                            pending: stats.submissionPending,
                            cap: stats.submissionCapacity,
                            drainerRunning: stats.submissionDrainerRunning,
                            waiters: stats.submissionWaiters,
                            epoch: stats.submissionProducerEpoch))
                            .monospacedDigit()
                            .font(.caption)
                    }

                    // Completion ring (bridge → DEXT).
                    LabeledContent("Completion ring") {
                        Text(ringSummary(
                            head: stats.completionHead,
                            tail: stats.completionTail,
                            pending: stats.completionPending,
                            cap: stats.completionCapacity,
                            drainerRunning: stats.completionDrainerRunning,
                            waiters: stats.completionWaiters,
                            epoch: stats.completionProducerEpoch))
                            .monospacedDigit()
                            .font(.caption)
                    }
                }
            }
            .padding(4)
        }
    }

    /// Show "—" instead of "0" when the bridge isn't connected so the
    /// user can distinguish "no data yet" from "zero events seen".
    private func placeholder<T: BinaryInteger>(_ value: T) -> String {
        stats.connected ? String(value) : "—"
    }

    private func ringSummary(head: UInt32,
                             tail: UInt32,
                             pending: UInt32,
                             cap: UInt32,
                             drainerRunning: UInt32,
                             waiters: UInt32,
                             epoch: UInt32) -> String {
        guard stats.connected else { return "—" }
        let dr = drainerRunning != 0 ? "yes" : "no"
        return "pending=\(pending)/\(cap)  head=\(head)  tail=\(tail)  drainer=\(dr)  waiters=\(waiters)  epoch=\(epoch)"
    }
}

// MARK: - Virtual HBA pane

/// Top-level view for the "Virtual HBA" sidebar node.  Houses the
/// driver lifecycle controls (install / uninstall) and live VHBA
/// statistics.  Kept distinct from the Configuration pane because
/// these are runtime / lifecycle concerns, not persisted settings.
struct VirtualHBAView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 8) {
                Text("Virtual HBA")
                    .font(.title2)
                    .fontWeight(.semibold)
                    .padding(.bottom, 2)

                GroupBox("Kernel Extension") {
                    let driverStatus = controller.driverLoaded ? "Loaded" : "Unloaded"
                    VStack(alignment: .leading, spacing: 8) {
                        Form {
                            LabeledContent("VHBA Driver Status") {
                                TextField("", text: .constant(driverStatus))
                                    .frame(width: 200)
                                    .disabled(true)
                            }
                            LabeledContent("Bundle Identifier") {
                                TextField("", text: .constant(controller.driverBundleIdentifier))
                                    .disabled(true)
                            }
                        }

                        HStack(spacing: 8) {
                            Button("Install Driver") {
                                controller.installDriver()
                            }
                            .disabled(!controller.canInstallDriver)

                            Button("Uninstall Driver") {
                                controller.uninstallDriver()
                            }
                            .disabled(!controller.canUninstallDriver)
                        }
                    }
                    .padding(4)
                }

                DriverStatsGroupBox(stats: controller.driverStats)
            }
            .padding(12)
            .frame(maxWidth: .infinity, alignment: .leading)
        }
    }
}
