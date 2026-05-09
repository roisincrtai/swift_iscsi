#!/bin/zsh
#
# strip_signature.sh — Best-effort removal of ad-hoc signatures from unsigned outputs.
#
# Usage:
#   ./scripts/macos/strip_signature.sh <path>

set -euo pipefail

if [[ $# -lt 1 ]]; then
    exit 0
fi

TARGET="$1"

if [[ ! -e "${TARGET}" ]]; then
    exit 0
fi

/usr/bin/codesign --remove-signature "${TARGET}" >/dev/null 2>&1 || true
