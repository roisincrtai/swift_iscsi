#!/bin/sh
#
# scripts/io_pressure_test.sh
#
# Sustained I/O pressure matrix for an iSCSI LUN (or any block/character
# device).  Complements scripts/verify_fio.sh — verify_fio proves byte-exact
# correctness across a 96-case matrix of short verified writes/reads, and
# THIS script hammers the same LUN at realistic production depths so we
# can catch stalls, memory leaks, PDU-sequencing regressions, and
# completion-ring stalls that only surface under sustained load.
#
# Dimensions swept (four fixed sub-tests):
#
#   1. throughput READ   — seq reads,  bs=1M,   iodepth=256, numjobs=8
#   2. throughput WRITE  — seq writes, bs=1M,   iodepth=256, numjobs=8
#   3. IOPS       READ   — randreads,  bs=512,  iodepth=256, numjobs=8
#   4. IOPS       WRITE  — randwrites, bs=4k,   iodepth=256, numjobs=8
#
# Each sub-test runs for $RUNTIME seconds (default 1800 == 30 min), so a
# full default matrix takes ~2 h of continuous load.  Set QUICK=1 for a
# short smoke run (60 s per sub-test, ~4 min total).
#
# Engine: posixaio across all sub-tests.  bs=512 was chosen for the IOPS
# read case specifically because 512 is the LUN logical block size on
# the posix-istgt canonical target — 4k/8k randreads look cleaner in
# throughput charts but skip the LBA-translation path we most want to
# exercise.
#
# Usage:
#   sudo ./scripts/io_pressure_test.sh /dev/disk6
#   sudo QUICK=1 ./scripts/io_pressure_test.sh /dev/disk6
#   sudo RUNTIME=600 TESTS="read randread" ./scripts/io_pressure_test.sh /dev/disk6
#
# Environment overrides:
#   RUNTIME    per-sub-test duration in seconds  (default 1800, or 60 when QUICK=1)
#   QUICK      "1" → RUNTIME=60                  (default unset)
#   TESTS      space-separated subset of:
#              "read write randread randwrite"   (default: all four)
#   BS_READ    bs for throughput reads           (default 1M)
#   BS_WRITE   bs for throughput writes          (default 1M)
#   BS_RAND_R  bs for random-read IOPS           (default 512)
#   BS_RAND_W  bs for random-write IOPS          (default 4k)
#   IODEPTH    iodepth for every sub-test        (default 256)
#   NUMJOBS    numjobs for every sub-test        (default 8)
#
# Safety: writes OVERWRITE data on the target device.  Run only against a
# disposable test LUN.  The read sub-tests do not write but still hold
# the device open at the requested iodepth, so don't point at a
# production disk even for read-only sweeps.

set -eu

# ---- defaults ----------------------------------------------------------

if [ "${QUICK:-0}" = "1" ]; then
    RUNTIME=${RUNTIME:-60}
else
    RUNTIME=${RUNTIME:-1800}
fi

TESTS=${TESTS:-"read write randread randwrite"}
BS_READ=${BS_READ:-1M}
BS_WRITE=${BS_WRITE:-1M}
BS_RAND_R=${BS_RAND_R:-512}
BS_RAND_W=${BS_RAND_W:-4k}
IODEPTH=${IODEPTH:-256}
NUMJOBS=${NUMJOBS:-8}

# ---- helpers -----------------------------------------------------------

usage() {
    echo "Usage: $0 <device>"
    echo "Example: $0 /dev/disk6"
    echo
    echo "Environment overrides: RUNTIME, QUICK, TESTS, BS_READ, BS_WRITE,"
    echo "                       BS_RAND_R, BS_RAND_W, IODEPTH, NUMJOBS"
    exit 1
}

die() {
    echo "ERROR: $*" >&2
    exit 1
}

# ---- cleanup / state-file sweep ---------------------------------------
#
# Mirrors verify_fio.sh's three-layer strategy (see verify_fio.sh header
# for the full rationale): prevention via fio flags, per-sub-test sweep,
# and exit trap.  fio runs via sudo so state files are root-owned; we
# cache sudo credentials and fall back to plain rm for user-readable
# files when credentials expire during a long pressure run.

FIO_STATE_DIR=$(pwd)

