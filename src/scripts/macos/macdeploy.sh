#!/bin/zsh
#
# macdeploy.sh — Sign and create DMG for Cetus iSCSI app bundle
#
# Called by CMake POST_BUILD or manually.
# Mirrors Qt reference macdeploy.sh signing logic.
#
# Usage:
#   ./scripts/macos/macdeploy.sh <unsigned_app> <deploy_dir> <version> [CODE_SIGN_IDENTITY]
#
# Example:
#   ./scripts/macos/macdeploy.sh "build/unsigned/Cetus iSCSI Target.app" build/dist 0.3.0
#   ./scripts/macos/macdeploy.sh "build/unsigned/Cetus iSCSI Initiator.app" build/dist 0.3.0
#   ./scripts/macos/macdeploy.sh "build/unsigned/Cetus iSCSI Target.app" build/dist 0.3.0 "Developer ID Application: You (TEAMID)"
#

set -euo pipefail

if [[ $# -lt 3 ]]; then
    echo "Usage: $0 <unsigned_app> <deploy_dir> <version> [CODE_SIGN_IDENTITY]" >&2
    exit 1
fi

UNSIGNED_APP="$1"
DEPLOY_DIR="$2"
VERSION="$3"
IDENTITY="${4:-}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/../../.." && pwd)"
UNSIGNED_APP_DIR="$(cd "$(dirname "$UNSIGNED_APP")" && pwd)"
APP_BUILD_ROOT="$(cd "${UNSIGNED_APP_DIR}/.." && pwd)"

APP_BASENAME="$(basename "$UNSIGNED_APP")"
APP_STEM="${APP_BASENAME%.app}"
APP_DISPLAY_NAME="${APP_STEM//-/ }"

SIGNED_APP="$DEPLOY_DIR/$APP_BASENAME"
DMG_OUTPUT="$DEPLOY_DIR/${APP_STEM}-${VERSION}.dmg"

# Colors
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m'

error() { printf '%b\n' "${RED}[deploy]${NC} $*" >&2; }
info()  { printf '%b\n' "${GREEN}[deploy]${NC} $*"; }
warn()  { printf '%b\n' "${YELLOW}[deploy]${NC} $*"; }

INITIATOR_DEXT_DST=""
INITIATOR_DEXT_DEPLOY_COPY=""
INITIATOR_APP_ENTITLEMENTS="${REPO_ROOT}/src/initiator/CetusISCSI-Initiator.entitlements"
TARGET_APP_ENTITLEMENTS="${REPO_ROOT}/src/target/CetusISCSI-Target.entitlements"
DRIVER_DEXT_ENTITLEMENTS="${REPO_ROOT}/src/driver/macos/CetusISCSIDext/CetusISCSIDext.entitlements"

find_initiator_dext() {
    if [[ -n "${CETUSISCSI_DEXT_PATH:-}" && -d "${CETUSISCSI_DEXT_PATH}" ]]; then
        echo "${CETUSISCSI_DEXT_PATH}"
        return 0
    fi

    local -a candidate_dirs=(
        "${UNSIGNED_APP_DIR}"
        "${APP_BUILD_ROOT}/unsigned"
        "${APP_BUILD_ROOT}/artifacts/Build/Products/Release-driverkit"
        "${APP_BUILD_ROOT}/artifacts/Build/Products/Debug-driverkit"
        "${APP_BUILD_ROOT}/artifacts/Build/Products/RelWithDebInfo-driverkit"
        "${APP_BUILD_ROOT}/artifacts/Build/Products/MinSizeRel-driverkit"
        "${APP_BUILD_ROOT}/dext/Release-driverkit"
        "${APP_BUILD_ROOT}/dext/Debug-driverkit"
        "${APP_BUILD_ROOT}/dext/Release"
        "${APP_BUILD_ROOT}/dext/Debug"
        "${REPO_ROOT}/build/unsigned"
        "${REPO_ROOT}/build/artifacts/Build/Products/Release-driverkit"
        "${REPO_ROOT}/build/artifacts/Build/Products/Debug-driverkit"
        "${REPO_ROOT}/build/artifacts/Build/Products/RelWithDebInfo-driverkit"
        "${REPO_ROOT}/build/artifacts/Build/Products/MinSizeRel-driverkit"
        "${REPO_ROOT}/build/dext/Release-driverkit"
        "${REPO_ROOT}/build/dext/Debug-driverkit"
        "${REPO_ROOT}/build/dext/Release"
        "${REPO_ROOT}/build/dext/Debug"
    )

    local -a preferred_names=(
        "com.cetuslab.cetusiscsi.initiator.dext.vhba.dext"
        "CetusISCSIDext.dext"
        "com.cetuslab.cetusiscsi.initiator.dext.vhba.systemextension"
        "CetusISCSIDext.systemextension"
    )

    local dir
    local entry
    local -a glob_entries
    # Every driver bundle found; the most recently built one wins, so a
    # driver rebuilt on its own is not shadowed by an older copy that an
    # app build left in another folder.
    local -a found=()
    for dir in "${candidate_dirs[@]}"; do
        [[ -d "${dir}" ]] || continue
        for entry in "${preferred_names[@]}"; do
            [[ -d "${dir}/${entry}" ]] && found+=("${dir}/${entry}")
        done
        glob_entries=("${dir}"/*.dext(N) "${dir}"/*.systemextension(N))
        for entry in "${glob_entries[@]}"; do
            [[ -d "${entry}" ]] && found+=("${entry}")
        done
    done
    (( ${#found[@]} )) || return 1

    local newest="" newest_time=0 t bin
    for entry in "${(@u)found}"; do
        bin="${entry}/$(basename "${entry}" .dext)"
        [[ -f "${bin}" ]] || bin="${entry}"
        t=$(stat -f %m "${bin}")
        if (( t > newest_time )); then newest_time=$t; newest="${entry}"; fi
    done
    echo "${newest}"
}

embed_initiator_driver() {
    local sysext_dir="${SIGNED_APP}/Contents/Library/SystemExtensions"
    local dext_src=""
    local dext_name=""
    local dext_dst=""
    local plist_path=""

    if ! dext_src="$(find_initiator_dext)"; then
        error "  DEXT not found; cannot package initiator without driver bundle"
        error "  Set CETUSISCSI_DEXT_PATH=<path/to/*.dext> to provide an explicit bundle"
        return 1
    fi

    dext_name="$(basename "${dext_src}")"
    dext_dst="${sysext_dir}/${dext_name}"
    INITIATOR_DEXT_DST="${dext_dst}"

    mkdir -p "${sysext_dir}"
    rm -rf "${dext_dst}"
    cp -a "${dext_src}" "${dext_dst}"

    if [[ -f "${dext_dst}/Info.plist" ]]; then
        plist_path="${dext_dst}/Info.plist"
    elif [[ -f "${dext_dst}/Contents/Info.plist" ]]; then
        plist_path="${dext_dst}/Contents/Info.plist"
    fi

    if [[ -z "${plist_path}" ]]; then
        error "  Copied DEXT is missing Info.plist: ${dext_dst}"
        return 1
    fi

    info "  Embedded DEXT: ${dext_src} -> ${dext_dst}"
    info "  Driver Info.plist: ${plist_path}"
}

sign_initiator_with_entitlements() {
    if [[ -z "${INITIATOR_DEXT_DST}" || ! -d "${INITIATOR_DEXT_DST}" ]]; then
        error "  Embedded initiator DEXT path not set"
        return 1
    fi

    if [[ ! -f "${INITIATOR_APP_ENTITLEMENTS}" ]]; then
        error "  Missing initiator entitlements: ${INITIATOR_APP_ENTITLEMENTS}"
        return 1
    fi

    if [[ ! -f "${DRIVER_DEXT_ENTITLEMENTS}" ]]; then
        error "  Missing driver entitlements: ${DRIVER_DEXT_ENTITLEMENTS}"
        return 1
    fi

    info "  Signing mode: explicit entitlements (DEXT + app)"

    # Sign inner DriverKit extension first with its own entitlements.
    if [[ "$IDENTITY" == "-" ]]; then
        codesign --force --options runtime --sign - \
            --entitlements "${DRIVER_DEXT_ENTITLEMENTS}" \
            "${INITIATOR_DEXT_DST}" 2>&1

        # Sign outer initiator app with initiator entitlements.
        codesign --force --options runtime --sign - \
            --entitlements "${INITIATOR_APP_ENTITLEMENTS}" \
            "${SIGNED_APP}" 2>&1
    else
        codesign --force --options runtime --timestamp --sign "$IDENTITY" \
            --entitlements "${DRIVER_DEXT_ENTITLEMENTS}" \
            "${INITIATOR_DEXT_DST}" 2>&1

        # Sign outer initiator app with initiator entitlements.
        codesign --force --options runtime --timestamp --sign "$IDENTITY" \
            --entitlements "${INITIATOR_APP_ENTITLEMENTS}" \
            "${SIGNED_APP}" 2>&1
    fi
}

stage_signed_driver_copy() {
    if [[ -z "${INITIATOR_DEXT_DST}" || ! -d "${INITIATOR_DEXT_DST}" ]]; then
        return 0
    fi

    local driver_deploy_dir="${DEPLOY_DIR}/driver"
    local dext_name
    dext_name="$(basename "${INITIATOR_DEXT_DST}")"
    INITIATOR_DEXT_DEPLOY_COPY="${driver_deploy_dir}/${dext_name}"

    mkdir -p "${driver_deploy_dir}"
    rm -rf "${INITIATOR_DEXT_DEPLOY_COPY}"
    cp -a "${INITIATOR_DEXT_DST}" "${INITIATOR_DEXT_DEPLOY_COPY}"

    info "  Signed driver copy: ${INITIATOR_DEXT_DEPLOY_COPY}"
}

# Auto-detect signing identity from keychain if not provided
if [[ -z "$IDENTITY" ]]; then
    IDENTITIES=$(security find-identity -v -p codesigning 2>/dev/null || true)

    # Prefer Apple Development, then Developer ID Application.  Pick the
    # certificate by its SHA-1 hash: codesign accepts it, and unlike the
    # display name it has no non-ASCII characters to mangle.
    pick_identity() {
        echo "$IDENTITIES" | grep "\"$1" | grep -v 'CSSMERR_TP_CERT_REVOKED' | head -1
    }
    LINE=$(pick_identity "Apple Development:")
    [[ -z "$LINE" ]] && LINE=$(pick_identity "Developer ID Application:")
    if [[ -n "$LINE" ]]; then
        IDENTITY=$(echo "$LINE" | awk '{print $2}')
        IDENTITY_NAME=$(echo "$LINE" | sed 's/.*"\(.*\)"/\1/')
    fi

    # Fallback: ad-hoc
    if [[ -z "$IDENTITY" ]]; then
        IDENTITY="-"
    fi
fi

# --- Sign ---
info "=== Signing ${APP_STEM} ==="
info "  Certificate: ${IDENTITY_NAME:-$IDENTITY}"

mkdir -p "$DEPLOY_DIR"
rm -rf "$SIGNED_APP"
cp -a "$UNSIGNED_APP" "$SIGNED_APP"

if [[ "$APP_BASENAME" == "Cetus iSCSI Initiator.app" ]]; then
    info "  Embedding DriverKit extension into initiator bundle"
    embed_initiator_driver
fi

if [[ "$APP_BASENAME" == "Cetus iSCSI Initiator.app" ]]; then
    if [[ "$IDENTITY" == "-" ]]; then
        warn "  Mode: ad-hoc signing (no certificate found)"
    else
        info "  Mode: certificate signing with hardened runtime"
    fi
    sign_initiator_with_entitlements
    stage_signed_driver_copy
else
    # Target.  Both the target and the initiator run sandboxed.
    # Previously this branch signed without `--entitlements`,
    # so the target's `app-sandbox: true` declaration in
    # CetusISCSI-Target.entitlements was never embedded into the signed
    # binary and the sandbox never activated at runtime.  We now pass
    # the entitlements file explicitly so the target genuinely runs
    # sandboxed — matching the initiator's behaviour and the contents
    # of the .entitlements file that's been on disk all along.
    if [[ ! -f "${TARGET_APP_ENTITLEMENTS}" ]]; then
        error "  Missing target entitlements: ${TARGET_APP_ENTITLEMENTS}"
        exit 1
    fi
    if [[ "$IDENTITY" == "-" ]]; then
        warn "  Mode: ad-hoc signing (no certificate found)"
        codesign --force --deep --options runtime --sign - \
            --entitlements "${TARGET_APP_ENTITLEMENTS}" \
            "$SIGNED_APP" 2>&1
    else
        info "  Mode: certificate signing with hardened runtime"
        codesign --force --deep --options runtime --timestamp --sign "$IDENTITY" \
            --entitlements "${TARGET_APP_ENTITLEMENTS}" \
            "$SIGNED_APP" 2>&1
    fi
fi

# Verify
if codesign --verify --deep --strict "$SIGNED_APP" 2>&1; then
    info "  Signature: VALID"
else
    warn "  Signature: INVALID (check above)"
fi

# Strip quarantine
xattr -dr com.apple.quarantine "$SIGNED_APP" 2>/dev/null || true

SIZE=$(du -sh "$SIGNED_APP" | cut -f1)
info "  Output: $SIGNED_APP ($SIZE)"

# --- DMG ---
info "=== Creating DMG ==="

# Create staging directory with app + Applications symlink for drag-install
STAGING="$DEPLOY_DIR/dmg-staging-${APP_STEM}"
rm -rf "$STAGING"
mkdir -p "$STAGING"
cp -a "$SIGNED_APP" "$STAGING/"
ln -s /Applications "$STAGING/Applications"

rm -f "$DMG_OUTPUT"
hdiutil create \
    -volname "${APP_DISPLAY_NAME} ${VERSION}" \
    -srcfolder "$STAGING" \
    -ov -format UDZO \
    "$DMG_OUTPUT"

rm -rf "$STAGING"

# Sign DMG itself if using a real certificate
if [[ "$IDENTITY" != "-" ]]; then
    codesign --force --sign "$IDENTITY" "$DMG_OUTPUT" 2>/dev/null && \
        info "  DMG signed" || warn "  DMG signing failed (non-fatal)"
fi

info "  Output: $DMG_OUTPUT"
info "=== Deploy complete ==="
info "  Unsigned: $UNSIGNED_APP"
info "  Signed:   $SIGNED_APP"
if [[ -n "${INITIATOR_DEXT_DEPLOY_COPY}" ]]; then
    info "  Driver:   ${INITIATOR_DEXT_DEPLOY_COPY}"
fi
info "  DMG:      $DMG_OUTPUT"
