/*
 * SwiftISCSIDextSharedTypes.h
 *
 * Types shared between the SwiftISCSI DEXT and the Qt initiator app.
 * Must compile in both DriverKit and regular userspace environments.
 *
 * Architecture (Option A — NullDriver-style, 2026-04-25 redesign):
 *   - The Qt app handles all iSCSI protocol (login, PDUs, sockets).
 *   - The DEXT is a thin IOUserSCSIParallelInterfaceController that
 *     presents SCSI targets to macOS and relays CDBs to the bridge via
 *     the DriverKit-official AsyncCompletion(OSAction) upcall path.
 *   - There are NO shared-memory rings any more.  The two upcall paths
 *     (IO + task-mgmt) carry the full descriptor in `asyncData[]` words;
 *     completions come back as a synchronous IOConnectCallStructMethod
 *     (kSwiftISCSIDextCompleteScsiCmd).  Per-task data buffers are mapped
 *     zero-copy via IOConnectMapMemory64(memType=0x80000000|taskTag),
 *     keyed by the full 32-bit taskTag (NOT a slot index — the previous
 *     slot scheme had a (slot, tag) desync race that produced the
 *     "DROPPED COMPLETION" mount-hang bug; the bit-31 memType encoding
 *     closes that race by atomic full-tag validation).
 *
 * Both options A and B were documented in doc/dext-bridge-ipc-design.md;
 * Option A is the implementation target.  If A's measured throughput is
 * inadequate (see §7 of that doc), switching to Option B reuses the
 * per-task data-buffer mapping unchanged.
 */

#ifndef SWIFTISCSI_DEXT_SHARED_TYPES_H
#define SWIFTISCSI_DEXT_SHARED_TYPES_H

#include <stdint.h>
#include <stdbool.h>

#pragma pack(push, 1)

/* ------------------------------------------------------------------ */
/*  Constants                                                          */
/* ------------------------------------------------------------------ */

enum {
    kSwiftISCSIDextMaxTargets          = 64,
    kSwiftISCSIDextMaxTasksPerTarget   = 32,
    kSwiftISCSIDextMaxTotalTasks       = 256,
    kSwiftISCSIDextMaxCDBLength        = 16,
    kSwiftISCSIDextMaxSenseLength      = 64,
    kSwiftISCSIDextVendorIdLength      = 8,
    kSwiftISCSIDextProductIdLength     = 16,

    /*
     * iSCSI Qualified Name — per RFC 3720 §3.2.6.3.1, the IQN string has
     * a maximum length of 223 bytes (not counting the NUL terminator).
     * 224 = 223 + 1 keeps the struct trivially NUL-terminated and aligned
     * to a sensible byte boundary.
     */
    kSwiftISCSIDextMaxIQNLength        = 224,

    /*
     * Submission ring (DEXT → bridge) and completion ring (bridge →
     * DEXT) entry counts.  Both rings are GLOBAL — shared across all
     * targets — and carry only METADATA descriptors (taskTag + small
     * fixed-size hot-path fields).  The actual SCSI READ/WRITE
     * payload is NEVER copied through these rings; it stays on the
     * SCSI framework's per-task IOMemoryDescriptor (zero-copy data
     * path, no preallocation of I/O buffers anywhere).
     */
    kSwiftISCSIDextSubmissionRingEntries = 2048,
    kSwiftISCSIDextCompletionRingEntries = 2048,

    /*
     * Coalescing batch size — both consumer drains stop after this
     * many entries even if the ring isn't yet empty, then re-arm
     * via a wake to the producer.  Bounds the per-drain CPU spike
     * and gives stalled producers a fairness window.
     */
    kSwiftISCSIDextDrainBatchSize        = 64,
};

/* ------------------------------------------------------------------ */
/*  UserClient ExternalMethod selectors                                */
/* ------------------------------------------------------------------ */

/*
 * Option A selector set (2026-04-25).  Removed selectors retain their
 * positions so legacy clients get a clean kIOReturnUnsupported instead
 * of accidentally hitting a different handler.
 *
 *   kSwiftISCSIDextSetRingBufferConfig (10) → REMOVED.  No rings to size.
 *   kSwiftISCSIDextWakeCompletionDrainer (13) → REMOVED.  No drainer to wake.
 *
 * The selector ID slots are kept reserved (no renumbering) so that an
 * older bridge that calls one of them gets kIOReturnUnsupported logged
 * loudly rather than silently corrupting a different operation.
 */
