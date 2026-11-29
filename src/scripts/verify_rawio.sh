#!/bin/sh

set -eu

usage() {
    echo "Usage: $0 <device>"
    echo "Example: $0 /dev/disk6"
    exit 1
}

die() {
    echo "ERROR: $*" >&2
    exit 1
}

md5_file() {
    file=$1

    if command -v md5sum >/dev/null 2>&1; then
        md5sum "$file" | awk '{print $1}'
    elif command -v md5 >/dev/null 2>&1; then
        md5 -q "$file"
    else
        die "md5 tool not found (need md5sum or md5)"
    fi
}

run_test() {
    bs=$1
    offset=$2
    count=$3
    seq=$4

    src="$TMPDIR/${seq}.src.dump"
    dst="$TMPDIR/${seq}.dst.dump"

    echo
    echo "=== VERIFY bs=$bs offset=$offset count=$count ==="

    dd if=/dev/urandom of="$src" bs="$bs" count="$count" >/dev/null 2>&1 \
        || die "Failed to create source dump for bs=$bs offset=$offset count=$count"

    src_md5=$(md5_file "$src")
    echo "source md5 : $src_md5"

    sudo dd if="$src" of="$DISK" bs="$bs" count="$count" seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "Write failed for bs=$bs offset=$offset count=$count"

    sudo dd if="$DISK" of="$dst" bs="$bs" count="$count" skip="$offset" >/dev/null 2>&1 \
        || die "Read failed for bs=$bs offset=$offset count=$count"

    dst_md5=$(md5_file "$dst")
    echo "read   md5 : $dst_md5"

    if [ "$src_md5" = "$dst_md5" ]; then
        echo "RESULT     : PASS"
    else
        echo "RESULT     : FAIL"
        die "MD5 mismatch for bs=$bs offset=$offset count=$count"
    fi
}

# ---------------------------------------------------------------------------
# diskutil eraseDisk simulation helpers
#
# The plain run_test above issues ONE big sequential dd write followed by ONE
# big sequential dd read — that is the pattern exercised by the base raw-I/O
# MD5 check.  macOS DiskManagement (diskutil eraseDisk, mkfs probing, volume
# wipe-verify) behaves very differently:
#   * 512-byte transfers at specific GPT magic LBAs;
#   * write-zero followed by read-back-and-must-be-zero (the literal "Wiping
#     volume data to prevent future accidental probing" step that triggers
#     the -69825 error when read data does not match what was written);
#   * the same LBA re-read many times in quick succession;
#   * interleaved write / read / write / read / zero / read on the same LBA;
#   * several in-flight small-block reads at once.
# These helpers reproduce those patterns on the raw device so the failure
# can be observed without going through diskutil / mkfs.vfat / mount.
# ---------------------------------------------------------------------------

run_zero_wipe_verify() {
    bs=$1
    offset=$2
    count=$3
    seq=$4
    label=${5:-""}

    src="$TMPDIR/${seq}.wipe.src"
    dst="$TMPDIR/${seq}.wipe.dst"

    echo
    echo "=== WIPE-VERIFY bs=$bs offset=$offset count=$count $label ==="

    dd if=/dev/zero of="$src" bs="$bs" count="$count" >/dev/null 2>&1 \
        || die "Failed to create zero source"

    src_md5=$(md5_file "$src")
    echo "zero md5   : $src_md5"

    sudo dd if="$src" of="$DISK" bs="$bs" count="$count" seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "Zero-write failed bs=$bs offset=$offset"

    sudo dd if="$DISK" of="$dst" bs="$bs" count="$count" skip="$offset" >/dev/null 2>&1 \
        || die "Read-back failed bs=$bs offset=$offset"

    dst_md5=$(md5_file "$dst")
    echo "read md5   : $dst_md5"

    if [ "$src_md5" = "$dst_md5" ]; then
        echo "RESULT     : PASS (all zero)"
    else
        echo "RESULT     : FAIL - read back did not match zero-fill"
        echo "first 32 bytes of unexpected non-zero read-back:"
        sudo dd if="$DISK" bs="$bs" count=1 skip="$offset" 2>/dev/null \
            | od -An -tx1 -N 32 || true
        die "WIPE-VERIFY FAIL bs=$bs offset=$offset"
    fi
}

