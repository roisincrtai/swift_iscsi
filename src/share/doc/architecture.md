# Cetus iSCSI — Architecture

This document describes how Cetus iSCSI is built: the components, how they
talk to each other, the threads they run on, the protocol behaviour they
implement, and how they are tested. Paths are relative to the repository
root.

## 1. Overview

Cetus iSCSI is two macOS products built from one code base:

| Product | Bundle ID | What it is |
|---|---|---|
| Cetus iSCSI Initiator | `com.cetuslab.cetusiscsi.initiator` | SwiftUI app + C++ iSCSI initiator |
| Cetus iSCSI VHBA Driver | `com.cetuslab.cetusiscsi.initiator.dext.vhba` | DriverKit driver extension embedded in the initiator |
| Cetus iSCSI Target | `com.cetuslab.cetusiscsi.target` | SwiftUI app + C++ iSCSI target |

The initiator logs in to iSCSI targets and makes their LUNs appear to macOS
as ordinary SCSI disks, which macOS formats, mounts and uses like any other
disk (APFS, HFS+, ExFAT, FAT). The target serves RAM disks, disk image files,
physical disks, CD-ROM images and virtual tapes to iSCSI initiators.

The protocol code is portable C++17. The user interfaces are SwiftUI. The
two halves meet at small C bridges.

```
                 Initiator Mac                                      Target Mac
 ┌─────────────────────────────────────────────┐        ┌──────────────────────────────┐
 │ macOS storage stack (APFS, IOBlockStorage…) │        │ Cetus iSCSI Target (SwiftUI) │
 │          │ SCSI tasks                        │        │          │ C bridge         │
 │ ┌────────▼─────────┐  shared rings  ┌──────┐ │  TCP   │ ┌────────▼──────────┐       │
 │ │ VHBA driver      │◄──────────────►│ app  │◄├────────┤►│ iSCSI target core │       │
 │ │ (DriverKit dext) │  task buffers  │ C++  │ │ iSCSI  │ │ sessions, LUNs,   │       │
 │ └──────────────────┘  mapped        │ core │ │        │ │ storage backends  │       │
 │                                     └──────┘ │        │ └───────────────────┘       │
 └─────────────────────────────────────────────┘        └──────────────────────────────┘
```

## 2. Repository layout

| Path | Contents |
|---|---|
| `src/initiator/` | initiator app: SwiftUI UI (`src/ui`), C bridge (`src/bridge`), iSCSI core (`src/iscsi`), driver loader and ring bridge (`src/driver_loader/macos`), configuration (`src/config`), Bonjour browser (`src/bonjour`) |
| `src/driver/macos/CetusISCSIDext/` | DriverKit virtual SCSI HBA |
| `src/target/` | target app: SwiftUI UI (`src/ui`), C bridge (`src/bridge`), iSCSI core (`src/iscsi`), LUNs (`src/lun`), storage (`src/storage`), configuration (`src/config`), Bonjour publisher (`src/bonjour`) |
| `src/common/` | code both sides use: iSCSI PDUs, CHAP, logging (`iscsi/`), SCSI helpers (`scsi/`), TCP (`net/`), platform paths (`platform/`), shared SwiftUI pieces (`ui/`, `logging/`) |
| `src/tools/scsi-conformance/` | SCSI and iSCSI conformance tests through the initiator core |
| `src/tools/iscsi-stress/` | concurrency, robustness and stability tests |
| `src/tools/ui-tests/` | UI corner-case tests that drive both apps in a VM |
| `src/tools/posix-istgt/` | POSIX port of the istgt target, used as a reference target |
| `src/submodules/macvm/` | scriptable macOS virtual machines (separate project) for testing the driver |
| `src/scripts/` | packaging, signing and test scripts |
| `src/share/` | icons and this documentation |

## 3. Initiator

### 3.1 Layers

```
SwiftUI views ── MainWindowController (Swift, @MainActor state)
                     │  C calls on a serial "runtime" queue
                 initiator_bridge (C API, InitiatorRuntime)
                     │
                 IscsiInitiator ── IscsiDiscovery (SendTargets)
                     │ one per target
                 SessionContext ── DextBridge (driver rings, task buffers)
                     │
                 IscsiSession  (login, negotiation, tasks, recovery)
                     │
                 IscsiConnection (TCP, PDU framing, digests)
```

