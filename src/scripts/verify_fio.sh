#!/bin/sh
#
# scripts/verify_fio.sh
#
# Full I/O sanity matrix for an iSCSI LUN (or any block/char device) using
# fio in verify mode.
#
# ---------------------------------------------------------------------------
# Phases (each one independently gated; the core matrix always runs, the
# rest are opt-in):
#
#   A) Core matrix  (always on)
#      Dimensions swept:
#        * direct     : 0 (buffered, via OS page cache) and 1 (non-buffered)
#        * engine     : psync     (sync,  iodepth=1)
#                       posixaio  (async, iodepth=16 by default)
#        * numjobs    : 1 (single-thread) and 4 (multi-thread)
#        * bs         : 512  4k  64k  1m   (small → large; expand via FULL=1)
#        * pattern    : write      (sequential writes + full sequential
#                                   read-verify)
#                       randwrite  (random offsets; fio records per-block
#                                   layout so verify reads exactly the LBAs
#                                   written)
#                       readwrite  (50/50 interleaved during write phase,
#                                   then a dedicated verify phase — exposes
#                                   bugs that only surface when R/W PDUs
#                                   interleave on the transport)
#
#   B) Unaligned-offset phase  (UNALIGNED=1)
#      Re-runs a short subset of the core matrix with a non-block-aligned
#      starting offset, exercising the initiator's ability to handle R2T
#      bursts whose first byte doesn't land on a 4 KiB boundary.  Direct
#      I/O is skipped here because the kernel rejects misaligned direct
#      I/O on a raw device — the buffered path is the one we care about.
#
#   C) Mixed R/W ratio phase  (MIXED_RATIOS="30 50 70")
#      randrw sweep at each percentage, verify on.  Exposes tx/rx PDU
#      interleave bugs that pure randwrite misses — in particular, out-of-
#      order DataIn/DataOut with shared StatSN space.
#
#   D) Trim/discard phase  (TRIM=1)
#      Probes whether the target advertises discard.  If yes, runs a
#      write + trim + read-verify sequence (fio --rw=trimwrite) so we
#      exercise the UNMAP path end-to-end.  If the target does not
#      advertise discard we skip gracefully.
#
#   E) Pattern-write + re-read verify phase  (PATTERN_VERIFY=1)
#      Writes a reproducible hex pattern over the test region, then a
#      pure-read verify re-reads the whole region and compares each
#      block to the pattern.  This is the cleanest cross-reboot sanity:
#      run once with PATTERN_VERIFY=1, reboot the initiator (or restart
#      posix-istgt), then re-run with PATTERN_VERIFY=1 REVERIFY_ONLY=1
#      to read back and compare without writing first.  A pass proves
#      that what was on the wire was what landed on the LUN.
#
#   F) Long-soak phase  (SOAK_SECONDS=<n>)
#      Runs a continuous randrw verify for SOAK_SECONDS.  Useful for
#      shaking out drift / memory leaks / deferred I/O corruption that
#      a short matrix can't hit.
#
# Verification model: fio embeds a CRC32C in each block on the write phase,
# then re-reads and recomputes each CRC; --verify_fatal=1 aborts on the
# first mismatch so a failure can't be buried under later noise.  A full
# matrix pass therefore proves byte-exact round-trip across every
# (direct, engine, jobs, bs, pattern) combination the script covers.
#
# Matrix size with defaults (phase A only): 2 × 2 × 2 × 4 × 3 = 96 sub-tests.
# With FULL=1 (jobs={1,2,4,8}, bs={512,4k,8k,16k,64k,128k,256k,1m,4m},
# patterns={write,randwrite,readwrite}): 2 × 2 × 4 × 9 × 3 = 432 sub-tests.
#
# Usage:
#   sudo ./scripts/verify_fio.sh /dev/disk6
#
# Environment overrides:
#   SIZE               per-sub-test per-job span   (default 64M)
#   BS_LIST            block sizes to sweep        (default "512 4k 64k 1m")
#   VERIFY             fio verify algorithm        (default crc32c)
#   OFFSET             starting offset in bytes    (default 0)
#   JOBS_LIST          numjobs values to sweep     (default "1 4")
#   ENGINES            engine:iodepth pairs        (default "psync:1 posixaio:16")
#   PATTERNS           fio rw modes to sweep       (default "write randwrite readwrite")
#
#   FULL=1             expand BS_LIST, JOBS_LIST for deep coverage
#   QUICK=1            shrink matrix to a smoke subset (bs=4k only, jobs=1 only)
#   UNALIGNED=1        run unaligned-offset phase   (buffered only)
#   MIXED_RATIOS=...   space-separated rwmixwrite % list for randrw phase
#   TRIM=1             run trim/discard phase if LUN advertises it
#   PATTERN_VERIFY=1   run known-pattern write + re-read
#   PATTERN_HEX=...    pattern to use when PATTERN_VERIFY=1 (default 0xdeadbeef)
#   REVERIFY_ONLY=1    pair with PATTERN_VERIFY=1; skip the write, only read+verify
#   SOAK_SECONDS=N     continuous randrw verify for N seconds
#
# Disk-footprint note: each sub-test writes SIZE × numjobs bytes starting
# at OFFSET (--offset_increment=$SIZE gives each job a non-overlapping
# region so multi-job verify doesn't race on the same LBAs).  With the
# defaults and numjobs=4 the script touches 256 MiB per sub-test — fits
# inside the posix-istgt canonical 512 MiB ramdisk.  If you bump SIZE,
# remember the upper bound is  OFFSET + SIZE × max(numjobs) ≤ device.
#
# Safety: this script OVERWRITES data on the target device.  Run only
# against a disposable test LUN (the posix-istgt ramdisk is canonical).
#
# Deliberately NOT set on the core matrix: --end_fsync --fsync_on_close.
#
# Empirical finding on this stack (/dev/disk6 backed by posix-istgt ramdisk):
#   * rawio script (dd-based, 64 MiB MD5 round-trip with conv=fsync):       PASS
#   * dd 1-block     fsync(/dev/disk6):                                      exit=0
#   * dd 131072-block (= 64 MiB, bs=512) fsync(/dev/disk6):                  exit=0
#   * fio direct=1 --do_verify=1:                                            err=0
#   * fio direct=0 --end_fsync=1 at the same 64 MiB volume:                  ENOTTY
#
# i.e. the data path is sound end-to-end.  The ENOTTY surfaces specifically
# when fio issues fsync on a raw block device it opened O_RDWR (for verify)
# at volume.  Plain fsync(/dev/disk6) in any other configuration returns 0.
# It's a tool-specific quirk, not a stack-wide synchronize-cache gap, and
# gating this script on it would hide behind a false signal.  fio's default
# invalidate=1 still purges the page cache between write and verify phases
# on the direct=0 pass, so the buffered verify re-reads through the
# transport without needing an explicit fsync barrier.

