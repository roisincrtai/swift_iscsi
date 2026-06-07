# SwiftISCSI Target SwiftUI - File Index

## Quick Navigation

### Essential Files
- **SwiftISCSITargetApp.swift** - Start here. App entry point and window setup
- **TargetViewModel.swift** - Core state management. All data flows through here
- **ContentView.swift** - Main navigation. Routes to different views

### View Files (Feature-Based)
- **DashboardView.swift** - Home/overview screen with statistics
- **TargetsView.swift** - Create and manage iSCSI targets
- **DisksView.swift** - Create and manage virtual disks
- **SessionsView.swift** - Monitor active iSCSI sessions
- **LogView.swift** - View and filter protocol logs
- **SettingsView.swift** - Configure application settings

### Dialog/Sheet Files
- **CreateTargetSheet.swift** - Add new target dialog
- **CreateDiskSheet.swift** - Create new disk dialog
- **CreateLunSheet.swift** - Add LUN to target dialog

### Documentation Files
- **README.md** - Start here for feature overview
- **IMPLEMENTATION_GUIDE.md** - Developer guide and best practices
- **ARCHITECTURE.md** - Detailed system architecture
- **INDEX.md** - This file

---

## File Purposes

### SwiftISCSITargetApp.swift
**Size:** 975 B  
**Purpose:** Application entry point  
**Contains:**
- @main App struct
- WindowGroup definition
- App lifecycle methods
- Menu commands setup

**When to modify:**
- Change app name or window setup
- Add new top-level menu items
- Modify window styling or properties

**Key code:**
```swift
@main
struct SwiftISCSITargetApp: App {
    @StateObject private var viewModel = TargetViewModel()
    
    var body: some Scene {
        WindowGroup { ... }
    }
}
```

---

### TargetViewModel.swift
**Size:** 14 KB  
**Purpose:** Central state management and business logic  
**Contains:**
- 5 data model classes (IscsiTarget, IscsiLUN, IscsiDisk, ActiveSession, LogEntry)
- 25+ public methods for operations
- 25+ @Published state properties
- Timer management for statistics refresh
- Mock data loader for testing

**When to modify:**
- Add new data properties or models
- Implement bridge calls (replace TODO comments)
- Add new business logic methods
- Modify statistics calculation

**Key sections:**
```swift
// Data Models
struct IscsiTarget { ... }
struct IscsiDisk { ... }

// ViewModel Class
class TargetViewModel: ObservableObject {
    @Published var targets: [IscsiTarget]
    @Published var disks: [IscsiDisk]
    // ... more published properties
    
    func startPortal() { /* TODO: Bridge call */ }
    func addTarget(...) { /* TODO: Bridge call */ }
    // ... more methods
}
```

---

### ContentView.swift
**Size:** 3.0 KB  
**Purpose:** Main navigation structure  
**Contains:**
- NavigationSplitView setup
- Sidebar with navigation items
- Dynamic detail view switching
- Sheet presentation setup

**When to modify:**
- Add/remove navigation items
- Change view hierarchy
- Modify sidebar styling
- Add new sheet dialogs

**Key code:**
```swift
NavigationSplitView {
    // Sidebar
    List(selection: $selectedNavigationItem) { ... }
} detail: {
    // Dynamic detail view
    switch selectedNavigationItem { ... }
}
```

---

### DashboardView.swift
**Size:** 12 KB  
**Purpose:** Overview dashboard with statistics  
**Contains:**
- Portal status card with start/stop button
- 4 stat cards (sessions, targets, disks, LUNs)
- 4 I/O stat cards (read/write throughput, IOPS)
- Sessions summary table
- Targets summary table
- Helper views (PortalStatusCard, StatCard, IOStatCard)

**When to modify:**
- Change dashboard layout
- Add new statistics cards
- Modify portal control UI
- Change table contents

**Key components:**
- PortalStatusCard: Shows portal status and control button
- StatCard: Generic statistics display card
- IOStatCard: I/O statistics with icon and unit

---

### TargetsView.swift
**Size:** 11 KB  
**Purpose:** iSCSI target management  
**Contains:**
- Split view with targets list and details
- Add/Remove target buttons
- TargetDetailsView subview showing:
  - Target configuration
  - LUN management
  - Performance statistics
- Delete target action

**When to modify:**
- Change target list appearance
- Modify target detail panel
- Add new target properties
- Change LUN management UI

**Key subview:**
```swift
struct TargetDetailsView: View {
    // Configuration form
    // LUNs table
    // Performance stats
}
```

