#!/bin/bash
# distribute.sh — release builds of Cetus iSCSI Target and Initiator.
# (Run with bash, sh or ./ — it re-runs itself under bash.)
if [ -z "${BASH_VERSION:-}" ] || (shopt -oq posix) 2>/dev/null; then exec /bin/bash "$0" "$@"; fi
set +x
set -euo pipefail
umask 077

usage() {
    cat <<'EOF'
Usage: distribute.sh [TARGET-NOTARY INITIATOR-NOTARY DRIVER-NOTARY]
       distribute.sh --method direct [--only target|initiator] [TARGET-NOTARY INITIATOR-NOTARY DRIVER-NOTARY]
       distribute.sh [--method appstore] [--only target|initiator] [--package-only]
       distribute.sh [--method appstore] --validate-only package.pkg

With no method, the script runs both distribution methods.

The direct method exports each app signed with Developer ID, has Apple
notarize it and staples the ticket, and writes a ZIP per app under
build/dist/direct.  Each component is notarized with its own notarytool
Keychain profile (xcrun notarytool store-credentials): the target app, the
initiator app, and the VHBA driver inside the initiator.  Defaults:
swift-iscsi-target-notary swift-iscsi-initiator-notary swift-iscsi-vhba-notary.

The appstore method exports an installer package per app under
build/dist/app-connect, and validates it when all three API key settings
are supplied.

Signing is automatic: Xcode fetches the certificates and provisioning
profiles from the account signed in to Xcode (or from the API key).

Environment:
  CETUS_STORE_TEAM_ID       Override the Apple Developer team selected in Xcode
  CETUS_STORE_KEY_ID        App Store Connect team API key ID
  CETUS_STORE_ISSUER_ID     App Store Connect issuer ID
  CETUS_STORE_KEY_PATH      Path to the .p8 key outside the repository
  CETUS_ISCSI_BUILD_NUMBER  Bundle build number (default: the Info.plist value)
  CETUS_STORE_KEEP_LOGS     Set to 1 to retain private diagnostic logs
  CETUS_SKIP_BUILD          Set to 1 to package the existing build/unsigned output

--package-only skips validation and selects appstore when --method is omitted.
EOF
}

fail() {
    printf '%s\n' "$1" >&2
    exit 1
}

mode=auto
package=
method=
only=
notary_target=swift-iscsi-target-notary
notary_initiator=swift-iscsi-initiator-notary
notary_driver=swift-iscsi-vhba-notary
args=()
while (( $# )); do
    case "$1" in
        --method)
            case "${2:-}" in direct|appstore) method=$2; shift 2 ;; *) usage >&2; exit 2 ;; esac ;;
        --only)
            case "${2:-}" in target|initiator) only=$2; shift 2 ;; *) usage >&2; exit 2 ;; esac ;;
        --help|-h) usage; exit 0 ;;
        --package-only) mode=package; method=${method:-appstore}; shift ;;
        --validate-only)
            [[ $# == 2 ]] || { usage >&2; exit 2; }
            mode=validate
            method=${method:-appstore}
            [[ "$method" == appstore ]] || fail "Validation requires a Mac App Store package."
            [[ "$2" == *.pkg && -f "$2" ]] || fail "Provide an existing installer package."
            package=$(cd -- "$(dirname -- "$2")" && pwd -P)/$(basename -- "$2")
            shift 2 ;;
        -*) usage >&2; exit 2 ;;
        *) args+=("$1"); shift ;;
    esac
