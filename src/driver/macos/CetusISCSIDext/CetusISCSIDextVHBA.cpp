/*
 * CetusISCSIDextVHBA.cpp
 *
 * DriverKit SCSI HBA — thin relay between the macOS SCSI framework and
 * the Qt initiator app's iSCSI session layer.
 *
 * Structure:
 *
 *   IVars are organised around the same three rules that govern
 *   CetusISCSIDextTarget / CetusISCSIDextUserClient:
 *
 *     1. ATOMIC STATE — a single std::atomic<uint32_t> controllerState
 *        with values {Stopped, Started, Draining}.  Replaces the old
 *        controllerStarted / currentPowerState bools.
 *
 *     2. ATOMIC REFCOUNT — std::atomic<uint32_t> refCnt for the VHBA
 *        object itself.  Currently incremented by attachUserClient
 *        and decremented by detachUserClient; the framework owns the
 *        object so the refcount is informational rather than
 *        controlling release.
 *
 *     3. LOCK GUARDS MUTATIONS — `IOLock *hbaLock` (allocated once at
 *        init, freed once at free) guards mutations of the
 *        targets[] slot array.  No spinlock; IOLock is DriverKit's
 *        sleeping-mutex primitive.  Every IOLockLock has its matching
 *        IOLockUnlock in the SAME function via ScopedIOLock RAII.
 *
 *   Targets are now stored as pointers to CetusISCSIDextTarget structs
 *   (declared in CetusISCSIDextInternal.h) — the per-target pending
 *   queues, per-target state machine, and per-target lock all live on
 *   the target struct.  The UC owns its target (1:1); the VHBA's
 *   targets[targetId] slot is a borrowed pointer cleared before the
 *   UC dies.
 *
 *   The old clients[64] / targetToClient[64] / nextClientId arrays
 *   are gone — each UC owns exactly one target via its `ownedTarget`
 *   ivar, and target lookup goes through targets[]->uc rather than
 *   targetToClient[].  attachUserClient/detachUserClient become
 *   bookkeeping for refCnt only.
 */

#include <stdio.h>
#include <string.h>
#include <os/log.h>

#include <atomic>
#include <time.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IODispatchQueue.h>
#include <DriverKit/IOMemoryMap.h>
#include <DriverKit/IOUserClient.h>
#include <DriverKit/OSDictionary.h>
#include <DriverKit/OSNumber.h>
#include <DriverKit/OSString.h>

#include "CetusISCSIDextVHBA.h"
#include "CetusISCSIDextUserClient.h"
#include "CetusISCSIDextSharedTypes.h"
#include "CetusISCSIDextInternal.h"

#define LOG_PREFIX "CetusISCSIDextVHBA: "

/*
 * SCSI opcode-to-name mapping for debug logging.  Inlined here because
 * the DriverKit SDK cannot include shared userspace headers.  The
 * verbose decode log block that was the sole call site is currently
 * #if 0'd; the function is kept compiled so the dead block can be
 * re-enabled without re-typing.
 */
__attribute__((unused))
static const char* scsiDextOpcodeName(uint8_t opcode)
{
    switch (opcode) {
    case 0x00: return "TEST_UNIT_READY";
    case 0x03: return "REQUEST_SENSE";
    case 0x04: return "FORMAT_UNIT";
    case 0x08: return "READ(6)";
    case 0x0A: return "WRITE(6)";
    case 0x12: return "INQUIRY";
    case 0x15: return "MODE_SELECT(6)";
    case 0x1A: return "MODE_SENSE(6)";
    case 0x1B: return "START_STOP_UNIT";
    case 0x1E: return "PREVENT_ALLOW_MEDIUM_REMOVAL";
    case 0x25: return "READ_CAPACITY(10)";
    case 0x28: return "READ(10)";
    case 0x2A: return "WRITE(10)";
    case 0x2F: return "VERIFY(10)";
    case 0x35: return "SYNCHRONIZE_CACHE(10)";
    case 0x43: return "READ_TOC";
    case 0x46: return "GET_CONFIGURATION";
    case 0x4A: return "GET_EVENT_STATUS_NOTIFICATION";
    case 0x5A: return "MODE_SENSE(10)";
    case 0x88: return "READ(16)";
    case 0x8A: return "WRITE(16)";
    case 0x9E: return "SERVICE_ACTION_IN(16)/READ_CAPACITY(16)";
    case 0xA0: return "REPORT_LUNS";
    case 0xA3: return "MAINTENANCE_IN";
    default:   return "UNKNOWN";
    }
}

static void
fireBridgeAsyncCompletion(IODispatchQueue *queue,
                          CetusISCSIDextUserClient *fireUC,
                          OSAction *action,
                          IOReturn result,
                          uint64_t scalar,
                          uint32_t scalarCount)
{
    if (!fireUC || !action) {
        if (action) action->release();
        if (fireUC) fireUC->release();
        return;
    }

    if (queue) {
        queue->DispatchAsync(^{
            uint64_t scalars[1] = { scalar };
            fireUC->AsyncCompletion(action, result, scalars, scalarCount);
            action->release();
            fireUC->release();
        });
        return;
    }

    uint64_t scalars[1] = { scalar };
    fireUC->AsyncCompletion(action, result, scalars, scalarCount);
    action->release();
    fireUC->release();
}

/*
 * IOKit / IOStorage property keys not exposed by the DriverKit SDK.
 */
#ifndef kIOPropertyVendorNameKey
#define kIOPropertyVendorNameKey                "Vendor Name"
#endif
#ifndef kIOPropertyProductNameKey
#define kIOPropertyProductNameKey               "Product Name"
#endif
#ifndef kIOPropertyProductRevisionLevelKey
#define kIOPropertyProductRevisionLevelKey      "Product Revision Level"
#endif
#ifndef kIOPropertyPortDescriptionKey
#define kIOPropertyPortDescriptionKey           "Port Description"
#endif
#ifndef kIOMaximumByteCountReadKey
#define kIOMaximumByteCountReadKey              "IOMaximumByteCountRead"
#endif
#ifndef kIOMaximumByteCountWriteKey
#define kIOMaximumByteCountWriteKey             "IOMaximumByteCountWrite"
#endif
#ifndef kIOMaximumSegmentCountReadKey
#define kIOMaximumSegmentCountReadKey           "IOMaximumSegmentCountRead"
#endif
#ifndef kIOMaximumSegmentCountWriteKey
#define kIOMaximumSegmentCountWriteKey          "IOMaximumSegmentCountWrite"
#endif
#ifndef kIOMaximumSegmentByteCountReadKey
#define kIOMaximumSegmentByteCountReadKey       "IOMaximumSegmentByteCountRead"
#endif
#ifndef kIOMaximumSegmentByteCountWriteKey
#define kIOMaximumSegmentByteCountWriteKey      "IOMaximumSegmentByteCountWrite"
#endif
#ifndef kIOMinimumSegmentAlignmentByteCountKey
#define kIOMinimumSegmentAlignmentByteCountKey  "IOMinimumSegmentAlignmentByteCount"
#endif
#ifndef kIOMaximumSegmentAddressableBitCountKey
#define kIOMaximumSegmentAddressableBitCountKey "IOMaximumSegmentAddressableBitCount"
#endif
#ifndef kIOPropertyProtocolCharacteristicsKey
#define kIOPropertyProtocolCharacteristicsKey    "Protocol Characteristics"
#endif
#ifndef kIOPropertyPhysicalInterconnectTypeKey
#define kIOPropertyPhysicalInterconnectTypeKey   "Physical Interconnect Type"
#endif
#ifndef kIOPropertyPhysicalInterconnectLocationKey
#define kIOPropertyPhysicalInterconnectLocationKey "Physical Interconnect Location"
#endif

/* ------------------------------------------------------------------ */
/*  IVars                                                              */
/* ------------------------------------------------------------------ */

/*
 * See CetusISCSIDextInternal.h
 * "No locks — single-work-queue serialisation" for the architecture.
 *
 * Field classes:
 *
 *   1. Queues (set-once at lifecycle, released in free()):
 *        workQueue       — the canonical serialiser.  Set in Start()
 *                          to GetWorkQueue() (the IOService default
 *                          queue).  ALL state-mutating work runs on
 *                          this queue.  No retain — borrowed from
 *                          the IOService.
 *        auxiliaryQueue  — framework-required AuxiliaryQueue (forced
 *                          by QUEUENAME(AuxiliaryQueue) annotations
 *                          in IOUserSCSIParallelInterfaceController.iig).
 *                          The framework dispatches UserCreateTargetForID
 *                          to this; our handler immediately
 *                          DispatchSyncs onto workQueue.
 *        interruptQueue  — dedicated serial queue for
 *                          ParallelTaskCompletion + IOMD release ONLY.
 *                          Required because the framework's
 *                          CompleteParallelTask synchronously upcalls
 *                          into the upper SCSI layer which can re-issue
 *                          UserProcessParallelTask onto workQueue —
 *                          if we ran ParallelTaskCompletion on workQueue
 *                          we'd deadlock the head-of-line.
 *
 *   2. Lifecycle (atomic):
 *        controllerState, refCnt, nextUniqueTaskID
 *
 *   3. Serial state — no lock; protected by workQueue serialisation:
 *        targets[], primaryUC, drained-action OSActions, ring fields
 *
 * Pre-refactor fields removed:
 *   - hbaLock, scsiCmdWaitLock        → no locks; workQueue serialises
 *   - ringQueue                        → drainCompletionRing runs on workQueue
 *   - notificationQueue                → AsyncCompletion fires inline /
 *                                        DispatchAsync onto workQueue
 */
struct CetusISCSIDextVHBA_IVars {
    /* The canonical serialiser.  Obtained in Start() via
     * CopyDispatchQueue(kIOServiceDefaultQueueName, &workQueue) —
     * RETAINED pointer per DriverKit/IOService.iig:189; released
     * in free() via OSSafeReleaseNULL. */
    IODispatchQueue            *workQueue = nullptr;
    /* Framework-required AuxiliaryQueue (set via SetDispatchQueue).
     * Allocated in UserInitializeController, released in free(). */
    IODispatchQueue            *auxiliaryQueue = nullptr;
    /* Dedicated serial queue for ParallelTaskCompletion synchronous-upcall
     * guard; allocated in UserInitializeController, released in free(). */
    IODispatchQueue            *interruptQueue = nullptr;

    /* ----- Lifecycle (all atomic) ----- */
    std::atomic<uint32_t>       controllerState{CetusISCSIDextVHBAState_Stopped};
    std::atomic<uint32_t>       refCnt{0};
    std::atomic<uint32_t>       nextUniqueTaskID{1};

    /*
     * Per-target slot.  Pointer is non-null iff the slot is occupied
     * by a target whose lifetime is bounded by its owning UC.
     *
     * No lock — all slot mutations (userCreateTarget, userRemoveTarget,
     * detachOrphanedTarget) and reads (UserProcessParallelTask) run on
     * workQueue, which is serial.  targetTryRetain (CAS on
     * target->state==Started + target->refCnt++) is still used at I/O
     * paths to extend the target's lifetime past whatever block reads
     * the slot, but it does not need a lock either.
     */
    CetusISCSIDextTarget          *targets[kCetusISCSIDextMaxTargets] = {};

    /* ------------------------------------------------------------------ */
    /*  Submission / completion rings                                     */
    /* ------------------------------------------------------------------ */
    /*
     * Two GLOBAL rings, one per direction.  Allocated in
     * UserInitializeController_Impl and freed in free().  Carry
     * METADATA descriptors only — never I/O payload.
     *
     * Submission ring (DEXT → bridge):
     *   submissionRingBuf  : IOBufferMemoryDescriptor backing memory
     *   submissionRingMap  : DEXT-side IOMemoryMap; the bridge maps
     *                        the same IOMD via
     *                        IOConnectMapMemory64(memoryType =
     *                        kCetusISCSIDextMemSubmissionRing).
     *   submissionHdr      : header pointer = submissionRingMap->
     *                        GetAddress() + offset 0
     *   submissionEntries  : entry array pointer = submissionRingMap
     *                        ->GetAddress() + sizeof(header) (rounded)
     *
     * Completion ring (bridge → DEXT): symmetric.
     *
     * Backpressure (post single-work-queue refactor):
     *   The drainCompletionRing handler now runs on workQueue
     *   (the IOService default queue).  No dedicated ringQueue.
     *   submitToRing's IOSleep-poll backpressure runs on workQueue
     *   too; producers and consumers serialise naturally.
     *
     * Async-callback OSAction handles for backpressure wakes
     * (registered by the bridge via the two register selectors):
     *   submissionDrainedAction : DEXT fires after dequeueing from
     *                             the submission ring to tell the
     *                             bridge "you may resume; we have
     *                             slots free now".  The submission
     *                             producer is the DEXT itself, so
     *                             the bridge would only ever wait
     *                             on this if it implemented its own
     *                             submission flow into the DEXT —
     *                             retained for ABI symmetry but
     *                             unused in the current direction.
     *   completionDrainedAction : DEXT fires after dequeueing from
     *                             the completion ring to wake bridge
     *                             producer(s) parked on full queue.
     */
    IOBufferMemoryDescriptor   *submissionRingBuf      = nullptr;
    IOMemoryMap                *submissionRingMap      = nullptr;
    CetusISCSIDextRingHeader      *submissionHdr          = nullptr;
    CetusISCSIDextSubmissionEntry *submissionEntries      = nullptr;

    IOBufferMemoryDescriptor   *completionRingBuf      = nullptr;
    IOMemoryMap                *completionRingMap      = nullptr;
    CetusISCSIDextRingHeader      *completionHdr          = nullptr;
    CetusISCSIDextCompletionEntry *completionEntries      = nullptr;

    /* No ringQueue, no scsiCmdWaitLock — see "No locks — single-work-
     * queue serialisation" in CetusISCSIDextInternal.h.  drainCompletionRing
     * runs on workQueue; submitToRing's bounded IOSleep-poll loop runs
     * on workQueue (a sleeping producer doesn't deadlock the consumer
     * because the consumer is the bridge, not the DEXT). */
    uint32_t                    scsiCmdWaitChan        = 0;

    OSAction                   *submissionDrainedAction = nullptr;
    OSAction                   *completionDrainedAction = nullptr;
    OSAction                   *taskCompletedAction     = nullptr;

    /*
     * The UC that registered the drained-actions above.  Stored
     * with retain so VHBA can route AsyncCompletion calls through
     * it (AsyncCompletion is an IOUserClient method; VHBA, an
     * IOUserSCSIParallelInterfaceController, doesn't have it).
     * Mutated by setCompletionDrainedAction / setSubmissionDrainedAction
     * on workQueue; replaced if a later registration arrives.
     * Released in free().
     */
    CetusISCSIDextUserClient      *primaryUC = nullptr;

    /* ------------------------------------------------------------------ */
    /*  Bundled-task defensive state                                       */
    /* ------------------------------------------------------------------ */
    /*
     * We OPT OUT of bundled mode (UserMapBundledParallelTaskCommandAnd-
     * ResponseBuffers returns a failure code), but we still RETAIN and
     * MAP the framework-provided shared command/response buffers so the
     * defensive UserProcessBundledParallelTasks handler can populate
     * proper DeliveryFailure responses and hand slot ownership back if
     * the closed kernel glue ever routes tasks to the bundled entry
     * point regardless of the opt-out.
     *
     * A handler that completes ZERO slots leaves every task routed there
     * framework-outstanding forever; the issuing kernel thread
     * sleeps in buf_biowait and system I/O wedges with both rings empty.
     *
     * DTS note (forums thread 806670): an IOMemoryMap does NOT keep its
     * descriptor alive — the descriptors must stay retained for as long
     * as the maps are held.  All four released in free() (map before
     * buf, mirroring the ring teardown order).
     */
    IOBufferMemoryDescriptor   *bundledCmdBuf = nullptr;
    IOBufferMemoryDescriptor   *bundledRspBuf = nullptr;
    IOMemoryMap                *bundledCmdMap = nullptr;
    IOMemoryMap                *bundledRspMap = nullptr;
    uint64_t                    bundledCmdLen = 0;
    uint64_t                    bundledRspLen = 0;

    /*
     * Task management requests from the kernel waiting for the app's
     * answer (see forwardTaskMgmt).  The waiter runs on workQueue; the
     * answer is posted by noteTaskMgmtResponse from the user client's
     * own thread, without going through workQueue.
     */
    struct TaskMgmtWait {
        std::atomic<uint32_t> mgmtTag{0};       /* 0 = slot free */
        std::atomic<int32_t>  response{-1};     /* -1 = no answer yet */
    };
    TaskMgmtWait                taskMgmtWaits[8];
    std::atomic<uint32_t>       nextMgmtTag{1};