---

### DisksView.swift
**Size:** 13 KB  
**Purpose:** Virtual disk management  
**Contains:**
- Split view with disk list and details
- Create/Remove disk buttons
- DiskDetailsView subview showing:
  - Disk properties
  - Performance statistics
  - "Used by" section
- Delete disk action

**When to modify:**
- Change disk list appearance
- Modify disk detail panel
- Add new disk properties
- Change disk type icons/colors

**Key subview:**
```swift
struct DiskDetailsView: View {
    // Properties form
    // Performance stats
    // Used by targets
}
```

---

### SessionsView.swift
**Size:** 13 KB  
**Purpose:** iSCSI session monitoring  
**Contains:**
- Split view with session list and details
- Auto-refresh toggle
- Disconnect button
- SessionDetailsView subview showing:
  - Connection details
  - I/O statistics
  - Throughput analysis with ratios
- Disconnect session action

**When to modify:**
- Change session list display
- Modify session detail panel
- Add new session metrics
- Change throughput analysis

**Key subview:**
```swift
struct SessionDetailsView: View {
    // Connection details
    // I/O statistics
    // Throughput analysis
}
```

---

### LogView.swift
**Size:** 6.0 KB  
**Purpose:** Protocol log viewer  
**Contains:**
- Log level filter dropdown
- Auto-scroll toggle
- Export/Clear buttons
- Color-coded log entries (5 levels)
- ScrollViewReader for auto-scroll
- LogEntryView subview for individual entries

**When to modify:**
- Change log filtering logic
- Modify log entry appearance
- Add new log levels
- Change color scheme

**Key subview:**
```swift
struct LogEntryView: View {
    // Timestamp display
    // Level indicator and color
    // Message text
}
```

---

### SettingsView.swift
**Size:** 6.2 KB  
**Purpose:** Application configuration  
**Contains:**
- Form-based settings interface with sections:
  - Portal Configuration
  - iSCSI Parameters (RFC 3720)
  - Advanced Parameters
  - Digest Configuration
  - SCSI Identification
  - Logging
- Save/Cancel buttons

**When to modify:**
- Add new configuration options
- Change parameter ranges
- Modify help text
- Change form sections

**Key sections:**
- Portal (address, port, auto-start)
- iSCSI (segment length, burst, R2T, digests)
- Advanced (recovery, timeouts)
- SCSI (vendor/product ID)

---

### CreateTargetSheet.swift
**Size:** 6.7 KB  
**Purpose:** Add new target dialog  
**Contains:**
- IQN input with auto-generate button
- Alias/display name input
- Network configuration (address, port)
- CHAP authentication group (optional)
- Mutual CHAP authentication (optional)
- Show/hide password toggle
- Create button with validation

**When to modify:**
- Add new target properties
- Change validation logic
- Modify IQN generation algorithm
- Add new auth methods

**Key functionality:**
```swift
func generateIQN() {
    // RFC 3720 compliant IQN
    // Format: iqn.YYYY-MM.com.example:name
}
```

---

### CreateDiskSheet.swift
**Size:** 8.6 KB  
**Purpose:** Create virtual disk dialog  
**Contains:**
- Disk ID and name inputs
- Disk type picker (5 types)
- Size input with unit selector
- File path input (non-RAM disks)
- Block size selector
- Size summary display
- Create button with validation

**When to modify:**
- Add new disk types
- Change size units
- Modify block size options
- Add disk validation rules

**Key enum:**
```swift
enum SizeUnit: String, CaseIterable {
    case mb = "MB"   // 1024 * 1024
    case gb = "GB"   // 1024 * 1024 * 1024
    case tb = "TB"   // 1024^4
}
```

---

### CreateLunSheet.swift
**Size:** 7.0 KB  
**Purpose:** Assign LUN to target dialog  
**Contains:**
- LUN number picker
- Disk selector dropdown with disk info
- Read-only toggle
- Disk summary display
- Add button with validation

**When to modify:**
- Change LUN number constraints
- Add new LUN properties
- Modify disk selector UI
- Change validation rules

**Key validation:**
```swift
var isValid: Bool {
    UInt64(lunNumber) != nil && !selectedDiskId.isEmpty
}
```

---

## Data Flow Overview

### Creating a Target
1. User clicks "Add Target" in TargetsView
2. showCreateTargetSheet = true in ViewModel
3. CreateTargetSheet displays
4. User fills form and clicks "Create"
5. viewModel.addTarget() called
6. TODO: Bridge call to C++ backend
7. IscsiTarget created and appended to targets array
8. @Published targets updated → TargetsView re-renders
9. Sheet dismisses

