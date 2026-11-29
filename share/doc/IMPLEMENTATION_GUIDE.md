# CetusISCSI Target SwiftUI - Implementation Guide

## Quick Start

### Building the Project

```bash
# Ensure Xcode 15+ is installed
xcode-select --install

# Build the target application
xcodebuild -scheme CetusISCSITarget -configuration Release

# Run in development
xcodebuild -scheme CetusISCSITarget -configuration Debug
```

### Project Structure

The SwiftUI application consists of:
- **1 App entry point** (CetusISCSITargetApp.swift)
- **1 ViewModel** (TargetViewModel.swift)
- **8 Content Views** (various views)
- **3 Sheet Dialogs** (create operations)

Total: **12 Swift files**, ~2,900 lines of code

## Architecture Quick Reference

```
CetusISCSITargetApp (entry point)
    ├── TargetViewModel (ObservableObject)
    │   ├── @Published targets: [IscsiTarget]
    │   ├── @Published disks: [IscsiDisk]
    │   ├── @Published activeSessions: [ActiveSession]
    │   ├── @Published logEntries: [LogEntry]
    │   └── Bridge stubs (marked with TODO)
    │
    └── ContentView (NavigationSplitView)
        ├── Sidebar (navigation list)
        └── Detail View (context-dependent)
            ├── DashboardView
            ├── TargetsView
            ├── DisksView
            ├── SessionsView
            ├── LogView
            └── SettingsView
```

## Bridging to C++ Backend

All C++ bridge integration points are marked with `// TODO: Bridge call` comments in TargetViewModel.swift.

### Key Bridge Methods to Implement

#### Portal Management
```swift
// In TargetViewModel.startPortal()
// TODO: Bridge call - iscsi_target_start(handle)
portalListening = true

// In TargetViewModel.stopPortal()
// TODO: Bridge call - iscsi_target_stop(handle)
portalListening = false
```

#### Target CRUD Operations
```swift
// In TargetViewModel.addTarget()
// TODO: Bridge call - iscsi_target_add_target(handle, iqn, ...)

// In TargetViewModel.removeTarget()
// TODO: Bridge call - iscsi_target_remove_target(handle, id)
```

#### Disk Management
```swift
// In TargetViewModel.addDisk()
// TODO: Bridge call - iscsi_disk_create(handle, id, type, size, ...)

// In TargetViewModel.removeDisk()
// TODO: Bridge call - iscsi_disk_destroy(handle, id)
```

#### LUN Assignment
```swift
// In TargetViewModel.addLUNToTarget()
// TODO: Bridge call - iscsi_target_add_lun(handle, targetId, lunNumber, diskId)

// In TargetViewModel.removeLUNFromTarget()
// TODO: Bridge call - iscsi_target_remove_lun(handle, targetId, lunNumber)
```

#### Session Management
```swift
// In TargetViewModel.disconnectSession()
// TODO: Bridge call - iscsi_session_disconnect(handle, id)
```

#### Statistics Query
```swift
// In TargetViewModel.updateStatistics()
// TODO: Bridge calls to fetch current stats from C++ layer
// Query each target, disk, and session for I/O stats
```

## UI Components Reference

### Navigation Items

**Dashboard** - Overview with portal status, stats cards, tables
- Portal status card with start/stop button
- 4 stat cards (sessions, targets, disks, LUNs)
- I/O statistics display
- Summary tables for sessions and targets

**Targets** - Split view for target management
- Add/Remove buttons in toolbar
- Left: List of targets with badges
- Right: Selected target details with LUN table and stats

**Disks** - Split view for disk inventory
- Create/Remove buttons
- Left: List of disks with type icons
- Right: Selected disk details with usage info

**Sessions** - Split view for active session monitoring
- Auto-refresh toggle
- Disconnect button
- Left: List of sessions with status indicators
- Right: Selected session details with throughput analysis

**Log** - Scrolling protocol log with filtering
- Level filter dropdown
- Auto-scroll toggle
- Export/Clear buttons
- Color-coded entries (5 levels: Trace, Debug, Info, Warning, Error)

**Settings** - Form-based configuration
- Portal settings (address, port, auto-start)
- RFC 3720 iSCSI parameters
- Digest configuration
- SCSI identification
- Log level selection

### Sheet Dialogs

**CreateTargetSheet**
- IQN input with auto-generate button
- Alias (friendly name)
- Network configuration (address, port)
- Optional CHAP authentication
- Optional mutual CHAP

**CreateDiskSheet**
- Disk type picker (5 types)
- Size input with unit selector
- File path input (for non-RAM disks)
- Block size selector
- Size summary

**CreateLunSheet**
- LUN number input
- Disk selector dropdown
- Read-only toggle
- Disk summary display

## Data Flow Patterns

### Creating a Target

1. User clicks "Add Target" button → `showCreateTargetSheet` becomes true
2. CreateTargetSheet displays modally
3. User fills form and clicks "Create"
4. Sheet calls `viewModel.addTarget(iqn:, alias:, ...)`
5. ViewModel:
   - Sends bridge call to C++ (TODO: implement)
   - Creates IscsiTarget model
   - Appends to @Published targets array
   - Logs operation
6. SwiftUI re-renders affected views
7. Sheet dismisses

### Monitoring Session Activity

1. RefreshTimer fires every 500ms (from TargetViewModel.startRefreshTimer)
2. Calls updateStatistics()
3. Queries C++ layer for current session list (TODO: implement)
4. Updates @Published activeSessions and sessionCount
5. Views subscribed to these properties automatically update
6. SessionsView shows updated list

### Filtering Log Entries

