# CetusISCSI Target SwiftUI Architecture

## System Overview

The CetusISCSI Target application is a native macOS SwiftUI application that provides a complete interface for managing iSCSI targets, virtual disks, LUNs, and monitoring active sessions. It replaces the Qt Widgets UI from the original project.

```
┌─────────────────────────────────────────────────────────────┐
│                 SwiftUI Application Layer                   │
│  (12 Swift files, ~2,900 lines of production code)          │
└─────────────────────────────────────────────────────────────┘
                             ↕
┌─────────────────────────────────────────────────────────────┐
│            TargetViewModel (ObservableObject)               │
│  - State management                                          │
│  - Bridge interface stubs                                    │
│  - Business logic                                            │
└─────────────────────────────────────────────────────────────┘
                             ↕
┌─────────────────────────────────────────────────────────────┐
│         C++ Bridge (iscsi_bridge.h) - TODO Implementation   │
│  - Portal control                                            │
│  - Target management                                         │
│  - LUN/Disk operations                                       │
│  - Session monitoring                                        │
└─────────────────────────────────────────────────────────────┘
                             ↕
┌─────────────────────────────────────────────────────────────┐
│         C++ iSCSI Core (IscsiTarget, DiskManager, etc.)     │
│  - RFC 3720 protocol implementation                          │
│  - Target state management                                   │
│  - LUN/Disk abstraction layer                                │
└─────────────────────────────────────────────────────────────┘
```

## Layer Breakdown

### 1. SwiftUI Presentation Layer

**Purpose**: User interface and user interactions

**Components**:
- CetusISCSITargetApp: App lifecycle and window setup
- ContentView: Main navigation structure (NavigationSplitView)
- DashboardView: Overview and quick status
- TargetsView: Target management with split detail view
- DisksView: Disk inventory with split detail view
- SessionsView: Active session monitoring
- LogView: Protocol log viewer with filtering
- SettingsView: Configuration form
- CreateTargetSheet: Add target dialog
- CreateDiskSheet: Create disk dialog
- CreateLunSheet: Add LUN dialog

**Characteristics**:
- Pure SwiftUI (no UIKit)
- Reactive to ViewModel changes
- Uses @State for local UI state
- Uses @EnvironmentObject for ViewModel access
- Handles all user interactions
- 10 main views + 3 sheet dialogs

### 2. State Management Layer (TargetViewModel)

**Purpose**: Central state management and business logic

**Key Responsibilities**:
- Maintains all application state (@Published properties)
- Implements data model classes
- Provides methods for all operations (add/remove/update)
- Manages timers for statistics refresh
- Provides mock data for development
- Marks bridge integration points

**Data Structures**:
- IscsiTarget: Target with IQN, LUNs, stats, auth config
- IscsiLUN: LUN number, disk reference, read-only flag, stats
- IscsiDisk: Virtual disk with type, size, path, stats
- ActiveSession: Connected initiator with I/O metrics
- LogEntry: Timestamped log message with level

**Observable State** (~18 @Published properties):
- Portal state (listening, address, port)
- Collections (targets, disks, activeSessions, logEntries)
- Statistics (bytes read/written, IOPS)
- Settings (iSCSI parameters, digests, identification)
- UI state (sheet visibility, selected items)

**Methods** (25+ public methods):
- Portal: startPortal(), stopPortal()
- Targets: addTarget(), removeTarget()
- Disks: addDisk(), removeDisk()
- LUNs: addLUNToTarget(), removeLUNFromTarget()
- Sessions: disconnectSession()
- Logging: addLog(), clearLog(), exportLog()
- Statistics: updateStatistics()

### 3. Bridge Integration Layer (C API)

**Purpose**: Connect Swift UI to C++ backend via opaque handles

**Key Functions** (marked as TODO in ViewModel):
- Portal control: iscsi_target_start/stop
- Target CRUD: iscsi_target_add/remove_target
- LUN management: iscsi_target_add/remove_lun
- Disk operations: iscsi_disk_create/destroy
- Session management: iscsi_session_disconnect
- Configuration: iscsi_target_set/get_*

**Integration Points**:
- TargetViewModel.startPortal() - calls iscsi_target_start()
- TargetViewModel.addTarget() - calls iscsi_target_add_target()
- TargetViewModel.updateStatistics() - queries C++ via bridge

**Design**:
- Opaque pointer handles (IscsiTargetHandle, IscsiSessionHandle)
- C function prototypes in iscsi_bridge.h
- Swift wrapper methods in TargetViewModel
- Error handling via return codes

### 4. C++ Core Layer