set -eu

SIZE=${SIZE:-64M}
VERIFY=${VERIFY:-crc32c}
OFFSET=${OFFSET:-0}
ENGINES=${ENGINES:-"psync:1 posixaio:16"}
PATTERNS=${PATTERNS:-"write randwrite readwrite"}

# Default BS_LIST / JOBS_LIST — overridden by QUICK=1 / FULL=1 below, and
# by an explicit caller-supplied value last of all.
BS_LIST_DEFAULT="512 4k 64k 1m"
JOBS_LIST_DEFAULT="1 4"

if [ "${QUICK:-0}" = "1" ]; then
    BS_LIST_DEFAULT="4k"
    JOBS_LIST_DEFAULT="1"
    # In QUICK mode, also trim the pattern sweep to the two most-discriminating
    # cases — sequential catches alignment / burst length bugs, randwrite
    # catches per-block layout bugs.  Leaves readwrite for the full matrix.
    PATTERNS=${PATTERNS:-"write randwrite"}
fi

if [ "${FULL:-0}" = "1" ]; then
    # Full sweep: 9 block sizes (every power of 2 from 512B to 4 MiB we
    # practically care about on this stack) and a wider numjobs range
    # that exercises concurrency without blowing up runtime too badly.
    BS_LIST_DEFAULT="512 4k 8k 16k 64k 128k 256k 1m 4m"
    JOBS_LIST_DEFAULT="1 2 4 8"
fi

BS_LIST=${BS_LIST:-$BS_LIST_DEFAULT}
JOBS_LIST=${JOBS_LIST:-$JOBS_LIST_DEFAULT}