run_probe_repeat() {
    bs=$1
    offset=$2
    repeat=$3
    seq=$4

    src="$TMPDIR/${seq}.probe.src"
    dst="$TMPDIR/${seq}.probe.dst"

    echo
    echo "=== PROBE-REPEAT bs=$bs offset=$offset repeat=$repeat ==="

    dd if=/dev/urandom of="$src" bs="$bs" count=1 >/dev/null 2>&1 \
        || die "Failed to create probe source"
    src_md5=$(md5_file "$src")
    echo "source md5 : $src_md5"

    sudo dd if="$src" of="$DISK" bs="$bs" count=1 seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "Probe-write failed"

    i=1
    while [ "$i" -le "$repeat" ]; do
        sudo dd if="$DISK" of="$dst" bs="$bs" count=1 skip="$offset" >/dev/null 2>&1 \
            || die "Probe read #$i failed"
        dst_md5=$(md5_file "$dst")
        if [ "$src_md5" != "$dst_md5" ]; then
            echo "FAIL on iteration $i: got $dst_md5"
            echo "first 32 bytes of bad read-back:"
            sudo dd if="$DISK" bs="$bs" count=1 skip="$offset" 2>/dev/null \
                | od -An -tx1 -N 32 || true
            die "PROBE-REPEAT divergence at iter=$i offset=$offset"
        fi
        i=$((i + 1))
    done

    echo "RESULT     : PASS ($repeat identical reads)"
}

run_interleaved_rw() {
    bs=$1
    offset=$2
    seq=$3

    patA="$TMPDIR/${seq}.pa.src"
    patB="$TMPDIR/${seq}.pb.src"
    patZ="$TMPDIR/${seq}.pz.src"
    dst="$TMPDIR/${seq}.il.dst"

    echo
    echo "=== INTERLEAVED-RW bs=$bs offset=$offset ==="

    dd if=/dev/urandom of="$patA" bs="$bs" count=1 >/dev/null 2>&1 || die "pat A failed"
    dd if=/dev/urandom of="$patB" bs="$bs" count=1 >/dev/null 2>&1 || die "pat B failed"
    dd if=/dev/zero    of="$patZ" bs="$bs" count=1 >/dev/null 2>&1 || die "pat Z failed"

    mdA=$(md5_file "$patA")
    mdB=$(md5_file "$patB")
    mdZ=$(md5_file "$patZ")

    # Step 1: write pattern A, read back, must be A.
    sudo dd if="$patA" of="$DISK" bs="$bs" count=1 seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "write A failed"
    sudo dd if="$DISK" of="$dst"  bs="$bs" count=1 skip="$offset" >/dev/null 2>&1 \
        || die "read-after-A failed"
    [ "$(md5_file "$dst")" = "$mdA" ] || die "read did not return A at offset=$offset"

    # Step 2: overwrite with pattern B, read back, must be B.
    sudo dd if="$patB" of="$DISK" bs="$bs" count=1 seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "write B failed"
    sudo dd if="$DISK" of="$dst"  bs="$bs" count=1 skip="$offset" >/dev/null 2>&1 \
        || die "read-after-B failed"
    [ "$(md5_file "$dst")" = "$mdB" ] || die "read did not return B at offset=$offset"

    # Step 3: overwrite with zero (the diskutil wipe step), read back, must be zero.
    sudo dd if="$patZ" of="$DISK" bs="$bs" count=1 seek="$offset" conv=fsync >/dev/null 2>&1 \
        || die "write Z failed"
    sudo dd if="$DISK" of="$dst"  bs="$bs" count=1 skip="$offset" >/dev/null 2>&1 \
        || die "read-after-Z failed"
    if [ "$(md5_file "$dst")" != "$mdZ" ]; then
        echo "WIPE-VERIFY FAIL at offset=$offset — expected all-zero"
        echo "first 32 bytes of bad read-back:"
        sudo dd if="$DISK" bs="$bs" count=1 skip="$offset" 2>/dev/null \
            | od -An -tx1 -N 32 || true
        die "INTERLEAVED-RW Z-verify fail"
    fi

    echo "RESULT     : PASS (A / B / Z at offset=$offset)"
}

