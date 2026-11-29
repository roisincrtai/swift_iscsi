import SwiftUI

struct SettingsDialogContainer: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        NavigationStack {
            SettingsDialogView()
                .navigationTitle("Preferences")
        }
        .frame(minWidth: 640, minHeight: 620)
    }
}
import SwiftUI

struct LegacySettingsDialogView: View {
    @EnvironmentObject var controller: MainWindowController

    var body: some View {
        SettingsDialogContainer()
    }
}