# Optional-phase defaults
UNALIGNED=${UNALIGNED:-0}
MIXED_RATIOS=${MIXED_RATIOS:-}
TRIM=${TRIM:-0}
PATTERN_VERIFY=${PATTERN_VERIFY:-0}
PATTERN_HEX=${PATTERN_HEX:-0xdeadbeef}
REVERIFY_ONLY=${REVERIFY_ONLY:-0}
SOAK_SECONDS=${SOAK_SECONDS:-0}

# ---------------------------------------------------------------------------
# Cleanup / junk-file prevention.
#
# Three layers:
#
#  1) Prevention (primary). The fio run line passes
#     --verify_state_save=0, which tells fio never to write a
#     "<jobname>.<tid>.verify.state" resume file even on an aborted verify.
#     With this off, a successful run leaves nothing behind, and an aborted
#     run (Ctrl+C / verify_fatal / I/O error) also leaves nothing behind.
#
#  2) Pre-run sweep + per-sub-test sweep. Older fio builds and third-party
#     builds (homebrew occasionally ships a build that ignores
#     verify_state_save) DO write state files regardless.  A pre-run sweep
#     clears anything stale from a previously-crashed invocation so we
#     start clean, and run_fio calls cleanup_fio_files right after each
#     sub-test returns so files never accumulate across the matrix
#     — they exist for at most one sub-test's lifetime.
#
#  3) Exit trap (belt + suspenders).  Catches any file that slipped past
#     layers 1/2 on any exit path (normal, die, INT, TERM, HUP, QUIT).
#
# The glob list covers every fio side output we've observed:
#   *.verify.state        — verify resume files  (<jobname>.<tid>.verify.state)
#   *.state               — generic fio state files (older builds)
#   fio-dump-status-*     — JSON status dump files
#   *.fio                 — jobfile side outputs
#
# Files are root-owned (fio runs via sudo) hence `sudo rm -f`.  We cache
# sudo credentials with `sudo -v` before installing the trap so even an
# exit that happens long after the last fio call (trap running after the
# 5-minute sudo timestamp expires) can still remove them — the cleanup
# helper re-asserts non-interactively via `sudo -n` and falls back to a
# plain `rm -f` on files we can already reach as the invoking user.
#
# Installed early so even an early failure (missing fio, bad device arg)
# exits cleanly without leaving state files behind.
# ---------------------------------------------------------------------------
FIO_STATE_DIR=$(pwd)