run_concurrent_reads() {
    bs=$1
    parallel=$2
    seq=$3
    base_offset=${4:-1000}

    echo
    echo "=== CONCURRENT-READS bs=$bs parallel=$parallel base_offset=$base_offset ==="

    # Seed `parallel` distinct offsets with distinct random patterns.
    i=0
    while [ "$i" -lt "$parallel" ]; do
        patf="$TMPDIR/${seq}.cc.${i}.src"
        dd if=/dev/urandom of="$patf" bs="$bs" count=1 >/dev/null 2>&1 \
            || die "concurrent seed $i: urandom failed"
        sudo dd if="$patf" of="$DISK" bs="$bs" count=1 seek=$((base_offset + i)) conv=fsync >/dev/null 2>&1 \
            || die "concurrent seed-write $i failed"
        i=$((i + 1))
    done

    # Fire `parallel` background reads — each drops a .ok marker on success.
    pids=""
    i=0
    while [ "$i" -lt "$parallel" ]; do
        dstf="$TMPDIR/${seq}.cc.${i}.dst"
        rm -f "$dstf.ok"
        (
            if sudo dd if="$DISK" of="$dstf" bs="$bs" count=1 skip=$((base_offset + i)) >/dev/null 2>&1; then
                : > "$dstf.ok"
            fi
        ) &
        pids="$pids $!"
        i=$((i + 1))
    done

    # Wait for them all (don't exit on first failure — we want to know the full shape).
    for p in $pids; do
        wait "$p" || true
    done

    # Verify every read matched its source.
    i=0
    fails=0
    while [ "$i" -lt "$parallel" ]; do
        patf="$TMPDIR/${seq}.cc.${i}.src"
        dstf="$TMPDIR/${seq}.cc.${i}.dst"
        if [ ! -e "$dstf.ok" ]; then
            echo "parallel read $i (offset=$((base_offset + i))) did not complete"
            fails=$((fails + 1))
        elif [ "$(md5_file "$patf")" != "$(md5_file "$dstf")" ]; then
            echo "parallel read $i (offset=$((base_offset + i))) returned wrong bytes"
            echo "  expected: $(md5_file "$patf")"
            echo "  got     : $(md5_file "$dstf")"
            fails=$((fails + 1))
        fi
        i=$((i + 1))
    done

    if [ "$fails" -eq 0 ]; then
        echo "RESULT     : PASS ($parallel parallel reads)"
    else
        die "CONCURRENT-READS $fails/$parallel mismatches at base_offset=$base_offset"
    fi
}

bs_to_bytes() {
    val=$1
    case "$val" in
        *[kK]) echo $(( ${val%[kK]} * 1024 )) ;;
        *[mM]) echo $(( ${val%[mM]} * 1024 * 1024 )) ;;
        *[gG]) echo $(( ${val%[gG]} * 1024 * 1024 * 1024 )) ;;
        *) echo "$val" ;;
    esac
}

get_disk_size_bytes() {
    if command -v diskutil >/dev/null 2>&1 && command -v plutil >/dev/null 2>&1; then
        bytes=$(diskutil info -plist "$DISK" 2>/dev/null \
            | plutil -extract TotalSize raw -o - - 2>/dev/null || true)
        if [ -n "${bytes:-}" ]; then
            echo "$bytes"
            return 0
        fi

        bytes=$(diskutil info "$DISK" 2>/dev/null \
            | sed -n 's/.*(\([0-9][0-9]*\) Bytes).*/\1/p' \
            | head -n 1)
        if [ -n "${bytes:-}" ]; then
            echo "$bytes"
            return 0
        fi
    fi

    return 1
}

# ---- argument check ----
[ $# -ge 1 ] || {
    echo "No device argument provided."
    usage
}

DISK=$1

[ -n "$DISK" ] || usage
[ -e "$DISK" ] || die "Device does not exist: $DISK"
[ -r "$DISK" ] || die "Device is not readable: $DISK"

if [ ! -b "$DISK" ] && [ ! -c "$DISK" ]; then
    die "Target is not a block/character device: $DISK"
fi

if ! sudo -n true >/dev/null 2>&1; then
    echo "sudo permission is required for device access."
    sudo true || die "sudo authentication failed"
fi

TMPDIR=$(mktemp -d "${TMPDIR:-/tmp}/disk-verify.XXXXXX") \
    || die "Failed to create temp directory"

cleanup() {
    rm -rf "$TMPDIR"
}
trap cleanup EXIT INT TERM

echo "Target device: $DISK"
echo "Temp dir     : $TMPDIR"
echo
echo "WARNING: this script writes test data to the target device."
echo "Run only on a disposable/test virtual disk."

seq=1

BS_LIST="512 1k 2k 4k 8k 16k 32k 64k 128k 256k 512k 1024k"

for bs in $BS_LIST; do
    run_test "$bs" 0 100 "$seq"
    seq=$((seq + 1))
done

for bs in $BS_LIST; do
    run_test "$bs" 123 100 "$seq"
    seq=$((seq + 1))
done