- **MainWindowController** (`src/initiator/src/ui/mainwindow.swift`) holds the
  UI state: discovered targets, sessions, statistics, settings, log. Every
  call into the C++ runtime runs on one serial dispatch queue so the UI
  thread never blocks on the network.
- **initiator_bridge** (`src/initiator/src/bridge/`) is the C API the Swift
  code calls (`cetusiscsi_initiator_discover_targets`,
  `…_connect_target`, `…_disconnect_target`, settings, statistics). It owns
  the configuration manager and waits for login results with a condition
  variable, turning asynchronous session events into a synchronous result
  plus an error message.
- **IscsiInitiator** owns one session per target name and forwards session
  callbacks (state changes, login failures).
- **SessionContext** owns the session's threads and its link to the driver.
- **IscsiSession** is the protocol state machine.
- **IscsiConnection** reads and writes PDUs on one TCP connection.

### 3.2 Threads

Each session has two threads:

- **I/O thread** (`IscsiConnection`): connects, reads PDUs (basic header
  segment, additional header segments, header digest, data segment, data
  digest) and writes PDUs. Data-In payload is received directly into the
  destination buffer.
- **CMD thread** (`SessionContext::commandLoop`): runs everything that
  changes session state. Work is posted to it on two queues: a high-priority
  queue for protocol events and a low-priority queue for new SCSI tasks.

A third, short-lived thread waits out the retry interval during session
recovery (section 3.6) and then posts the reconnect to the CMD thread.

### 3.3 Login

`IscsiSession` implements the RFC 7143 login phase:

1. **Security negotiation.** With CHAP configured the initiator offers
   `AuthMethod=CHAP` (`CHAP,None` for discovery sessions) and `CHAP_A=5`
   (MD5). It answers the target's `CHAP_I`/`CHAP_C` with `CHAP_N`/`CHAP_R`.
   With mutual CHAP it sends its own `CHAP_I`/`CHAP_C` and verifies the
   target's answer; it refuses a target that answers `AuthMethod=None` to a
   CHAP-only offer, a reflected challenge, or a wrong mutual answer. Binary
   values are sent as `0x` hex and accepted as `0x` hex or `0b` base64.
2. **Operational negotiation.** Proposes and applies `HeaderDigest`,
   `DataDigest` (CRC32C or None), `MaxRecvDataSegmentLength`,
   `MaxBurstLength`, `FirstBurstLength`, `InitialR2T`, `ImmediateData`,
   `MaxOutstandingR2T`, `ErrorRecoveryLevel`, `DefaultTime2Wait/Retain`,
   `DataPDUInOrder`, `DataSequenceInOrder`, `MaxConnections`.
3. **Full Feature Phase.** Digests take effect after the final login
   response. Login redirection (status class 1) reconnects to the new
   portal.

A refused login (status class 2 or 3) is reported with its meaning, for
example `status 2.1 (authentication failed: check the CHAP credentials)`.

### 3.4 SCSI commands

For each SCSI task `IscsiSession` assigns an initiator task tag and a CmdSN
inside the target's command window (ExpCmdSN..MaxCmdSN; commands wait in
order when the window is closed), then:

- **Reads** receive Data-In PDUs straight into the task's buffer; the final
  Data-In may carry status, otherwise a SCSI Response follows.
- **Writes** send immediate data (when `ImmediateData=Yes`), then unsolicited
  Data-Out up to `FirstBurstLength` (when `InitialR2T=No`), then answer each
  R2T with Data-Out PDUs of at most the target's
  `MaxRecvDataSegmentLength`, bursts of at most `MaxBurstLength`. Write data
  is read directly from the task's buffer; it is never copied.
- **Residuals.** Underflow and overflow residuals are passed up. An overflow
  (the target had more data than the expected length) is not an error: the
  expected length was transferred.
- **Timeouts.** A task that exceeds its timeout is aborted with ABORT TASK
  and completed as failed.

### 3.5 Task management

`requestTaskManagement` sends ABORT TASK, ABORT TASK SET, CLEAR TASK SET,
LOGICAL UNIT RESET, TARGET WARM RESET and TARGET COLD RESET and tracks the
response. When a function succeeds, the tasks it covered are completed with
TASK ABORTED. Task management requests from macOS (through the driver) are
forwarded to the target the same way.

### 3.6 Error recovery