### Monitoring Statistics
1. TargetViewModel.startRefreshTimer() called on init
2. Timer fires every 500ms
3. updateStatistics() called
4. TODO: Query C++ for real data
5. @Published statistics updated
6. All subscribed views auto-update

### Filtering Logs
1. User selects log level in LogView
2. selectedLevel @State updated
3. filteredLogEntries computed property recalculates
4. LogView body re-evaluates
5. Filtered entries displayed

---

## State Management Quick Reference

### Observable State (@Published in ViewModel)
```swift
// Portal
portalListening: Bool
portalAddress: String
portalPort: UInt16

// Collections
targets: [IscsiTarget]
disks: [IscsiDisk]
activeSessions: [ActiveSession]
logEntries: [LogEntry]

// Statistics
totalBytesRead/Written: UInt64
totalReadIOPS/WriteIOPS: UInt64

// Settings (iSCSI parameters)
maxRecvDataSegmentLength: UInt32
maxBurstLength: UInt32
// ... more settings

// UI State
showCreateTargetSheet: Bool
showCreateDiskSheet: Bool
showCreateLunSheet: Bool
selectedTargetId: String?
```

### Local State (@State in Views)
```swift
// ContentView
selectedNavigationItem: String

// SessionsView
selectedSessionId: String?
autoRefresh: Bool

// LogView
autoScroll: Bool
selectedLevel: LogLevel

// Various views
Form field states (text, toggles, pickers)
```

---

## Common Code Patterns

### Adding a New Property to ViewModel
```swift
@Published var newProperty: PropertyType = defaultValue

// Add to loadMockData() for testing
newProperty = mockValue
```

### Adding a New View to Navigation
```swift
// 1. Add to sidebar in ContentView
NavigationLink(value: "newview") {
    Label("New View", systemImage: "icon")
}

// 2. Add to detail switch
case "newview":
    NewView()

// 3. Create NewView.swift
struct NewView: View {
    @EnvironmentObject var viewModel: TargetViewModel
    
    var body: some View {
        // UI here
    }
}
```

### Adding a Bridge Call
```swift
// 1. Find TODO in TargetViewModel
func someOperation() {
    // TODO: Bridge call - iscsi_something()
    
    // 2. Replace with actual call
    let result = iscsi_something(handle)
    
    // 3. Handle result
    if result {
        // Update state
    }
}
```

---

## File Size Reference

| File | Size | Lines | Purpose |
|------|------|-------|---------|
| TargetViewModel.swift | 14 KB | 700+ | Core state management |
| DashboardView.swift | 12 KB | 400+ | Overview dashboard |
| TargetsView.swift | 11 KB | 400+ | Target management |
| DisksView.swift | 13 KB | 380+ | Disk management |
| SessionsView.swift | 13 KB | 380+ | Session monitoring |
| CreateDiskSheet.swift | 8.6 KB | 300+ | Create disk dialog |
| CreateTargetSheet.swift | 6.7 KB | 260+ | Create target dialog |
| CreateLunSheet.swift | 7.0 KB | 280+ | Add LUN dialog |
| SettingsView.swift | 6.2 KB | 220+ | Configuration form |
| LogView.swift | 6.0 KB | 200+ | Log viewer |
| ContentView.swift | 3.0 KB | 100+ | Main navigation |
| SwiftISCSITargetApp.swift | 975 B | 30+ | App entry point |

**Total: 2,881 lines across 12 files**

---

## Bridge Integration Checklist

All bridge integration points in TargetViewModel:

Portal Control:
- [ ] startPortal() - iscsi_target_start()
- [ ] stopPortal() - iscsi_target_stop()

Target Management:
- [ ] addTarget() - iscsi_target_add_target()
- [ ] removeTarget() - iscsi_target_remove_target()

Disk Management:
- [ ] addDisk() - iscsi_disk_create()
- [ ] removeDisk() - iscsi_disk_destroy()

LUN Management:
- [ ] addLUNToTarget() - iscsi_target_add_lun()
- [ ] removeLUNFromTarget() - iscsi_target_remove_lun()

Session Management:
- [ ] disconnectSession() - iscsi_session_disconnect()

Statistics:
- [ ] updateStatistics() - multiple query calls

Each marked with // TODO: Bridge call for easy identification.

---

End of Index