enum SwiftISCSIDextSelector {
    kSwiftISCSIDextOpen                       = 0,
    kSwiftISCSIDextClose                      = 1,
    kSwiftISCSIDextCreateTarget               = 2,
    kSwiftISCSIDextRemoveTarget               = 3,
    kSwiftISCSIDextFetchTask                  = 4,    /* Legacy no-op, kept for ABI */
    kSwiftISCSIDextCompleteTask               = 5,    /* Legacy alias of CompleteScsiCmd */
    kSwiftISCSIDextGetTaskWriteData           = 6,    /* Legacy no-op */
    kSwiftISCSIDextSetTaskReadData            = 7,    /* Legacy no-op */
    /*
     * Reactivated 2026-04-25 (Option A) — bridge calls this synchronously
     * when an iSCSI exchange completes.  Payload is SwiftISCSIDextTaskCompletion.
     * The DEXT validates full 32-bit taskTag against pendingTasks[] under
     * stateLock and calls ParallelTaskCompletion on success.
     */
    kSwiftISCSIDextCompleteScsiCmd            = 8,
    kSwiftISCSIDextCompleteTaskMgmt           = 9,
    kSwiftISCSIDextSetRingBufferConfig        = 10,   /* REMOVED — handler returns kIOReturnUnsupported */
    /*
     * Async-callback registration — bridge calls IOConnectCallAsyncStructMethod
     * with these selectors so the DEXT can save the OSAction* completion
     * handle and later call AsyncCompletion(action, status, scalars, count)
     * to deliver each new task descriptor.  Under Option A the asyncData[]
     * array carries the full SwiftISCSIDextTaskDescriptor / SwiftISCSIDextTaskMgmtDescriptor
     * — see SwiftISCSIDextTaskAsyncSlotCount below.
     */
    /*
     * Async-callback registration — bridge calls IOConnectCallAsyncStructMethod
     * with these selectors so the DEXT can save the OSAction* completion
     * handle and later call AsyncCompletion(action, status, scalars, count).
     *
     * Selector 11 (RegisterIoTaskCallback) and 12 (RegisterTaskMgmtCallback)
     * keep their original semantics during the ringbuf transition:
     * deliver task descriptors via asyncData[].  Step 5 of the ringbuf
     * cutover decommissions these in favour of submission-ring traffic.
     */
    kSwiftISCSIDextRegisterIoTaskCallback     = 11,
    kSwiftISCSIDextRegisterTaskMgmtCallback   = 12,

    /*
     * Wake selectors — bridge → DEXT zero-payload doorbells.
     *
     *   selector 13: bridge fires after enqueueing a completion onto
     *                the completion ring, IF it observed
     *                drainerRunning==0; tells the DEXT to start
     *                drainCompletionRing.
     *
     *   selector 14: bridge fires after dequeueing a submission entry
     *                (and at end-of-batch), so any DEXT-side producer
     *                that parked on scsiCmdWaitChan (because the
     *                submission ring was full at enqueue time) can
     *                wake and retry.  (Wired in step 5.)
     */
    kSwiftISCSIDextWakeCompletionDrainer      = 13,
    kSwiftISCSIDextWakeSubmissionProducers    = 14,

    /*
     * Backpressure-drained registration selectors (NEW with the
     * ringbuf architecture).  Bridge calls IOConnectCallAsyncStructMethod
     * to register an OSAction the DEXT fires after a drain — wakes
     * producer-side waiters that parked on full-queue.
     *
     *   selector 15: bridge registers the OSAction the DEXT fires
     *                AsyncCompletion on after draining the completion
     *                ring (wakes bridge-side producer waiters parked
     *                on m_completionProducerCv).
     *
     *   selector 16: bridge registers the OSAction the DEXT fires
     *                after dequeueing from the submission ring (wakes
     *                bridge-side waiters — currently unused since the
     *                bridge isn't a submission-ring producer; kept for
     *                API symmetry).
     */
    kSwiftISCSIDextRegisterCompletionDrainedAction = 15,
    kSwiftISCSIDextRegisterSubmissionDrainedAction = 16,

