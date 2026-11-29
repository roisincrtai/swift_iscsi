# Swift iSCSI

An iSCSI initiator and an iSCSI target for macOS. The initiator is a SwiftUI
app with a C++ iSCSI core and a DriverKit driver extension that presents
remote LUNs to macOS as SCSI disks. The target is a SwiftUI app that serves
file-backed virtual disks over iSCSI.

## Architecture

- **Initiator app** (`initiator/`): SwiftUI front end and a C++ iSCSI core
  (discovery, login, sessions, PDUs over TCP).
- **Driver extension** (`driver/macos/SwiftISCSIDext`): a virtual SCSI HBA
  (`IOUserSCSIParallelInterfaceController`). It speaks no iSCSI; it relays
  each SCSI task to the app.
- **App ↔ driver**: the app opens the driver's user client. Task descriptors
  go driver → app on a shared submission ring, and completions go app →
  driver on a shared completion ring. The rings carry metadata only: each
  task's data buffer is mapped into the app, so payload is not copied.
- **Target app** (`target/`): SwiftUI front end and a C++ iSCSI target.
- **Shared code** (`shared/`): iSCSI PDUs and authentication, SCSI helpers,
  TCP, platform paths.
- **`posix-istgt/`**: a POSIX port of the istgt target, used as a reference
  target for testing.
- **`macvm/`** (submodule): scriptable macOS guest VMs for testing the driver.

## Build

Requires macOS 14 or later on Apple silicon, Xcode 15 or later (with the
DriverKit SDK) and CMake 3.25 or later.

```sh
cmake --preset macos -DENABLE_POSIX_ISTGT=OFF
cmake --build --preset macos -j
```

| Output | Contents |
|---|---|
| `build/unsigned/` | unsigned apps and driver extension |
| `build/dist/` | signed apps and `.dmg` installers |

`-DENABLE_POSIX_ISTGT=OFF` skips the reference target: it needs
`posix-istgt/src/config.h` and `posix-istgt/src/build.h`, which are not in
this repository.

Signing uses your own identity; none is stored in this repository. By default
the build picks the first `Apple Development` or `Developer ID Application`
identity in your keychain and falls back to ad-hoc signing. To choose one:

```sh
cmake --preset macos -DENABLE_POSIX_ISTGT=OFF -DCODE_SIGN_IDENTITY="<your signing identity>"
```

`-DCODE_SIGN_IDENTITY=-` forces ad-hoc signing.

`macvm/` is not part of this build. Fetch it with
`git submodule update --init` and see its own README.

## Install

1. Open a `.dmg` from `build/dist/` and drag the app to `/Applications`.
2. Initiator only: open Settings, click **Install Driver**, and approve the
   system extension in System Settings.

The driver extension needs the DriverKit entitlements listed in
`driver/macos/SwiftISCSIDext/SwiftISCSIDext.entitlements`. macOS loads it only
if your signing identity is provisioned for them, or on a development machine
or VM set up for unsigned system extensions (see `macvm/`).

See `license.txt` for the license.