The initiator runs at ErrorRecoveryLevel 0 and adds session recovery:

- When the connection of a logged-in session is lost (target restart,
  network loss), the session logs in again up to *Max Retries* times,
  *Retry Interval* seconds apart (the Connection Retries settings).
- Commands in flight at the moment of the loss are completed as failed so
  macOS retries them. SCSI tasks that arrive from the driver while the
  session is recovering are held and replayed after the new login, or failed
  if recovery gives up.
- A refused login ends recovery (it is not a transport problem), and so does
  a logout the user asked for.
- With ErrorRecoveryLevel 1 or more, digest errors also reconnect rather than
  tear the session down.

### 3.7 Credentials and settings

- CHAP credentials entered in the Discover dialog are stored per target in
  the user's keychain (service `com.cetuslab.cetusiscsi.initiator.chap`,
  account = target IQN) and used for every later login, including after a
  relaunch. Removing targets deletes their credentials. Secrets never go to
  the configuration file.
- Settings and discovered targets are saved in
  `~/Library/Containers/com.cetuslab.cetusiscsi.initiator/Data/Documents/cetusiscsi/config/iscsi_initiator.json`.
- The default initiator name is
  `iqn.<yyyy>-<mm>.com.cetuslab:<lowercased host name>`.

### 3.8 Discovery

Discovery opens a `SessionType=Discovery` session, sends
`SendTargets=All`, parses `TargetName`/`TargetAddress` pairs and logs out.
The initiator also browses Bonjour for `_iscsi._tcp` services and can start
a discovery from a browsed target; a target that advertises that it needs
CHAP opens the Discover dialog for credentials.

## 4. VHBA driver

### 4.1 Role

`CetusISCSIDextVHBA` is an `IOUserSCSIParallelInterfaceController`: macOS
sees a SCSI host bus adapter. It does not speak iSCSI. For every SCSI task
macOS gives it, it hands a descriptor to the initiator app and waits for the
app to complete the task.

Limits it reports to macOS:

| Property | Value |
|---|---|
| targets | 64 (one per logged-in iSCSI target) |
| outstanding tasks | 256 in total, 32 per target |
| CDB length | 16 bytes |
| sense data | 64 bytes |
| segment alignment | 4096 bytes |
| highest LUN without REPORT LUNS | 0 (LUNs are found with REPORT LUNS) |

The 4 KiB segment alignment matters on machines without an IOMMU: buffers
that straddle physical pages would otherwise fail in the block storage
layer.

### 4.2 App ↔ driver interface

The app opens the driver's user client (`CetusISCSIDextUserClient`) and
talks to it in three ways:

1. **External methods** (selectors in `CetusISCSIDextSharedTypes.h`): open
   and close, create and remove a target (`CreateTarget` with capacity,
   block size and device type), complete a SCSI task, complete a task
   management request, wake the drainers, read statistics, and register the
   asynchronous callbacks.
2. **Two shared rings**, each 2048 entries behind a 64-byte header with
   producer (`head`) and consumer (`tail`) counters:
   - the **submission ring** (driver → app) carries SCSI task descriptors
     (tag, target, LUN, CDB, direction, transfer length, timeout) and task
     management descriptors;
   - the **completion ring** (app → driver) carries completions (tag, SCSI
     status, sense data, transferred length).
   Doorbells (asynchronous callbacks one way, `Wake…` selectors the other)
   wake the consumer when a ring goes from empty to non-empty.
3. **Task buffers.** The data buffer of each SCSI task is mapped into the
   app with `IOConnectMapMemory64`, using memory type `0x80000000 | tag`.
   The iSCSI core reads write data from that mapping and receives read data
   into it, so payload is never copied between the driver and the app.

Task management requests from macOS (abort, LUN reset, …) arrive on the
submission ring; the app forwards them to the target and answers with the
`CompleteTaskMgmt` selector, which the driver handles without going through
its default queue (that queue is the one waiting for the answer).

### 4.3 Lifecycle

The app activates the driver with `OSSystemExtensionRequest` from
`/Applications`. When a session logs in, the app creates a driver target
for it; macOS then sends INQUIRY and REPORT LUNS and attaches a disk for
every LUN. When the session ends the app removes the driver target and macOS
detaches the disks. Tasks still outstanding when the app closes are drained
by the driver.

## 5. Target

### 5.1 Layers