1. User selects LogLevel from dropdown in LogView
2. `selectedLevel` state updates
3. `filteredLogEntries` computed property recalculates
4. Filtered entries displayed in ScrollView
5. Auto-scroll can jump to bottom if enabled

## Styling and Theming

### Colors
- Uses system colors: Color(nsColor: .controlBackgroundColor), .textBackgroundColor
- Log level colors: Red (error), Yellow (warning), Green (info), Blue (debug), Gray (trace)
- Disk type colors: Blue (RAM), Orange (Virtual), Green (Physical), Purple (CD-ROM), Red (Tape)

### Icons
- SF Symbols used throughout (arrow.down.circle.fill, person.2.fill, etc.)
- Type-specific icons for disk types
- Status indicators (filled circles for connected sessions)

### Layout Patterns
- VStack/HStack for basic layout
- Form for configuration
- List for scrollable collections
- Table for tabular data (requires macOS 13+)
- NavigationSplitView for master-detail
- ScrollView with ScrollViewReader for log jumping

## State Management Checklist

### Observable State (@Published in ViewModel)
- [ ] portalListening
- [ ] portalAddress, portalPort
- [ ] targets, disks, activeSessions, logEntries
- [ ] Statistics (totalBytesRead/Written, etc.)
- [ ] Settings (various parameters)
- [ ] UI state (showCreateTargetSheet, etc.)

### Local State (@State in Views)
- [ ] selectedNavigationItem (ContentView)
- [ ] selectedTargetId, selectedDiskId, selectedSessionId
- [ ] Form inputs (text, toggles, pickers)
- [ ] autoScroll, autoRefresh toggles

### Computed Properties
- [ ] filteredLogEntries (based on selectedLevel)
- [ ] isValid (form validation)
- [ ] computedSize (size unit conversion)

## Testing Checklist

### Unit Tests (ViewModel Logic)
- [ ] Test target creation/removal
- [ ] Test disk creation/removal
- [ ] Test LUN assignment/removal
- [ ] Test session disconnect
- [ ] Test log filtering and export
- [ ] Test statistics aggregation
- [ ] Test size unit conversions
- [ ] Test IQN generation

### UI Tests
- [ ] Test navigation between views
- [ ] Test sheet presentation/dismissal
- [ ] Test form validation
- [ ] Test button enable/disable states
- [ ] Test table selection
- [ ] Test auto-scroll functionality
- [ ] Test color-coded log levels

### Integration Tests
- [ ] Test bridge method calls (after implementation)
- [ ] Test data persistence
- [ ] Test concurrent operations
- [ ] Test error handling

## Common Tasks

### Adding a New View

1. Create file: `MyNewView.swift`
2. Structure:
```swift
struct MyNewView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    @Environment(\.dismiss) var dismiss
    @State private var localState: String = ""

    var body: some View {
        VStack {
            // UI here
        }
    }
}

#Preview {
    MyNewView()
        .environmentObject(TargetViewModel())
}
```

3. Add navigation item to ContentView sidebar
4. Add case to ContentView detail switch

### Adding a New Configuration Option

1. Add @Published property to TargetViewModel
2. Add Form section to SettingsView
3. Add bridge call marker with TODO comment
4. Update mock data in TargetViewModel.loadMockData() for testing

### Adding a New Data Type

1. Create struct in TargetViewModel.swift
2. Make it Identifiable and Equatable
3. Add @Published collection in ViewModel
4. Add display view components
5. Create add/remove methods in ViewModel
6. Add sheet dialog for creation (if needed)

## Performance Optimization Tips

1. **List Performance**: Use `.id()` on ForEach items for proper reuse
2. **Expensive Computations**: Memoize in @State or computed properties
3. **Network Calls**: Batch updates instead of per-item
4. **Large Tables**: Use List instead of ForEach when possible
5. **Animations**: Use `.animation(.default)` sparingly
6. **State Updates**: Debounce frequent changes with Timer

## Debugging Tips

1. Use `print(viewModel.targets)` in onAppear
2. Add breakpoints in ViewModel methods
3. Check Console output for layout warnings
4. Use Xcode's View Debugger (Debug → View Hierarchy)
5. Profile with Instruments for performance issues
6. Test with dark/light mode toggle: Cmd+Shift+A

## Migration from Qt

### Equivalent Components

| Qt Widget | SwiftUI |
|-----------|---------|
| QMainWindow | WindowGroup + NavigationSplitView |
| QTreeWidget | List + NavigationLink |
| QTableWidget | Table |
| QDialog | .sheet() or .fullScreenCover() |
| QLineEdit | TextField |
| QSpinBox | Stepper or TextField with format |
| QCheckBox | Toggle |
| QComboBox | Picker |
| QPushButton | Button |
| QLabel | Text |
| QPlainTextEdit | TextEditor or ScrollView + Text |

## Troubleshooting

### Views Not Updating
- Check that properties are @Published in ViewModel
- Ensure views use @EnvironmentObject or @StateObject
- Verify ForEach has proper .id() bindings

### Sheets Not Showing
- Check @State binding is true
- Verify sheet modifier is in view hierarchy
- Ensure isPresented binding is @State, not @Published

### Forms Not Validating
- Check isValid computed property logic
- Verify input fields are bound to correct @State properties
- Ensure disabled state updates with form changes

### Performance Issues
- Profile with Xcode Instruments
- Reduce List/ForEach item complexity
- Batch refresh operations instead of per-item updates
- Consider virtualization for large datasets

## Resources

- SwiftUI Documentation: https://developer.apple.com/documentation/swiftui
- RFC 3720 (iSCSI Specification): https://tools.ietf.org/html/rfc3720
- macOS Design Guidelines: https://developer.apple.com/design/human-interface-guidelines/macos
- SF Symbols: https://developer.apple.com/sf-symbols/