    /* ------------------------------------------------------------------ */
    /*  Split segment-count contract                                       */
    /* ------------------------------------------------------------------ */
    /*
     * See the comment above updateSegmentContract().  All four fields
     * are read and written on workQueue only (UserProcessParallelTask,
     * userRemoveTarget, UserReportHBAConstraints) — no lock.
     *
     *   probingLunMask[t]  bit (lun & 63) set while that LUN's storage
     *                      stack may still be starting
     *   probingSinceNs[t]  time of the target's last INQUIRY /
     *                      READ CAPACITY (probe-window start)
     *   probingLunCount    total bits set across all targets
     *   publishedSegCount  IOMaximumSegmentCountRead/Write currently
     *                      on the controller (0 = not published yet)
     */
    uint64_t                    probingLunMask[kCetusISCSIDextMaxTargets] = {};
    uint64_t                    probingSinceNs[kCetusISCSIDextMaxTargets] = {};
    uint32_t                    probingLunCount = 0;
    uint64_t                    publishedSegCount = 0;

    /* ------------------------------------------------------------------ */
    /*  VHBA Stats (atomic, lock-free) — diagnostic counters               */
    /* ------------------------------------------------------------------ */
    /*
     * Single global stats block held in VHBA ivars.  Every counter is
     * std::atomic so update sites do not contend a lock with the I/O
     * hot path.  The User Client exposes a snapshot via the
     * kCetusISCSIDextGetVhbaStats selector (see CetusISCSIDextUserClient.cpp);
     * the bridge polls it from the Settings UI driver section.
     *
     * Counter semantics (all monotonic except *Pending which are live
     * gauges):
     *
     *   scsiFromFramework : UserProcessParallelTask_Impl entry count.
     *                       Incremented BEFORE any reject decision, so
     *                       this is the raw rate of SCSI tasks the
     *                       framework is feeding the dext.
     *   scsiCompleted     : completeParallelTask call count (successful
     *                       ParallelTaskCompletion delivery).
     *   scsiRejected      : failParallelTask call count — every reject
     *                       site (target unavailable, UserGetDataBuffer
     *                       failed, GetLength==0, enqueueTask failed,
     *                       not-ready, etc.).
     *   scsiPending       : LIVE gauge of pendingScsiCmds aggregate
     *                       across all targets.  ++ on postTask emplace
     *                       success, -- on completeTaskFromApp /
     *                       drainPendingTasks erase.
     *   scsiDropped       : drainCompletionRing entries dropped because
     *                       the target/UC was already torn down.
     *   mgmtFromFramework : UserAbortTaskRequest etc. entry count.
     *   mgmtCompleted     : mgmt completion count.
     *   mgmtPending       : LIVE gauge of pendingMgmtCmds aggregate.
     *   targetCount       : LIVE gauge of active targets across the
     *                       targets[] slot array.
     *   submissionRingCap : set-once capacity of submission ring.
     *   completionRingCap : set-once capacity of completion ring.
     */
    struct VhbaStats {
        std::atomic<uint64_t> scsiFromFramework{0};
        std::atomic<uint64_t> scsiCompleted{0};
        std::atomic<uint64_t> scsiRejected{0};
        std::atomic<uint64_t> scsiDropped{0};
        std::atomic<uint64_t> mgmtFromFramework{0};
        std::atomic<uint64_t> mgmtCompleted{0};
        std::atomic<uint32_t> scsiPending{0};
        std::atomic<uint32_t> mgmtPending{0};
        std::atomic<uint32_t> targetCount{0};
        std::atomic<uint32_t> submissionRingCap{0};
        std::atomic<uint32_t> completionRingCap{0};
    };
    VhbaStats stats;
};

/* ------------------------------------------------------------------ */
/*  Singleton — used by UserClient to reach the HBA instance           */
/* ------------------------------------------------------------------ */

static CetusISCSIDextVHBA *g_sharedHBA = nullptr;

CetusISCSIDextVHBA *
CetusISCSIDextVHBA::sharedInstance()
{
    return g_sharedHBA;
}

/* ------------------------------------------------------------------ */
/*  IOService lifecycle                                                */
/* ------------------------------------------------------------------ */

bool
CetusISCSIDextVHBA::init()
{
    if (!super::init()) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "init — super::init() FAILED");
        return false;
    }

    ivars = IONewZero(CetusISCSIDextVHBA_IVars, 1);
    if (!ivars) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "init — IONewZero FAILED (out of memory)");
        return false;
    }
    /* Run the C++ default constructor on the zero-initialised memory so
     * std::atomic<uint32_t> members and the targets[] array get their
     * proper initial state. */
    new (ivars) CetusISCSIDextVHBA_IVars();

    /* No locks to allocate — see CetusISCSIDextInternal.h "No locks —
     * single-work-queue serialisation".  workQueue is set in Start()
     * (it's GetWorkQueue() which only becomes valid after super::Start). */
    return true;
}

void
CetusISCSIDextVHBA::free()
{
    if (ivars) {
        /* Diagnostic: count slots still occupied at free time. */
        uint32_t activeTargets = 0;
        for (uint32_t i = 0; i < kCetusISCSIDextMaxTargets; i++) {
            if (ivars->targets[i] != nullptr) activeTargets++;
        }
        if (activeTargets > 0) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — WARNING: %u targets "
                   "still occupy slots (UCs leaked their owned target)",
                   activeTargets);
        }

        /*
         * Ring teardown ORDER:
         *
         *   1. Release drained-action OSActions + primaryUC.  Any
         *      notification already queued owns its own retained action
         *      and UC snapshot.
         *   2. Release the DEXT-side IOMemoryMap for each ring.  The
         *      map holds a retain on the IOBufferMemoryDescriptor; it
         *      releases that retain on its own release.
         *   3. Release the IOBufferMemoryDescriptor itself.  By this
         *      point the only remaining retains on the IOMD are those
         *      held by bridge-side IOConnectMapMemory64 mappings —
         *      the kernel keeps the underlying memory alive for the
         *      bridge until it calls IOConnectUnmapMemory64 (typically
         *      on its own disconnect path).
         *   4. Release the ring/notification dispatch queues.  After
         *      this, no new drainCompletionRing or bridge notification
         *      work can run.
         *
         * The order matters: releasing the map BEFORE the IOMD
         * ensures the DEXT-side mapping is gone before the IOMD's
         * underlying physical pages can be reclaimed.  Releasing
         * actions/UCs first drops the registered references while any
         * already-queued notification remains independently retained.
         */
        if (ivars->submissionDrainedAction) {
            OSSafeReleaseNULL(ivars->submissionDrainedAction);
        }
        if (ivars->completionDrainedAction) {
            OSSafeReleaseNULL(ivars->completionDrainedAction);
        }
        if (ivars->taskCompletedAction) {
            OSSafeReleaseNULL(ivars->taskCompletedAction);
        }
        if (ivars->primaryUC) {
            OSSafeReleaseNULL(ivars->primaryUC);
        }
        if (ivars->submissionRingMap) {
            OSSafeReleaseNULL(ivars->submissionRingMap);
            ivars->submissionHdr     = nullptr;
            ivars->submissionEntries = nullptr;
        }
        if (ivars->submissionRingBuf) {
            OSSafeReleaseNULL(ivars->submissionRingBuf);
        }
        if (ivars->completionRingMap) {
            OSSafeReleaseNULL(ivars->completionRingMap);
            ivars->completionHdr     = nullptr;
            ivars->completionEntries = nullptr;
        }
        if (ivars->completionRingBuf) {
            OSSafeReleaseNULL(ivars->completionRingBuf);
        }
        /* Bundled-task defensive mappings: map before
         * buf, same order rationale as the ring teardown above.  The
         * buf retains were taken in UserMapBundledParallelTaskCommand-
         * AndResponseBuffers_Impl. */
        if (ivars->bundledCmdMap) {
            OSSafeReleaseNULL(ivars->bundledCmdMap);
        }
        if (ivars->bundledCmdBuf) {
            OSSafeReleaseNULL(ivars->bundledCmdBuf);
        }
        if (ivars->bundledRspMap) {
            OSSafeReleaseNULL(ivars->bundledRspMap);
        }
        if (ivars->bundledRspBuf) {
            OSSafeReleaseNULL(ivars->bundledRspBuf);
        }
        /* No ringQueue, notificationQueue, hbaLock, scsiCmdWaitLock —
         * the single-work-queue refactor removed all of these.  See
         * CetusISCSIDextInternal.h "No locks — single-work-queue
         * serialisation". */

        if (ivars->interruptQueue) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — releasing interrupt queue");
            OSSafeReleaseNULL(ivars->interruptQueue);
        }
        if (ivars->auxiliaryQueue) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — releasing auxiliary queue");
            OSSafeReleaseNULL(ivars->auxiliaryQueue);
        }

        /* workQueue was obtained via CopyDispatchQueue (returns a
         * retained pointer per DriverKit/IOService.iig:189) — release
         * the matching +1 retain. */
        if (ivars->workQueue) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — releasing workQueue");
            OSSafeReleaseNULL(ivars->workQueue);
        }

        ivars->~CetusISCSIDextVHBA_IVars();
        IOSafeDeleteNULL(ivars, CetusISCSIDextVHBA_IVars, 1);
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — IVars deallocated");
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — calling super::free()");
    super::free();
}

kern_return_t
CetusISCSIDextVHBA::Start_Impl(IOService * provider)
{
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — super::Start FAILED: 0x%x", ret);
        Stop(provider, SUPERDISPATCH);
        return ret;
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — super::Start succeeded");

    /*
     * Capture the IOService default queue as our canonical work queue.
     *
     * Apple's SimpleAudioDriver sample uses GetWorkQueue() (defined
     * by AudioDriverKit's IOUserAudioDriver), but generic DriverKit
     * does NOT expose that helper.  The DriverKit-public API is
     * IOService::CopyDispatchQueue(kIOServiceDefaultQueueName, &queue)
     * — see DriverKit/IOService.iig:192-195.  CopyDispatchQueue
     * returns a RETAINED pointer that the caller must release in
     * free().
     *
     * Only valid AFTER super::Start succeeds — the default queue is
     * created by IOService::init() per
     * DriverKit/IOService.iig:197-205.
     *
     * From this point on EVERY state-mutating method on the DEXT runs
     * on this queue.  Methods invoked on a different queue (e.g., UC's
     * ExternalMethod / CopyClientMemoryForType on the UC's default
     * queue) MUST DispatchSync onto workQueue at the entry point.
     * See CetusISCSIDextInternal.h "No locks — single-work-queue
     * serialisation" for the architecture.
     */
    if (ivars) {
        ret = CopyDispatchQueue(kIOServiceDefaultQueueName, &ivars->workQueue);
        if (ret != kIOReturnSuccess || !ivars->workQueue) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — "
                   "CopyDispatchQueue(Default) FAILED: 0x%x", ret);
            Stop(provider, SUPERDISPATCH);
            return ret == kIOReturnSuccess ? kIOReturnInvalid : ret;
        }
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — "
               "workQueue captured via CopyDispatchQueue(Default) (%p)",
               ivars->workQueue);
    }

    /* Singleton — must be set before RegisterService so an arriving UC
     * can resolve the parent HBA pointer immediately. */
    g_sharedHBA = this;
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — singleton published");

    ret = RegisterService();
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — RegisterService FAILED: 0x%x", ret);
        Stop(provider, SUPERDISPATCH);
        return ret;
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — RegisterService succeeded");

    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::Stop_Impl(IOService * provider)
{
    if (g_sharedHBA == this) {
        g_sharedHBA = nullptr;
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Stop_Impl — singleton cleared");
    }

    if (ivars) {
        /*
         * Drain in-flight I/O before
         * returning to the framework.  Stop_Impl is the framework's
         * "controller is going away" signal.  By the time we return,
         * the framework expects no more upcalls (ParallelTaskCompletion
         * etc.) from this DEXT; any cmd still in a target's pending
         * map at this moment must be completed (with DeliveryFailure).
         *
         * Order:
         *   1. controllerState→Draining — UserProcessParallelTask now
         *      rejects new submissions (it gates on Started).
         *   2. For each occupied slot: drain that target's UC via the
         *      same path userRemoveTarget uses (CAS-claim teardown,
         *      drain, quiesce, slot clear, delete).
         *   3. controllerState→Stopped.
         */
        ivars->controllerState.store(CetusISCSIDextVHBAState_Draining,
                                      std::memory_order_release);

        for (uint32_t i = 0; i < kCetusISCSIDextMaxTargets; i++) {
            /* No lock — Stop_Impl runs on workQueue and so do all other
             * methods that mutate targets[].  Serial queue == no race. */
            CetusISCSIDextTarget *t = ivars->targets[i];
            CetusISCSIDextUserClient *uc = t ? t->uc : nullptr;
            if (!t || !uc) continue;

            /* Try to claim teardown via state CAS.  If somebody else
             * (UC::free, racing userRemoveTarget) already claimed it,
             * skip — they'll finish the work. */
            uint32_t expected = CetusISCSIDextTargetState_Started;
            const bool claimed = t->state.compare_exchange_strong(
                expected,
                CetusISCSIDextTargetState_Draining,
                std::memory_order_acq_rel,
                std::memory_order_acquire);
            if (!claimed) {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "Stop_Impl — target %u teardown "
                       "already claimed (state=%u); skipping", i, expected);
                continue;
            }

            uc->drainPendingTasks();

            while (t->refCnt.load(std::memory_order_acquire) > 0) {
                IOSleep(1);
            }

            if (ivars->targets[i] == t) {
                ivars->targets[i] = nullptr;
            }
            uc->setOwnedTarget(nullptr);
            t->state.store(CetusISCSIDextTargetState_Stopped,
                            std::memory_order_release);
            delete t;
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "Stop_Impl — drained + destroyed target %u", i);
        }

        ivars->controllerState.store(CetusISCSIDextVHBAState_Stopped,
                                      std::memory_order_release);
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Stop_Impl — drain complete, state→Stopped");
    }

    return Stop(provider, SUPERDISPATCH);
}