    /*
     * Diagnostic stats snapshot (selector 17).  Bridge calls
     * IOConnectCallStructMethod with output buffer sized to
     * SwiftISCSIDextVhbaStatsSnapshot.  Lock-free path: the handler
     * just performs atomic loads on the VHBA's ivars stats counters
     * and copies them into the output struct.  Safe to poll at the
     * UI refresh interval without affecting the I/O hot path.
     */
    kSwiftISCSIDextGetVhbaStats               = 17,

    /*
     * Selector 18: bridge registers an OSAction the DEXT fires after
     * ParallelTaskCompletion has returned for a SCSI task.  The single
     * async scalar is the DEXT taskTag.  The bridge uses this as the
     * ownership boundary for unmapping the per-task zero-copy IOMD:
     * data remains mapped until the Apple SCSI framework has accepted
     * the completion, but no payload is copied.
     */
    kSwiftISCSIDextRegisterTaskCompletedAction = 18,
    kSwiftISCSIDextSelectorCount               = 19
};

/* CopyClientMemoryForType type IDs */
enum SwiftISCSIDextMemoryType {
    /*
     * Per-task zero-copy data buffer, addressed by the FULL 32-bit taskTag.
     *
     * Bit 31 set → "this is a per-task data buffer; the low 31 bits are
     * the 32-bit taskTag the DEXT assigned in postTask()".
     *
     * The DEXT's CopyClientMemoryForType_Impl decodes:
     *
     *     if (type & 0x80000000) {
     *         uint32_t taskTag = (uint32_t)(type & 0x7FFFFFFFu);
     *         uint32_t slot    = taskTag % kSwiftISCSIDextMaxTotalTasks;
     *         // validate pendingTasks[slot].active && taskTag matches
     *     }
     *
     * This replaces the 2026-04-24 "kSwiftISCSIDextMemDataBufferBase + slot"
     * scheme.  The slot scheme had a desync window where a stale completion
     * for tag T1 (slot S) could be delivered after T1 completed and slot S
     * was reused for T2 — the bridge could then map S and write into T2's
     * buffer.  The full-tag scheme closes the race because T1's tag never
     * collides with T2's tag (32-bit space wraps in days at 24k IOPS), and
     * the DEXT-side validation atomically checks `taskTag == ivars->pendingTasks[slot].taskTag`
     * under stateLock.
     *
     * Bit 31 stays clear for the "named" memory types; we never used 0x80000000+
     * for anything else, so this is a one-time taxonomy commitment.  All types
     * with bit 31 clear are reserved for future named additions; today there
     * are no such types — Option A eliminates the three ring-buffer types.
     *
     * Memory type 0..3 are kept as REMOVED markers so legacy bridges get a
     * clear kIOReturnUnsupported instead of an unrelated default branch.
     */
    kSwiftISCSIDextMemPerTaskBase          = 0x80000000u,
    kSwiftISCSIDextMemPerTaskMask          = 0x7FFFFFFFu,

    /* Legacy shared-memory ring types — REMOVED 2026-04-25, reserved.
     * The DEXT returns kIOReturnUnsupported for any of these so older
     * bridges fail loudly. */
    kSwiftISCSIDextMemIoRingBuffer         = 0,   /* REMOVED */
    kSwiftISCSIDextMemDataBuffer           = 1,   /* REMOVED (was the old 64MB pool) */
    kSwiftISCSIDextMemTaskMgmtRingBuffer   = 2,   /* REMOVED */
    kSwiftISCSIDextMemCompletionRingBuffer = 3,   /* REMOVED (renamed to ...RingV2 below) */

