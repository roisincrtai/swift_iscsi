#!/bin/zsh
#
# distribute.sh — build Cetus iSCSI Initiator and Target for the Mac App Store
# and produce, for each, a signed .app and a signed installer .pkg ready to
# upload to App Store Connect (Transporter, or `xcrun altool --upload-package`).
#
# Steps: Release build (CMake) → copy the apps to build/appstore/ → embed the
# driver extension into the initiator → embed provisioning profiles → sign the
# driver, then the apps, with your distribution identity → productbuild a
# signed .pkg → verify.  Nothing is installed.
#
# Usage:
#   src/scripts/macos/distribute.sh [options]
#
# Options (or the environment variables in brackets):
#   --initiator-profile FILE   provisioning profile for com.cetuslab.cetusiscsi.initiator     [INITIATOR_PROFILE]
#   --driver-profile FILE      provisioning profile for com.cetuslab.cetusiscsi.initiator.dext.vhba [DRIVER_PROFILE]
#   --target-profile FILE      provisioning profile for com.cetuslab.cetusiscsi.target        [TARGET_PROFILE]
#   --app-identity NAME|HASH   "Apple Distribution: …" or "3rd Party Mac Developer Application: …" [APP_IDENTITY]
#   --installer-identity NAME|HASH  "3rd Party Mac Developer Installer: …" / "Mac Installer Distribution: …" [INSTALLER_IDENTITY]
#   --build NUMBER             CFBundleVersion for this upload (must grow with every upload) [BUILD_NUMBER]
#   --only initiator|target    package one app
#   --skip-build               use the existing build/unsigned/ output
#   --check                    verify profiles, identities and entitlements only
#   --unsigned-test            no profiles or certificates: ad-hoc signed apps and an
#                              unsigned .pkg, to test the packaging steps (not uploadable)
#
# Identities default to the first matching certificate in your keychain.
# Profiles come from the Certificates, Identifiers & Profiles page of your
# Apple Developer account ("Mac App Store Connect" distribution profiles).
# The driver profile must carry the DriverKit entitlements Apple granted for
# the driver's bundle ID.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$REPO_ROOT/build}"
CMAKE_BUILD_DIR="${CMAKE_BUILD_DIR:-$BUILD_DIR/cmake-appstore}"
OUT="$BUILD_DIR/appstore"

INITIATOR_ID="com.cetuslab.cetusiscsi.initiator"
DRIVER_ID="com.cetuslab.cetusiscsi.initiator.dext.vhba"
TARGET_ID="com.cetuslab.cetusiscsi.target"
INITIATOR_APP="Cetus iSCSI Initiator.app"
TARGET_APP="Cetus iSCSI Target.app"
DRIVER_BUNDLE="$DRIVER_ID.dext"
INITIATOR_ENT="$REPO_ROOT/src/initiator/CetusISCSI-Initiator.entitlements"
TARGET_ENT="$REPO_ROOT/src/target/CetusISCSI-Target.entitlements"
DRIVER_ENT="$REPO_ROOT/src/driver/macos/CetusISCSIDext/CetusISCSIDext.entitlements"

INITIATOR_PROFILE="${INITIATOR_PROFILE:-}"
DRIVER_PROFILE="${DRIVER_PROFILE:-}"
TARGET_PROFILE="${TARGET_PROFILE:-}"
APP_IDENTITY="${APP_IDENTITY:-}"
INSTALLER_IDENTITY="${INSTALLER_IDENTITY:-}"
BUILD_NUMBER="${BUILD_NUMBER:-}"
ONLY=""
SKIP_BUILD=0
CHECK_ONLY=0
UNSIGNED_TEST=0

say()  { print -P "%F{green}[distribute]%f $*"; }
warn() { print -P "%F{yellow}[distribute]%f $*" >&2; }
die()  { print -P "%F{red}[distribute]%f $*" >&2; exit 1; }

while (( $# )); do
    case "$1" in
        --initiator-profile) INITIATOR_PROFILE="$2"; shift 2 ;;
        --driver-profile)    DRIVER_PROFILE="$2"; shift 2 ;;
        --target-profile)    TARGET_PROFILE="$2"; shift 2 ;;
        --app-identity)      APP_IDENTITY="$2"; shift 2 ;;
        --installer-identity) INSTALLER_IDENTITY="$2"; shift 2 ;;
        --build)             BUILD_NUMBER="$2"; shift 2 ;;
        --only)              ONLY="$2"; shift 2 ;;
        --skip-build)        SKIP_BUILD=1; shift ;;
        --check)             CHECK_ONLY=1; shift ;;
        --unsigned-test)     UNSIGNED_TEST=1; shift ;;
        -h|--help)           sed -n '2,32p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) die "unknown option $1 (see --help)" ;;
    esac
done
[[ -z "$ONLY" || "$ONLY" == initiator || "$ONLY" == target ]] || die "--only takes initiator or target"
want() { [[ -z "$ONLY" || "$ONLY" == "$1" ]]; }

# ---------------------------------------------------------------- identities