cleanup_fio_files() {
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

cleanup() {
    cleanup_fio_files
}

trap 'cleanup' EXIT
trap 'trap - EXIT; cleanup; exit 130' INT
trap 'trap - EXIT; cleanup; exit 143' TERM
trap 'trap - EXIT; cleanup; exit 129' HUP
trap 'trap - EXIT; cleanup; exit 131' QUIT

# ---- run_pressure ------------------------------------------------------
#
# One sustained fio invocation.  Runs for $RUNTIME seconds (time_based),
# then prints a PASS/FAIL line.  The label is used in the banner and in
# the failure message so the matrix log is self-documenting even without
# the fio output.
#
# Flags of note:
#   --time_based --runtime=$RUNTIME  — run for a wall-clock duration
#                                       regardless of how much I/O that
#                                       translates to (pressure-test
#                                       semantics, not a size budget).
#   --direct=1                       — skip the OS page cache; every
#                                       block leaves for the DEXT and
#                                       comes back from the target.
#                                       Buffered I/O hides transport
#                                       stalls behind the page cache.
#   --ioengine=posixaio --iodepth=N  — N outstanding requests per job;
#                                       numjobs jobs means up to N*jobs
#                                       concurrent PDUs in flight.
#   --group_reporting                — one aggregated stats block per
#                                       sub-test instead of one per job.

run_pressure() {
    label=$1
    pattern=$2
    bs=$3

    jobname="pressure_${pattern}_bs${bs}_qd${IODEPTH}_j${NUMJOBS}"

    echo
    echo "============================================================"
    echo "# $label"
    echo "#   pattern=$pattern  bs=$bs  iodepth=$IODEPTH  numjobs=$NUMJOBS"
    echo "#   runtime=${RUNTIME}s  device=$DISK"
    echo "============================================================"

    # Capture fio's exit status without tripping `set -e` so the
    # per-sub-test cleanup always runs (even on failure) and the
    # final summary can report partial progress.
    set +e
    sudo fio \
        --name="$jobname" \
        --filename="$DISK" \
        --ioengine=posixaio \
        --direct=1 \
        --rw="$pattern" \
        --bs="$bs" \
        --iodepth="$IODEPTH" \
        --numjobs="$NUMJOBS" \
        --runtime="$RUNTIME" \
        --time_based \
        --group_reporting
    fio_rc=$?
    set -e

    cleanup_fio_files

    if [ "$fio_rc" -ne 0 ]; then
        echo "RESULT     : FAIL ($label)"
        die "fio pressure FAILED ($label: pattern=$pattern bs=$bs)"
    fi

    echo "RESULT     : PASS ($label)"
}

# ---- dependency / argument checks -------------------------------------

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

# Validate TESTS list up-front so a typo doesn't waste an hour.
for t in $TESTS; do
    case $t in
        read|write|randread|randwrite) ;;
        *) die "Unknown test '$t' in TESTS (valid: read write randread randwrite)" ;;
    esac
done

# ---- banner ------------------------------------------------------------

quick_note=""
if [ "${QUICK:-0}" = "1" ]; then
    quick_note=" (QUICK mode)"
fi

echo "Target device     : $DISK"
echo "Per-sub-test time : ${RUNTIME}s${quick_note}"
echo "Sub-tests         : $TESTS"
echo "Throughput BS     : read=$BS_READ  write=$BS_WRITE"
echo "IOPS BS           : randread=$BS_RAND_R  randwrite=$BS_RAND_W"
echo "iodepth / numjobs : $IODEPTH / $NUMJOBS"
echo
echo "WARNING: the 'write' and 'randwrite' sub-tests OVERWRITE data on the"
echo "         target device.  Run only on a disposable/test virtual disk."
echo

# ---- pre-run sweep ----------------------------------------------------
cleanup_fio_files

# ---- matrix ------------------------------------------------------------

total=0
pass_count=0
start_epoch=$(date +%s)

for t in $TESTS; do
    total=$((total + 1))
    case $t in
        read)
            run_pressure "throughput READ (seq reads, bs=$BS_READ)" \
                         "read" "$BS_READ"
            ;;
        write)
            run_pressure "throughput WRITE (seq writes, bs=$BS_WRITE)" \
                         "write" "$BS_WRITE"
            ;;
        randread)
            run_pressure "IOPS READ (randreads, bs=$BS_RAND_R)" \
                         "randread" "$BS_RAND_R"
            ;;
        randwrite)
            run_pressure "IOPS WRITE (randwrites, bs=$BS_RAND_W)" \
                         "randwrite" "$BS_RAND_W"
            ;;
    esac
    pass_count=$((pass_count + 1))
done

end_epoch=$(date +%s)
elapsed=$((end_epoch - start_epoch))

echo
echo "============================================================"
echo "All $pass_count / $total fio pressure sub-tests passed."
echo "Wall-clock elapsed: ${elapsed}s"
echo "============================================================"