**Purpose**: iSCSI protocol implementation and target logic

**Not included in this implementation**, but this layer would contain:
- IscsiTarget class (main target logic)
- IscsiTargetSession class (connection handling)
- DiskManager (virtual disk abstraction)
- TargetConfigManager (persistence)
- RFC 3720 compliance

## Data Flow Patterns

### Creating a Target

```
User clicks "Add Target"
    ↓
CreateTargetSheet displays
    ↓
User fills form + clicks "Create"
    ↓
viewModel.addTarget(iqn:, alias:, ...) called
    ↓
[TODO] Bridge call: iscsi_target_add_target()
    ↓
IscsiTarget model created locally
    ↓
@Published targets array updated
    ↓
SwiftUI re-renders TargetsView
```

### Monitoring Sessions

```
TargetViewModel.startRefreshTimer()
    ↓
Timer fires every 500ms
    ↓
updateStatistics() called
    ↓
[TODO] Query C++ for current sessions
    ↓
@Published activeSessions updated
    ↓
SessionsView auto-updates via Combine
```

### Viewing Logs

```
User selects log level filter
    ↓
@State selectedLevel updated
    ↓
filteredLogEntries computed property recalculates
    ↓
LogView body re-evaluates
    ↓
Filtered entries displayed
    ↓
Auto-scroll jumps to bottom (if enabled)
```

## View Hierarchy

```
WindowGroup
    ├── ContentView (NavigationSplitView)
    │   ├── Sidebar (List)
    │   │   ├── Dashboard link
    │   │   ├── Targets link (badge: count)
    │   │   ├── Disks link (badge: count)
    │   │   ├── Sessions link (badge: count)
    │   │   ├── Log link
    │   │   └── Settings link
    │   │
    │   └── Detail View (conditional)
    │       ├── DashboardView
    │       │   ├── PortalStatusCard
    │       │   ├── StatCard (×4)
    │       │   ├── IOStatCard (×4)
    │       │   ├── Table (Sessions)
    │       │   └── Table (Targets)
    │       │
    │       ├── TargetsView (split)
    │       │   ├── List (Targets)
    │       │   └── TargetDetailsView
    │       │       ├── LUNs table
    │       │       ├── Config form
    │       │       └── Performance stats
    │       │
    │       ├── DisksView (split)
    │       │   ├── List (Disks)
    │       │   └── DiskDetailsView
    │       │       ├── Properties form
    │       │       ├── Performance stats
    │       │       └── Used by section
    │       │
    │       ├── SessionsView (split)
    │       │   ├── List (Sessions)
    │       │   └── SessionDetailsView
    │       │       ├── Connection details
    │       │       ├── I/O statistics
    │       │       └── Throughput analysis
    │       │
    │       ├── LogView
    │       │   ├── Level filter
    │       │   └── Scrollable log entries
    │       │
    │       └── SettingsView
    │           ├── Portal configuration
    │           ├── iSCSI parameters
    │           ├── Digest settings
    │           └── SCSI identification
    │
    └── Sheets
        ├── CreateTargetSheet
        │   ├── IQN input + auto-generate
        │   ├── Alias input
        │   ├── Network config
        │   └── CHAP auth (optional)
        │
        ├── CreateDiskSheet
        │   ├── Disk type picker
        │   ├── Size + unit selector
        │   ├── File path input
        │   └── Block size selector
        │
        └── CreateLunSheet
            ├── LUN number input
            ├── Disk selector
            └── Read-only toggle
```

## State Model

### Observable State in ViewModel

```swift
@Published var portalListening: Bool
@Published var portalAddress: String
@Published var portalPort: UInt16

@Published var targets: [IscsiTarget]
@Published var disks: [IscsiDisk]
@Published var activeSessions: [ActiveSession]
@Published var logEntries: [LogEntry]

@Published var totalBytesRead: UInt64
@Published var totalBytesWritten: UInt64
@Published var totalReadIOPS: UInt64
@Published var totalWriteIOPS: UInt64
@Published var sessionCount: Int

@Published var maxRecvDataSegmentLength: UInt32
@Published var maxBurstLength: UInt32
@Published var firstBurstLength: UInt32
@Published var initialR2T: Bool
@Published var immediateData: Bool
@Published var maxOutstandingR2T: UInt32
@Published var errorRecoveryLevel: UInt32
@Published var headerDigestEnabled: Bool
@Published var dataDigestEnabled: Bool
@Published var logLevel: LogLevel
@Published var vendorID: String
@Published var productID: String
@Published var autoStartPortal: Bool

@Published var showSettingsSheet: Bool
@Published var showCreateTargetSheet: Bool
@Published var showCreateDiskSheet: Bool
@Published var showCreateLunSheet: Bool
@Published var selectedTargetId: String?
@Published var selectedDiskId: String?
@Published var logFilterLevel: LogLevel
```