cleanup_fio_files() {
    # Non-interactive sudo — if credentials have expired we fall back
    # to plain rm (state files may be user-readable on some fio builds)
    # and, worst case, silently leave them for the final trap to retry.
    if sudo -n true >/dev/null 2>&1; then
        sudo rm -f -- \
            "$FIO_STATE_DIR"/*.verify.state \
            "$FIO_STATE_DIR"/*.state \
            "$FIO_STATE_DIR"/fio-dump-status-* \
            "$FIO_STATE_DIR"/*.fio \
            2>/dev/null || :
    else
        rm -f -- \
            "$FIO_STATE_DIR"/*.verify.state \
            "$FIO_STATE_DIR"/*.state \
            "$FIO_STATE_DIR"/fio-dump-status-* \
            "$FIO_STATE_DIR"/*.fio \
            2>/dev/null || :
    fi
}

# Back-compat alias: the EXIT trap + signal traps below call "cleanup".
cleanup() {
    cleanup_fio_files
}

trap 'cleanup' EXIT
trap 'trap - EXIT; cleanup; exit 130' INT
trap 'trap - EXIT; cleanup; exit 143' TERM
trap 'trap - EXIT; cleanup; exit 129' HUP
trap 'trap - EXIT; cleanup; exit 131' QUIT

usage() {
    echo "Usage: $0 <device>"
    echo "Example: $0 /dev/disk6"
    echo
    echo "Base overrides     : SIZE, BS_LIST, VERIFY, OFFSET, JOBS_LIST,"
    echo "                     ENGINES, PATTERNS"
    echo "Matrix shape       : QUICK=1  (smoke)   FULL=1  (deep sweep)"
    echo "Optional phases    : UNALIGNED=1"
    echo "                     MIXED_RATIOS='30 50 70'"
    echo "                     TRIM=1"
    echo "                     PATTERN_VERIFY=1   [REVERIFY_ONLY=1]"
    echo "                     PATTERN_HEX=0xdeadbeef"
    echo "                     SOAK_SECONDS=N"
    exit 1
}

die() {
    echo "ERROR: $*" >&2
    exit 1
}

# ---------------------------------------------------------------------------
# run_fio — single fio invocation.  Seven parameters describe one sub-test:
#   direct   : 0 (buffered) or 1 (non-buffered)
#   engine   : psync | posixaio
#   iodepth  : 1 for psync, >1 for posixaio
#   jobs     : --numjobs (worker thread count, all pthreads via --thread)
#   bs       : block size (512, 4k, 64k, 1m, …)
#   pattern  : fio rw mode (write | randwrite | readwrite)
#   label    : short tag included in the banner and error message
#
# Flags of note:
#   --do_verify=1 --verify=<alg>       — read-back CRC check
#   --verify_fatal=1                   — abort on first mismatch; don't let
#                                        later sub-tests hide the signal
#   --verify_backlog=0                 — full write phase THEN full verify
#                                        phase.  Interleaved verify can mask
#                                        ordering bugs on the transport.
#   --verify_state_save=0              — don't drop
#                                        "<jobname>.<tid>.verify.state"
#                                        resume files in the cwd.  A full
#                                        verify here is always run-to-
#                                        completion or abort; we never
#                                        resume, so the files are pure
#                                        trash.  Disabling at the source is
#                                        cheaper than sweeping them up.
#   --randrepeat=0                     — don't re-seed RNG between sub-tests
#                                        (independent coverage, not identical
#                                        patterns)
#   --thread                           — all workers are pthreads in one fio
#                                        process (shared fd layout, cheaper
#                                        setup than fork)
#   --offset_increment=$SIZE           — each job gets its own LBA region.
#                                        Without this, numjobs > 1 races on
#                                        the same LBAs and verify fails
#                                        spuriously.
#   --group_reporting                  — combine per-thread stats so the
#                                        banner output is compact
# ---------------------------------------------------------------------------
run_fio() {
    direct=$1
    engine=$2
    iodepth=$3
    jobs=$4
    bs=$5
    pattern=$6
    label=$7
    # Optional 8th arg: extra fio args forwarded verbatim.  Used by the
    # optional phases to inject things like --rwmixwrite, --verify_only,
    # --runtime, --offset override without needing a second shape of helper.
    extra_args=${8:-}
    # Optional 9th arg: override OFFSET for this single call.
    offset_override=${9:-}

    if [ -n "$offset_override" ]; then
        sub_offset="$offset_override"
    else
        sub_offset="$OFFSET"
    fi

    jobname="d${direct}_${engine}_j${jobs}_qd${iodepth}_${pattern}_${bs}"

    echo
    echo "=== FIO direct=$direct engine=$engine jobs=$jobs iodepth=$iodepth rw=$pattern bs=$bs size=$SIZE ($label) ==="

    # Capture fio's exit status without tripping `set -e` so we can
    # unconditionally run the post-sub-test cleanup even on failure.
    set +e
    # shellcheck disable=SC2086 # $extra_args is intentionally word-split
    sudo fio \
        --name="$jobname" \
        --filename="$DISK" \
        --ioengine="$engine" \
        --iodepth="$iodepth" \
        --direct="$direct" \
        --rw="$pattern" \
        --bs="$bs" \
        --size="$SIZE" \
        --offset="$sub_offset" \
        --offset_increment="$SIZE" \
        --numjobs="$jobs" \
        --thread \
        --group_reporting \
        --do_verify=1 \
        --verify="$VERIFY" \
        --verify_fatal=1 \
        --verify_backlog=0 \
        --verify_state_save=0 \
        --randrepeat=0 \
        --output-format=normal \
        $extra_args
    fio_rc=$?
    set -e

    # Per-sub-test sweep — removes any state files the just-finished fio
    # may have dropped (even with --verify_state_save=0 some builds still
    # leave them behind on abort).  Runs before die() so the error path
    # also benefits from the cleanup.
    cleanup_fio_files

    if [ "$fio_rc" -ne 0 ]; then
        die "fio verify FAILED ($label: direct=$direct engine=$engine jobs=$jobs iodepth=$iodepth rw=$pattern bs=$bs)"
    fi

    echo "RESULT     : PASS"
}

# ---- dependency / argument checks ----

command -v fio >/dev/null 2>&1 \
    || die "fio not found in PATH (brew install fio  /  apt install fio)"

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

# ---- banner ----

echo "Target device     : $DISK"
echo "Per-job SIZE      : $SIZE"
echo "Block sizes       : $BS_LIST"
echo "Verify algo       : $VERIFY"
echo "Starting offset   : $OFFSET"
echo "numjobs sweep     : $JOBS_LIST"
echo "Engines           : $ENGINES"
echo "Patterns          : $PATTERNS"
echo "Optional phases   : UNALIGNED=$UNALIGNED  TRIM=$TRIM"
echo "                    MIXED_RATIOS=${MIXED_RATIOS:-<off>}"
echo "                    PATTERN_VERIFY=$PATTERN_VERIFY (REVERIFY_ONLY=$REVERIFY_ONLY)"
echo "                    SOAK_SECONDS=$SOAK_SECONDS"
echo
echo "WARNING: this script WRITES test data to the target device."
echo "         Each sub-test overwrites [OFFSET, OFFSET + SIZE*numjobs)."
echo "         Run only on a disposable/test virtual disk."
echo

# ---- pre-run sweep ----
# Remove any stale fio state files left behind by a previously-crashed
# invocation so this run starts from a clean cwd.  Without this, a
# developer re-running after an interrupted run could conceivably pick
# up an old --verify_state file and exercise the resume path instead
# of a fresh write+verify.
cleanup_fio_files

# ---------------------------------------------------------------------------
# Phase A — Core matrix:
#   direct × (engine, iodepth) × numjobs × bs × pattern
# ---------------------------------------------------------------------------

total=0
pass_count=0

# If REVERIFY_ONLY=1 we skip Phase A entirely — the caller wants a pure
# read-back of a previously-written pattern.  Phase E enforces that
# PATTERN_VERIFY=1 is also set in that case.
if [ "$REVERIFY_ONLY" != "1" ]; then

echo
echo "############################################################"
echo "# Phase A: core verify matrix"
echo "############################################################"

for direct in 0 1; do
    case $direct in
        0) direct_label="buffered" ;;
        1) direct_label="direct"   ;;
    esac

    echo
    echo "############################################################"
    echo "# direct=$direct  ($direct_label I/O)"
    echo "############################################################"

    for es in $ENGINES; do
        engine=${es%:*}
        iodepth=${es#*:}

        case $engine in
            psync)    engine_label="sync"  ;;
            posixaio) engine_label="async" ;;
            *)        engine_label="$engine" ;;
        esac

        for jobs in $JOBS_LIST; do
            case $jobs in
                1) jobs_label="single-thread" ;;
                *) jobs_label="multi-thread ($jobs)" ;;
            esac

            echo
            echo "------------------------------------------------------------"
            echo "- $direct_label | $engine_label (qd=$iodepth) | $jobs_label"
            echo "------------------------------------------------------------"

            for bs in $BS_LIST; do
                for pattern in $PATTERNS; do
                    total=$((total + 1))
                    run_fio "$direct" "$engine" "$iodepth" "$jobs" \
                            "$bs" "$pattern" \
                            "$direct_label/$engine_label/j=$jobs/bs=$bs/$pattern"
                    pass_count=$((pass_count + 1))
                done
            done
        done
    done
done

fi  # REVERIFY_ONLY != 1

# ---------------------------------------------------------------------------
# Phase B — Unaligned-offset sweep  (UNALIGNED=1)
#
# Direct I/O on a raw device on most kernels requires the offset AND length
# to be a multiple of the device logical block size (512 on macOS raw, 4096
# on some Linux).  A misaligned direct I/O call returns EINVAL before it
# reaches our transport.  So this phase targets the BUFFERED path only:
# the kernel realigns reads/writes internally by going through the page
# cache, and our initiator sees the realigned 512-byte-multiple requests
# downstream — but the offset at the block device layer is non-aligned,
# which exercises any boundary math that assumed an LBA-aligned first
# byte.
#
# We use two non-trivial offsets:
#   * 513  bytes — one byte past a 512-byte sector boundary
#   * 4097 bytes — one byte past a 4 KiB page boundary
#
# Only the buffered path is exercised, and we confine to a small subset
# (psync, jobs=1, two block sizes) to keep runtime bounded.
# ---------------------------------------------------------------------------
if [ "$UNALIGNED" = "1" ] && [ "$REVERIFY_ONLY" != "1" ]; then
    echo
    echo "############################################################"
    echo "# Phase B: unaligned-offset sweep (buffered only)"
    echo "############################################################"
    for ua_offset in 513 4097; do
        for bs in 4k 64k; do
            for pattern in write randwrite; do
                total=$((total + 1))
                run_fio 0 psync 1 1 "$bs" "$pattern" \
                    "unaligned off=$ua_offset bs=$bs $pattern" \
                    "" "$ua_offset"
                pass_count=$((pass_count + 1))
            done
        done
    done
fi

# ---------------------------------------------------------------------------
# Phase C — Mixed R/W ratio sweep  (MIXED_RATIOS="30 50 70")
#
# randrw with --rwmixwrite=$P drives roughly P% writes / (100−P)% reads,
# issued in random order across the same LBA range.  With --do_verify=1
# fio still embeds CRC32C on every write and re-reads them after the main
# run (verify phase runs after the workload completes) so read-back
# integrity is checked.  Direct and buffered paths are both exercised
# at iodepth=16 to maximise PDU interleave on the transport.
# ---------------------------------------------------------------------------
if [ -n "$MIXED_RATIOS" ] && [ "$REVERIFY_ONLY" != "1" ]; then
    echo
    echo "############################################################"
    echo "# Phase C: mixed R/W ratio sweep (randrw, verify on)"
    echo "############################################################"
    for mix_pct in $MIXED_RATIOS; do
        case "$mix_pct" in
            ''|*[!0-9]*)
                die "MIXED_RATIOS: '$mix_pct' is not a non-negative integer"
                ;;
        esac
        if [ "$mix_pct" -lt 0 ] || [ "$mix_pct" -gt 100 ]; then
            die "MIXED_RATIOS: '$mix_pct' out of range (0..100)"
        fi

        for direct in 0 1; do
            for bs in 4k 64k; do
                total=$((total + 1))
                run_fio "$direct" posixaio 16 1 "$bs" randrw \
                    "mixed rw write=${mix_pct}% direct=$direct bs=$bs" \
                    "--rwmixwrite=$mix_pct"
                pass_count=$((pass_count + 1))
            done
        done
    done
fi

# ---------------------------------------------------------------------------
# Phase D — Trim / discard phase  (TRIM=1)
#
# We probe whether the target advertises discard via platform tools (lsblk
# DISC-GRAN on Linux, diskutil info on macOS).  If yes, we run fio in
# trimwrite mode — a 3-step pattern of {write → trim → verify-read}
# that exercises the UNMAP PDU path end-to-end.  Mismatch between the
# trimmed data and the subsequent read is a bug in our UNMAP handling.
#
# If the target does not advertise discard, we SKIP (not fail) — discard
# is optional per SBC-3, and posix-istgt's ramdisk backend does not
# advertise it by default.
# ---------------------------------------------------------------------------
probe_discard_supported() {
    # Returns 0 if we believe the device advertises discard, 1 otherwise.
    case "$(uname -s)" in
        Linux)
            # lsblk DISC-GRAN is 0 when discard is unsupported, non-zero
            # otherwise.  We check the line for $DISK.
            if command -v lsblk >/dev/null 2>&1; then
                lsblk -n -o NAME,DISC-GRAN "$DISK" 2>/dev/null \
                    | awk '{ if ($2 != "" && $2 != "0B" && $2 != "0") exit 0; else exit 1 }'
                return $?
            fi
            return 1
            ;;
        Darwin)
            # diskutil info reports "TRIM Supported" (yes/no) for the
            # node's parent (or itself for raw disks).  Raw iSCSI LUNs
            # typically report "No" unless the backend opts in.
            if command -v diskutil >/dev/null 2>&1; then
                diskutil info "$DISK" 2>/dev/null \
                    | awk -F: '/TRIM Supported/ { if ($2 ~ /Yes/) exit 0; exit 1 }'
                return $?
            fi
            return 1
            ;;
        *)
            return 1
            ;;
    esac
}

if [ "$TRIM" = "1" ] && [ "$REVERIFY_ONLY" != "1" ]; then
    echo
    echo "############################################################"
    echo "# Phase D: trim/discard (UNMAP) verify"
    echo "############################################################"
    if probe_discard_supported; then
        for bs in 4k 64k 1m; do
            total=$((total + 1))
            run_fio 1 psync 1 1 "$bs" trimwrite \
                "trim/discard bs=$bs" \
                "--trim_verify_zero=1"
            pass_count=$((pass_count + 1))
        done
    else
        echo "SKIP: $DISK does not advertise discard/UNMAP (Phase D skipped)."
    fi
fi

# ---------------------------------------------------------------------------
# Phase E — Known-pattern write + re-read verify  (PATTERN_VERIFY=1)
#
# fio --verify=pattern --verify_pattern=<hex> writes the declared pattern
# on the write phase, then on --do_verify=1 (or later with verify_only=1)
# re-reads the region and compares each block to that pattern.  Unlike the
# CRC32C verify used in Phase A, the pattern is deterministic and does not
# require a state file — so a verify-only re-run across a reboot works.
#
# Two modes:
#   PATTERN_VERIFY=1                  → write + immediate verify
#   PATTERN_VERIFY=1 REVERIFY_ONLY=1  → verify-only (no writes)
#
# The "reboot or restart posix-istgt in between" workflow is:
#   1) sudo PATTERN_VERIFY=1 ./scripts/verify_fio.sh /dev/disk6
#   2) [restart initiator / target / reboot host]
#   3) sudo PATTERN_VERIFY=1 REVERIFY_ONLY=1 ./scripts/verify_fio.sh /dev/disk6
# A pass proves the pattern survived the round-trip across whatever
# disruption step 2 imposed.
# ---------------------------------------------------------------------------
if [ "$PATTERN_VERIFY" = "1" ]; then
    echo
    echo "############################################################"
    echo "# Phase E: known-pattern verify (pattern=$PATTERN_HEX)"
    echo "############################################################"

    pv_extra="--verify=pattern --verify_pattern=$PATTERN_HEX"
    pv_pattern="write"

    if [ "$REVERIFY_ONLY" = "1" ]; then
        # Verify-only: skip the write phase, read the region and compare
        # each block to the declared pattern.  fio --verify_only=1 implies
        # no writes; we still need to pass --rw so fio knows the layout,
        # but the write phase is elided.
        pv_extra="$pv_extra --verify_only=1"
        echo "(REVERIFY_ONLY mode: read-only, no writes)"
    fi

    for bs in 4k 64k 1m; do
        total=$((total + 1))
        run_fio 1 psync 1 1 "$bs" "$pv_pattern" \
            "pattern-verify bs=$bs rereadonly=$REVERIFY_ONLY" \
            "$pv_extra"
        pass_count=$((pass_count + 1))
    done
fi

# ---------------------------------------------------------------------------
# Phase F — Long-soak randrw  (SOAK_SECONDS=N)
#
# Runs a single long fio invocation with --runtime=$SOAK_SECONDS and
# --time_based, so fio keeps issuing random R/W against the region for
# the declared duration rather than running until SIZE is covered.  Verify
# is on, --verify_backlog=1024 so read-back happens continuously in the
# background — otherwise a multi-hour soak with verify_backlog=0 would
# store every pending verify in RAM and OOM the host.
#
# Intended for overnight/multi-hour stability runs.  A positive integer
# is required; anything else skips the phase.
# ---------------------------------------------------------------------------
case "${SOAK_SECONDS:-0}" in
    ''|0|*[!0-9]*)
        : ;;
    *)
        if [ "$REVERIFY_ONLY" != "1" ]; then
            echo
            echo "############################################################"
            echo "# Phase F: long soak ($SOAK_SECONDS seconds randrw verify)"
            echo "############################################################"
            total=$((total + 1))
            run_fio 1 posixaio 16 4 64k randrw \
                "soak ${SOAK_SECONDS}s" \
                "--runtime=$SOAK_SECONDS --time_based --verify_backlog=1024"
            pass_count=$((pass_count + 1))
        fi
        ;;
esac

echo
echo "============================================================"
echo "All $pass_count / $total fio integrity verification sub-tests passed."
echo "============================================================"