done
if (( ${#args[@]} )); then
    [[ ${#args[@]} == 3 && "$method" != appstore && "$mode" == auto ]] || { usage >&2; exit 2; }
    notary_target=${args[0]}; notary_initiator=${args[1]}; notary_driver=${args[2]}
fi
method=${method:-both}

root=$(cd -- "$(dirname -- "$0")/../../.." && pwd -P)
if [[ "$method" == both ]]; then
    status=0
    only_args=(); [[ -n "$only" ]] && only_args=(--only "$only")
    printf 'Direct distribution\n'
    "$root/src/scripts/macos/distribute.sh" --method direct "${only_args[@]}" \
        "$notary_target" "$notary_initiator" "$notary_driver" || status=1
    printf '\nMac App Store distribution\n'
    CETUS_SKIP_BUILD=1 "$root/src/scripts/macos/distribute.sh" --method appstore "${only_args[@]}" || status=1
    exit "$status"
fi
want() { [[ -z "$only" || "$only" == "$1" ]]; }

key_id=${CETUS_STORE_KEY_ID:-}
issuer=${CETUS_STORE_ISSUER_ID:-}
key=${CETUS_STORE_KEY_PATH:-}
if [[ "$mode" == validate || ( -n "$key_id" && -n "$issuer" && -n "$key" ) ]]; then
    [[ "$key_id" =~ ^[A-Z0-9]+$ && "$issuer" =~ ^[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}$ && -r "$key" ]] ||
        fail "Set the App Store Connect key ID, issuer ID, and readable private key path."
    key=$(/usr/bin/realpath "$key")
    [[ "$key" != "$root/"* ]] || fail "Keep the App Store Connect key outside the repository."
else
    key=
fi

team=${CETUS_STORE_TEAM_ID:-}
if [[ "$mode" != validate ]]; then
    if [[ -z "$team" ]]; then
        team=$(/usr/bin/defaults read com.apple.dt.Xcode IDEProvisioningTeamManagerLastSelectedTeamID 2>/dev/null) || team=
        if [[ ! "$team" =~ ^[A-Z0-9]{10}$ ]]; then
            team=$(/usr/bin/security find-identity -v -p codesigning 2>/dev/null |
                /usr/bin/sed -nE '/"(Apple Distribution|Developer ID Application):/s/.* \(([A-Z0-9]{10})\)".*/\1/p' |
                /usr/bin/sort -u | /usr/bin/head -1) || team=
        fi
    fi
    [[ "$team" =~ ^[A-Z0-9]{10}$ ]] ||
        fail "Select your Apple Developer team in Xcode or set CETUS_STORE_TEAM_ID to its team ID."
fi

work=$(/usr/bin/mktemp -d /tmp/cetus-iscsi-distribute.XXXXXXXX)
cleanup() {
    if [[ "${CETUS_STORE_KEEP_LOGS:-}" == 1 ]]; then
        printf 'Private diagnostic logs: %s\n' "$work/logs" >&2
    else
        /bin/rm -rf "${work:?}/logs"
    fi
    /bin/rm -rf "${work:?}/archives" "${work:?}/export" "${work:?}/private_keys"
    /bin/rm -f "${work:?}/ExportOptions.plist"
    /bin/rmdir "$work" 2>/dev/null || true
}
trap cleanup EXIT
mkdir "$work/logs"

run() {
    local phase=$1
    shift
    printf '%s\n' "$phase"
    if ! "$@" > "$work/logs/$phase.log" 2>&1; then
        fail "$phase failed. Set CETUS_STORE_KEEP_LOGS=1 to keep the diagnostic output locally."
    fi
}

validate() {
    mkdir -p "$work/private_keys"
    ln -sf "$key" "$work/private_keys/AuthKey_$key_id.p8"
    run "Validate-$(basename "$1" .pkg)" /usr/bin/env API_PRIVATE_KEYS_DIR="$work/private_keys" /usr/bin/xcrun altool \
        --validate-app -f "$1" -t macos --apiKey "$key_id" --apiIssuer "$issuer"
    printf 'App Store validation passed: %s\n' "$(basename "$1")"
}

if [[ "$mode" == validate ]]; then
    validate "$package"
    exit 0
fi

# ---------------------------------------------------------------- build

unsigned="$root/build/unsigned"
initiator_app="Cetus iSCSI Initiator.app"
target_app="Cetus iSCSI Target.app"
driver_id=com.cetuslab.cetusiscsi.initiator.dext.vhba
driver_bundle="$driver_id.dext"
initiator_ent="$root/src/initiator/CetusISCSI-Initiator.entitlements"
target_ent="$root/src/target/CetusISCSI-Target.entitlements"
driver_ent="$root/src/driver/macos/CetusISCSIDext/CetusISCSIDext.entitlements"

if [[ "${CETUS_SKIP_BUILD:-}" != 1 ]]; then
    targets=()
    want initiator && targets+=(CetusISCSI-Initiator)
    want target && targets+=(CetusISCSI-Target)
    # Apple silicon only.  The driver must be arm64e (macOS starts a
    # DriverKit driver only from arm64e there, whatever the signature), and
    # Xcode's export thins every nested binary to the app's architectures,
    # so the apps carry arm64e next to arm64 to keep the driver whole.
    run Configure cmake -S "$root" --preset macos -DENABLE_POSIX_ISTGT=OFF -DCODE_SIGN_IDENTITY=- \
        "-DCMAKE_OSX_ARCHITECTURES=arm64;arm64e" "-DCETUSISCSI_DEXT_ARCHS=arm64e"
    run Build cmake --build "$root/build/artifacts" --config Release --target "${targets[@]}"
fi
if want target; then
    [[ -d "$unsigned/$target_app" ]] || fail "No $target_app in build/unsigned."
fi
if want initiator; then
    [[ -d "$unsigned/$initiator_app" ]] || fail "No $initiator_app in build/unsigned."
    [[ -d "$unsigned/$driver_bundle" ]] || fail "No $driver_bundle in build/unsigned."
fi

# ---------------------------------------------------------------- archive and export

export_method=developer-id
[[ "$method" == appstore ]] && export_method=app-store-connect
auth=(-allowProvisioningUpdates)
if [[ -n "$key" ]]; then
    auth+=(-authenticationKeyPath "$key" -authenticationKeyID "$key_id" -authenticationKeyIssuerID "$issuer")
fi
/usr/bin/plutil -create xml1 "$work/ExportOptions.plist"
/usr/bin/plutil -insert method -string "$export_method" "$work/ExportOptions.plist"
/usr/bin/plutil -insert destination -string export "$work/ExportOptions.plist"
/usr/bin/plutil -insert teamID -string "$team" "$work/ExportOptions.plist"
/usr/bin/plutil -insert signingStyle -string automatic "$work/ExportOptions.plist"

# The CMake build makes unsigned apps; the driver is built from its own
# Xcode project.  Each app is staged (driver embedded in the initiator),
# signed locally with its entitlements, and wrapped in an .xcarchive, so
# Xcode's export signs it, and the driver inside it, for distribution.
stage_and_export() {   # stage_and_export APP_NAME BUNDLE_ID ENTITLEMENTS SCHEME
    local name=$1 bundle_id=$2 ent=$3 scheme=$4
    local archive="$work/archives/$scheme.xcarchive"
    local app="$archive/Products/Applications/$name"
    mkdir -p "$archive/Products/Applications"
    /usr/bin/ditto --norsrc --noextattr --noqtn "$unsigned/$name" "$app"
    local info="$app/Contents/Info.plist"
    if [[ -n "${CETUS_ISCSI_BUILD_NUMBER:-}" ]]; then
        /usr/bin/plutil -replace CFBundleVersion -string "$CETUS_ISCSI_BUILD_NUMBER" "$info"
    fi
    if [[ "$bundle_id" == com.cetuslab.cetusiscsi.initiator ]]; then
        local sysext="$app/Contents/Library/SystemExtensions"
        mkdir -p "$sysext"
        /usr/bin/ditto --norsrc --noextattr --noqtn "$unsigned/$driver_bundle" "$sysext/$driver_bundle"
        if [[ -n "${CETUS_ISCSI_BUILD_NUMBER:-}" ]]; then
            /usr/bin/plutil -replace CFBundleVersion -string "$CETUS_ISCSI_BUILD_NUMBER" "$sysext/$driver_bundle/Info.plist"
        fi
        run "Sign-driver" /usr/bin/codesign --force --sign - --options runtime --entitlements "$driver_ent" "$sysext/$driver_bundle"
    fi
    /usr/bin/xattr -cr "$app"
    # Hardened runtime (notarization requires it; export keeps these options).
    run "Sign-$scheme" /usr/bin/codesign --force --sign - --options runtime --entitlements "$ent" "$app"
    local version build plist="$archive/Info.plist"
    version=$(/usr/bin/plutil -extract CFBundleShortVersionString raw "$info")
    build=$(/usr/bin/plutil -extract CFBundleVersion raw "$info")
    /usr/bin/plutil -create xml1 "$plist"
    /usr/bin/plutil -insert ApplicationProperties -dictionary "$plist"
    /usr/bin/plutil -insert ApplicationProperties.ApplicationPath -string "Applications/$name" "$plist"
    /usr/bin/plutil -insert ApplicationProperties.CFBundleIdentifier -string "$bundle_id" "$plist"
    /usr/bin/plutil -insert ApplicationProperties.CFBundleShortVersionString -string "$version" "$plist"
    /usr/bin/plutil -insert ApplicationProperties.CFBundleVersion -string "$build" "$plist"
    # Every architecture in the bundle (arm64, arm64e).
    /usr/bin/plutil -insert ApplicationProperties.Architectures -array "$plist"
    local arch i=0
    for arch in $(/usr/bin/find "$app" -type f -perm -u+x -exec /usr/bin/lipo -archs {} \; 2>/dev/null | /usr/bin/tr ' ' '\n' | /usr/bin/sort -u); do
        /usr/bin/plutil -insert "ApplicationProperties.Architectures.$i" -string "$arch" "$plist"
        i=$((i + 1))
    done
    /usr/bin/plutil -insert ArchiveVersion -integer 2 "$plist"
    /usr/bin/plutil -insert CreationDate -date "$(/bin/date -u +%Y-%m-%dT%H:%M:%SZ)" "$plist"
    /usr/bin/plutil -insert Name -string "${name%.app}" "$plist"
    /usr/bin/plutil -insert SchemeName -string "$scheme" "$plist"
    run "Export-$scheme" /usr/bin/xcodebuild -exportArchive -archivePath "$archive" \
        -exportPath "$work/export/$scheme" -exportOptionsPlist "$work/ExportOptions.plist" "${auth[@]}"
}

notarize() {   # notarize PATH PROFILE LABEL
    local path=$1 profile=$2 label=$3
    local submission="$work/export/$label-notarization.zip" response="$work/logs/Notarize-$label.plist"
    run "Zip-$label" /usr/bin/ditto -c -k --keepParent "$path" "$submission"
    printf 'Notarize-%s\n' "$label"
    if ! /usr/bin/xcrun notarytool submit "$submission" --keychain-profile "$profile" \
        --wait --output-format plist > "$response" 2> "$work/logs/Notarize-$label.log"; then
        fail "Notarization of $label failed. Set CETUS_STORE_KEEP_LOGS=1 to keep the diagnostic output locally."
    fi
    local status
    status=$(/usr/bin/plutil -extract status raw "$response" 2>/dev/null) ||
        fail "Could not read the notarization status of $label. Set CETUS_STORE_KEEP_LOGS=1 to keep the response locally."
    [[ "$status" == Accepted ]] ||
        fail "Apple did not accept $label for notarization ($status). Set CETUS_STORE_KEEP_LOGS=1 to keep the response locally."
}

developer_id_signed() {   # developer_id_signed PATH
    local signature
    signature=$(/usr/bin/codesign --display --verbose=2 "$1" 2>&1) || return 1
    [[ "$signature" == *'Authority=Developer ID Application:'* ]]
}

distribute_app() {   # distribute_app APP_NAME BUNDLE_ID ENTITLEMENTS SCHEME NOTARY_PROFILE SHORT_NAME
    local name=$1 bundle_id=$2 ent=$3 scheme=$4 notary=$5 short=$6
    stage_and_export "$name" "$bundle_id" "$ent" "$scheme"
    local staged_info="$work/archives/$scheme.xcarchive/Products/Applications/$name/Contents/Info.plist"
    local version build
    version=$(/usr/bin/plutil -extract CFBundleShortVersionString raw "$staged_info")
    build=$(/usr/bin/plutil -extract CFBundleVersion raw "$staged_info")
    if [[ "$method" == direct ]]; then
        local exported="$work/export/$scheme/$name"
        [[ -d "$exported" ]] || fail "Xcode did not export the Developer ID application $name."
        run "Verify-$scheme" /usr/bin/codesign --verify --deep --strict "$exported"
        developer_id_signed "$exported" || fail "$name does not have a Developer ID Application signature."
        if [[ "$bundle_id" == com.cetuslab.cetusiscsi.initiator ]]; then
            local driver="$exported/Contents/Library/SystemExtensions/$driver_bundle"
            developer_id_signed "$driver" || fail "The driver in $name does not have a Developer ID Application signature."
            notarize "$driver" "$notary_driver" VHBA-Driver
        fi
        notarize "$exported" "$notary" "$scheme"
        run "Staple-$scheme" /usr/bin/xcrun stapler staple "$exported"
        run "VerifyTicket-$scheme" /usr/bin/xcrun stapler validate "$exported"
        local zip="Cetus-iSCSI-$short-$version-$build.zip"
        run "Zip-$scheme" /usr/bin/ditto -c -k --keepParent "$exported" "$work/export/$zip"
        local dist="$root/build/dist/direct"
        mkdir -p "$dist"
        mv -f -- "$work/export/$zip" "$dist/$zip"
        printf 'Direct distribution archive: %s\n' "$dist/$zip"
        return 0
    fi
    shopt -s nullglob
    local packages=("$work/export/$scheme/"*.pkg)
    shopt -u nullglob
    [[ "${#packages[@]}" == 1 ]] || fail "Xcode did not export exactly one installer package for $name."
    run "VerifyPackage-$scheme" /usr/sbin/pkgutil --check-signature "${packages[0]}"
    local dist="$root/build/dist/app-connect"
    mkdir -p "$dist"
    local out="$dist/Cetus-iSCSI-$short-$version-$build.pkg"
    mv -f -- "${packages[0]}" "$out"
    printf 'Store package: %s\n' "$out"
    if [[ "$mode" == auto && -n "$key" ]]; then
        validate "$out"
    fi
}

status=0
if want target; then
    ( distribute_app "$target_app" com.cetuslab.cetusiscsi.target "$target_ent" CetusISCSI-Target "$notary_target" Target ) || status=1
fi
if want initiator; then
    ( distribute_app "$initiator_app" com.cetuslab.cetusiscsi.initiator "$initiator_ent" CetusISCSI-Initiator "$notary_initiator" Initiator ) || status=1
fi
exit "$status"
