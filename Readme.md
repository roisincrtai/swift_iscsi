# Cetus iSCSI

An iSCSI initiator and an iSCSI target for macOS. The initiator is a SwiftUI
app with a C++ iSCSI core and a DriverKit driver extension that presents
remote LUNs to macOS as SCSI disks. The target is a SwiftUI app that serves
file-backed virtual disks over iSCSI.

## Architecture

- **Initiator app** (`src/initiator/`): SwiftUI front end and a C++ iSCSI core
  (discovery, login, sessions, PDUs over TCP).
- **Driver extension** (`src/driver/macos/CetusISCSIDext`): a virtual SCSI HBA
  (`IOUserSCSIParallelInterfaceController`). It speaks no iSCSI; it relays
  each SCSI task to the app.
- **App ↔ driver**: the app opens the driver's user client. Task descriptors
  go driver → app on a shared submission ring, and completions go app →
  driver on a shared completion ring. The rings carry metadata only: each
  task's data buffer is mapped into the app, so payload is not copied.
- **Target app** (`src/target/`): SwiftUI front end and a C++ iSCSI target.
- **Shared code** (`src/common/`): iSCSI PDUs and authentication, SCSI helpers,
  TCP, platform paths.
- **`src/tools/posix-istgt/`**: a POSIX port of the istgt target, used as a
  reference target for testing.
- **`src/tools/scsi-conformance/`**: SCSI command conformance tests (SPC,
  SBC, iSCSI residuals, queueing, task management) run through the
  initiator's iSCSI core against any target.
- **`src/tools/iscsi-stress/`**: concurrency, robustness (malformed PDUs)
  and stability (dropped connections) tests against a target.
- **`src/tools/ui-tests/`**: UI corner-case tests that drive both apps in a
  macvm guest.
- **`src/submodules/macvm/`** (submodule): scriptable macOS guest VMs for
  testing the driver.
- **`src/scripts/`**: packaging and test scripts; **`src/share/`**: icons and the
  architecture spec (`src/share/doc/architecture.md`).

## Build

Requires macOS 14 or later on Apple silicon, Xcode 15 or later (with the
DriverKit SDK) and CMake 3.25 or later.

```sh
cmake --preset macos
cmake --build --preset macos -j
```

| Output | Contents |
|---|---|
| `build/unsigned/` | unsigned apps and driver extension |
| `build/dist/` | signed apps and `.dmg` installers |

The reference target is built into `build/posix-istgt/`;
`-DENABLE_POSIX_ISTGT=OFF` skips it.

Signing uses your own identity; none is stored in this repository. By default
the build picks the first `Apple Development` or `Developer ID Application`
identity in your keychain and falls back to ad-hoc signing. To choose one:

```sh
cmake --preset macos -DCODE_SIGN_IDENTITY="<your signing identity>"
```

`-DCODE_SIGN_IDENTITY=-` forces ad-hoc signing.

`run_build.sh` also builds Scriptable MacVM (`src/submodules/macvm/`, fetched
with `git submodule update --init`) into `build/macvm/`; see its own README.

## Distribute

```sh
src/scripts/macos/distribute.sh swift-iscsi-target-notary swift-iscsi-initiator-notary swift-iscsi-vhba-notary
```

With no method it runs both:

- **direct**: each app signed with Developer ID, notarized and stapled, as a
  ZIP in `build/dist/direct/`. The three arguments are notarytool Keychain
  profiles (`xcrun notarytool store-credentials`) for the target app, the
  initiator app and the VHBA driver.
- **appstore**: an installer package per app in `build/dist/app-connect/`,
  validated when `CETUS_STORE_KEY_ID`, `CETUS_STORE_ISSUER_ID` and
  `CETUS_STORE_KEY_PATH` are set.

Signing is automatic through the account signed in to Xcode. `--method`,
`--only target|initiator`, `--package-only` and `--validate-only` narrow a
run; `--help` lists them and the environment variables.

```sh
src/scripts/macos/distribute.sh --check-profiles
```

downloads fresh provisioning profiles from Apple (Developer ID; add
`--method appstore` for the Store ones) and checks that each grants the
restricted entitlements the apps and the driver ask for. It uses the existing
build, so build first.

## Test

```sh
build/bin/scsi-conformance --portal HOST[:PORT] --target IQN --write
build/bin/iscsi-stress --portal HOST[:PORT] --target IQN --write
```

`--write` overwrites part of the LUN. `--help` lists the options (login
parameters, CHAP, sessions, duration). `src/tools/ui-tests/cetus-ui-tests.sh`
describes its own setup.

## Install

### Released builds (Mac App Store, or signed and notarized)

No change to macOS security is needed: SIP stays on, and no developer mode.

1. Install from the Mac App Store, or open the `.dmg` and drag the app to
   `/Applications`. The initiator must run from `/Applications`: macOS
   activates driver extensions only from there.
2. Open **Cetus iSCSI Initiator**, select **Virtual HBA** and click
   **Install Driver**.
3. Approve the driver when macOS asks (an administrator password is needed):
   - macOS 15 and later: **System Settings > General > Login Items &
     Extensions > Driver Extensions**, turn on Cetus iSCSI VHBA Driver.
   - macOS 14: **System Settings > Privacy & Security**, click **Allow**
     next to the blocked system software message.
4. Allow **Local Network** access when asked, so the app can reach targets
   on your network.

No restart is needed. To remove it, click **Uninstall Driver** in **Virtual
HBA**, then delete the app.

The target app needs no driver: install it the same way and allow Local
Network access.

### Development builds

A build signed ad-hoc, or with a certificate that does not carry Apple's
DriverKit entitlements for these bundle IDs
(`src/driver/macos/CetusISCSIDext/CetusISCSIDext.entitlements`), installs the
same way, but macOS refuses to load its driver unless system extension
developer mode is on, which requires SIP to be disabled:

```sh
# from macOS Recovery: csrutil disable, then restart
systemextensionsctl developer on
```

Do this on a test machine or in a virtual machine (`src/submodules/macvm/`),
not on a Mac you rely on.

See `license.txt` for the license.