    /*
     * Ring shared memory — fixed memoryType IDs for the two rings.
     * Each ring is an IOBufferMemoryDescriptor allocated by the DEXT
     * at UserInitializeController time, exposed to the bridge via
     * CopyClientMemoryForType_Impl returning the IOMD for the
     * matching memoryType.
     *
     *   memoryType = 4: submission ring (DEXT → bridge).  DEXT
     *                   writes SwiftISCSIDextSubmissionEntry; bridge
     *                   reads.  Header: SwiftISCSIDextRingHeader.
     *
     *   memoryType = 5: completion ring (bridge → DEXT).  Bridge
     *                   writes SwiftISCSIDextCompletionEntry; DEXT
     *                   reads.  Header: SwiftISCSIDextRingHeader.
     *
     * The 0x80000000-bit per-task data-buffer scheme above stays
     * — those IDs ARE used and live in a different numeric range.
     */
    kSwiftISCSIDextMemSubmissionRing       = 4,
    kSwiftISCSIDextMemCompletionRing       = 5,
};

/* ------------------------------------------------------------------ */
/*  Data direction                                                     */
/* ------------------------------------------------------------------ */

enum SwiftISCSIDextDataDirection {
    kSwiftISCSIDextDataNone    = 0,
    kSwiftISCSIDextDataRead    = 1,   /* Target -> Initiator (data-in)  */
    kSwiftISCSIDextDataWrite   = 2,   /* Initiator -> Target (data-out) */
};

/*
 * Apple SCSI transfer direction constants (kSCSIDataTransfer_*) are
 * defined in the DriverKit SDK's SCSITask.h, which the DEXT includes
 * transitively via IOUserSCSIParallelInterfaceController.h.
 *
 * The Qt app does NOT use these constants — it uses our
 * SwiftISCSIDextDataDirection enum (kSwiftISCSIDextDataRead/Write/None).
 * The DEXT maps Apple's direction constants to ours in
 * UserProcessParallelTask_Impl.
 *
 * Reference values (from SCSITask.h):
 *   kSCSIDataTransfer_NoDataTransfer            = 0x00
 *   kSCSIDataTransfer_FromInitiatorToTarget      = 0x01  (WRITE)
 *   kSCSIDataTransfer_FromTargetToInitiator      = 0x02  (READ)
 */

/* ------------------------------------------------------------------ */
/*  Task status codes (SAM standard)                                   */
/* ------------------------------------------------------------------ */

enum SwiftISCSIDextTaskResult {
    kSwiftISCSIDextTaskGood            = 0x00,
    kSwiftISCSIDextTaskCheckCondition  = 0x02,
    kSwiftISCSIDextTaskBusy            = 0x08,
    kSwiftISCSIDextTaskFailed          = 0xFF,
};

/* ------------------------------------------------------------------ */
/*  Structures                                                         */
/* ------------------------------------------------------------------ */

/*
 * CreateTarget input: app tells DEXT to add a SCSI target to the HBA.
 *
 * Layout note: the IQN tail is intentionally at the end of the struct so
 * older bridges that zero-initialise the struct and don't touch iqn still
 * produce a valid (empty-IQN) payload — the DEXT treats an empty first
 * byte as "IQN unknown" and simply skips the IORegistry publication.
 */
typedef struct {
    uint32_t    targetId;
    char        vendorId[kSwiftISCSIDextVendorIdLength];
    char        productId[kSwiftISCSIDextProductIdLength];
    uint64_t    capacityBlocks;
    uint32_t    blockSize;
    uint8_t     deviceType;
    uint8_t     removable;
    uint8_t     readOnly;
    uint8_t     reserved;
    char        iqn[kSwiftISCSIDextMaxIQNLength];   /* NUL-terminated; empty = unknown */
} SwiftISCSIDextCreateTargetArgs;

/*
 * RemoveTarget input.
 */
typedef struct {
    uint32_t    targetId;
} SwiftISCSIDextRemoveTargetArgs;

/*
 * Task descriptor: the full payload the DEXT delivers to the bridge via
 * AsyncCompletion(ioTaskCallbackAction, status, scalars, count) under
 * Option A.  Carried across the kernel boundary as `asyncData[]` words —
 * see SwiftISCSIDextTaskAsyncSlotCount for the wire layout the bridge unpacks.
 *
 * Same fields the IO ring buffer used to carry; the wire transport changed,
 * the meaning did not.  `dataSlotIndex` is retained for source compatibility
 * but Option A does NOT use it for buffer mapping (the bridge maps via
 * `0x80000000 | taskTag` instead — see kSwiftISCSIDextMemPerTaskBase).
 */