pick_identity() {   # pick_identity POLICY PREFIX… → SHA-1 of the first match
    local policy=$1; shift
    local list; list=$(security find-identity -v -p "$policy" 2>/dev/null || true)
    local p line
    for p in "$@"; do
        line=$(print -r -- "$list" | grep "\"$p" | grep -v CSSMERR_TP_CERT_REVOKED | head -1 || true)
        [[ -n "$line" ]] && { print -r -- "$line" | awk '{print $2}'; return 0; }
    done
    return 1
}
if (( UNSIGNED_TEST )); then
    APP_IDENTITY="-"; INSTALLER_IDENTITY=""
fi
if [[ -z "$APP_IDENTITY" ]]; then
    APP_IDENTITY=$(pick_identity codesigning "Apple Distribution:" "3rd Party Mac Developer Application:") ||
        die "no Apple Distribution certificate in the keychain (pass --app-identity)"
fi
if [[ -z "$INSTALLER_IDENTITY" ]] && (( ! UNSIGNED_TEST )); then
    INSTALLER_IDENTITY=$(pick_identity basic "3rd Party Mac Developer Installer:" "Mac Installer Distribution:") ||
        die "no Mac Installer Distribution certificate in the keychain (pass --installer-identity)"
fi

# ---------------------------------------------------------------- profiles

TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

profile_plist() {   # decoded profile → plist file
    local profile=$1 out="$TMP/$(basename "$1").plist"
    [[ -f "$profile" ]] || die "profile not found: $profile"
    security cms -D -i "$profile" > "$out" 2>/dev/null || die "cannot decode $profile"
    print -r -- "$out"
}
pl() { /usr/libexec/PlistBuddy -c "Print :$2" "$1" 2>/dev/null; }

# check_profile PROFILE BUNDLE_ID ENTITLEMENTS_FILE → team id
check_profile() {
    local profile=$1 bundle=$2 ent=$3
    local p; p=$(profile_plist "$profile")
    local team; team=$(pl "$p" "TeamIdentifier:0")
    local appid; appid=$(pl "$p" "Entitlements:com.apple.application-identifier")
    [[ "$appid" == "$team.$bundle" ]] ||
        die "$(basename "$profile") is for $appid, not $team.$bundle"
    local expires; expires=$(pl "$p" "ExpirationDate")
    say "  $(basename "$profile"): $appid, expires $expires"
    # Every entitlement the binary asks for must be granted by the profile.
    local key
    for key in $(/usr/libexec/PlistBuddy -c "Print" "$ent" | sed -n 's/^    \([a-zA-Z0-9._-]*\) = .*/\1/p'); do
        [[ "$key" == com.apple.security.* ]] && continue      # sandbox keys need no grant
        pl "$p" "Entitlements:$key" >/dev/null ||
            die "$(basename "$profile") does not grant $key (requested by $(basename "$ent"))"
    done
    # user-client access must name the driver the app embeds.
    if [[ "$bundle" == "$INITIATOR_ID" ]]; then
        local uc; uc=$(/usr/libexec/PlistBuddy -c "Print :com.apple.developer.driverkit.userclient-access:0" "$ent" 2>/dev/null || true)
        [[ "$uc" == "$DRIVER_ID" ]] ||
            die "$(basename "$ent"): com.apple.developer.driverkit.userclient-access is \"$uc\", but the driver is $DRIVER_ID"
    fi
    print -r -- "$team"
}

say "Checking identities and profiles"
say "  app identity: $APP_IDENTITY"
say "  installer identity: ${INSTALLER_IDENTITY:-none (unsigned test)}"
if (( UNSIGNED_TEST )); then
    warn "unsigned test: profiles are not checked and the packages cannot be uploaded"
elif want initiator; then
    [[ -n "$INITIATOR_PROFILE" && -n "$DRIVER_PROFILE" ]] || die "--initiator-profile and --driver-profile are required"
    TEAM=$(check_profile "$INITIATOR_PROFILE" "$INITIATOR_ID" "$INITIATOR_ENT" | tail -1)
    check_profile "$DRIVER_PROFILE" "$DRIVER_ID" "$DRIVER_ENT" >/dev/null
fi
if (( ! UNSIGNED_TEST )) && want target; then
    [[ -n "$TARGET_PROFILE" ]] || die "--target-profile is required"
    TEAM=$(check_profile "$TARGET_PROFILE" "$TARGET_ID" "$TARGET_ENT" | tail -1)
fi
(( CHECK_ONLY )) && { say "Profiles, identities and entitlements are consistent."; exit 0; }

# ---------------------------------------------------------------- build

if (( ! SKIP_BUILD )); then
    say "Building (Release)"
    cmake -S "$REPO_ROOT" -B "$CMAKE_BUILD_DIR" -G Xcode -DCODE_SIGN_IDENTITY=- -DENABLE_POSIX_ISTGT=OFF >/dev/null
    local_targets=()
    want initiator && local_targets+=(CetusISCSI-Initiator)
    want target && local_targets+=(CetusISCSI-Target)
    cmake --build "$CMAKE_BUILD_DIR" --config Release --target "${local_targets[@]}" -- -quiet