```
SwiftUI views ── TargetViewModel / AppConfig (Swift)
                     │  C calls
                 target_bridge (C API, TargetRuntime)
                     │
                 IscsiTarget ── IscsiPortal (listening socket)
                     │           BonjourPublisher
                     │ one per connection
                 SessionContext ── IscsiTargetConnection (reader thread)
                     │
                 IscsiTargetSession (login, negotiation, SCSI, TMF)
                     │
                 LunManager ── DiskManager ── storage backends
```

- **TargetViewModel** (`src/target/src/ui/TargetViewModel.swift`) mirrors the
  engine's disks, targets, LUNs and sessions for the UI. Edits to a
  target's alias, portal or CHAP settings are applied to the engine shortly
  after the last keystroke.
- **AppConfig** (`ConfigManager.swift`) holds the protocol settings (session
  parameters, digests, timers, Bonjour). After each save the engine re-reads
  them; new sessions use the new values.
- **target_bridge** is the C API: portal start/stop, add/update/remove
  target, add/remove disk, map/unmap LUN, statistics, session list,
  settings reload.
- **IscsiTarget** owns the targets, their LUN managers and the sessions, and
  accepts connections from the portal.

### 5.2 Threads

Per connection:

- **Reader thread** (`IscsiTargetConnection`): reads PDUs (BHS, AHS, header
  digest, data segment, data digest) and queues them. A header digest error
  closes the connection; a data digest error answers Reject (Data Digest
  Error); a data segment longer than the session accepts closes the
  connection.
- **CMD thread** (`SessionContext::commandLoop`): processes queued PDUs in
  order and closes the connection when the session asks (rejected login,
  cold reset, protocol error).
- **NOP timer thread**: sends NOP-In pings on idle sessions.

Responses are written synchronously under a per-connection send lock.

### 5.3 Login and security

- The first login PDU must name the initiator and (for normal sessions) a
  target this portal serves; otherwise the login is refused with 2/7
  (missing parameter) or 2/3 (target not found). Only version 0 is accepted
  (2/5 otherwise).
- Before Full Feature Phase only Login and Logout PDUs are accepted;
  anything else closes the connection.
- **CHAP** per target: when required, the target accepts only
  `AuthMethod=CHAP` with MD5, sends a 16-byte challenge, verifies `CHAP_N`
  and `CHAP_R`, refuses reflected challenges, and answers the initiator's
  mutual challenge with the target credentials. A failed authentication is
  refused with 2/1 and the connection is closed. The security stage cannot
  be skipped when CHAP is required.
- Discovery sessions follow the global authentication settings (none by
  default) and answer SendTargets with the targets the portal serves.

### 5.4 SCSI commands

`IscsiTargetSession::dispatchScsiCommand` handles the SPC and SBC commands
macOS and other initiators use, among them: TEST UNIT READY, INQUIRY
(standard and VPD pages 00, 80, 83, B0, B1, B2), READ CAPACITY 10/16,
REPORT LUNS, REQUEST SENSE, MODE SENSE/SELECT 6/10, READ and WRITE 6/10/12/16,
WRITE AND VERIFY, VERIFY, WRITE SAME 10/16, UNMAP, SYNCHRONIZE CACHE,
PREFETCH, START STOP UNIT, PREVENT ALLOW MEDIUM REMOVAL, RESERVE/RELEASE,
FORMAT UNIT, READ DEFECT DATA, and the MMC/SSC commands for CD-ROM and tape
LUNs. Unsupported commands get CHECK CONDITION, ILLEGAL REQUEST, INVALID
COMMAND OPERATION CODE.

- **Bounds.** Reads and writes beyond the last LBA get LOGICAL BLOCK ADDRESS
  OUT OF RANGE.
- **Data-Out.** Data is placed at its buffer offset. With `InitialR2T=Yes`
  the target solicits everything after the immediate data with R2Ts; with
  `InitialR2T=No` it accepts unsolicited data up to `FirstBurstLength` and
  solicits the rest, keeping up to `MaxOutstandingR2T` R2Ts outstanding.
  Commands whose parameters arrive as data (MODE SELECT, WRITE SAME, UNMAP)
  collect the whole buffer before they run.
- **Residuals.** SCSI Response and Data-In report underflow and overflow
  residuals against the expected data transfer length.

### 5.5 Task management

