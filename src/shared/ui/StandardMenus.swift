import AppKit
import SwiftUI

/// Menu commands both apps add to SwiftUI's menu bar: About and Settings in
/// the application menu, and an Edit menu so Undo/Cut/Copy/Paste/Select All
/// work in every text field.
struct CetusStandardCommands: Commands {
    let appName: String
    let about: () -> Void
    let settings: () -> Void

    var body: some Commands {
        CommandGroup(replacing: .appInfo) {
            Button("About \(appName)", action: about)
        }
        CommandGroup(replacing: .appSettings) {
            Button("Settings…", action: settings)
                .keyboardShortcut(",", modifiers: .command)
        }
        CommandGroup(replacing: .undoRedo) {
            Button("Undo") { send(Selector(("undo:"))) }
                .keyboardShortcut("z", modifiers: .command)
            Button("Redo") { send(Selector(("redo:"))) }
                .keyboardShortcut("z", modifiers: [.command, .shift])
        }
        CommandGroup(replacing: .pasteboard) {
            Button("Cut") { send(#selector(NSText.cut(_:))) }
                .keyboardShortcut("x", modifiers: .command)
            Button("Copy") { send(#selector(NSText.copy(_:))) }
                .keyboardShortcut("c", modifiers: .command)
            Button("Paste") { send(#selector(NSText.paste(_:))) }
                .keyboardShortcut("v", modifiers: .command)
            Button("Delete") { send(#selector(NSText.delete(_:))) }
            Button("Select All") { send(#selector(NSText.selectAll(_:))) }
                .keyboardShortcut("a", modifiers: .command)
        }
    }

    private func send(_ action: Selector) {
        NSApp.sendAction(action, to: nil, from: nil)
    }
}