typedef struct {
    uint32_t    taskTag;
    uint32_t    targetId;
    uint64_t    lun;
    uint8_t     cdb[kSwiftISCSIDextMaxCDBLength];
    uint8_t     cdbLength;
    uint8_t     dataDirection;      /* SwiftISCSIDextDataDirection */
    uint8_t     reserved[2];
    uint32_t    transferLength;     /* Expected data transfer bytes */
    uint32_t    dataSlotIndex;      /* Vestigial; bridge maps by taskTag instead */
    uint32_t    timeoutMs;          /* Timeout in milliseconds (from fTimeoutInMilliSec) */
} SwiftISCSIDextTaskDescriptor;

/*
 * Number of uint64_t scalars used to carry SwiftISCSIDextTaskDescriptor across
 * AsyncCompletion under Option A.  Wire layout (DEXT pack ↔ bridge unpack):
 *
 *   asyncData[0] = (uint64_t)taskTag     | ((uint64_t)targetId      << 32)
 *   asyncData[1] = lun                                                   (full 64-bit)
 *   asyncData[2] = (uint64_t)transferLength | ((uint64_t)timeoutMs << 32)
 *   asyncData[3] = (uint64_t)cdbLength   | ((uint64_t)dataDirection << 8)
 *   asyncData[4] = bytes  0..7  of cdb (little-endian on Apple Silicon)
 *   asyncData[5] = bytes  8..15 of cdb
 *
 * Total 6 scalars × 8 B = 48 B — exactly sizeof(SwiftISCSIDextTaskDescriptor) minus the
 * vestigial `dataSlotIndex` and `reserved[2]` (which the bridge does not consume
 * under Option A).  Comfortably below the IOKit async-arg ceiling (16 scalars).
 */
enum { kSwiftISCSIDextTaskAsyncSlotCount = 6 };

/*
 * Task completion: bridge sends this back to the DEXT via the synchronous
 * IOConnectCallStructMethod(kSwiftISCSIDextCompleteScsiCmd) selector under
 * Option A.  The DEXT validates the full 32-bit taskTag against
 * pendingTasks[taskTag % kSwiftISCSIDextMaxTotalTasks].taskTag under stateLock.
 */
typedef struct {
    uint32_t    taskTag;
    uint8_t     scsiStatus;         /* SwiftISCSIDextTaskResult */
    uint8_t     senseLength;
    uint8_t     reserved[2];
    uint8_t     sense[kSwiftISCSIDextMaxSenseLength];
    uint32_t    actualTransferLength;
} SwiftISCSIDextTaskCompletion;

/*
 * Data transfer args (legacy GetTaskWriteData / SetTaskReadData).  Kept
 * for selector ABI; Option A handlers are no-ops returning kIOReturnSuccess.
 */
typedef struct {
    uint32_t    taskTag;
    uint32_t    dataLength;
} SwiftISCSIDextTaskDataArgs;

/* ------------------------------------------------------------------ */
/*  Task management                                                    */
/* ------------------------------------------------------------------ */

enum SwiftISCSIDextTaskMgmtFunction {
    kSwiftISCSIDextTaskMgmtAbortTask       = 0x01,
    kSwiftISCSIDextTaskMgmtAbortTaskSet    = 0x02,
    kSwiftISCSIDextTaskMgmtClearACA        = 0x03,
    kSwiftISCSIDextTaskMgmtClearTaskSet    = 0x04,
    kSwiftISCSIDextTaskMgmtLUNReset        = 0x05,
    kSwiftISCSIDextTaskMgmtTargetReset     = 0x06,
};

/*
 * Task management descriptor: DEXT delivers this to the bridge via
 * AsyncCompletion(taskMgmtCallbackAction, ...) under Option A.  Wire layout:
 *
 *   asyncData[0] = (uint64_t)mgmtTag    | ((uint64_t)targetId   << 32)
 *   asyncData[1] = lun
 *   asyncData[2] = (uint64_t)function   | ((uint64_t)refTaskTag << 32)
 *
 * Total 3 scalars × 8 B = 24 B — same as sizeof(SwiftISCSIDextTaskMgmtDescriptor).
 */