fi

# ---------------------------------------------------------------- sign + package

# entitlements_for ENT PROFILE → ENT plus the identifiers the profile assigns
entitlements_for() {
    local ent=$1 profile=$2 out="$TMP/$(basename "$1")"
    if [[ -z "$profile" ]]; then print -r -- "$ent"; return; fi
    local p; p=$(profile_plist "$profile")
    cp "$ent" "$out"
    local key
    for key in com.apple.application-identifier com.apple.developer.team-identifier; do
        /usr/libexec/PlistBuddy -c "Delete :$key" "$out" >/dev/null 2>&1 || true
        /usr/libexec/PlistBuddy -c "Add :$key string $(pl "$p" "Entitlements:$key")" "$out"
    done
    print -r -- "$out"
}

set_build_number() {   # set_build_number BUNDLE (apps: Contents/Info.plist; driver extensions are flat)
    [[ -n "$BUILD_NUMBER" ]] || return 0
    local plist="$1/Contents/Info.plist"
    [[ -f "$plist" ]] || plist="$1/Info.plist"
    /usr/libexec/PlistBuddy -c "Set :CFBundleVersion $BUILD_NUMBER" "$plist"
}

package() {   # package APP_NAME PROFILE ENTITLEMENTS [DRIVER_PROFILE]
    local name=$1 profile=$2 ent=$3 drvprofile=${4:-}
    local src="$BUILD_DIR/unsigned/$name" app="$OUT/$name"
    [[ -d "$src" ]] || die "$src is missing (build first, or drop --skip-build)"
    say "Packaging $name"
    rm -rf "$app"; mkdir -p "$OUT"
    ditto --norsrc --noextattr --noqtn "$src" "$app"
    rm -rf "$app/Contents/_CodeSignature"
    set_build_number "$app"

    if [[ "$name" == "$INITIATOR_APP" ]]; then
        local drvsrc="$BUILD_DIR/unsigned/$DRIVER_BUNDLE"
        [[ -d "$drvsrc" ]] || die "$drvsrc is missing"
        local drv="$app/Contents/Library/SystemExtensions/$DRIVER_BUNDLE"
        rm -rf "$drv"; mkdir -p "$(dirname "$drv")"
        ditto --norsrc --noextattr --noqtn "$drvsrc" "$drv"
        rm -rf "$drv/_CodeSignature"
        set_build_number "$drv"
        [[ -n "$drvprofile" && -f "$drvprofile" ]] && cp "$drvprofile" "$drv/embedded.provisionprofile"
        codesign --force --sign "$APP_IDENTITY" --entitlements "$(entitlements_for "$DRIVER_ENT" "$drvprofile")" \
            --timestamp=none "$drv"
        say "  signed $DRIVER_BUNDLE"
    fi

    [[ -n "$profile" ]] && cp "$profile" "$app/Contents/embedded.provisionprofile"
    xattr -cr "$app"                      # no extended attributes (or ._ files) in the package
    codesign --force --sign "$APP_IDENTITY" --entitlements "$(entitlements_for "$ent" "$profile")" \
        --timestamp=none "$app"
    codesign --verify --deep --strict "$app" || die "signature check failed for $name"
    say "  signed $name"

    local version; version=$(/usr/libexec/PlistBuddy -c "Print :CFBundleShortVersionString" "$app/Contents/Info.plist")
    local build; build=$(/usr/libexec/PlistBuddy -c "Print :CFBundleVersion" "$app/Contents/Info.plist")
    local pkg="$OUT/${name%.app}-$version-$build.pkg"
    rm -f "$pkg"
    if [[ -n "$INSTALLER_IDENTITY" ]]; then
        productbuild --component "$app" /Applications --sign "$INSTALLER_IDENTITY" "$pkg" >/dev/null
        pkgutil --check-signature "$pkg" | head -3 | sed 's/^/  /'
    else
        productbuild --component "$app" /Applications "$pkg" >/dev/null
    fi
    # Extended attributes the system will not let us remove (e.g.
    # com.apple.provenance, added when the files were created by a tool
    # macOS tracks) are archived as AppleDouble ._ entries.  Build from a
    # plain Terminal session to avoid them.
    local appledouble; appledouble=$(pkgutil --payload-files "$pkg" | grep -c '/\._' || true)
    if (( appledouble > 0 )); then
        warn "  $appledouble AppleDouble (._) entries in the package, from protected extended attributes:"
        warn "    $(xattr "$app/Contents/Info.plist" | tr '\n' ' ')"
        warn "  rebuild from Terminal (not from an app-hosted shell) before uploading"
    fi
    say "  $pkg"
}

want initiator && package "$INITIATOR_APP" "$INITIATOR_PROFILE" "$INITIATOR_ENT" "$DRIVER_PROFILE"
want target && package "$TARGET_APP" "$TARGET_PROFILE" "$TARGET_ENT"

say "Done.  Upload the .pkg files in $OUT with Transporter, or:"
say "  xcrun altool --upload-package FILE.pkg --type macos --apiKey KEY --apiIssuer ISSUER"