/* ------------------------------------------------------------------ */
/*  NewUserClient                                                      */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::NewUserClient_Impl(uint32_t type, IOUserClient ** userClient)
{
    kern_return_t ret = kIOReturnSuccess;
    IOService *client = nullptr;

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "NewUserClient — type=%u", type);

    ret = Create(this, "UserClientProperties", &client);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "NewUserClient — Create failed: 0x%08x", ret);
        return ret;
    }

    *userClient = OSDynamicCast(IOUserClient, client);
    if (*userClient == nullptr) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "NewUserClient — OSDynamicCast failed");
        client->release();
        return kIOReturnError;
    }

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Controller lifecycle                                               */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::UserInitializeController_Impl()
{
    if (!ivars) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — FAILED: ivars is NULL");
        return kIOReturnNoMemory;
    }

    kern_return_t ret;

    ret = IODispatchQueue::Create("com.cetuslab.cetusiscsi.dext.vhba.auxiliary",
                                  0, 0, &ivars->auxiliaryQueue);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "auxiliary queue creation FAILED: 0x%x", ret);
        return ret;
    }

    ret = SetDispatchQueue("AuxiliaryQueue", ivars->auxiliaryQueue);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "SetDispatchQueue(AuxiliaryQueue) FAILED: 0x%x", ret);
        return ret;
    }

    ret = IODispatchQueue::Create("com.cetuslab.cetusiscsi.dext.vhba.interrupt",
                                  0, 0, &ivars->interruptQueue);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "interrupt queue creation FAILED: 0x%x", ret);
        return ret;
    }

    /* No notification queue — AsyncCompletion calls run inline (or
     * are DispatchAsync'd onto workQueue when needed).  See
     * fireBridgeAsyncCompletion. */

    /* Atomic counters re-initialised — ctor already does this; reset
     * here is defensive in case a re-init occurs. */
    ivars->nextUniqueTaskID.store(1, std::memory_order_release);

    /*
     * Publish HBA constraints — see UserReportHBAConstraints_Impl for
     * the rationale.  The framework requires this to be driven from
     * the dext before UserInitializeController returns (Apple docs).
     */
    OSDictionary *constraints = OSDictionary::withCapacity(8);
    if (!constraints) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "OSDictionary::withCapacity for HBA constraints FAILED");
        return kIOReturnNoMemory;
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
           "calling UserReportHBAConstraints() now (manual)");
    kern_return_t cRet = UserReportHBAConstraints(constraints);
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
           "manual UserReportHBAConstraints() returned 0x%x, dict has %u keys",
           cRet, constraints->getCount());
    OSSafeReleaseNULL(constraints);
    if (cRet != kIOReturnSuccess) {
        return cRet;
    }
    /* Actual constraint values are logged inside
     * UserReportHBAConstraints_Impl using the live local constants —
     * no hardcoded restatement here. */

    /* Force a manual UserGetDMASpecification round-trip. */
    {
        uint64_t              maxXfer = 0;
        uint32_t              dmaAlign = 0;
        uint8_t               addrBitsOut = 0;
        DMAOutputSegmentType  segTypeOut = kDMAOutputSegmentHost64;

        kern_return_t dRet = UserGetDMASpecification(
            &maxXfer, &dmaAlign, &addrBitsOut, &segTypeOut);

        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "manual UserGetDMASpecification() returned 0x%x: "
               "maxTransfer=%llu alignment=%u addrBits=%u segType=%d",
               dRet,
               (unsigned long long)maxXfer,
               dmaAlign,
               (unsigned)addrBitsOut,
               (int)segTypeOut);
    }

    /* ------------------------------------------------------------------ */
    /*  Submission / completion ring allocation                            */
    /* ------------------------------------------------------------------ */
    /*
     * Allocate the two shared rings as IOBufferMemoryDescriptors and
     * map each one DEXT-side via CreateMapping.  The bridge maps the
     * same IOMDs via IOConnectMapMemory64(memoryType=N) — see
     * CetusISCSIDextUserClient::CopyClientMemoryForType_Impl.
     *
     * Same allocation pattern as the audio sample
     * (CreatingAnAudioDeviceDriver/SimpleAudioDevice.cpp:159):
     *   IOBufferMemoryDescriptor::Create(direction, bytes, 0, &buf)
     *   buf->CreateMapping(0, 0, 0, 0, 0, &map)
     */
    ret = allocateRingBuffers();
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
               "allocateRingBuffers FAILED: 0x%x", ret);
        return ret;
    }

    /* No dedicated ringQueue — drainCompletionRing runs on
     * workQueue (the IOService default queue).  See CetusISCSIDextInternal.h
     * "No locks — single-work-queue serialisation". */

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeController — "
           "rings allocated: submission=%u entries × %zu B, completion=%u entries × %zu B",
           kCetusISCSIDextSubmissionRingEntries, sizeof(CetusISCSIDextSubmissionEntry),
           kCetusISCSIDextCompletionRingEntries, sizeof(CetusISCSIDextCompletionEntry));

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Ring allocation helper                                             */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::allocateRingBuffers()
{
    kern_return_t ret = kIOReturnSuccess;

    /* Header is 64 B; pad up to multiple of entryStride so entries
     * stay aligned.  For now entries are <= 64 B so the header IS
     * aligned to entry boundary. */
    const size_t kHeaderBytes = sizeof(CetusISCSIDextRingHeader);

    /* ----- Submission ring (DEXT → bridge) ----- */
    {
        const size_t entryBytes = sizeof(CetusISCSIDextSubmissionEntry);
        const size_t totalBytes = kHeaderBytes
                                + (size_t)kCetusISCSIDextSubmissionRingEntries * entryBytes;

        ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionInOut,
                                               totalBytes,
                                               0,
                                               &ivars->submissionRingBuf);
        if (ret != kIOReturnSuccess || !ivars->submissionRingBuf) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "allocateRingBuffers — "
                   "submission IOBufferMemoryDescriptor::Create FAILED: 0x%x", ret);
            return ret == kIOReturnSuccess ? kIOReturnNoMemory : ret;
        }

        ret = ivars->submissionRingBuf->CreateMapping(0, 0, 0, 0, 0,
                                                      &ivars->submissionRingMap);
        if (ret != kIOReturnSuccess || !ivars->submissionRingMap) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "allocateRingBuffers — "
                   "submission CreateMapping FAILED: 0x%x", ret);
            return ret == kIOReturnSuccess ? kIOReturnNoMemory : ret;
        }

        uint8_t *base = reinterpret_cast<uint8_t *>(ivars->submissionRingMap->GetAddress());
        memset(base, 0, totalBytes);

        ivars->submissionHdr     = reinterpret_cast<CetusISCSIDextRingHeader *>(base);
        ivars->submissionEntries = reinterpret_cast<CetusISCSIDextSubmissionEntry *>(base + kHeaderBytes);

        ivars->submissionHdr->entryCount  = kCetusISCSIDextSubmissionRingEntries;
        ivars->submissionHdr->entryBytes  = (uint32_t)entryBytes;
        ivars->submissionHdr->headerBytes = (uint32_t)kHeaderBytes;
        /* head, tail, drainerRunning, producerEpoch, waitersWaiting
         * already zero from the memset above. */
        ivars->stats.submissionRingCap.store(
            kCetusISCSIDextSubmissionRingEntries, std::memory_order_relaxed);
    }

    /* ----- Completion ring (bridge → DEXT) ----- */
    {
        const size_t entryBytes = sizeof(CetusISCSIDextCompletionEntry);
        const size_t totalBytes = kHeaderBytes
                                + (size_t)kCetusISCSIDextCompletionRingEntries * entryBytes;

        ret = IOBufferMemoryDescriptor::Create(kIOMemoryDirectionInOut,
                                               totalBytes,
                                               0,
                                               &ivars->completionRingBuf);
        if (ret != kIOReturnSuccess || !ivars->completionRingBuf) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "allocateRingBuffers — "
                   "completion IOBufferMemoryDescriptor::Create FAILED: 0x%x", ret);
            return ret == kIOReturnSuccess ? kIOReturnNoMemory : ret;
        }

        ret = ivars->completionRingBuf->CreateMapping(0, 0, 0, 0, 0,
                                                      &ivars->completionRingMap);
        if (ret != kIOReturnSuccess || !ivars->completionRingMap) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "allocateRingBuffers — "
                   "completion CreateMapping FAILED: 0x%x", ret);
            return ret == kIOReturnSuccess ? kIOReturnNoMemory : ret;
        }

        uint8_t *base = reinterpret_cast<uint8_t *>(ivars->completionRingMap->GetAddress());
        memset(base, 0, totalBytes);

        ivars->completionHdr     = reinterpret_cast<CetusISCSIDextRingHeader *>(base);
        ivars->completionEntries = reinterpret_cast<CetusISCSIDextCompletionEntry *>(base + kHeaderBytes);

        ivars->completionHdr->entryCount  = kCetusISCSIDextCompletionRingEntries;
        ivars->completionHdr->entryBytes  = (uint32_t)entryBytes;
        ivars->completionHdr->headerBytes = (uint32_t)kHeaderBytes;
        ivars->stats.completionRingCap.store(
            kCetusISCSIDextCompletionRingEntries, std::memory_order_relaxed);
    }

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Ring IOMD accessors (used by UserClient::CopyClientMemoryForType)  */
/* ------------------------------------------------------------------ */

IOBufferMemoryDescriptor *
CetusISCSIDextVHBA::submissionRingIOMD()
{
    return ivars ? ivars->submissionRingBuf : nullptr;
}

IOBufferMemoryDescriptor *
CetusISCSIDextVHBA::completionRingIOMD()
{
    return ivars ? ivars->completionRingBuf : nullptr;
}

/* ------------------------------------------------------------------ */
/*  Wake-action setters                                                */
/* ------------------------------------------------------------------ */

/*
 * Helper: replace the primaryUC pointer under hbaLock with retain
 * discipline.  Called from both action-setter paths.  Caller holds
 * the new UC implicitly (via this method's parameter); old UC is
 * released after the lock drops.
 */
static void
swapPrimaryUC_locked(CetusISCSIDextVHBA_IVars *ivars,
                     CetusISCSIDextUserClient *newUC,
                     CetusISCSIDextUserClient **outOldUC)
{
    *outOldUC = ivars->primaryUC;
    if (newUC) newUC->retain();
    ivars->primaryUC = newUC;
}

/*
 * An OSAction is the
 * single-shot binding between (UC's wakePort, refcon, async-callback
 * ABI).  Re-registering replaces the binding atomically under hbaLock,
 * but any in-flight AsyncCompletion(oldAction, ...) call from the DEXT
 * is allowed to complete because oldAction is refcounted and the call
 * holds its own retain.  Log loudly on re-registration so the
 * developer notices the (rare in practice) bridge reconnect dance.
 */
void
CetusISCSIDextVHBA::setCompletionDrainedAction(CetusISCSIDextUserClient *uc,
                                             OSAction *action)
{
    if (!ivars) return;
    OSAction *oldAction = nullptr;
    CetusISCSIDextUserClient *oldUC = nullptr;
    bool replaced = false;
    {
        /* No lock — workQueue serialises this state. */
        oldAction = ivars->completionDrainedAction;
        replaced  = (oldAction != nullptr);
        if (action) action->retain();
        ivars->completionDrainedAction = action;
        swapPrimaryUC_locked(ivars, uc, &oldUC);
    }
    if (replaced) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "setCompletionDrainedAction — "
               "REPLACING existing OSAction (bridge reconnect path); "
               "old action will be released after in-flight delivery completes");
    }
    if (oldAction) oldAction->release();
    if (oldUC)     oldUC->release();
}

void
CetusISCSIDextVHBA::setSubmissionDrainedAction(CetusISCSIDextUserClient *uc,
                                             OSAction *action)
{
    if (!ivars) return;
    OSAction *oldAction = nullptr;
    CetusISCSIDextUserClient *oldUC = nullptr;
    bool replaced = false;
    {
        /* No lock — workQueue serialises this state. */
        oldAction = ivars->submissionDrainedAction;
        replaced  = (oldAction != nullptr);
        if (action) action->retain();
        ivars->submissionDrainedAction = action;
        swapPrimaryUC_locked(ivars, uc, &oldUC);
    }
    if (replaced) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "setSubmissionDrainedAction — "
               "REPLACING existing OSAction (bridge reconnect path); "
               "old action will be released after in-flight delivery completes");
    }
    if (oldAction) oldAction->release();
    if (oldUC)     oldUC->release();
}

void
CetusISCSIDextVHBA::setTaskCompletedAction(CetusISCSIDextUserClient *uc,
                                         OSAction *action)
{
    if (!ivars) return;
    OSAction *oldAction = nullptr;
    CetusISCSIDextUserClient *oldUC = nullptr;
    bool replaced = false;
    {
        /* No lock — workQueue serialises this state. */
        oldAction = ivars->taskCompletedAction;
        replaced  = (oldAction != nullptr);
        if (action) action->retain();
        ivars->taskCompletedAction = action;
        swapPrimaryUC_locked(ivars, uc, &oldUC);
    }
    if (replaced) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "setTaskCompletedAction — "
               "REPLACING existing OSAction (bridge reconnect path); "
               "old action will be released after in-flight delivery completes");
    }
    if (oldAction) oldAction->release();
    if (oldUC)     oldUC->release();
}

void
CetusISCSIDextVHBA::notifyTaskCompleted(uint32_t taskTag)
{
    if (!ivars || taskTag == 0) return;

    OSAction *action              = nullptr;
    CetusISCSIDextUserClient *fireUC = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        if (ivars->taskCompletedAction && ivars->primaryUC) {
            ivars->taskCompletedAction->retain();
            ivars->primaryUC->retain();
            action = ivars->taskCompletedAction;
            fireUC = ivars->primaryUC;
        }
    }

    if (action && fireUC) {
        /* No notificationQueue — pass nullptr so the helper fires
         * AsyncCompletion inline on workQueue.  See "No locks —
         * single-work-queue serialisation" in CetusISCSIDextInternal.h. */
        fireBridgeAsyncCompletion(nullptr,
                                  fireUC,
                                  action,
                                  kIOReturnSuccess,
                                  taskTag,
                                  1);
    }
}

/* ------------------------------------------------------------------ */
/*  Wake helpers (called from UC ExternalMethod selectors 13/14)       */
/* ------------------------------------------------------------------ */

void
CetusISCSIDextVHBA::drainCompletionRingFromMIG()
{
    if (!ivars || !ivars->workQueue) return;
    /* Dispatch onto workQueue (the canonical serialiser). */
    ivars->workQueue->DispatchAsync(^{
        this->drainCompletionRing();
    });
}

void
CetusISCSIDextVHBA::wakeSubmissionProducers()
{
    /*
     * No-op under the IOSleep-poll backpressure model — DriverKit's
     * IOLib does NOT expose IOLockSleep/IOLockWakeup, so producers
     * spin-poll the ring with IOSleep(1) instead of parking on a
     * channel.  This selector is kept for ABI symmetry with the
     * bridge but does no work.  See submitToRing for the polling
     * loop.
     */
}

void
CetusISCSIDextVHBA::noteScsiPendingDelta(int32_t delta)
{
    if (!ivars || delta == 0) return;
    if (delta > 0) {
        ivars->stats.scsiPending.fetch_add(static_cast<uint32_t>(delta),
                                            std::memory_order_relaxed);
    } else {
        ivars->stats.scsiPending.fetch_sub(static_cast<uint32_t>(-delta),
                                            std::memory_order_relaxed);
    }
}

void
CetusISCSIDextVHBA::noteMgmtPendingDelta(int32_t delta)
{
    if (!ivars || delta == 0) return;
    if (delta > 0) {
        ivars->stats.mgmtPending.fetch_add(static_cast<uint32_t>(delta),
                                            std::memory_order_relaxed);
    } else {
        ivars->stats.mgmtPending.fetch_sub(static_cast<uint32_t>(-delta),
                                            std::memory_order_relaxed);
    }
}

void
CetusISCSIDextVHBA::noteScsiRejected()
{
    if (!ivars) return;
    ivars->stats.scsiRejected.fetch_add(1, std::memory_order_relaxed);
}

void
CetusISCSIDextVHBA::fillVhbaStats(CetusISCSIDextVhbaStatsSnapshot *out)
{
    if (!out) return;
    /* Caller (UC ExternalMethod handler) already validated buffer size.
     * Zero first so reserved tail bytes don't carry stale data across
     * the IPC boundary. */
    memset(out, 0, sizeof(*out));
    out->version = kCetusISCSIDextVhbaStatsSnapshotVersion1;

    if (!ivars) return;

    /* All loads are std::atomic relaxed — non-blocking, no lock. */
    out->submissionRingCapacity = ivars->stats.submissionRingCap.load(std::memory_order_relaxed);
    out->completionRingCapacity = ivars->stats.completionRingCap.load(std::memory_order_relaxed);
    out->targetCount            = ivars->stats.targetCount.load(std::memory_order_relaxed);

    out->scsiFromFramework      = ivars->stats.scsiFromFramework.load(std::memory_order_relaxed);
    out->scsiCompleted          = ivars->stats.scsiCompleted.load(std::memory_order_relaxed);
    out->scsiRejected           = ivars->stats.scsiRejected.load(std::memory_order_relaxed);
    out->scsiDropped            = ivars->stats.scsiDropped.load(std::memory_order_relaxed);
    out->scsiPending            = ivars->stats.scsiPending.load(std::memory_order_relaxed);

    out->mgmtFromFramework      = ivars->stats.mgmtFromFramework.load(std::memory_order_relaxed);
    out->mgmtCompleted          = ivars->stats.mgmtCompleted.load(std::memory_order_relaxed);
    out->mgmtPending            = ivars->stats.mgmtPending.load(std::memory_order_relaxed);

    /* Ring header counters — atomic loads against shared memory. */
    if (ivars->submissionHdr) {
        CetusISCSIDextRingHeader *h = ivars->submissionHdr;
        out->submissionHead           = __atomic_load_n(&h->head,           __ATOMIC_RELAXED);
        out->submissionTail           = __atomic_load_n(&h->tail,           __ATOMIC_RELAXED);
        out->submissionDrainerRunning = __atomic_load_n(&h->drainerRunning, __ATOMIC_RELAXED);
        out->submissionWaitersWaiting = __atomic_load_n(&h->waitersWaiting, __ATOMIC_RELAXED);
        out->submissionProducerEpoch  = __atomic_load_n(&h->producerEpoch,  __ATOMIC_RELAXED);
    }
    if (ivars->completionHdr) {
        CetusISCSIDextRingHeader *h = ivars->completionHdr;
        out->completionHead           = __atomic_load_n(&h->head,           __ATOMIC_RELAXED);
        out->completionTail           = __atomic_load_n(&h->tail,           __ATOMIC_RELAXED);
        out->completionDrainerRunning = __atomic_load_n(&h->drainerRunning, __ATOMIC_RELAXED);
        out->completionWaitersWaiting = __atomic_load_n(&h->waitersWaiting, __ATOMIC_RELAXED);
        out->completionProducerEpoch  = __atomic_load_n(&h->producerEpoch,  __ATOMIC_RELAXED);
    }
}


/* ------------------------------------------------------------------ */
/*  drainCompletionRing — bridge → DEXT consumer                       */
/* ------------------------------------------------------------------ */