typedef struct {
    uint32_t    mgmtTag;
    uint32_t    targetId;
    uint64_t    lun;
    uint8_t     function;       /* SwiftISCSIDextTaskMgmtFunction */
    uint8_t     reserved[3];
    uint32_t    refTaskTag;     /* For AbortTask: tag of task to abort */
} SwiftISCSIDextTaskMgmtDescriptor;

enum { kSwiftISCSIDextTaskMgmtAsyncSlotCount = 3 };

/*
 * Task management completion: bridge sends back to DEXT.
 */
typedef struct {
    uint32_t    mgmtTag;
    uint8_t     response;       /* SAM task management response */
    uint8_t     reserved[3];
} SwiftISCSIDextTaskMgmtCompletion;

/*
 * VHBA stats snapshot — the output struct of the kSwiftISCSIDextGetVhbaStats
 * selector.  The DEXT's User Client copies atomic counter values from
 * the VHBA's global stats block into this buffer; the bridge polls it
 * from the Settings UI driver-section refresh path.  Lock-free on both
 * sides — DEXT does std::atomic loads, bridge does plain struct copy.
 *
 * `version` is set-once to kSwiftISCSIDextVhbaStatsSnapshotVersion1 and
 * lets future fields evolve without breaking older bridges (a bridge
 * built against version 1 reads only the first version-1 fields and
 * ignores any tail bytes the DEXT writes).
 *
 * Bridge-side struct layout MUST match DEXT-side; if you add fields,
 * BUMP the version number AND keep the existing fields' offsets stable.
 */
#define kSwiftISCSIDextVhbaStatsSnapshotVersion1   1u

typedef struct SwiftISCSIDextVhbaStatsSnapshot {
    uint32_t    version;                    /* set-once at allocation */
    uint32_t    submissionRingCapacity;     /* set-once on init */
    uint32_t    completionRingCapacity;     /* set-once on init */
    uint32_t    targetCount;                /* live: active targets */

    /* SCSI counters */
    uint64_t    scsiFromFramework;          /* monotonic */
    uint64_t    scsiCompleted;              /* monotonic */
    uint64_t    scsiRejected;               /* monotonic */
    uint64_t    scsiDropped;                /* monotonic */
    uint32_t    scsiPending;                /* live gauge */

    /* Task-management counters */
    uint64_t    mgmtFromFramework;          /* monotonic */
    uint64_t    mgmtCompleted;              /* monotonic */
    uint32_t    mgmtPending;                /* live gauge */

    /* Submission ring counters (snapshot from header — same as the
     * memory-mapped header but bundled here so the bridge can avoid
     * holding any mapping lock just to display stats). */
    uint32_t    submissionHead;
    uint32_t    submissionTail;
    uint32_t    submissionDrainerRunning;
    uint32_t    submissionWaitersWaiting;
    uint32_t    submissionProducerEpoch;

    /* Completion ring counters (snapshot from header). */
    uint32_t    completionHead;
    uint32_t    completionTail;
    uint32_t    completionDrainerRunning;
    uint32_t    completionWaitersWaiting;
    uint32_t    completionProducerEpoch;

    uint32_t    reserved[8];                /* pad for future fields */
} SwiftISCSIDextVhbaStatsSnapshot;

/*
 * 2026-04-26 refactor — SwiftISCSIDextTargetInfo (the previous DEXT-internal
 * per-target metadata struct) is REMOVED.  Per-target state, lock, and
 * pending queues now live on SwiftISCSIDextTarget in the DEXT-internal
 * header SwiftISCSIDextInternal.h.  SwiftISCSIDextTarget is NOT shared with
 * the bridge — it carries C++ types (std::atomic, std::unordered_map,
 * std::unique_ptr, IOLock*) that the userspace bridge cannot consume.
 */

/* ------------------------------------------------------------------ */
/*  Submission / completion rings                                      */
/* ------------------------------------------------------------------ */

/*
 * SwiftISCSIDextSubmissionEntry — DEXT → bridge submission descriptor.
 *
 * One ring carries both SCSI cmds and task-mgmt requests.  The
 * `entryType` byte discriminates: 0 = SCSI, 1 = task management.
 * Ignored fields are zero-padded.
 *
 * NO I/O DATA payload here.  The READ/WRITE bytes the SCSI
 * framework wants transferred stay on the per-task IOMemoryDescriptor
 * the framework hands the DEXT in UserGetDataBuffer; the bridge
 * maps that IOMD on demand at completion time and the kernel
 * releases it once the cmd's pending-map entry is erased.
 *
 * Wire-fixed-size; 1-byte packed; safe to memcpy.
 */