if DISK_BYTES=$(get_disk_size_bytes); then
    echo
    echo "Running end-of-disk tests (GPT tail simulation)"
    echo "Disk size bytes: $DISK_BYTES"

    for bs in $BS_LIST; do
        bs_bytes=$(bs_to_bytes "$bs")
        [ "$bs_bytes" -gt 0 ] || continue

        total_blocks=$((DISK_BYTES / bs_bytes))
        if [ "$total_blocks" -lt 1 ]; then
            echo "Skipping bs=$bs (disk smaller than one block)"
            continue
        fi

        last_block_offset=$((total_blocks - 1))
        run_test "$bs" "$last_block_offset" 1 "$seq"
        seq=$((seq + 1))
    done
else
    echo
    echo "WARNING: Unable to determine disk size; skipping end-of-disk tests."
    DISK_BYTES=""
fi

# ---------------------------------------------------------------------------
# diskutil eraseDisk simulation block
#
# The tests above catch gross raw-I/O failures (sequential dd read-verify).
# The tests below reproduce the *small-block, same-LBA, write-then-read-back*
# patterns that macOS DiskManagement (diskutil eraseDisk, mkfs probing, the
# wipe-verify that throws -69825) actually issues.  These are the patterns
# the sequential dd tests do NOT catch.
# ---------------------------------------------------------------------------

echo
echo "============================================================"
echo "diskutil eraseDisk simulation"
echo "============================================================"

# --- (1) Zero-fill wipe + verify at GPT magic LBAs --------------------------
# diskutil wipes LBA 0 (protective MBR), LBA 1 (primary GPT header),
# LBAs 2..33 (primary partition entries), and LBA 34 (first usable block)
# as part of eraseDisk.  The read-back after the zero-fill is literally what
# triggers -69825 "Wiping volume data to prevent future accidental probing".
GPT_HEAD_LBAS="0 1 2 3 4 5 16 32 33 34 63 64"

echo
echo "--- (1) Zero-fill wipe-verify at GPT head LBAs (512B) ---"
for off in $GPT_HEAD_LBAS; do
    run_zero_wipe_verify 512 "$off" 1 "$seq" "GPT-head"
    seq=$((seq + 1))
done

# --- (1b) Zero-fill wipe + verify at GPT tail LBAs --------------------------
# diskutil also wipes the GPT backup at end-of-disk (last LBA for header,
# LBAs last-33..last-2 for backup partition entries).
if [ -n "${DISK_BYTES:-}" ]; then
    total_512=$((DISK_BYTES / 512))
    if [ "$total_512" -ge 65 ]; then
        last=$((total_512 - 1))
        echo
        echo "--- (1b) Zero-fill wipe-verify at GPT tail LBAs (512B) ---"
        for delta in 1 2 16 32 33 34; do
            off=$((last - delta + 1))
            run_zero_wipe_verify 512 "$off" 1 "$seq" "GPT-tail(-${delta})"
            seq=$((seq + 1))
        done
    else
        echo
        echo "Skipping GPT tail wipe-verify (disk too small: $total_512 sectors)"
    fi
else
    echo
    echo "Skipping GPT tail wipe-verify (unknown disk size)"
fi

# --- (2) Repeated probe reads at the same LBA -------------------------------
# mkfs / diskutil frequently re-read the same magic LBAs many times during
# probing (is this HFS?  APFS?  exFAT?  FAT32?).  Each re-read must return
# the same bytes — if slot reuse or cache coherency is broken, a later read
# will return a stale or zero pattern even though the underlying target did
# not change.
echo
echo "--- (2) Repeated probe reads at same LBA (512B x 32 reads) ---"
for off in 0 1 63 128 256; do
    run_probe_repeat 512 "$off" 32 "$seq"
    seq=$((seq + 1))
done

# --- (3) Interleaved write/read/write/read/zero/read -----------------------
# This is the exact write-then-read-back sequence DiskManagement issues when
# it wipes volume data: write pattern, verify, write zeros, verify zeros.
# Failure in the final zero-verify step is literally -69825.
echo
echo "--- (3) Interleaved RW (A -> B -> Zero) at small LBAs ---"
for off in 0 1 33 100; do
    run_interleaved_rw 512 "$off" "$seq"
    seq=$((seq + 1))
done

# --- (4) Concurrent in-flight small-block reads ----------------------------
# mkfs/diskutil can issue several in-flight 512B reads at the same time.
# Our DEXT-initiator shared-memory path uses (tag % 256) for the data slot.
# If any slot bookkeeping is wrong, parallel reads will cross-contaminate.
echo
echo "--- (4) Concurrent in-flight reads (512B) ---"
for par in 4 8 16 32; do
    run_concurrent_reads 512 "$par" "$seq" 1000
    seq=$((seq + 1))
done

echo
echo "All MD5 verification tests passed."