void
CetusISCSIDextVHBA::drainCompletionRing()
{
    if (!ivars || !ivars->completionHdr || !ivars->completionEntries) {
        return;
    }
    CetusISCSIDextRingHeader      *hdr     = ivars->completionHdr;
    CetusISCSIDextCompletionEntry *entries = ivars->completionEntries;
    const uint32_t              cap     = hdr->entryCount;

    __atomic_store_n(&hdr->drainerRunning, 1, __ATOMIC_RELEASE);
    const uint32_t epoch_at_start =
        __atomic_load_n(&hdr->producerEpoch, __ATOMIC_ACQUIRE);

    uint32_t drained = 0;
    while (drained < kCetusISCSIDextDrainBatchSize) {
        const uint32_t head = __atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE);
        const uint32_t tail = __atomic_load_n(&hdr->tail, __ATOMIC_RELAXED);
        if (head == tail) break;

        /* Copy entry out of the ring before advancing tail so the
         * bridge can reuse the slot immediately. */
        CetusISCSIDextCompletionEntry e = entries[tail % cap];
        __atomic_store_n(&hdr->tail, tail + 1, __ATOMIC_RELEASE);

        /* Decode target from encoded tag.  Look up + retain under
         * hbaLock; if the target is gone (UC torn down before the
         * completion arrived), drop the entry — the framework's
         * task accounting has already been resolved by drain on
         * removal. */
        const uint32_t targetId = taskTagToTargetId(e.taskTag);
        if (targetId >= kCetusISCSIDextMaxTargets) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "drainCompletionRing — "
                   "dropping entry: tag=%u decodes targetId=%u out of range",
                   e.taskTag, targetId);
            ivars->stats.scsiDropped.fetch_add(1, std::memory_order_relaxed);
            notifyTaskCompleted(e.taskTag);
            drained++;
            continue;
        }
        CetusISCSIDextTarget *t = nullptr;
        {
            /* No lock — workQueue serialises this state. */
            t = targetTryRetain(ivars->targets[targetId]);
        }
        if (!t) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "drainCompletionRing — "
                   "dropping entry: tag=%u target=%u not retainable",
                   e.taskTag, targetId);
            ivars->stats.scsiDropped.fetch_add(1, std::memory_order_relaxed);
            notifyTaskCompleted(e.taskTag);
            drained++;
            continue;
        }
        /*
         * The target's
         * back-pointer to its owning UC is borrowed only — UC's
         * lifecycle is bounded by IOKit refcount + the cmd structs in
         * the pending map.  Between reading t->uc and calling
         * completeTaskFromApp, a concurrent path (last cmd dtor,
         * Stop_Impl) could drop the final UC retain and free the UC.
         * Retain explicitly here for the duration of the call so
         * ivars/ucLock stay valid.
         */
        CetusISCSIDextUserClient *uc = t->uc;
        if (uc) {
            uc->retain();
            uc->completeTaskFromApp(&e, sizeof(e));
            uc->release();
        }
        targetRelease(t);
        drained++;
    }

    __atomic_store_n(&hdr->drainerRunning, 0, __ATOMIC_RELEASE);

    /* Wake bridge-side producers parked on full-queue.  Route via
     * primaryUC->AsyncCompletion since AsyncCompletion lives on
     * IOUserClient (VHBA itself doesn't inherit from it). */
    if (drained > 0) {
        OSAction *action               = nullptr;
        CetusISCSIDextUserClient *fireUC  = nullptr;
        {
            /* No lock — workQueue serialises this state. */
            if (ivars->completionDrainedAction && ivars->primaryUC) {
                ivars->completionDrainedAction->retain();
                ivars->primaryUC->retain();
                action = ivars->completionDrainedAction;
                fireUC = ivars->primaryUC;
            }
        }
        if (action && fireUC) {
            /* No notificationQueue — pass nullptr so the helper fires
         * AsyncCompletion inline on workQueue.  See "No locks —
         * single-work-queue serialisation" in CetusISCSIDextInternal.h. */
        fireBridgeAsyncCompletion(nullptr,
                                      fireUC,
                                      action,
                                      kIOReturnSuccess,
                                      0,
                                      1);
        }
    }

    /* Close the wake race: if the bridge enqueued AFTER our last
     * head load (epoch bumped) OR there are still entries in the
     * ring (head != tail) OR we hit the batch limit, redispatch. */
    const uint32_t cur_head = __atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE);
    const uint32_t cur_tail = __atomic_load_n(&hdr->tail, __ATOMIC_RELAXED);
    const uint32_t cur_epoch =
        __atomic_load_n(&hdr->producerEpoch, __ATOMIC_ACQUIRE);
    const bool more = (cur_head != cur_tail)
                   || (cur_epoch != epoch_at_start)
                   || (drained == kCetusISCSIDextDrainBatchSize);
    if (more && ivars->workQueue) {
        /* Self-redispatch onto workQueue. */
        ivars->workQueue->DispatchAsync(^{
            this->drainCompletionRing();
        });
    }
}