enum SwiftISCSIDextSubmissionType {
    kSwiftISCSIDextSubmissionScsi  = 0,
    kSwiftISCSIDextSubmissionMgmt  = 1,
};

typedef struct SwiftISCSIDextSubmissionEntry {
    uint8_t     entryType;          /* SwiftISCSIDextSubmissionType */
    uint8_t     dataDirection;      /* SwiftISCSIDextDataDirection (SCSI only) */
    uint8_t     cdbLength;          /* SCSI only */
    uint8_t     mgmtFunction;       /* SwiftISCSIDextTaskMgmtFunction (mgmt only) */
    uint32_t    taskTag;            /* SCSI: encoded (targetId<<24)|counter; mgmt: mgmtTag */
    uint32_t    targetId;
    uint32_t    transferLength;     /* SCSI only */
    uint64_t    lun;
    uint32_t    timeoutMs;          /* SCSI only */
    uint32_t    refTaskTag;         /* mgmt: tag of task to abort, etc. */
    uint8_t     cdb[kSwiftISCSIDextMaxCDBLength]; /* SCSI only */
} SwiftISCSIDextSubmissionEntry;

/*
 * SwiftISCSIDextCompletionEntry — bridge → DEXT completion descriptor.
 * Wire-identical to SwiftISCSIDextTaskCompletion (the existing struct
 * the synchronous IOConnectCallStructMethod path uses); bridge writes
 * directly into the ring instead of issuing a per-completion MIG.
 */
typedef SwiftISCSIDextTaskCompletion SwiftISCSIDextCompletionEntry;

/*
 * Ring header — 64 B aligned, lives at the start of each shared
 * IOBufferMemoryDescriptor.  Entries follow at offset
 * sizeof(SwiftISCSIDextRingHeader), ROUNDED UP to entryStride to
 * keep entries cache-line-aligned in the array.
 *
 * Layout invariants:
 *   - entryCount and entryBytes are write-once at allocation by
 *     the DEXT; both sides treat them as constants thereafter.
 *   - head: producer-write, consumer-read.  Modulo arithmetic
 *     against entryCount.  Stored as the absolute monotonic
 *     producer counter so head==tail is the unambiguous empty
 *     condition (and (head - tail) == entryCount is full).
 *   - tail: consumer-write, producer-read.  Same monotonic
 *     counter convention.
 *   - drainerRunning: 0/1.  Consumer sets 1 on entry to drain,
 *     0 on exit.  Producer fires the wake selector ONLY if it
 *     observes drainerRunning==0 after its enqueue — coalesces
 *     the doorbell to ~0 mach calls under sustained load.
 *   - producerEpoch: incremented per enqueue.  Consumer captures
 *     value at start of drain and re-checks after clearing
 *     drainerRunning to close the wake race.
 *   - waitersWaiting: producer-side count of threads parked on
 *     the producer wait condition (full-queue backpressure).
 *     Consumer fires the producer-wake selector ONLY if this is
 *     non-zero — coalesces the wake too.
 */
typedef struct SwiftISCSIDextRingHeader {
    uint32_t    entryCount;         /* set-once; e.g. 2048 */
    uint32_t    entryBytes;         /* set-once; sizeof(entry) */
    uint32_t    headerBytes;        /* set-once; offset to entries[0] */
    uint32_t    reserved0;
    uint32_t    head;               /* producer counter (atomic) */
    uint32_t    tail;               /* consumer counter (atomic) */
    uint32_t    drainerRunning;     /* 0/1 (atomic) */
    uint32_t    producerEpoch;      /* incremented per enqueue (atomic) */
    uint32_t    waitersWaiting;     /* producer waiters (atomic) */
    uint32_t    reserved1[7];       /* pad to 64 B */
} SwiftISCSIDextRingHeader;

#pragma pack(pop)

#endif /* SWIFTISCSI_DEXT_SHARED_TYPES_H */