ABORT TASK, ABORT TASK SET, CLEAR TASK SET and LOGICAL UNIT RESET terminate
the writes still waiting for data; target resets terminate all of them, and
a cold reset closes the connection. Responses use FUNCTION COMPLETE, TASK
DOES NOT EXIST, LUN DOES NOT EXIST and FUNCTION NOT SUPPORTED as RFC 7143
defines them.

### 5.6 Storage

`DiskManager` owns the storage objects; `LunManager` maps LUN numbers of a
target to them (LUN IDs 0–255, unique per target; storage that is mapped
cannot be deleted).

| Type | Backend |
|---|---|
| RAM disk | memory, lost when the app quits |
| Virtual disk | a disk image file, created or existing |
| Physical disk | an unmounted local disk |
| CD-ROM | an ISO or DMG image, read-only |
| Virtual tape | memory, a file or a physical device (sequential access) |

### 5.7 Configuration

Disks, targets, LUN mappings and protocol settings are saved in
`~/Library/Containers/com.cetuslab.cetusiscsi.target/Data/Documents/cetusiscsi/config/iscsi_target.json`.
The Swift settings UI writes the protocol section; the engine writes disks
and targets and re-reads the protocol section after each UI save, so neither
overwrites the other's changes.

The target advertises each target over Bonjour (`_iscsi._tcp`) with its IQN,
portal and whether CHAP is required.

## 6. Common code (`src/common/`)

| Module | Contents |
|---|---|
| `iscsi/iscsi_pdu` | PDU model, serialization, text keys, CRC32C |
| `iscsi/iscsi_auth` | CHAP MD5, identifiers and challenges, hex/base64 encoding |
| `iscsi/iscsi_logger` | leveled logging with callbacks into the UIs |
| `iscsi/iscsi_types` | opcodes, constants, session states |
| `scsi/` | SCSI command helpers, opcode names |
| `net/` | TCP connection and server |
| `platform/` | per-platform home, configuration and disk paths |
| `ui/`, `logging/` | SwiftUI pieces used by both apps: realtime plots, formatting, standard menu commands, log formatting |

## 7. Packaging and security

- Both apps run in the App Sandbox (the initiator with network client
  access, the target with network server access); their files live in
  their containers.
- The initiator embeds the driver extension in
  `Contents/Library/SystemExtensions/`. Loading it requires Apple's
  DriverKit entitlements (`src/driver/macos/CetusISCSIDext/CetusISCSIDext.entitlements`)
  provisioned for the driver's bundle ID, and the app's
  `com.apple.developer.driverkit.userclient-access` entitlement naming the
  driver.
- `src/scripts/macos/macdeploy.sh` signs the apps (with the first Apple
  Development or Developer ID identity in the keychain, chosen by its
  certificate hash, or ad hoc) and builds `.dmg` files into `build/dist/`.

## 8. Testing

| Tool | What it checks |
|---|---|
| `scsi-conformance` | 55 SCSI and iSCSI cases through the initiator core: INQUIRY and VPD pages, capacity, reads and writes of every size and CDB length, bounds, residuals, WRITE SAME, UNMAP, queue depths up to 256, mixed concurrent I/O, error handling, and every task management function. Options select login parameters (PDU and burst sizes, InitialR2T, ImmediateData, digests) and CHAP. |
| `iscsi-stress` | concurrency (several sessions doing verified I/O, writers racing on the same blocks, login churn, concurrent discovery), robustness (21 raw-PDU attacks: garbage, truncated and oversized PDUs, PDUs before login, bad versions and keys, CHAP abuse, slow login, session reinstatement, reserved opcodes, duplicate tags, stray Data-Out, CmdSN outside the window, abandoned writes, bad digests, NOP ping, connection floods; the target must stay healthy after each), and stability (I/O through a proxy that cuts the connection every few seconds; every block must verify). |
| `ui-tests/cetus-ui-tests.sh` | drives both apps in a macOS VM by on-screen labels: blocked deletion of mapped storage, input validation, duplicate LUN IDs, invalid and unreachable portals, wrong CHAP, portal restart under a live session, live CHAP changes, rapid connect/disconnect, disconnect during I/O, Remove All while connected, quit while connected. |
| `posix-istgt` | an independent reference target to test the initiator against. |
| `macvm` | macOS guest VMs with a guest agent, used to install the driver, run the tools inside the guest and drive the UI. |