/* ------------------------------------------------------------------ */
/*  submitToRing — DEXT → bridge producer                              */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::submitToRing(const CetusISCSIDextSubmissionEntry *entry)
{
    if (!ivars || !ivars->submissionHdr || !ivars->submissionEntries
        || !entry) {
        return kIOReturnNotReady;
    }
    CetusISCSIDextRingHeader      *hdr     = ivars->submissionHdr;
    CetusISCSIDextSubmissionEntry *entries = ivars->submissionEntries;
    const uint32_t              cap     = hdr->entryCount;

    /*
     * No scsiCmdWaitLock.  All producers
     * run on workQueue (serial), so head/tail check + entry write are
     * already serialised against other producers.  The atomic ops on
     * head/tail/producerEpoch remain because the BRIDGE (a different
     * process) is the consumer and accesses these via shared memory.
     *
     * Producer protocol:
     *   1. Re-test (head - tail) < entryCount.  If a slot is free,
     *      write entry, bump head + epoch atomically, snapshot
     *      drainerRunning, fire wake (if needed).
     *   2. If full, increment waitersWaiting, IOSleep(1) ms, retry up
     *      to a small bound.  Returning kIOReturnNoResources lets
     *      UserProcessParallelTask complete the framework task with
     *      DeliveryFailure instead of pinning the SCSI callback queue.
     *
     * IOSleep on workQueue is fine — the consumer is the bridge (a
     * different process, not running on workQueue), so we can never
     * starve our own consumer.
     */
    static constexpr uint32_t kSubmitRingFullRetryLimit = 8;
    bool needWake = false;
    for (uint32_t attempt = 0; attempt <= kSubmitRingFullRetryLimit; attempt++) {
        const uint32_t head = __atomic_load_n(&hdr->head, __ATOMIC_RELAXED);
        const uint32_t tail = __atomic_load_n(&hdr->tail, __ATOMIC_ACQUIRE);
        if ((head - tail) < cap) {
            /*
             * Slot available — write entry, bump head + epoch.
             *
             * producerEpoch
             * fetch_add uses RELEASE only.  The producer never reads
             * back from this counter — only the consumer reads it
             * (under ACQUIRE) at drain end to close the wake race.
             */
            entries[head % cap] = *entry;
            __atomic_store_n(&hdr->head, head + 1, __ATOMIC_RELEASE);
            __atomic_fetch_add(&hdr->producerEpoch, 1, __ATOMIC_RELEASE);
            needWake =
                (__atomic_load_n(&hdr->drainerRunning, __ATOMIC_ACQUIRE) == 0);
            break;
        }
        /* Ring full — leave a marker so the bridge consumer wakes
         * us via the kCetusISCSIDextWakeSubmissionProducers selector
         * (no-op under this model but kept for ABI symmetry).
         * Sleep + retry, bounded to avoid wedging the framework queue. */
        if (attempt == kSubmitRingFullRetryLimit) {
            return kIOReturnNoResources;
        }
        __atomic_fetch_add(&hdr->waitersWaiting, 1, __ATOMIC_ACQ_REL);
        IOSleep(1);
        __atomic_fetch_sub(&hdr->waitersWaiting, 1, __ATOMIC_ACQ_REL);
        /* Loop and re-test head - tail. */
    }

    if (needWake) {
        OSAction              *action = nullptr;
        CetusISCSIDextUserClient *fireUC = nullptr;
        {
            /* No lock — workQueue serialises this state. */
            if (ivars->submissionDrainedAction && ivars->primaryUC) {
                ivars->submissionDrainedAction->retain();
                ivars->primaryUC->retain();
                action = ivars->submissionDrainedAction;
                fireUC = ivars->primaryUC;
            }
        }
        if (action && fireUC) {
            /* No notificationQueue — pass nullptr so the helper fires
         * AsyncCompletion inline on workQueue.  See "No locks —
         * single-work-queue serialisation" in CetusISCSIDextInternal.h. */
        fireBridgeAsyncCompletion(nullptr,
                                      fireUC,
                                      action,
                                      kIOReturnSuccess,
                                      0,
                                      1);
        }
    }

    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserStartController_Impl()
{
    if (ivars) {
        ivars->controllerState.store(CetusISCSIDextVHBAState_Started,
                                      std::memory_order_release);
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserStartController — controller "
               "state→Started, nextUniqueTaskID=%u",
               ivars->nextUniqueTaskID.load(std::memory_order_acquire));
    } else {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserStartController — WARNING: ivars is NULL");
    }

    OSDictionary *hbaProps = OSDictionary::withCapacity(4);
    if (hbaProps) {
        OSString *vendor   = OSString::withCString("CetusISCSI");
        OSString *product  = OSString::withCString("Initiator");
        OSString *revision = OSString::withCString("1.0");
        OSString *portDesc = OSString::withCString("iSCSI Initiator");

        if (vendor)   hbaProps->setObject(kIOPropertyVendorNameKey,             vendor);
        if (product)  hbaProps->setObject(kIOPropertyProductNameKey,            product);
        if (revision) hbaProps->setObject(kIOPropertyProductRevisionLevelKey,   revision);
        if (portDesc) hbaProps->setObject(kIOPropertyPortDescriptionKey,        portDesc);

        kern_return_t setRet = UserSetHBAProperties(hbaProps);
        if (setRet == kIOReturnSuccess) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserStartController — "
                   "HBA properties set: Vendor=CetusISCSI Product=Initiator");
        } else {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserStartController — "
                   "UserSetHBAProperties FAILED: 0x%x", setRet);
        }

        OSSafeReleaseNULL(vendor);
        OSSafeReleaseNULL(product);
        OSSafeReleaseNULL(revision);
        OSSafeReleaseNULL(portDesc);
        OSSafeReleaseNULL(hbaProps);
    }

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  HBA property reporting                                             */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::UserReportInitiatorIdentifier_Impl(uint64_t *id)
{
    if (id) *id = kCetusISCSIDextInitiatorID;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserReportHighestSupportedDeviceID_Impl(uint64_t *id)
{
    if (id) *id = kCetusISCSIDextMaxTargets - 1;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserReportMaximumTaskCount_Impl(uint32_t *count)
{
    if (count) *count = kCetusISCSIDextMaxTotalTasks;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserDoesHBAPerformDeviceManagement_Impl(bool *result)
{
    if (result) *result = true;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserReportHBAHighestLogicalUnitNumber_Impl(uint64_t *value)
{
    /*
     * This is the protocol fallback limit Apple uses when REPORT LUNS
     * fails.  It is not the target-id count.  Reporting 63 here makes the
     * mount path brute-force TUR/probe LUNs 1..63 after any REPORT LUNS
     * problem, amplifying stack-backed descriptor failures into an apparent
     * filesystem hang.  Real multi-LUN targets are still discovered through
     * REPORT LUNS when that command completes successfully.
     */
    if (value) *value = 0;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserDoesHBASupportSCSIParallelFeature_Impl(uint32_t theValue, bool *result)
{
    bool supported = false;
    switch (theValue) {
    case kSCSIParallelFeature_WideDataTransfer:
    case kSCSIParallelFeature_SynchronousDataTransfer:
    case kSCSIParallelFeature_QuickArbitrationAndSelection:
    case kSCSIParallelFeature_DoubleTransitionDataTransfers:
    case kSCSIParallelFeature_InformationUnitTransfers:
        supported = true;
        break;
    default:
        break;
    }

    if (result) *result = supported;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserInitializeTargetForID_Impl(SCSITargetIdentifier targetID)
{
    /*
     * Look up the target struct in the slot.  Read under hbaLock and
     * use the metadata only if the slot is non-null.  No retain/release
     * needed — we don't keep the pointer past this function.
     */
    CetusISCSIDextTarget *t = nullptr;
    if (ivars && targetID < kCetusISCSIDextMaxTargets) {
        /* No lock — workQueue serialises this state. */
        t = ivars->targets[targetID];
    }

    if (t) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeTargetForID — target %llu details: "
               "deviceType=0x%02x capacity=%llu blocks blockSize=%u "
               "removable=%u readOnly=%u",
               targetID, t->deviceType, t->capacityBlocks,
               t->blockSize, t->removable, t->readOnly);
    } else {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeTargetForID — target %llu "
               "not yet in local table (normal if framework probes before userCreateTarget)",
               targetID);
    }

    OSDictionary *protocolDict = OSDictionary::withCapacity(3);
    if (protocolDict) {
        OSString *interconnect = OSString::withCString("iSCSI");
        OSString *location     = OSString::withCString("External");
        if (interconnect) {
            protocolDict->setObject(kIOPropertyPhysicalInterconnectTypeKey, interconnect);
            OSSafeReleaseNULL(interconnect);
        }
        if (location) {
            protocolDict->setObject(kIOPropertyPhysicalInterconnectLocationKey, location);
            OSSafeReleaseNULL(location);
        }

        bool iqnPublished = false;
        if (t && t->iqn[0] != '\0') {
            const char *iqn = t->iqn;
            OSString *iqnString = OSString::withCString(iqn);
            if (iqnString) {
                protocolDict->setObject("iSCSI Qualified Name", iqnString);
                OSSafeReleaseNULL(iqnString);
                iqnPublished = true;
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeTargetForID — "
                       "publishing IQN=\"%{public}s\" for target %llu", iqn, targetID);
            }
        }

        OSDictionary *hbaProps = OSDictionary::withCapacity(1);
        if (hbaProps) {
            hbaProps->setObject(kIOPropertyProtocolCharacteristicsKey, protocolDict);
            kern_return_t setRet = UserSetHBAProperties(hbaProps);
            if (setRet == kIOReturnSuccess) {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeTargetForID — "
                       "set Protocol Characteristics: iSCSI/External IQN=%s (target %llu)",
                       iqnPublished ? "yes" : "(not supplied)", targetID);
            } else {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserInitializeTargetForID — "
                       "UserSetHBAProperties FAILED: 0x%x (non-fatal)", setRet);
            }
            OSSafeReleaseNULL(hbaProps);
        }
        OSSafeReleaseNULL(protocolDict);
    }

    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserDoesHBAPerformAutoSense_Impl(bool *result)
{
    if (result) *result = true;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserDoesHBASupportMultiPathing_Impl(bool *result)
{
    if (result) *result = false;
    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Split segment-count contract                                       */
/* ------------------------------------------------------------------ */

/*
 * IOMaximumSegmentCountRead/Write on the controller is read by two
 * kernel components that need different answers (the two facts are in
 * the UserReportHBAConstraints comment):
 *
 *   IOBlockStorageDriver   needs 1.  It reads the key once, in
 *                          handleStart, and from then on splits every
 *                          request into physically contiguous runs —
 *                          the only shape the DriverKit SCSI glue
 *                          accepts without an IOMMU.
 *   a mount (cluster_io)   needs >= 2.  It reads the key at mount time
 *                          through DKIOCGETMAXSEGMENTCOUNTREAD/WRITE;
 *                          with 1 xnu loops on zero-length I/O and
 *                          drains the global I/O-buffer pool.
 *
 * Both walk the same registry chain, so the only thing that separates
 * them is time: handleStart runs when a LUN's storage stack is built,
 * a mount needs the media to exist and to have been read first.
 *
 *   probing starts  on INQUIRY or READ CAPACITY for a LUN.  SCSI
 *                   Architecture Model sends INQUIRY before it creates
 *                   any nub for the LUN, and for a fixed disk it sends
 *                   READ CAPACITY (after waiting for the unit to become
 *                   ready) right before it creates the storage nub.
 *   probing ends    on the first READ/WRITE for that LUN (the media
 *                   object exists, so handleStart has run), or
 *                   kProbeWindowNs after the last probe command (a LUN
 *                   that is not a disk, or a drive with no medium).
 *
 * While any LUN is probing the controller publishes
 * kSegCountBlockLayer; otherwise kSegCountFilesystem.  The command
 * that changes the answer is held until SetProperties has returned,
 * so the kernel cannot act on it before the new value is in place.
 *
 * Runs on workQueue only (no lock).  Log token: SEGCOUNT.
 */
static constexpr uint64_t kSegCountBlockLayer = 1ULL;
static constexpr uint64_t kSegCountFilesystem = 64ULL;   /* 64 x 16 KiB = the 1 MiB request cap */
static constexpr uint64_t kProbeWindowNs      = 10ULL * 1000ULL * 1000ULL * 1000ULL;

static uint64_t
segmentContractNowNs()
{
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

static constexpr uint64_t kSegmentAlignBytes = 4096ULL;

static void
publishSegmentCount(CetusISCSIDextVHBA *self, CetusISCSIDextVHBA_IVars *iv,
                    uint64_t count, const char *why, uint32_t targetId, uint64_t lun)
{
    if (!self || !iv || iv->publishedSegCount == count) return;

    /*
     * The two extra keys are re-asserted with every change because the
     * kernel glue replaces what UserReportHBAConstraints supplied with
     * its defaults (32 addressable bits, 4-byte alignment; seen in the
     * registry after start).  With 32 bits IOBlockStorageDriver cuts
     * every run that lies above 4 GiB — all memory on Apple silicon —
     * down to one page, i.e. one 16 KiB command per page.
     *
     * Segment alignment is kSegmentAlignBytes (4 KiB), not 1: raw-device
     * clients (storagekitd, the user-space FAT/ExFAT drivers, ...) read
     * it through DKIOCGETMINSEGMENTALIGNMENTBYTECOUNT and align their
     * buffers to it.  Every task must be one physically contiguous run,
     * and without an IOMMU a block that straddles two pages is two runs;
     * IOBlockStorageDriver then cannot split the request and fails it
     * (kIOReturnDMAError, EIO) before it reaches us.  A buffer aligned
     * to 4 KiB never splits a 512-byte or 4 KiB block across pages.
     */
    OSDictionary *props = OSDictionary::withCapacity(4);
    OSNumber     *num   = OSNumber::withNumber(count, 64);
    OSNumber     *bits  = OSNumber::withNumber(64ULL, 64);
    OSNumber     *align = OSNumber::withNumber(kSegmentAlignBytes, 64);
    kern_return_t ret   = kIOReturnNoMemory;
    if (props && num && bits && align) {
        props->setObject(kIOMaximumSegmentCountReadKey,  num);
        props->setObject(kIOMaximumSegmentCountWriteKey, num);
        props->setObject(kIOMaximumSegmentAddressableBitCountKey, bits);
        props->setObject(kIOMinimumSegmentAlignmentByteCountKey,  align);
        ret = self->SetProperties(props);
        if (ret == kIOReturnSuccess) {
            iv->publishedSegCount = count;
        }
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "SEGCOUNT — IOMaximumSegmentCount → %llu "
           "(%{public}s, target=%u lun=%llu, probing LUNs=%u) ret=0x%x",
           (unsigned long long)count, why, targetId, (unsigned long long)lun,
           iv->probingLunCount, ret);
    OSSafeReleaseNULL(align);
    OSSafeReleaseNULL(bits);
    OSSafeReleaseNULL(num);
    OSSafeReleaseNULL(props);
}

/*
 * Called for every task before it is forwarded, and (with opcode 0xFF
 * and removed=true) when a target goes away.
 */
static void
updateSegmentContract(CetusISCSIDextVHBA *self, CetusISCSIDextVHBA_IVars *iv,
                      uint32_t targetId, uint64_t lun,
                      uint8_t opcode, uint8_t serviceAction, bool removed)
{
    if (!self || !iv || targetId >= kCetusISCSIDextMaxTargets) return;

    const uint64_t bit = 1ULL << (lun & 63ULL);
    const uint64_t now = segmentContractNowNs();
    const char    *why = "no LUN probing";

    const bool probe =
        opcode == 0x12                                   /* INQUIRY */
        || opcode == 0x25                                /* READ CAPACITY (10) */
        || (opcode == 0x9E && (serviceAction & 0x1F) == 0x10);  /* READ CAPACITY (16) */
    const bool data =
        opcode == 0x08 || opcode == 0x28 || opcode == 0xA8 || opcode == 0x88    /* READ 6/10/12/16 */
        || opcode == 0x0A || opcode == 0x2A || opcode == 0xAA || opcode == 0x8A; /* WRITE 6/10/12/16 */

    if (removed) {
        iv->probingLunCount -= static_cast<uint32_t>(__builtin_popcountll(iv->probingLunMask[targetId]));
        iv->probingLunMask[targetId] = 0;
        why = "target removed";
    } else if (probe) {
        if (!(iv->probingLunMask[targetId] & bit)) {
            iv->probingLunMask[targetId] |= bit;
            iv->probingLunCount++;
        }
        iv->probingSinceNs[targetId] = now;
        why = "LUN probing";
    } else if (data && (iv->probingLunMask[targetId] & bit)) {
        iv->probingLunMask[targetId] &= ~bit;
        iv->probingLunCount--;
        why = "first READ/WRITE";
    }

    /* Probe windows that ran out, on any target. */
    if (iv->probingLunCount > 0) {
        for (uint32_t i = 0; i < kCetusISCSIDextMaxTargets; i++) {
            if (iv->probingLunMask[i] != 0
                && now - iv->probingSinceNs[i] > kProbeWindowNs) {
                iv->probingLunCount -= static_cast<uint32_t>(__builtin_popcountll(iv->probingLunMask[i]));
                iv->probingLunMask[i] = 0;
                why = "probe window ended";
            }
        }
    }

    publishSegmentCount(self, iv,
                        iv->probingLunCount > 0 ? kSegCountBlockLayer : kSegCountFilesystem,
                        why, targetId, lun);
}

/* ------------------------------------------------------------------ */
/*  HBA constraints (framework callback)                               */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::UserReportHBAConstraints_Impl(OSDictionary *constraints)
{
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserReportHBAConstraints — entering (constraints=%p)",
           constraints);

    if (!constraints) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserReportHBAConstraints — FAILED: NULL");
        return kIOReturnBadArgument;
    }

    /*
     * Split segment-count contract.
     *
     * Two facts about the kernel, both observed with kernel tracing:
     *
     * 1. Every task must be ONE physically contiguous run.
     *    IOUserSCSIParallelInterfaceController::ProcessParallelTask
     *    prepares the task's IODMACommand and asks for exactly one
     *    segment covering the whole transfer; anything else fails in
     *    the kernel before the dext is called.  Our provider is
     *    IOUserResources, which has no IOMMU mapper, so a segment is a
     *    physical run.  IOBlockStorageDriver splits requests into such
     *    runs only when IOMaximumSegmentCount is 1 (it reads the value
     *    once, in handleStart).  With a larger value every transfer
     *    over one page that is not physically contiguous fails (EIO).
     *
     * 2. A mount must NOT see IOMaximumSegmentCount == 1.  xnu's
     *    cluster_io() computes a zero-length I/O when max_vectors is 1
     *    and a request starts mid-page with a whole number of pages
     *    left (any 4 KiB-block filesystem on 16 KiB pages).  It then
     *    loops forever issuing zero-byte I/Os, takes every buffer in
     *    the kernel's global I/O-buffer pool and all file I/O on the
     *    machine stops (seen as a hang on mount after a diskutil
     *    erase).  Any value >= 2 is safe.
     *
     * The same registry key feeds both readers, so the controller
     * publishes 1 while a LUN's storage stack is starting and
     * kSegCountFilesystem afterwards; see updateSegmentContract().
     * The value reported here is the start-up one.
     *
     *   segCount        = 1       (block-layer view; filesystems see
     *                              kSegCountFilesystem once probing ends)
     *   segByteCount    = 1 MiB   (one contiguous run may be as large
     *                              as a whole request)
     *   maxByteCount    = 1 MiB   (per-request cap)
     *   maxTransferSize = 2 MiB   (UserGetDMASpecification; the kernel
     *                              uses it as the DMA segment-size
     *                              limit, so it must be >= maxByteCount)
     *
     * The relay data path is segmentation-agnostic: the bridge maps
     * the per-task IOMD with IOConnectMapMemory64, which returns ONE
     * virtually-contiguous range, and the session layer bounds every
     * transfer by the mapped slotSize.  The GetLength < transferLength
     * guard in UserProcessParallelTask (log token MULTISEG-TRUNCATION)
     * stays as a defensive check.
     */
    const uint64_t kPerSegmentByteLimit = 1ULL * 1024ULL * 1024ULL;
    const uint64_t kMaxSegmentCount     = kSegCountBlockLayer;
    const uint64_t kSegAlignBytes       = kSegmentAlignBytes;     /* see publishSegmentCount */
    /*
     * kIOMinimumHBADataAlignmentMaskKey encoding (per
     * IOSCSIParallelControllerCharacteristics.h:91-95): "the alignment
     * mask used when allocating per-task HBA data.  It allows the HBA
     * to declare whether or not it supports 64-bit addressability and
     * what the minimum byte alignment is for the data.  E.g. By
     * specifying 0x0000FFFFFFFFFFFEULL, the controller would be
     * indicating that it supports 48-bits of addressability, but at a
     * minimum of being 2-byte aligned."
     *
     * Format: bits set in the mask = bits PERMITTED in valid
     * addresses.  Bits NOT set must be zero.
     *   - Trailing zeros in the mask  → alignment requirement
     *     (low N bits zero in mask = 2^N-byte aligned).
     *   - Upper zeros in the mask     → addressability limit
     *     (top set bit + 1 = bits of addressability).
     *
     * Examples:
     *   0x00000000FFFFFFF0  → kernel default: 16-byte aligned,
     *                         32-bit addressable
     *                         (IOSCSIParallelInterfaceController.cpp:2254).
     *   0x0000FFFFFFFFFFFE  → header example: 2-byte aligned,
     *                         48-bit addressable.
     *   0xFFFFFFFFFFFFFFFF  → ours: 1-byte aligned (no alignment
     *                         requirement), 64-bit addressable.
     *
     * Earlier values:
     *   0x3F (= 64ULL - 1ULL) — inverted encoding, treated by the
     *     framework as "valid addresses 0..63".  Latent because
     *     UserReportHBASpecificTaskDataSize=0 means the only kernel
     *     consumer (SCSIParallelTask::Create) never allocates the
     *     per-task HBA buffer, but exposed as a service property
     *     to higher-layer DMA-prep paths.
     *   0xFFFFFFFFFFFFFFC0 — 64-byte aligned, 64-bit addressable.
     *     Tightened intentionally to match the DMA spec's prior
     *     `alignment=64`.  Reverted to fully permissive below
     *     because we are a virtual HBA over network — no hardware
     *     DMA, no alignment requirement.
     */
    const uint64_t kAlignMaskBytes      = 0xFFFFFFFFFFFFFFFFULL;    /* 1-byte aligned, 64-bit addressable */
    const uint64_t kAddrBits            = 64ULL;
    const uint64_t kMaxByteRWBytes      = 1ULL * 1024ULL * 1024ULL; /* 1 MiB */

    auto *segCountRead  = OSNumber::withNumber(kMaxSegmentCount,    64);
    auto *segCountWrite = OSNumber::withNumber(kMaxSegmentCount,    64);
    auto *segByteRead   = OSNumber::withNumber(kPerSegmentByteLimit, 64);
    auto *segByteWrite  = OSNumber::withNumber(kPerSegmentByteLimit, 64);
    auto *segAlign      = OSNumber::withNumber(kSegAlignBytes,      64);
    auto *addrBits      = OSNumber::withNumber(kAddrBits,           64);
    auto *alignMask     = OSNumber::withNumber(kAlignMaskBytes,     64);
    auto *maxByteRead   = OSNumber::withNumber(kMaxByteRWBytes,     64);
    auto *maxByteWrite  = OSNumber::withNumber(kMaxByteRWBytes,     64);

    constraints->setObject(kIOMaximumSegmentCountReadKey,          segCountRead);
    constraints->setObject(kIOMaximumSegmentCountWriteKey,         segCountWrite);
    constraints->setObject(kIOMaximumSegmentByteCountReadKey,      segByteRead);
    constraints->setObject(kIOMaximumSegmentByteCountWriteKey,     segByteWrite);
    constraints->setObject(kIOMinimumSegmentAlignmentByteCountKey, segAlign);
    constraints->setObject(kIOMaximumSegmentAddressableBitCountKey, addrBits);
    constraints->setObject(kIOMinimumHBADataAlignmentMaskKey,      alignMask);
    constraints->setObject(kIOMaximumByteCountReadKey,             maxByteRead);
    constraints->setObject(kIOMaximumByteCountWriteKey,            maxByteWrite);

    {
        unsigned int populated = constraints->getCount();
        os_log(OS_LOG_DEFAULT, LOG_PREFIX
               "UserReportHBAConstraints — dict populated with %u keys "
               "(segCount=%llu segByteCount=%llu segAlign=%llu addrBits=%llu "
               "alignMask=0x%llx maxByte=%llu)",
               populated,
               (unsigned long long)kMaxSegmentCount,
               (unsigned long long)kPerSegmentByteLimit,
               (unsigned long long)kSegAlignBytes,
               (unsigned long long)kAddrBits,
               (unsigned long long)kAlignMaskBytes,
               (unsigned long long)kMaxByteRWBytes);

        kern_return_t setRet = SetProperties(constraints);
        /* publishedSegCount stays 0 so the first task makes
         * updateSegmentContract publish the full key set. */
        os_log(OS_LOG_DEFAULT, LOG_PREFIX
               "UserReportHBAConstraints — SetProperties(constraints) returned 0x%x %s",
               setRet,
               setRet == kIOReturnSuccess ? "(OK)"
                 : setRet == kIOReturnUnsupported ? "(UNSUPPORTED)"
                 : "(FAILED)");
    }

    OSSafeReleaseNULL(segCountRead);
    OSSafeReleaseNULL(segCountWrite);
    OSSafeReleaseNULL(segByteRead);
    OSSafeReleaseNULL(segByteWrite);
    OSSafeReleaseNULL(segAlign);
    OSSafeReleaseNULL(addrBits);
    OSSafeReleaseNULL(alignMask);
    OSSafeReleaseNULL(maxByteRead);
    OSSafeReleaseNULL(maxByteWrite);

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Power state management                                             */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::SetPowerState_Impl(uint32_t powerStateOrdinal)
{
    /*
     * Power state is no longer stored separately — controllerState
     * already encodes "running vs not running" semantics.  We log
     * the transition and acknowledge by calling super.
     *
     * Hard-power-off transitions could in principle flip
     * controllerState→Stopped, but the framework expects that to be
     * driven by Stop_Impl rather than SetPowerState; we keep the
     * states orthogonal here.
     */
    if (powerStateOrdinal == kIOServicePowerCapabilityOn) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "SetPowerState — ON");
    } else if (powerStateOrdinal == kIOServicePowerCapabilityOff) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "SetPowerState — OFF");
    } else if (powerStateOrdinal == kIOServicePowerCapabilityPause) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "SetPowerState — PAUSE");
    }

    return SetPowerState(powerStateOrdinal, SUPERDISPATCH);
}

