import SwiftUI

struct RealtimePlotWidgetView: View {
    @ObservedObject var model: RealtimePlotViewModel

    var body: some View {
        RealtimePlotView(viewModel: model)
            .frame(height: 180)
    }
}
import SwiftUI

struct RealtimePlotGridView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        HStack(spacing: 12) {
            GroupBox("Read Throughput") {
                RealtimePlotWidgetView(model: controller.readThroughputPlot)
            }
            GroupBox("Write Throughput") {
                RealtimePlotWidgetView(model: controller.writeThroughputPlot)
            }
        }
    }
}