### Local State in Views

- `selectedNavigationItem` (ContentView)
- `selectedSessionId` (SessionsView)
- `autoScroll` (LogView)
- `autoRefresh` (SessionsView)
- Form field states (text, toggles, pickers)

## Reactive Flow

All views are reactive through Combine:

1. User interaction updates @State or ViewModel @Published property
2. SwiftUI detects change through @Environment or subscription
3. View body re-evaluates
4. Dependent computed properties recalculate
5. UI updates automatically

Example:
```
User clicks "Add Target" button
    → showCreateTargetSheet = true
    → .sheet(isPresented: $showCreateTargetSheet) triggers
    → CreateTargetSheet displays

User enters data and clicks "Create"
    → viewModel.addTarget(...) called
    → targets.append(newTarget)
    → @Published property changed
    → TargetsView observes change
    → TargetsView body re-evaluates
    → List updates with new target
    → Sheet dismisses
```

## Error Handling Strategy

Current implementation:
- Form validation (isValid computed properties)
- Disabled buttons when invalid
- Bridge calls marked as TODO

Future implementation should add:
- Try/catch around bridge calls
- Error states in ViewModel
- User-facing error alerts
- Retry mechanisms
- Detailed error logging

## Performance Characteristics

### Memory Usage
- ViewModel: ~1-2 MB for typical configuration (20 targets, 50 disks, 100 sessions)
- Views: Minimal overhead through SwiftUI's optimization
- Log buffer: Capped at 1,000 entries

### CPU Usage
- Refresh timer: 500ms interval (configurable)
- View updates: Only affected views re-render
- Statistics aggregation: O(n) where n = number of targets/disks

### Network Usage
- None at this layer (managed by C++ core)
- iSCSI traffic handled entirely by C++ implementation

## Thread Safety

Current design:
- All UI updates on main thread (SwiftUI guarantee)
- ViewModel accessed via @EnvironmentObject (main thread safe)
- Bridge calls should be thread-safe (C++ layer responsibility)

Future consideration:
- Async bridge calls for blocking operations
- DispatchQueue for heavy computation
- Combine publishers for async data loading

## Testing Strategy

### Unit Tests
- ViewModel logic (add/remove operations)
- Size conversions
- IQN generation
- Form validation
- Log filtering

### UI Tests
- Navigation between views
- Sheet presentation/dismissal
- Form submission
- Table selection
- Filter functionality

### Integration Tests (post-bridge implementation)
- Bridge method calls
- Data persistence
- Concurrent operations
- Error recovery

## Future Enhancements

1. **Persistence**: Save/load configuration to disk
2. **Real-time Graphing**: Performance metric graphs over time
3. **Bulk Operations**: Multi-select for batch actions
4. **Advanced Filtering**: Search and filter across all views
5. **Export/Import**: Configuration backup and restore
6. **Event Notifications**: User alerts for important events
7. **Advanced Monitoring**: Per-LUN and per-session performance graphs
8. **Plugin System**: Extensible functionality
9. **Rest API**: Remote management capability
10. **Docker Support**: Containerized deployment

## Deployment

### System Requirements
- macOS 14.0 (Sonoma) or later
- Apple Silicon or Intel processor
- 256 MB RAM minimum
- 100 MB disk space

### Build Process
1. Install Xcode 15+
2. Clone repository
3. Open project in Xcode
4. Configure module.modulemap for C++ bridge
5. Build scheme "CetusISCSITarget"
6. Distribute as macOS app bundle

### Code Signing
- Sign with Apple Developer ID
- Enable hardened runtime
- Configure entitlements for network access

## Maintenance Notes

### Code Organization
- One file per major view component
- ViewModel as central coordination point
- Models defined in ViewModel for simplicity
- Helper functions (formatBytes) in relevant views

### Documentation
- ARCHITECTURE.md: This file
- README.md: Feature overview
- IMPLEMENTATION_GUIDE.md: Developer guide
- Inline comments for complex logic
- Bridge stubs marked with TODO

### Version Control
- Git-based workflow
- Feature branches for new functionality
- Pull requests for code review
- Semantic versioning (major.minor.patch)

### Future Refactoring Opportunities
- Extract helpers into separate file
- Create custom views for repeated patterns
- Implement view-specific ViewModels
- Add async/await for bridge calls
- Migrate to Swift Concurrency patterns