/* ------------------------------------------------------------------ */
/*  DMA specification                                                  */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::UserGetDMASpecification_Impl(
    uint64_t *maxTransferSize,
    uint32_t *alignment,
    uint8_t *numAddressBits,
    DMAOutputSegmentType *segmentType)
{
    if (maxTransferSize) *maxTransferSize = 2ULL * 1024ULL * 1024ULL;  /* 2 MiB.  The kernel passes this value
                                                     to IODMACommand as BOTH maxSegmentSize and
                                                     maxTransferSize, so it must be >= the 1 MiB
                                                     kIOMaximumByteCountRead/WriteKey request cap. */
    if (alignment)       *alignment       = 1;    /* 1 byte; virtual HBA over network
                                                     does no hardware DMA, no alignment requirement. */
    if (numAddressBits)  *numAddressBits  = 64;   /* full 64-bit addressing */
    if (segmentType)     *segmentType     = kDMAOutputSegmentHost64;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserMapHBAData_Impl(uint32_t *uniqueTaskID)
{
    if (!ivars || !uniqueTaskID) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserMapHBAData — FAILED: bad argument "
               "(ivars=%p uniqueTaskID=%p)", ivars, uniqueTaskID);
        return kIOReturnBadArgument;
    }

    /* Hot path — atomic increment, lock-free.  Wraps to 1 to keep
     * 0 reserved as "unset". */
    uint32_t newId = ivars->nextUniqueTaskID.fetch_add(1, std::memory_order_relaxed) + 1;
    if (newId == 0) {
        /* Wrap-around: bump again so we land on 1. */
        newId = ivars->nextUniqueTaskID.fetch_add(1, std::memory_order_relaxed) + 1;
        if (newId == 0) newId = 1;
    }
    *uniqueTaskID = newId;

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Bundled task APIs — opt out (defensively)                          */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::UserMapBundledParallelTaskCommandAndResponseBuffers_Impl(
    IOBufferMemoryDescriptor *parallelCommandIOMemoryDescriptor,
    IOBufferMemoryDescriptor *parallelResponseIOMemoryDescriptor)
{
    /*
     * OPT OUT of bundled mode — but defensively.
     *
     * Contract (IOUserSCSIParallelInterfaceController.iig:689-693): a
     * dext that does not want the shared buffers returns a failure
     * code and the framework uses UserProcessParallelTask /
     * UserCompleteParallelTask instead.  The doc names
     * "kIOReturnFailure"; no SDK constant of that exact name exists,
     * so we return kIOReturnError (the generic failure).  The previous
     * kIOReturnUnsupported is NOT the documented value — if the closed
     * glue tests for a specific code, Unsupported risks being misread
     * as something other than a clean opt-out.
     *
     * Defensive retain+map: the framework hands us the shared buffers
     * exactly once, before UserStartController (iig flow diagram,
     * lines 96-105).  We keep a retained mapping of BOTH buffers even
     * though we opt out, so UserProcessBundledParallelTasks_Impl can
     * populate real DeliveryFailure responses and return slot
     * ownership if the glue ever routes tasks to the bundled entry
     * point anyway.  Cost: two small dext-side mappings for the dext
     * lifetime.  Released in free() (map before buf).
     */
    if (ivars && parallelCommandIOMemoryDescriptor && !ivars->bundledCmdMap) {
        IOMemoryMap *map = nullptr;
        kern_return_t mapRet =
            parallelCommandIOMemoryDescriptor->CreateMapping(0, 0, 0, 0, 0, &map);
        if (mapRet == kIOReturnSuccess && map) {
            parallelCommandIOMemoryDescriptor->retain();   /* paired in free() */
            ivars->bundledCmdBuf = parallelCommandIOMemoryDescriptor;
            ivars->bundledCmdMap = map;
            ivars->bundledCmdLen = map->GetLength();
        } else {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX
                   "UserMapBundledParallelTaskCommandAndResponseBuffers — "
                   "command-buffer CreateMapping FAILED: 0x%x (defensive map "
                   "unavailable; bundled fallback will complete without "
                   "task identifiers)", mapRet);
            if (map) map->release();
        }
    }

    if (ivars && parallelResponseIOMemoryDescriptor && !ivars->bundledRspMap) {
        IOMemoryMap *map = nullptr;
        kern_return_t mapRet =
            parallelResponseIOMemoryDescriptor->CreateMapping(0, 0, 0, 0, 0, &map);
        if (mapRet == kIOReturnSuccess && map) {
            parallelResponseIOMemoryDescriptor->retain();  /* paired in free() */
            ivars->bundledRspBuf = parallelResponseIOMemoryDescriptor;
            ivars->bundledRspMap = map;
            ivars->bundledRspLen = map->GetLength();
        } else {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX
                   "UserMapBundledParallelTaskCommandAndResponseBuffers — "
                   "response-buffer CreateMapping FAILED: 0x%x (defensive map "
                   "unavailable; bundled fallback cannot write responses)", mapRet);
            if (map) map->release();
        }
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX
           "UserMapBundledParallelTaskCommandAndResponseBuffers — opting out "
           "of bundled mode (kIOReturnError); defensive maps: cmd=%s (%llu B) "
           "rsp=%s (%llu B)",
           (ivars && ivars->bundledCmdMap) ? "yes" : "NO",
           (unsigned long long)(ivars ? ivars->bundledCmdLen : 0),
           (ivars && ivars->bundledRspMap) ? "yes" : "NO",
           (unsigned long long)(ivars ? ivars->bundledRspLen : 0));

    return kIOReturnError;
}

void
CetusISCSIDextVHBA::UserProcessBundledParallelTasks_Impl(
    const uint16_t parallelRequestSlotIndices[kMaxBundledParallelTasks],
    uint16_t parallelRequestSlotIndicesCount,
    OSAction *completion)
{
    /*
     * We opted out of bundled mode, so this entry point should never
     * run.  If the closed glue routes tasks here anyway, slot
     * ownership is OURS until returned via BundledParallelTaskCompletion
     * (iig:683-693).
     *
     * Calling BundledParallelTaskCompletion with
     * parallelResponseSlotIndicesCount=0 would return NO slots: every
     * task routed here would stay framework-outstanding forever, the
     * issuing kernel thread would sleep in buf_biowait, and system I/O
     * would wedge with both rings empty and TUR still flowing.
     *
     * Instead: write a DeliveryFailure SCSIUserParallelResponse into every
     * received response slot (shared response buffer was mapped
     * defensively at UserMapBundled... time) and return ALL received
     * slot indices.  The framework then completes them upward as
     * transport failures — an error the storage stack can handle,
     * instead of a silent leak it cannot.
     *
     * Log token BUNDLED-UNEXPECTED is the witness that the
     * glue uses the bundled path despite our opt-out.
     *
     * Per DTS (forums thread 806670): the bundled OSAction's ownership
     * model differs from per-task completion actions — do NOT release
     * it here.
     */
    uint16_t count = parallelRequestSlotIndicesCount;
    if (count > kMaxBundledParallelTasks) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessBundledParallelTasks — "
               "count=%u exceeds kMaxBundledParallelTasks=%u; clamping",
               count, (unsigned)kMaxBundledParallelTasks);
        count = kMaxBundledParallelTasks;
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessBundledParallelTasks — "
           "BUNDLED-UNEXPECTED: called despite opt-out; count=%u — "
           "completing all with DeliveryFailure", count);

    if (ivars) {
        ivars->stats.scsiFromFramework.fetch_add(count, std::memory_order_relaxed);
    }

    if (!completion) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessBundledParallelTasks — "
               "completion action is NULL; %u slot(s) cannot be returned", count);
        return;
    }

    uint8_t  *cmdBase = nullptr;
    uint8_t  *rspBase = nullptr;
    uint64_t  cmdLen  = 0;
    uint64_t  rspLen  = 0;
    if (ivars) {
        if (ivars->bundledCmdMap) {
            cmdBase = reinterpret_cast<uint8_t *>(ivars->bundledCmdMap->GetAddress());
            cmdLen  = ivars->bundledCmdLen;
        }
        if (ivars->bundledRspMap) {
            rspBase = reinterpret_cast<uint8_t *>(ivars->bundledRspMap->GetAddress());
            rspLen  = ivars->bundledRspLen;
        }
    }

    uint16_t responseSlots[kMaxBundledParallelTasks] = {};
    uint16_t respCount = 0;

    for (uint16_t i = 0; i < count; i++) {
        const uint16_t slot   = parallelRequestSlotIndices[i];
        const uint64_t rspOff = (uint64_t)slot * sizeof(SCSIUserParallelResponse);

        if (rspBase
            && slot < kMaxBundledParallelTasks
            && (rspOff + sizeof(SCSIUserParallelResponse)) <= rspLen) {
            SCSIUserParallelResponse *r =
                reinterpret_cast<SCSIUserParallelResponse *>(rspBase + rspOff);
            memset(r, 0, sizeof(*r));
            r->version = kScsiUserParallelTaskResponseCurrentVersion1;

            /* One-to-one slot mapping (iig:71-77): copy the task
             * identifiers from the command slot so the framework can
             * correlate the completion. */
            const uint64_t cmdOff = (uint64_t)slot * sizeof(SCSIUserParallelTask);
            if (cmdBase && (cmdOff + sizeof(SCSIUserParallelTask)) <= cmdLen) {
                const SCSIUserParallelTask *t =
                    reinterpret_cast<const SCSIUserParallelTask *>(cmdBase + cmdOff);
                r->fTargetID                 = t->fTargetID;
                r->fControllerTaskIdentifier = t->fControllerTaskIdentifier;
            }

            r->fCompletionStatus = kSCSITaskStatus_DeliveryFailure;
            r->fServiceResponse  = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
            r->fBytesTransferred = 0;
            r->fSenseLength      = 0;
        } else {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessBundledParallelTasks — "
                   "slot %u unmappable (rspBase=%s rspLen=%llu); returning "
                   "ownership without response payload", slot,
                   rspBase ? "ok" : "NULL", (unsigned long long)rspLen);
        }

        /* ALWAYS return the slot — never leak ownership, even when the
         * response payload could not be written. */
        responseSlots[respCount++] = slot;
        if (ivars) {
            ivars->stats.scsiRejected.fetch_add(1, std::memory_order_relaxed);
        }
    }

    BundledParallelTaskCompletion(completion, responseSlots, respCount, SUPERDISPATCH);
}

/* ------------------------------------------------------------------ */
/*  SCSI task processing                                               */
/* ------------------------------------------------------------------ */

/*
 * Helper — fail a task with DeliveryFailure on `completion`.  Used at
 * every reject site in UserProcessParallelTask_Impl to keep the cleanup
 * code uniform.
 *
 * NOTE: `SUPERDISPATCH` expands to `&super::_Dispatch`, which only
 * resolves inside a member function of a class whose iig-generated
 * header defines `super`.  This free function cannot use the macro
 * directly — the caller (a member function) passes the dispatch
 * method through `superDispatch`.
 */
static void
failParallelTask(SCSIUserParallelTask &req,
                 uint32_t *response,
                 OSAction *completion,
                 IOUserSCSIParallelInterfaceController *vhba,
                 OSDispatchMethod superDispatch)
{
    /*
     * Reject paths have not accepted ownership of the task, so use the
     * framework's synchronous failure contract: any response other than
     * Request_In_Process makes IOSCSIParallelInterfaceDevice remove and
     * complete the task itself.  Do not call ParallelTaskCompletion here;
     * that would be a second completion for the same framework task.
     */
    CetusISCSIDextVHBA *hba = vhba ? static_cast<CetusISCSIDextVHBA *>(vhba) : nullptr;
    (void)req;
    (void)completion;
    (void)superDispatch;
    if (response) {
        *response = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
    }

    /* Stats: one increment per failParallelTask call covers all six
     * UserProcessParallelTask reject paths (not-ready, no-target,
     * no-uc, UserGetDataBuffer-fail, GetLength-zero, enqueueTask-fail).
     * vhba is CetusISCSIDextVHBA upcast; downcast safe — only ourselves
     * call into here. */
    if (hba) {
        hba->noteScsiRejected();
    }
}

kern_return_t
CetusISCSIDextVHBA::UserProcessParallelTask_Impl(
    SCSIUserParallelTask parallelRequest,
    uint32_t *response,
    OSAction *completion)
{
    /* Stats: count every framework-issued task at the entry point,
     * BEFORE any reject/accept decision.  Atomic, no lock contention. */
    if (ivars) {
        ivars->stats.scsiFromFramework.fetch_add(1, std::memory_order_relaxed);
    }

    uint8_t cdbSize = parallelRequest.fCommandSize;
    if (cdbSize > 16) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — WARNING: "
               "CDB truncated %u → 16 bytes (target=%llu ctrlID=%llu opcode=0x%02x)",
               cdbSize,
               parallelRequest.fTargetID,
               parallelRequest.fControllerTaskIdentifier,
               parallelRequest.fCommandDescriptorBlock[0]);
        cdbSize = 16;
    }

    if (!ivars
        || ivars->controllerState.load(std::memory_order_acquire) != CetusISCSIDextVHBAState_Started
        || !response) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — REJECTED: not ready");
        failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
        return kIOReturnSuccess;
    }

    /*
     * Target lookup with state-guarded retain.  Lock guards the slot
     * read; targetTryRetain CAS-bumps refCnt only if state==Started,
     * so a concurrent userRemoveTarget that already flipped state to
     * Draining cannot grant a new reference.  Once retained the
     * target stays alive until targetRelease, regardless of slot
     * mutation in the meantime.
     *
     * `t` is held with a refcount across the slow ops below
     * (UserGetDataBuffer + enqueueTask).  Release on every exit path.
     */
    const uint32_t targetId = static_cast<uint32_t>(parallelRequest.fTargetID);
    CetusISCSIDextTarget *t = nullptr;
    if (targetId < kCetusISCSIDextMaxTargets) {
        /* No lock — workQueue serialises this state. */
        t = targetTryRetain(ivars->targets[targetId]);
    }

    /*
     * A task for a target that is gone (removed, or being removed) is
     * accepted and completed as DEVICE NOT PRESENT: the upper layers then
     * treat the device as detached.  A synchronous delivery failure makes
     * the SCSI family start its own recovery for the controller, which
     * holds up the next target's discovery.
     */
    auto completeDeviceGone = [&](const char *why) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — target %u %s: "
               "completing as device not present", targetId, why);
        if (!completion) {
            failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
            return;
        }
        SCSIUserParallelResponse r = {};
        r.version = kScsiUserParallelTaskResponseCurrentVersion1;
        r.fTargetID = parallelRequest.fTargetID;
        r.fControllerTaskIdentifier = parallelRequest.fControllerTaskIdentifier;
        r.fServiceResponse = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
        r.fCompletionStatus = kSCSITaskStatus_DeviceNotPresent;
        r.fBytesTransferred = 0;
        r.fSenseLength = 0;
        completion->retain();                   // completeParallelTask releases it
        completeParallelTask(completion, r, 0);
        if (response) *response = kSCSIServiceResponse_Request_In_Process;
    };

    if (!t) {
        completeDeviceGone("unavailable (no slot or draining)");
        return kIOReturnSuccess;
    }

    CetusISCSIDextUserClient *client = t->uc;
    if (!client) {
        targetRelease(t);
        completeDeviceGone("has no user client");
        return kIOReturnSuccess;
    }

    /* Map data direction. */
    uint8_t dataDirection = kCetusISCSIDextDataNone;
    switch (parallelRequest.fTransferDirection) {
        case kSCSIDataTransfer_FromTargetToInitiator:
            dataDirection = kCetusISCSIDextDataRead; break;
        case kSCSIDataTransfer_FromInitiatorToTarget:
            dataDirection = kCetusISCSIDextDataWrite; break;
        default:
            dataDirection = kCetusISCSIDextDataNone; break;
    }

    /* SAM-5 LUN extraction. */
    uint64_t lun = 0;
    {
        const uint8_t *lb = parallelRequest.fLogicalUnitBytes;
        lun = ((uint64_t)(lb[0] & 0x3F) << 8) | (uint64_t)lb[1];
    }

    /* Keep IOMaximumSegmentCount right for whoever reads it next; must
     * happen before this task is forwarded (see updateSegmentContract). */
    updateSegmentContract(this, ivars, targetId, lun,
                          parallelRequest.fCommandDescriptorBlock[0],
                          parallelRequest.fCommandDescriptorBlock[1], false);

    uint32_t transferLength = static_cast<uint32_t>(parallelRequest.fRequestedTransferCount);

    IOBufferMemoryDescriptor *dataBufDescForTask = nullptr;
    if ((dataDirection == kCetusISCSIDextDataRead || dataDirection == kCetusISCSIDextDataWrite)
        && transferLength > 0) {
        IOBufferMemoryDescriptor *dataBufDesc = nullptr;
        kern_return_t dataRet = UserGetDataBuffer(
            parallelRequest.fTargetID,
            parallelRequest.fControllerTaskIdentifier,
            &dataBufDesc);

        if (dataRet != kIOReturnSuccess || !dataBufDesc) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — REJECTED: "
                   "UserGetDataBuffer failed (ret=0x%x target=%llu taskID=%llu cdb0=0x%02x xferLen=%u)",
                   dataRet, parallelRequest.fTargetID, parallelRequest.fControllerTaskIdentifier,
                   parallelRequest.fCommandDescriptorBlock[0], transferLength);
            targetRelease(t);
            /* NOTE: dataBufDesc is NULL here (UserGetDataBuffer failed),
             * so no release is needed.  This early-reject path is
             * exercised at mount time on commands like
             * DetermineMediumWriteProtectState which Apple wraps with
             * IOMemoryDescriptor::withAddress over a STACK-allocated
             * buffer (SCSI_Sense_Data / UInt8 modeBuffer[16] —
             * IOSCSIBlockCommandsDevice.cpp:2117–2155).  If the
             * framework cannot translate that to a DriverKit-compatible
             * IOBufferMemoryDescriptor for the dext IPC boundary,
             * UserGetDataBuffer returns failure and we land here. */
            failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
            return kIOReturnSuccess;
        }

        uint64_t dataBufLen = 0;
        if (dataBufDesc->GetLength(&dataBufLen) != kIOReturnSuccess || dataBufLen == 0) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — REJECTED: "
                   "GetLength failed/zero target=%llu taskID=%llu cdb0=0x%02x xferLen=%u dataBufLen=%llu",
                   parallelRequest.fTargetID, parallelRequest.fControllerTaskIdentifier,
                   parallelRequest.fCommandDescriptorBlock[0], transferLength,
                   (unsigned long long)dataBufLen);
            /*
             * UserGetDataBuffer succeeded and handed us a +1 IOMD retain.
             * In this early-reject branch the IOMD never reaches
             * postTask, so the ownership-transfer contract does
             * NOT apply — caller still owns the +1, and we must release
             * it here before failing the task.  Without this release,
             * every GetLength==0 reject would leak the +1 retain.
             *
             * This path is rare in normal I/O (fio's randwrite never
             * hit GetLength==0) but mount-time probe sequences pass
             * sub-block-sized stack-backed IOMDs through the iig
             * boundary — those are the candidates for hitting this
             * branch if the framework's translation produces a
             * zero-length IOMD.
             */
            dataBufDesc->release();
            targetRelease(t);
            failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
            return kIOReturnSuccess;
        }

        /*
         * Multi-segment contract guard.  With segCount>1
         * advertised, the closed kernel framework builds fDextDataBuffer
         * from the task's DMA segment list.  If it ever materialises
         * fewer bytes than fRequestedTransferCount, transferring short
         * data would corrupt the I/O.  Fail the task loudly instead —
         * this log token shows whether the framework truncates
         * multi-segment buffers.
         */
        if (dataBufLen < transferLength) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — REJECTED: "
                   "MULTISEG-TRUNCATION dext buffer %llu B < requested %u B "
                   "(target=%llu taskID=%llu cdb0=0x%02x dir=%u)",
                   (unsigned long long)dataBufLen, transferLength,
                   parallelRequest.fTargetID, parallelRequest.fControllerTaskIdentifier,
                   parallelRequest.fCommandDescriptorBlock[0], dataDirection);
            dataBufDesc->release();
            targetRelease(t);
            failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
            return kIOReturnSuccess;
        }

        /*
         * IOMD ownership note (verified against Apple's
         * SCSIControllerDriverKit/IOUserSCSIParallelInterfaceController.iig
         * and SCSIControllerDriverKit.exports):
         *
         * UserGetDataBuffer is a framework-provided method (NOT a dext
         * callback — it is absent from the SCSIControllerDriverKit
         * exports list as a `_Invoke` symbol).  The dext invokes it
         * across the iig IPC boundary, and per iig out-parameter
         * convention for cross-process IOObject** results, the
         * framework hands the dext a +1 retain.  The dext owns that
         * retain.
         *
         * Never releasing the +1 leaks one IOMD per task.  Balancing it
         * with a SECOND retain in postTask (cmd->dataBufDesc) plus an
         * inline caller-side release after enqueueTask has a
         * fast-completion race window: under mount-time fskit.exfat
         * probes, the cmd dtor on the bridge async path can free the
         * IOMD before the inline release runs (use-after-free).
         *
         * The window is closed by transferring sole ownership of
         * the +1 into cmd inside postTask — single retain, single
         * release.  Caller does not release after enqueueTask; postTask
         * handles all early-return paths (including its own internal
         * failures) via inline release or via cmd dtor.
         */
        dataBufDescForTask = dataBufDesc;
    }

    /* Enqueue: the UC inserts a CetusISCSIDEXTVHBAPendingSCSICmd into
     * its target's pendingScsiCmds map (keyed by the encoded tag)
     * and fires AsyncCompletion.
     *
     * IOMD OWNERSHIP TRANSFER:
     * postTask UNCONDITIONALLY takes ownership of the +1 retain
     * on `dataBufDescForTask` from UserGetDataBuffer.  Every exit
     * path inside postTask either stores the IOMD into cmd (cmd dtor
     * later releases) or releases inline.  Callers MUST NOT release
     * after this call, even on enqueueTask failure — see postTask
     * commentary above for the mount-time UAF that motivates this
     * single-ownership rule. */
    kern_return_t enqRet = client->enqueueTask(
        parallelRequest.fTargetID,
        parallelRequest.fControllerTaskIdentifier,
        parallelRequest.fCommandDescriptorBlock,
        cdbSize,
        dataDirection,
        transferLength,
        parallelRequest.fTimeoutInMilliSec,
        lun,
        parallelRequest.fTaskTagIdentifier,
        completion,
        dataBufDescForTask);

    /* dataBufDescForTask is now owned by postTask (success path: cmd
     * holds the +1; failure path: postTask released inline).  Do NOT
     * release here — would double-release. */

    if (enqRet != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "UserProcessParallelTask — enqueueTask FAILED: 0x%x", enqRet);
        targetRelease(t);
        failParallelTask(parallelRequest, response, completion, this, SUPERDISPATCH);
        return kIOReturnSuccess;
    }

    *response = kSCSIServiceResponse_Request_In_Process;
    targetRelease(t);
    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  SCSI SAM task management                                           */
