#!/bin/zsh
# Generate macOS .icns files.
# Default (no args): generates both app icons:
#   - initiator/resources/cetusiscsi_initiator.icns from icon/initiator.png
#   - src/target/resources/cetusiscsi_target.icns from icon/target.png
#
# Optional:
#   ./scripts/macos/make_icns.sh icon/initiator.png
#   ./scripts/macos/make_icns.sh icon/target.png
#   ./scripts/macos/make_icns.sh icon/initiator.png icon/target.png

set -euo pipefail

build_one() {
    local src="$1"
    local iconset="$2"
    local output="$3"

    if [ ! -f "$src" ]; then
        echo "Error: Source image not found: $src"
        exit 1
    fi

    echo "=== Creating .icns from $src ==="

    mkdir -p "$iconset"

    sips -z 16 16     "$src" --out "$iconset/icon_16x16.png"      >/dev/null
    sips -z 32 32     "$src" --out "$iconset/icon_16x16@2x.png"   >/dev/null
    sips -z 32 32     "$src" --out "$iconset/icon_32x32.png"      >/dev/null
    sips -z 64 64     "$src" --out "$iconset/icon_32x32@2x.png"   >/dev/null
    sips -z 128 128   "$src" --out "$iconset/icon_128x128.png"    >/dev/null
    sips -z 256 256   "$src" --out "$iconset/icon_128x128@2x.png" >/dev/null
    sips -z 256 256   "$src" --out "$iconset/icon_256x256.png"    >/dev/null
    sips -z 512 512   "$src" --out "$iconset/icon_256x256@2x.png" >/dev/null
    sips -z 512 512   "$src" --out "$iconset/icon_512x512.png"    >/dev/null
    cp "$src"         "$iconset/icon_512x512@2x.png"

    if ! iconutil -c icns "$iconset" -o "$output"; then
        if [ ! -f "$output" ]; then
            echo "Error: iconutil failed and did not produce $output"
            rm -rf "$iconset"
            exit 1
        fi
        echo "Warning: iconutil returned non-zero for $src, but $output was generated; continuing."
    fi
    rm -rf "$iconset"

    echo "  Output: $output ($(du -sh "$output" | cut -f1))"
}

declare -a sources
if [ "$#" -eq 0 ]; then
    sources=("src/share/icon/initiator.png" "src/share/icon/target.png")
else
    sources=("$@")
fi

for src in "${sources[@]}"; do
    base="$(basename "$src")"

    if [ "$base" = "initator.png" ]; then
        echo "Error: detected legacy typo filename 'initator.png'. Use 'src/share/icon/initiator.png'."
        exit 1
    fi

    case "$base" in
        initiator.png)
            build_one "$src" "src/share/icon/cetusiscsi_initiator.iconset" "src/initiator/resources/cetusiscsi_initiator.icns"
            ;;
        target.png)
            build_one "$src" "src/share/icon/cetusiscsi_target.iconset" "src/target/resources/cetusiscsi_target.icns"
            ;;
        *)
            echo "Error: unsupported icon source '$src'. Use src/share/icon/initiator.png and/or src/share/icon/target.png."
            exit 1
            ;;
    esac
done

echo "=== Done ==="