/* ------------------------------------------------------------------ */

/*
 * Acquire-and-retain the target for a task-mgmt op.  Returns nullptr
 * if the target slot is empty or the target is not in Started state.
 *
 * Caller MUST call targetRelease() on the returned pointer when done.
 */
static CetusISCSIDextTarget *
retainTargetForMgmt(CetusISCSIDextVHBA_IVars *ivars, uint32_t targetId)
{
    if (!ivars || targetId >= kCetusISCSIDextMaxTargets) return nullptr;
    /* No lock — workQueue serialises this state. */
    return targetTryRetain(ivars->targets[targetId]);
}

/*
 * Forward one SCSI task management function to the app, which sends it
 * to the target over iSCSI (RFC 7143 §11.5), and wait for the target's
 * answer.
 *
 * The framework calls the User*Request methods on the default queue
 * (workQueue) and expects the service response on return, so this waits
 * there, polling a slot that noteTaskMgmtResponse fills.  Everything the
 * app does while we wait avoids workQueue: the request leaves through
 * the submission ring (its doorbell is fired inline), the answer comes
 * back through the CompleteTaskMgmt selector's direct path, and SCSI
 * completions only queue up behind us.  The app gives the target 10 s;
 * we give up after 15 s.
 *
 * Mapping (iSCSI TMF response → SAM service response):
 *   0 FUNCTION COMPLETE, 1 TASK DOES NOT EXIST   → FUNCTION COMPLETE
 *   2 LUN DOES NOT EXIST, 5 NOT SUPPORTED,
 *   6 AUTHORIZATION FAILED, 255 REJECTED          → FUNCTION REJECTED
 *   no answer (session lost, timeout)             → SERVICE DELIVERY OR TARGET FAILURE
 */
static uint32_t
forwardTaskMgmt(CetusISCSIDextVHBA_IVars *ivars, uint32_t targetId, uint64_t lun,
                uint8_t function, uint64_t kernelTaskTag)
{
    if (!ivars) return kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
    ivars->stats.mgmtFromFramework.fetch_add(1, std::memory_order_relaxed);

    CetusISCSIDextTarget *t = retainTargetForMgmt(ivars, targetId);
    if (!t || !t->uc) {
        if (t) targetRelease(t);
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "task management fn=%u target=%u lun=%llu — no target",
               function, targetId, lun);
        ivars->stats.mgmtCompleted.fetch_add(1, std::memory_order_relaxed);
        return kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
    }

    /* ABORT TASK names the kernel's tag; the app knows our task tag. */
    uint32_t refTaskTag = 0;
    if (function == kCetusISCSIDextTaskMgmtAbortTask) {
        for (const auto &kv : t->pendingScsiCmds) {
            if (kv.second && kv.second->taggedTaskID == kernelTaskTag && kv.second->lun == lun) {
                refTaskTag = kv.first;
                break;
            }
        }
        if (refTaskTag == 0) {
            /* Not outstanding here: already completed — nothing to abort. */
            targetRelease(t);
            ivars->stats.mgmtCompleted.fetch_add(1, std::memory_order_relaxed);
            return kSCSIServiceResponse_FUNCTION_COMPLETE;
        }
    }

    uint32_t mgmtTag = ivars->nextMgmtTag.fetch_add(1, std::memory_order_relaxed);
    if (mgmtTag == 0) mgmtTag = ivars->nextMgmtTag.fetch_add(1, std::memory_order_relaxed);
    CetusISCSIDextVHBA_IVars::TaskMgmtWait *wait = nullptr;
    for (auto &w : ivars->taskMgmtWaits) {
        uint32_t expected = 0;
        if (w.mgmtTag.compare_exchange_strong(expected, mgmtTag, std::memory_order_acq_rel)) {
            w.response.store(-1, std::memory_order_release);
            wait = &w;
            break;
        }
    }
    if (!wait) {
        targetRelease(t);
        ivars->stats.mgmtCompleted.fetch_add(1, std::memory_order_relaxed);
        return kSCSIServiceResponse_FUNCTION_REJECTED;
    }

    kern_return_t kr = t->uc->enqueueTaskMgmt(mgmtTag, targetId, lun, function, refTaskTag);
    targetRelease(t);

    int32_t answer = -1;
    if (kr == kIOReturnSuccess) {
        for (uint32_t waited = 0; waited < 15000; waited++) {
            answer = wait->response.load(std::memory_order_acquire);
            if (answer >= 0) break;
            IOSleep(1);
        }
    }
    wait->mgmtTag.store(0, std::memory_order_release);

    uint32_t service;
    if (answer == 0x00 || answer == 0x01) {
        service = kSCSIServiceResponse_FUNCTION_COMPLETE;
    } else if (answer == 0x02 || answer == 0x05 || answer == 0x06 || answer == 0xFF) {
        service = kSCSIServiceResponse_FUNCTION_REJECTED;
    } else {
        service = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "task management fn=%u target=%u lun=%llu ref=%u mgmtTag=%u "
           "enqueue=0x%x answer=%d → service response %u",
           function, targetId, lun, refTaskTag, mgmtTag, kr, answer, service);
    ivars->stats.mgmtCompleted.fetch_add(1, std::memory_order_relaxed);
    return service;
}

void
CetusISCSIDextVHBA::noteTaskMgmtResponse(uint32_t mgmtTag, uint8_t response)
{
    if (!ivars || mgmtTag == 0) return;
    for (auto &w : ivars->taskMgmtWaits) {
        if (w.mgmtTag.load(std::memory_order_acquire) == mgmtTag) {
            w.response.store(response, std::memory_order_release);
            return;
        }
    }
}

kern_return_t
CetusISCSIDextVHBA::UserAbortTaskRequest_Impl(
    uint64_t theT, uint64_t theL, uint64_t theQ, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), theL,
                                 kCetusISCSIDextTaskMgmtAbortTask, theQ);
    if (response) *response = r;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserAbortTaskSetRequest_Impl(
    uint64_t theT, uint64_t theL, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), theL,
                                 kCetusISCSIDextTaskMgmtAbortTaskSet, 0);
    if (response) *response = r;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserClearACARequest_Impl(
    uint64_t theT, uint64_t theL, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), theL,
                                 kCetusISCSIDextTaskMgmtClearACA, 0);
    if (response) *response = r;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserClearTaskSetRequest_Impl(
    uint64_t theT, uint64_t theL, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), theL,
                                 kCetusISCSIDextTaskMgmtClearTaskSet, 0);
    if (response) *response = r;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserLogicalUnitResetRequest_Impl(
    uint64_t theT, uint64_t theL, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), theL,
                                 kCetusISCSIDextTaskMgmtLUNReset, 0);
    if (response) *response = r;
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::UserTargetResetRequest_Impl(uint64_t theT, uint32_t *response)
{
    uint32_t r = forwardTaskMgmt(ivars, static_cast<uint32_t>(theT), 0,
                                 kCetusISCSIDextTaskMgmtTargetReset, 0);
    if (response) *response = r;
    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  UserClient interface (LOCALONLY)                                   */
/* ------------------------------------------------------------------ */

/*
 * attachUserClient — bookkeeping only under the new design.
 *
 * The previous implementation maintained a clients[64] array to track
 * which UCs were attached to the HBA so task-mgmt callbacks could
 * scan them.  Under the refactored design each UC owns exactly one
 * target, the target's pointer is installed in targets[targetId] in
 * userCreateTarget, and routing goes via targets[t]->uc.  The old
 * clients[] / nextClientId pair has no remaining function — we
 * simply bump refCnt for telemetry and return a synthetic clientId
 * derived from refCnt.
 */
uint32_t
CetusISCSIDextVHBA::attachUserClient(CetusISCSIDextUserClient * client)
{
    if (!ivars || !client) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "attachUserClient — FAILED: ivars=%p client=%p",
               ivars, client);
        return UINT32_MAX;
    }

    uint32_t newCnt = ivars->refCnt.fetch_add(1, std::memory_order_relaxed) + 1;
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "attachUserClient — refCnt=%u (synthetic clientId)", newCnt);

    /*
     * First consumer since the last one left: the shared rings still hold
     * the previous connection's state.  Entries left in them belong to
     * tasks that were already completed when that connection's targets
     * were removed (drainPendingTasks), and a drainerRunning flag left at
     * 1 by a consumer that stopped mid-drain would stop us from ever
     * ringing the new consumer's doorbell.  Start both rings empty and
     * idle.
     */
    if (newCnt == 1) {
        CetusISCSIDextRingHeader *rings[2] = { ivars->submissionHdr, ivars->completionHdr };
        for (CetusISCSIDextRingHeader *h : rings) {
            if (!h) continue;
            const uint32_t head = __atomic_load_n(&h->head, __ATOMIC_ACQUIRE);
            const uint32_t tail = __atomic_load_n(&h->tail, __ATOMIC_ACQUIRE);
            if (head != tail || __atomic_load_n(&h->drainerRunning, __ATOMIC_ACQUIRE) != 0) {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "attachUserClient — resetting ring: %u stale entr%s, drainerRunning=%u",
                       head - tail, (head - tail) == 1 ? "y" : "ies",
                       __atomic_load_n(&h->drainerRunning, __ATOMIC_ACQUIRE));
            }
            __atomic_store_n(&h->tail, head, __ATOMIC_RELEASE);
            __atomic_store_n(&h->drainerRunning, 0, __ATOMIC_RELEASE);
            __atomic_store_n(&h->waitersWaiting, 0, __ATOMIC_RELEASE);
        }
    }
    return newCnt;
}

void
CetusISCSIDextVHBA::detachUserClient(CetusISCSIDextUserClient * client)
{
    if (!ivars || !client) return;

    uint32_t old = ivars->refCnt.fetch_sub(1, std::memory_order_acq_rel);
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "detachUserClient — refCnt %u → %u",
           old, (old > 0 ? old - 1 : 0));
}

/* ------------------------------------------------------------------ */
/*  userCreateTarget / userRemoveTarget                                 */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextVHBA::userCreateTarget(const void * args, uint32_t argsSize,
                                   CetusISCSIDextUserClient * client)
{
    if (!ivars || !args || argsSize < sizeof(CetusISCSIDextCreateTargetArgs) || !client) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — FAILED: bad argument "
               "(ivars=%p args=%p argsSize=%u client=%p)", ivars, args, argsSize, client);
        return kIOReturnBadArgument;
    }

    const CetusISCSIDextCreateTargetArgs *a =
        static_cast<const CetusISCSIDextCreateTargetArgs *>(args);
    if (a->targetId == kCetusISCSIDextInitiatorID) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — FAILED: target id %u is the "
               "controller's own SCSI ID", a->targetId);
        return kIOReturnBadArgument;
    }


    os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — request: id=%u type=0x%02x "
           "capacity=%llu blocks blockSize=%u removable=%u readOnly=%u",
           a->targetId, a->deviceType, a->capacityBlocks,
           a->blockSize, a->removable, a->readOnly);

    if (a->targetId >= kCetusISCSIDextMaxTargets) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — FAILED: targetId=%u >= max=%u",
               a->targetId, kCetusISCSIDextMaxTargets);
        return kIOReturnBadArgument;
    }

    /*
     * Allocate the new CetusISCSIDextTarget.  Trivial ctor (no lock alloc,
     * no syscalls — just zero-initialise atomic counters).
     */
    auto *t = new CetusISCSIDextTarget();
    if (!t) {
        return kIOReturnNoMemory;
    }

    /* Set-once metadata. */
    t->targetId       = a->targetId;
    t->capacityBlocks = a->capacityBlocks;
    t->blockSize      = a->blockSize;
    t->deviceType     = a->deviceType;
    t->removable      = a->removable;
    t->readOnly       = a->readOnly;
    memcpy(t->vendorId,  a->vendorId,  kCetusISCSIDextVendorIdLength);
    memcpy(t->productId, a->productId, kCetusISCSIDextProductIdLength);
    memcpy(t->iqn,       a->iqn,       kCetusISCSIDextMaxIQNLength);
    t->iqn[kCetusISCSIDextMaxIQNLength - 1] = '\0';
    t->uc = client;     /* borrowed back-pointer; UC owns t */

    if (t->iqn[0] != '\0') {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — target %u IQN=\"%{public}s\"",
               a->targetId, t->iqn);
    }

    /*
     * Install in slot AND publish to UC's ownedTarget under hbaLock,
     * then transition state to Started — all in the SAME critical
     * section.  This eliminates the previous race window in which:
     *   (a) slot was installed under hbaLock,
     *   (b) lock dropped,
     *   (c) setOwnedTarget(t) ran lock-free,
     * during which a concurrent userRemoveTarget could observe
     * t->uc==client (set at line ~261 above) but the UC's ownedTarget
     * was nullptr — leaving the two views of ownership inconsistent.
     *
     * setOwnedTarget takes the UC's ucLock.  Lock order is hbaLock →
     * ucLock; userRemoveTarget acquires only hbaLock at step 1, so
     * no inverse-order acquisition can deadlock.  Verified call sites:
     *   - postTask: ucLock first (resolves ownedTarget), then targetLock.
     *     Never touches hbaLock.  No conflict.
     *   - drainPendingTasks: ucLock briefly to read ownedTarget, then
     *     targetLock.  Never touches hbaLock.  No conflict.
     */
    bool installed = false;
    {
        /* No lock — workQueue serialises this state. */
        if (ivars->targets[a->targetId] != nullptr) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — FAILED: target %u "
                   "slot already occupied", a->targetId);
        } else {
            ivars->targets[a->targetId] = t;
            client->setOwnedTarget(t);
            t->state.store(CetusISCSIDextTargetState_Started, std::memory_order_release);
            installed = true;
            ivars->stats.targetCount.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (!installed) {
        /* Slot lost — discard the freshly-allocated target.  Pending
         * maps are empty, ~CetusISCSIDextTarget frees targetLock. */
        delete t;
        return kIOReturnExclusiveAccess;
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget — installed target %u, "
           "dispatching UserCreateTargetForID on auxiliary queue", a->targetId);

    /*
     * Dispatch UserCreateTargetForID on the auxiliary queue (avoids
     * Default Queue deadlock — see WWDC 2020 10210).  If the
     * framework call fails we roll back: state→Draining, slot clear,
     * UC's ownedTarget cleared, target deleted.
     *
     * RETAIN DISCIPLINE for the captured pointers:
     *   - capturedClient gets a paired retain()/release() across
     *     DispatchAsync.  Without this, the UC could be freed by
     *     IOKit refcount drop between dispatch and block execution,
     *     and the rollback would dereference a freed UC.
     *   - capturedTarget is a target that's currently installed in
     *     the VHBA's slot AND has uc=client.  A racing userRemoveTarget
     *     can transition state→Draining and tear it down.  We protect
     *     against that with a "claim ownership of teardown" check
     *     inside the block — only the path that successfully flips
     *     state Started→Draining via CAS owns the destruction.  The
     *     other paths (concurrent userRemoveTarget, UC::free) check
     *     the same state and skip.
     */
    uint32_t capturedTargetId = a->targetId;
    CetusISCSIDextUserClient *capturedClient = client;
    CetusISCSIDextTarget *capturedTarget = t;
    capturedClient->retain();   /* paired with release at end of block */

    /*
     * Ordering: a target removed just before (a reconnect) has its
     * UserDestroyTargetForID queued interruptQueue → auxiliaryQueue.  The
     * create takes the same two serial hops, so it always runs after any
     * destroy queued before it; dispatched straight to the auxiliary
     * queue it could overtake a destroy still waiting behind completions
     * on the interrupt queue, and the framework then refused the create.
     * A create that still fails is retried briefly before rolling back.
     */
    IODispatchQueue *auxQ = ivars->auxiliaryQueue;
    auto createBlock = ^{
        kern_return_t createRet = kIOReturnError;
        for (int attempt = 1; attempt <= 10; attempt++) {
            createRet = UserCreateTargetForID(capturedTargetId, nullptr);
            if (createRet == kIOReturnSuccess) {
                if (attempt > 1) {
                    os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget [aux queue] — "
                           "UserCreateTargetForID(%u) succeeded on attempt %d", capturedTargetId, attempt);
                }
                break;
            }
            /* Removed meanwhile (slot cleared or reused): stop, and let the
             * rollback below see that it no longer owns the target. */
            if (ivars->targets[capturedTargetId] != capturedTarget ||
                capturedTarget->state.load(std::memory_order_acquire) != CetusISCSIDextTargetState_Started) break;
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget [aux queue] — "
                   "UserCreateTargetForID(%u) attempt %d failed: 0x%x; retrying",
                   capturedTargetId, attempt, createRet);
            IOSleep(200);
        }
        if (createRet != kIOReturnSuccess) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget [aux queue] — "
                   "UserCreateTargetForID(%u) FAILED: 0x%x — rolling back",
                   capturedTargetId, createRet);

            /* Claim teardown ownership: CAS state Started→Draining.
             * If the CAS fails, somebody else (userRemoveTarget or
             * UC::free) is already tearing this target down — skip
             * the rollback entirely, including the slot clear and
             * the delete, to avoid double-tearing-down. */
            uint32_t expected = CetusISCSIDextTargetState_Started;
            const bool claimed = capturedTarget->state.compare_exchange_strong(
                expected,
                CetusISCSIDextTargetState_Draining,
                std::memory_order_acq_rel,
                std::memory_order_acquire);

            if (claimed) {
                while (capturedTarget->refCnt.load(std::memory_order_acquire) > 0) {
                    IOSleep(1);
                }

                {
                    /* No lock — workQueue serialises this state. */
                    if (ivars->targets[capturedTargetId] == capturedTarget) {
                        ivars->targets[capturedTargetId] = nullptr;
                    }
                }
                capturedClient->setOwnedTarget(nullptr);
                capturedTarget->state.store(CetusISCSIDextTargetState_Stopped,
                                             std::memory_order_release);
                /* Rollback path: undo the targetCount++ from the
                 * synchronous install above. */
                ivars->stats.targetCount.fetch_sub(1, std::memory_order_relaxed);
                delete capturedTarget;
            } else {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "userCreateTarget [aux queue] — "
                       "rollback skipped: target %u already torn down by "
                       "concurrent path", capturedTargetId);
            }
        }
        capturedClient->release();   /* paired with retain before dispatch */
    };
    if (ivars->interruptQueue) {
        ivars->interruptQueue->DispatchAsync(^{ auxQ->DispatchAsync(createBlock); });
    } else {
        auxQ->DispatchAsync(createBlock);
    }

    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextVHBA::userRemoveTarget(uint32_t targetId,
                                   CetusISCSIDextUserClient * client)
{
    if (!ivars || targetId >= kCetusISCSIDextMaxTargets) {
        return kIOReturnBadArgument;
    }

    /*
     * Step 1 (under hbaLock): find the target in the slot, validate
     * ownership, CAS state Started→Draining to claim teardown.
     *
     * The CAS-claim coordinates with UC::free's emergency teardown
     * path: only ONE path can flip
     * Started→Draining successfully; the loser observes
     * state!=Started and aborts its teardown.  After this point, no
     * new targetTryRetain can succeed (the CAS loop sees state!=Started
     * and returns nullptr), so the in-flight count can only decrease.
     */
    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->targets[targetId];
        if (!t) {
            return kIOReturnNotFound;
        }
        if (t->uc != client) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget — FAILED: client %p does "
                   "not own target %u (owner=%p)", client, targetId, t->uc);
            return kIOReturnNotPermitted;
        }
        uint32_t expected = CetusISCSIDextTargetState_Started;
        const bool claimed = t->state.compare_exchange_strong(
            expected,
            CetusISCSIDextTargetState_Draining,
            std::memory_order_acq_rel,
            std::memory_order_acquire);
        if (!claimed) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget — target %u already "
                   "draining/stopped (state=%u); concurrent path owns teardown",
                   targetId, expected);
            return kIOReturnNotFound;
        }
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget — target %u state→Draining; "
           "draining pending cmds", targetId);

    /*
     * Step 2 (lock-free w.r.t. hbaLock; uses target->targetLock
     * internally): drain pending SCSI + mgmt cmds.  After drain
     * returns, the maps are empty.  drainPendingTasks is idempotent:
     * even if a stray completion races in afterwards, the map find
     * returns end() and the completion is silently dropped.
     */
    if (client) {
        client->drainPendingTasks();
    }

    /*
     * Step 3: wait for in-flight references (held by concurrent
     * UserProcessParallelTask paths or task-mgmt entry points) to
     * drop to 0.  Brief poll — those paths are short.
     *
     * Note this is NOT a busy-wait-as-signal; it's a quiesce wait
     * after the state transition has guaranteed no new references
     * can be granted.  The expected wait time is sub-millisecond.
     */
    while (t->refCnt.load(std::memory_order_acquire) > 0) {
        IOSleep(1);
    }

    /*
     * Step 4 (under hbaLock): clear the slot.  After this no new
     * UserProcessParallelTask can find the target.
     */
    {
        /* No lock — workQueue serialises this state. */
        if (ivars->targets[targetId] == t) {
            ivars->targets[targetId] = nullptr;
        }
    }
    updateSegmentContract(this, ivars, targetId, 0, 0xFF, 0, true);

    /*
     * Step 5: clear UC's ownedTarget pointer.  UC must not retain a
     * pointer to a target we're about to delete.
     */
    if (client) {
        client->setOwnedTarget(nullptr);
    }

    /*
     * Step 6: state→Stopped and delete.  At this point:
     *   - state is Draining (no new targetTryRetain), about to be Stopped;
     *   - refCnt is 0 (all in-flight referencers released);
     *   - slot is cleared (no new lookups);
     *   - UC's ownedTarget is cleared (UC dropped its pointer).
     * So we own t exclusively and can delete safely.
     */
    t->state.store(CetusISCSIDextTargetState_Stopped, std::memory_order_release);
    ivars->stats.targetCount.fetch_sub(1, std::memory_order_relaxed);
    delete t;

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget — target %u destroyed; "
           "dispatching UserDestroyTargetForID on auxiliary queue", targetId);

    /*
     * Completions are delivered on interruptQueue (completeParallelTask),
     * and drainPendingTasks above has just queued one for every task this
     * target still had.  The framework must receive them before the
     * target is destroyed: a completion that arrives for a target it has
     * already torn down is dropped, and its SCSIParallelTask never goes
     * back to the controller's pool (after enough such disconnects under
     * load the pool is empty and new targets cannot even send INQUIRY).
     * interruptQueue is serial, so hopping through it orders the destroy
     * after every completion already queued.
     */
    uint32_t capturedId = targetId;
    IODispatchQueue *aux = ivars->auxiliaryQueue;
    auto destroy = ^{
        aux->DispatchAsync(^{
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget [aux queue] — UserDestroyTargetForID(%u) start", capturedId);
            kern_return_t r = UserDestroyTargetForID(capturedId);
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "userRemoveTarget [aux queue] — UserDestroyTargetForID(%u) done: 0x%x", capturedId, r);
        });
    };
    if (ivars->interruptQueue) {
        ivars->interruptQueue->DispatchAsync(destroy);
    } else {
        destroy();
    }

    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Task completion helpers                                            */
/* ------------------------------------------------------------------ */

IODispatchQueue *
CetusISCSIDextVHBA::workQueueRef()
{
    /* Borrowed pointer to the IOService default queue captured by
     * Start_Impl via CopyDispatchQueue.  Caller MUST NOT release —
     * the +1 retain belongs to the VHBA and is dropped in free().
     * Safe to use for the duration of any single UC method (UC
     * lifetime is bounded by VHBA's). */
    return ivars ? ivars->workQueue : nullptr;
}

IODispatchQueue *
CetusISCSIDextVHBA::interruptQueueRef()
{
    /* Borrowed pointer.  See IIG comment for lifetime rules. */
    return ivars ? ivars->interruptQueue : nullptr;
}

void
CetusISCSIDextVHBA::completeParallelTask(OSAction * action,
                                       SCSIUserParallelResponse resp,
                                       uint32_t taskTag)
{
    completeParallelTaskAndRelease(action, resp, taskTag, nullptr);
}

void
CetusISCSIDextVHBA::completeParallelTaskAndRelease(OSAction * action,
                                                SCSIUserParallelResponse resp,
                                                uint32_t taskTag,
                                                IOBufferMemoryDescriptor *dataBufDesc)
{
    if (!action) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "completeParallelTask — FAILED: action is NULL");
        if (dataBufDesc) {
            dataBufDesc->release();
        }
        notifyTaskCompleted(taskTag);
        return;
    }

    /*
     * Deadlock avoidance.
     *
     * ParallelTaskCompletion(action, resp, SUPERDISPATCH) is a synchronous
     * super-class call that hands control to the framework's binary glue
     * (UserCompleteParallelTask, IOUserSCSIParallelInterfaceController.iig:766)
     * → kernel-side CompleteSCSITask → CommandCompleted → upper SCSI layer.
     * The upper layer can synchronously re-issue another SCSI command,
     * landing as UserProcessParallelTask on our Default Queue.  If
     * Default Queue is blocked on a lock that the queue currently
     * running this method holds (e.g., an IOLock acquired during the
     * task lifecycle), we deadlock: framework upcall waits for Default
     * Queue, Default Queue waits for the lock, and this queue is
     * parked inside ParallelTaskCompletion holding the lock.
     *
     * Mitigation: dispatch the actual ParallelTaskCompletion call onto
     * the dedicated interruptQueue.  This is the third queue in the
     * 3-queue model (CetusISCSIDextVHBA.iig:28-33: Default / Auxiliary /
     * Interrupt) — Apple's documented home for completion handling.
     * No DEXT-side lock is held while running on interruptQueue, so
     * any framework upcall through SUPERDISPATCH can find Default
     * Queue idle and proceed without deadlock.
     *
     * The double-async hop is:
     *   ringQueue → completionQueue (UC) → interruptQueue (VHBA) → ParallelTaskCompletion
     *
     * Stats accounting moved into the dispatched lambda so it counts
     * the actual delivered completion, not the dispatch.
     */
    if (!ivars || !ivars->interruptQueue) {
        /* Fallback: queues weren't created (init path failed).  Run
         * inline rather than leak the action retain. */
        ParallelTaskCompletion(action, resp, SUPERDISPATCH);
        action->release();
        if (dataBufDesc) {
            dataBufDesc->release();
        }
        if (ivars) {
            ivars->stats.scsiCompleted.fetch_add(1, std::memory_order_relaxed);
        }
        notifyTaskCompleted(taskTag);
        return;
    }

    CetusISCSIDextVHBA *capturedHba          = this;
    OSAction        *capturedAction       = action;
    SCSIUserParallelResponse capturedResp = resp;
    uint32_t capturedTaskTag              = taskTag;
    IOBufferMemoryDescriptor *capturedDataBufDesc = dataBufDesc;
    /*
     * Resolve `&super::_Dispatch` HERE in the member-function scope
     * where `super` is a valid typedef, then capture into the block.
     * Inside an ObjC block the `super::` qualifier may or may not
     * resolve depending on compiler — capturing the resolved value
     * sidesteps the question.  Same pattern as the static
     * failParallelTask helper above.
     */
    OSDispatchMethod capturedSuperDispatch = SUPERDISPATCH;

    ivars->interruptQueue->DispatchAsync(^{
        capturedHba->ParallelTaskCompletion(capturedAction,
                                            capturedResp,
                                            capturedSuperDispatch);
        capturedAction->release();
        if (capturedDataBufDesc) {
            capturedDataBufDesc->release();
        }
        if (capturedHba->ivars) {
            capturedHba->ivars->stats.scsiCompleted.fetch_add(1, std::memory_order_relaxed);
        }
        capturedHba->notifyTaskCompleted(capturedTaskTag);
    });
}

/* ------------------------------------------------------------------ */
/*  detachOrphanedTarget — emergency slot clear from UC::free()         */
/* ------------------------------------------------------------------ */

void
CetusISCSIDextVHBA::detachOrphanedTarget(CetusISCSIDextTarget *t)
{
    if (!ivars || !t) return;

    /* Clear the slot if it currently points at this target.  Other
     * slots may legitimately be different targets owned by other
     * UCs, so we don't blindly nuke the array. */
    /* No lock — workQueue serialises this state. */
    if (t->targetId < kCetusISCSIDextMaxTargets
        && ivars->targets[t->targetId] == t) {
        ivars->targets[t->targetId] = nullptr;
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "detachOrphanedTarget — cleared slot %u",
               t->targetId);
        updateSegmentContract(this, ivars, t->targetId, 0, 0xFF, 0, true);
    }
}

/*
 * There is no DEXT-side READ copy path: RULE 1 (zero-copy) applies.
 * The user-space iSCSI session
 * recv()s Data-In bytes directly into the bridge slotWritePtr mapping
 * (see IscsiConnection::setDataInTargetCallback wiring); the DEXT only
 * signals task completion via ParallelTaskCompletion.  No DEXT-side
 * memcpy of READ payload exists in any code path.
 */
