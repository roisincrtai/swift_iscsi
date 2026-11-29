/*
 * CetusISCSIDextUserClient.cpp
 *
 * Per-client IOUserClient for the CetusISCSIDext HBA.
 *
 * Architecture:
 *
 *   Each UserClient owns exactly one CetusISCSIDextTarget (`ownedTarget`
 *   ivar, set at userCreateTarget, cleared at userRemoveTarget).  The
 *   target carries the per-target state machine, refcount, lock, and
 *   pending-cmd maps (see CetusISCSIDextInternal.h):
 *
 *       target->state                : atomic Stopped/Started/Draining
 *       target->refCnt               : atomic; CAS-guarded retain
 *       target->targetLock           : IOLock; guards map mutations
 *       target->pendingScsiCmds      : map keyed by encoded taskTag
 *       target->pendingMgmtCmds      : map keyed by mgmtTag
 *
 *   The UC ivars carry:
 *     - state machine (ucState) and refcount (refCnt) for the UC
 *       object itself (lifecycle bookkeeping; the IOKit framework
 *       still controls ultimate release);
 *     - ucLock — guards mutations of the OSAction* callback
 *       handles + the ownedTarget pointer.  Allocated once at init,
 *       freed once at free.
 *     - ownedTarget — pointer to the target this UC owns (1:1).
 *
 *   Tag encoding: enqueueTask assigns
 *       tag = encodeTaskTag(targetId, target->nextTaskTag++)
 *   so any consumer (completeTaskFromApp, CopyClientMemoryForType_Impl)
 *   can decode targetId from a bare tag and look the cmd up in the
 *   target's map.
 *
 *   Submission: postTask allocates CetusISCSIDEXTVHBAPendingSCSICmd,
 *   wraps it in std::unique_ptr, emplaces under target->targetLock,
 *   snapshots the bridge's ioTaskCallbackAction under ucLock, then
 *   fires AsyncCompletion lock-free.  Insertion into the queue IS
 *   the submission point — no bridge ack handshake.
 *
 *   Completion: completeTaskFromApp finds the cmd in the target's
 *   pendingScsiCmds map under target->targetLock, moves the
 *   unique_ptr out (erasing the map entry), drops the lock, and
 *   completes via ParallelTaskCompletion.  The cmd's unique_ptr
 *   destructor runs the cmd dtor which releases the retained UC /
 *   OSAction / IOMD.
 *
 *   Drain: drainPendingTasks transitions target->state → Draining if
 *   not already there, then iteratively snapshots-and-completes every
 *   cmd in the target's pendingScsiCmds + pendingMgmtCmds maps.
 *   After drain returns, both maps are empty and stay empty (no new
 *   cmds can be inserted because postTask checks state).
 */

#include <stdio.h>
#include <string.h>
#include <os/log.h>

#include <atomic>
#include <algorithm>
#include <memory>
#include <unordered_map>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IODispatchQueue.h>
#include <DriverKit/IOMemoryDescriptor.h>
#include <DriverKit/IOMemoryMap.h>
#include <DriverKit/OSData.h>
#include <DriverKit/IORPC.h>

#include "CetusISCSIDextUserClient.h"
#include "CetusISCSIDextVHBA.h"
#include "CetusISCSIDextSharedTypes.h"
#include "CetusISCSIDextInternal.h"

#define LOG_PREFIX "CetusISCSIDextUC: "

/*
 * DriverKit's public SDK does not export IOMapTypes.h, but
 * IOUserClient::clientMemoryForType still consumes the xnu mapping option
 * bits.  xnu/iokit/IOKit/IOMapTypes.h defines kIOMapReadOnly as 0x00001000.
 */
static constexpr uint64_t kCetusISCSIDextIOMapReadOnly = 0x00001000ull;

/* ------------------------------------------------------------------ */
/*  IVars                                                              */
/* ------------------------------------------------------------------ */

/*
 * Fields fall into three classes:
 *
 *   1. Lifecycle (atomic):
 *        ucState, refCnt
 *
 *   2. Mutation under ucLock:
 *        ioTaskCallbackAction, taskMgmtCallbackAction, ownedTarget
 *
 *   3. Set-once at Start; read-only after:
 *        hba, completionQueue, auxQueue, clientId
 *
 * Pre-refactor fields removed:
 *   - queueLock (sleeping mutex)        → ucLock (same kind, scoped
 *                                          to callback-handle and
 *                                          ownedTarget mutations);
 *                                          per-target map mutations
 *                                          now use target->targetLock
 *   - draining bool                     → encoded in target->state
 *                                          (Draining)
 *   - opened bool                       → ucState != Stopped
 *   - m_pendingScsiCmds / m_pendingMgmtCmds → moved to target
 *   - nextTaskTag (uint32 counter)      → moved to target as
 *                                          atomic<uint32_t>
 *   - clientId synthetic field          → moved to a synthetic id
 *                                          assigned at attachUserClient
 *                                          (not stored on UC)
 */
struct CetusISCSIDextUserClient_IVars {
    /* ----- Lifecycle (all atomic) ----- */
    std::atomic<uint32_t>       ucState{CetusISCSIDextUCState_Stopped};
    std::atomic<uint32_t>       refCnt{0};

    /* ----- Set-once at Start; read-only after ----- */
    CetusISCSIDextVHBA            *hba             = nullptr;
    /* No completionQueue — completeTaskFromApp runs inline on
     * VHBA's workQueue. */
    IODispatchQueue            *auxQueue        = nullptr;
    uint32_t                    clientId        = 0;

    /* ----- No ucLock — all UC ivar mutations are serialised by
     *       VHBA's workQueue (UC entry points DispatchSync onto it).
     *       See CetusISCSIDextInternal.h "No locks — single-work-queue
     *       serialisation" for the architecture. ----- */

    /* The single target this UC owns (1:1 ownership).  Set by
     * setOwnedTarget under ucLock; cleared by setOwnedTarget(nullptr)
     * before the target is deleted in userRemoveTarget. */
    CetusISCSIDextTarget          *ownedTarget = nullptr;

    /* DriverKit-official async-callback handles.  Saved from
     * arguments->completion when the bridge calls
     * IOConnectCallAsyncStructMethod.  Released in free(). */
    OSAction                   *ioTaskCallbackAction   = nullptr;
    OSAction                   *taskMgmtCallbackAction = nullptr;
};

/* ------------------------------------------------------------------ */
/*  postTask — allocate cmd, emplace into target map, ring-submit       */
/* ------------------------------------------------------------------ */

/*
 * postTask — per-target submission.
 *
 *   LOCK-FREE   : new CetusISCSIDEXTVHBAPendingSCSICmd; IOKit retains on
 *                 completionAction / uc / dataBufDesc.  Allocate the
 *                 wrapping unique_ptr.
 *   ucLOCKED    : snapshot ioTaskCallbackAction (retain).
 *   targetLOCKED: assign tag = encodeTaskTag(targetId, target->nextTaskTag++);
 *                 emplace unique_ptr into target->pendingScsiCmds.
 *   LOCK-FREE   : pack scalars; AsyncCompletion(callbackAction, ...);
 *                 release the snapshot retain.
 *
 * Locks are acquired in TWO separate scopes, each delimited by a
 * ScopedIOLock RAII guard.  No lock is held across the
 * AsyncCompletion call (which can block on the kernel mach-msg
 * pipe).
 *
 * IOMD OWNERSHIP CONTRACT:
 * postTask UNCONDITIONALLY takes ownership of the +1 retain on
 * `dataBufDesc` that the caller obtained from
 * IOUserSCSIParallelInterfaceController::UserGetDataBuffer().  Every
 * exit path either (a) stores the IOMD into cmd->dataBufDesc — in
 * which case the cmd dtor on completion / drain releases the +1, or
 * (b) explicitly releases `dataBufDesc` before returning.  Callers
 * MUST NOT release after calling enqueueTask/postTask.  A caller-side
 * retain+release pair would leave a window: under fast completion
 * (mount-time fskit.exfat probes), an inline release after
 * enqueueTask can race with the cmd dtor's release executing on
 * the bridge async path, producing a use-after-free when the kernel
 * subsequently touches the freed IOBufferMemoryDescriptor wrapping a
 * stack-allocated probe buffer.
 */
static kern_return_t
postTask(CetusISCSIDextUserClient *uc,
         CetusISCSIDextUserClient_IVars *ivars,
         uint64_t targetID,
         uint64_t controllerTaskID,
         const uint8_t *cdb,
         uint8_t cdbLength,
         uint8_t dataDirection,
         uint32_t transferLength,
         uint32_t timeoutMs,
         uint64_t lun,
         uint64_t taggedTaskID,
         OSAction *completionAction,
         IOBufferMemoryDescriptor *dataBufDesc)
{
    if (!uc || !ivars) {
        /* Caller's +1 retain on dataBufDesc is ours to release. */
        if (dataBufDesc) dataBufDesc->release();
        return kIOReturnNotReady;
    }

    /* Resolve the UC's owned target under ucLock.  This pointer is
     * borrowed only — the target's lifetime is bounded by the UC,
     * so as long as we're inside a UC method the target cannot be
     * freed under us. */
    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->ownedTarget;
    }

    if (!t) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "postTask — REJECTED: UC has no owned target "
               "(target=%llu ctrlID=%llu)", targetID, controllerTaskID);
        if (dataBufDesc) dataBufDesc->release();
        return kIOReturnNotReady;
    }

    /* NOTE: state == Started is checked ATOMICALLY with the map
     * insertion under target->targetLock below — single check at
     * the only point that matters. */

    /* ---------- LOCK-FREE: allocate cmd + retain refcounted members --- */

    auto cmd = std::unique_ptr<CetusISCSIDEXTVHBAPendingSCSICmd>(
                    new (std::nothrow) CetusISCSIDEXTVHBAPendingSCSICmd());
    if (!cmd) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "postTask — FAILED: new cmd returned null");
        if (dataBufDesc) dataBufDesc->release();
        return kIOReturnNoMemory;
    }

    const bool needsDataBuf = (transferLength > 0)
                           && (dataDirection == kCetusISCSIDextDataRead
                            || dataDirection == kCetusISCSIDextDataWrite);

    cmd->controllerTaskID = controllerTaskID;
    cmd->taggedTaskID     = taggedTaskID;
    cmd->lun              = lun;
    cmd->targetID         = static_cast<uint32_t>(targetID);
    cmd->transferLength   = transferLength;
    cmd->dataDirection    = dataDirection;

    if (completionAction) {
        completionAction->retain();
        cmd->completionAction = completionAction;
    }
    if (uc) {
        uc->retain();
        cmd->uc = uc;
    }
    if (dataBufDesc) {
        if (needsDataBuf) {
            /* Transfer ownership of the +1 retain into cmd.  No
             * additional retain — cmd owns the single live reference;
             * cmd dtor releases on completion / drain.  A caller-side
             * retain+release pair would have a fast-completion race
             * window. */
            cmd->dataBufDesc = dataBufDesc;
        } else {
            /* We were handed an IOMD but the task is not data-bearing
             * (transferLength == 0 or direction == none).  Release
             * here — caller never re-releases. */
            dataBufDesc->release();
        }
    }

    /* ---------- targetLOCKED: assign tag + emplace ---------- */

    uint32_t tag = 0;
    {
        /* No lock — workQueue serialises target state. */

        if (t->state.load(std::memory_order_acquire) != CetusISCSIDextTargetState_Started) {
            /* unique_ptr will run cmd dtor, releasing retained refs. */
            return kIOReturnNotReady;
        }

        /*
         * Stale-task reconciliation.
         *
         * fControllerTaskIdentifier is assigned ONCE per kernel
         * SCSIParallelTask (UserMapHBAData) and the kernel pools and
         * reuses those tasks.  So if a new request arrives carrying a
         * controllerTaskID that is still in our pending map, the
         * kernel has already finished the old request on its own —
         * the only way that happens is the kernel's per-task timer
         * (IOSCSIParallelInterfaceController::HandleTimeout completes
         * the task with TaskTimeoutOccurred; our task-management
         * callbacks never complete anything).
         *
         * If we later called ParallelTaskCompletion for the OLD entry,
         * the framework would apply it to the NEW request that now
         * owns the same task object: the new I/O is completed early
         * with the old I/O's status and byte count, its dext buffer
         * is released (CompleteParallelTask drops fDextDataBuffer),
         * and the new I/O's genuine completion then lands on nothing.
         * Under diskutil's partition/wipe/probe burst that corrupts
         * whatever the reused task was carrying and wedges the
         * storage stack.
         *
         * Fix: drop the stale entry's completion action now (no
         * framework completion — the kernel already did it).  The
         * entry stays in the map so the bridge's eventual completion
         * for its tag still finds it and releases the IOMD + mapping
         * through the normal action==nullptr path in
         * completeTaskFromApp / drainPendingTasks.
         *
         * Log token: STALE-TASK-REUSE.
         */
        for (auto &kv : t->pendingScsiCmds) {
            CetusISCSIDEXTVHBAPendingSCSICmd *old = kv.second.get();
            if (old && old->controllerTaskID == controllerTaskID && old->completionAction) {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "postTask — STALE-TASK-REUSE: "
                       "ctrlID=%llu reissued while tag=%u still pending "
                       "(kernel timed it out); old completion suppressed",
                       controllerTaskID, old->taskTag);
                old->completionAction->release();
                old->completionAction = nullptr;
            }
        }

        const size_t maxAttempts =
            std::min<size_t>(static_cast<size_t>(kTagCounterMask),
                             t->pendingScsiCmds.size() + 2);
        for (size_t attempt = 0; attempt < maxAttempts; attempt++) {
            uint32_t counter = t->nextTaskTag.fetch_add(1, std::memory_order_relaxed)
                             & kTagCounterMask;
            if (counter == 0) {
                continue;
            }
            const uint32_t candidate = encodeTaskTag(t->targetId, counter);
            if (t->pendingScsiCmds.find(candidate) == t->pendingScsiCmds.end()) {
                tag = candidate;
                break;
            }
        }
        if (tag == 0) {
            return kIOReturnNoResources;
        }
        cmd->taskTag  = tag;
        cmd->targetID = t->targetId;

        /* Emplace.  Map takes ownership of the unique_ptr. */
        t->pendingScsiCmds.emplace(tag, std::move(cmd));
    }

    /* Stats: live gauge of in-flight SCSI tasks across all targets.
     * Atomic increment, no lock — paired with the decrement in
     * completeTaskFromApp / drainPendingTasks. */
    if (ivars->hba) {
        ivars->hba->noteScsiPendingDelta(+1);
    }

    /* ---------- LOCK-FREE: build entry + submit to ring ---------- */

    CetusISCSIDextSubmissionEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.entryType     = kCetusISCSIDextSubmissionScsi;
    entry.dataDirection = dataDirection;
    entry.cdbLength     = cdbLength;
    entry.taskTag       = tag;
    entry.targetId      = static_cast<uint32_t>(targetID);
    entry.transferLength= transferLength;
    entry.lun           = lun;
    entry.timeoutMs     = timeoutMs;
    if (cdbLength > 0 && cdb) {
        uint8_t copyLen = cdbLength;
        if (copyLen > kCetusISCSIDextMaxCDBLength) copyLen = kCetusISCSIDextMaxCDBLength;
        memcpy(entry.cdb, cdb, copyLen);
    }

    /* submitToRing handles backpressure with a bounded wait; if the
     * bridge does not drain promptly, this returns an error so the
     * framework task can be failed instead of pinning cache pages. */
    CetusISCSIDextVHBA *hba = ivars->hba;
    kern_return_t submitRet = hba ? hba->submitToRing(&entry) : kIOReturnNotReady;
    if (submitRet != kIOReturnSuccess) {
        bool erased = false;
        {
            /* No lock — workQueue serialises target state. */
            erased = (t->pendingScsiCmds.erase(tag) != 0);
        }
        if (erased && hba) {
            hba->noteScsiPendingDelta(-1);
        }
    }
    return submitRet;
}

/* ------------------------------------------------------------------ */
/*  Task management async submission                                   */
/* ------------------------------------------------------------------ */

static kern_return_t
postTaskMgmt(CetusISCSIDextUserClient *uc,
             CetusISCSIDextUserClient_IVars *ivars,
             const CetusISCSIDextTaskMgmtDescriptor *desc)
{
    if (!uc || !ivars || !desc) {
        return kIOReturnBadArgument;
    }

    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->ownedTarget;
    }

    if (!t) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "postTaskMgmt — REJECTED: UC has no owned target");
        return kIOReturnNotReady;
    }

    auto cmd = std::unique_ptr<CetusISCSIDEXTVHBAPendingMgmtCmd>(
                    new (std::nothrow) CetusISCSIDEXTVHBAPendingMgmtCmd());
    if (!cmd) {
        return kIOReturnNoMemory;
    }
    cmd->mgmtTag    = desc->mgmtTag;
    cmd->targetID   = desc->targetId;
    cmd->lun        = desc->lun;
    cmd->function   = desc->function;
    cmd->refTaskTag = desc->refTaskTag;
    if (uc) {
        uc->retain();
        cmd->uc = uc;
    }

    {
        /* No lock — workQueue serialises target state. */
        if (t->state.load(std::memory_order_acquire) != CetusISCSIDextTargetState_Started) {
            return kIOReturnNotReady;
        }
        auto inserted = t->pendingMgmtCmds.emplace(desc->mgmtTag, std::move(cmd));
        if (!inserted.second) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "postTaskMgmt — duplicate mgmtTag=%u", desc->mgmtTag);
            return kIOReturnInternalError;
        }
    }

    /* Stats: live gauge of in-flight management cmds across all targets.
     * Atomic increment, paired with decrement in completeTaskMgmtFromApp
     * (or bulk in drainPendingTasks). */
    if (ivars->hba) {
        ivars->hba->noteMgmtPendingDelta(+1);
    }

    CetusISCSIDextSubmissionEntry entry;
    memset(&entry, 0, sizeof(entry));
    entry.entryType    = kCetusISCSIDextSubmissionMgmt;
    entry.mgmtFunction = desc->function;
    entry.taskTag      = desc->mgmtTag;
    entry.targetId     = desc->targetId;
    entry.lun          = desc->lun;
    entry.refTaskTag   = desc->refTaskTag;

    CetusISCSIDextVHBA *hba = ivars->hba;
    if (!hba) return kIOReturnNotReady;
    return hba->submitToRing(&entry);
}

/* ------------------------------------------------------------------ */
/*  IOService lifecycle                                                */
/* ------------------------------------------------------------------ */

bool
CetusISCSIDextUserClient::init()
{
    if (!super::init()) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "init — super::init() FAILED");
        return false;
    }
    ivars = IONewZero(CetusISCSIDextUserClient_IVars, 1);
    if (!ivars) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "init — IONewZero FAILED");
        return false;
    }
    new (ivars) CetusISCSIDextUserClient_IVars();

    /* No locks to allocate — all state is serialised on one work queue.
     * See CetusISCSIDextInternal.h "No locks — single-work-queue
     * serialisation". */
    return true;
}

void
CetusISCSIDextUserClient::free()
{
    if (ivars) {
        /*
         * Emergency teardown for any target that wasn't explicitly
         * removed via the RemoveTarget selector.
         *
         * CONCURRENT-TEARDOWN GUARD:
         *
         *   A target's destruction can be triggered from two paths:
         *     (a) explicit userRemoveTarget — claims via state CAS
         *         Started → Draining;
         *     (b) UC::free() emergency cleanup — same CAS.
         *
         *   We CAS state Started→Draining first.  If the CAS fails,
         *   path (a) has already claimed teardown — just clear our
         *   ownedTarget pointer (so we don't dereference a struct that
         *   userRemoveTarget is about to delete) and skip the rest.
         *
         *   If the CAS succeeds, we own the teardown:
         *     - drainPendingTasks() can still resolve ownedTarget at
         *       this point because we haven't nulled it yet — it
         *       finishes the SCSI/mgmt cmd completions.
         *     - then null ownedTarget under ucLock.
         *     - clear the VHBA slot via detachOrphanedTarget.
         *     - wait on refCnt to drain.
         *     - delete the target.
         */
        CetusISCSIDextTarget *orphanTarget = nullptr;
        {
            /* No lock — workQueue serialises this state. */
            orphanTarget = ivars->ownedTarget;
        }

        if (orphanTarget) {
            uint32_t expected = CetusISCSIDextTargetState_Started;
            const bool claimed = orphanTarget->state.compare_exchange_strong(
                expected,
                CetusISCSIDextTargetState_Draining,
                std::memory_order_acq_rel,
                std::memory_order_acquire);

            if (claimed) {
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — UC dying with owned target %u; "
                       "claimed teardown, completing", orphanTarget->targetId);

                /* Drain SCSI + mgmt cmds (the maps live on
                 * orphanTarget; drainPendingTasks resolves it via
                 * ownedTarget which is still set). */
                drainPendingTasks();

                /* Now we can safely null ownedTarget — drain is
                 * done, no method depending on ownedTarget will run
                 * during the rest of free(). */
                {
                    /* No lock — workQueue serialises this state. */
                    ivars->ownedTarget = nullptr;
                }

                if (ivars->hba) {
                    ivars->hba->detachOrphanedTarget(orphanTarget);
                }
                while (orphanTarget->refCnt.load(std::memory_order_acquire) > 0) {
                    IOSleep(1);
                }
                orphanTarget->state.store(CetusISCSIDextTargetState_Stopped,
                                           std::memory_order_release);
                delete orphanTarget;
            } else {
                /* Concurrent userRemoveTarget already claimed the
                 * teardown.  Just drop our pointer — it's about to
                 * dangle as soon as the other path's delete runs. */
                os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — target %u teardown already "
                       "claimed by concurrent path; dropping our pointer",
                       orphanTarget->targetId);
                /* No lock — workQueue serialises this state. */
                if (ivars->ownedTarget == orphanTarget) {
                    ivars->ownedTarget = nullptr;
                }
            }
        }

        /* No completionQueue — single work queue. */
        OSSafeReleaseNULL(ivars->auxQueue);
        OSSafeReleaseNULL(ivars->ioTaskCallbackAction);
        OSSafeReleaseNULL(ivars->taskMgmtCallbackAction);

        /* No ucLock to free — see CetusISCSIDextInternal.h "No locks —
         * single-work-queue serialisation". */
        ivars->~CetusISCSIDextUserClient_IVars();
        IOSafeDeleteNULL(ivars, CetusISCSIDextUserClient_IVars, 1);
    }
    os_log(OS_LOG_DEFAULT, LOG_PREFIX "free — calling super::free()");
    super::free();
}

kern_return_t
CetusISCSIDextUserClient::Start_Impl(IOService * provider)
{
    kern_return_t ret = Start(provider, SUPERDISPATCH);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — super::Start FAILED: 0x%x", ret);
        Stop(provider, SUPERDISPATCH);
        return ret;
    }

    ivars->hba = CetusISCSIDextVHBA::sharedInstance();
    if (!ivars->hba) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — CetusISCSIDextVHBA::sharedInstance() is NULL");
        return kIOReturnNotReady;
    }

    /* No completionQueue allocation — completeTaskFromApp runs
     * inline on VHBA's workQueue.
     * See CetusISCSIDextInternal.h "No locks — single-work-queue
     * serialisation". */
    ret = IODispatchQueue::Create(
        "com.cetuslab.cetusiscsi.dext.userclient.aux",
        0, 0, &ivars->auxQueue);
    if (ret != kIOReturnSuccess || !ivars->auxQueue) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — aux queue alloc FAILED: 0x%x", ret);
        return ret;
    }

    ivars->clientId = ivars->hba->attachUserClient(this);
    ivars->ucState.store(CetusISCSIDextUCState_Started, std::memory_order_release);

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "Start_Impl — exit, clientId=%u state→Started",
           ivars->clientId);
    return kIOReturnSuccess;
}

kern_return_t
CetusISCSIDextUserClient::Stop_Impl(IOService * provider)
{
    if (ivars && ivars->hba) {
        ivars->ucState.store(CetusISCSIDextUCState_Draining, std::memory_order_release);
        drainPendingTasks();
        ivars->hba->detachUserClient(this);
        ivars->hba = nullptr;
        ivars->ucState.store(CetusISCSIDextUCState_Stopped, std::memory_order_release);
    }
    return Stop(provider, SUPERDISPATCH);
}

/* ------------------------------------------------------------------ */
/*  Owned target accessor (LOCALONLY)                                  */
/* ------------------------------------------------------------------ */

void
CetusISCSIDextUserClient::setOwnedTarget(CetusISCSIDextTarget *t)
{
    if (!ivars) return;
    /* No lock — workQueue serialises this state. */
    ivars->ownedTarget = t;
}

CetusISCSIDextTarget *
CetusISCSIDextUserClient::ownedTarget()
{
    if (!ivars) return nullptr;
    /* No lock — workQueue serialises this state. */
    return ivars->ownedTarget;
}

/* ------------------------------------------------------------------ */
/*  ExternalMethod dispatch                                            */
/* ------------------------------------------------------------------ */

static const char *selectorName(uint64_t sel)
{
    switch (sel) {
    case kCetusISCSIDextOpen:                       return "Open";
    case kCetusISCSIDextClose:                      return "Close";
    case kCetusISCSIDextCreateTarget:               return "CreateTarget";
    case kCetusISCSIDextRemoveTarget:               return "RemoveTarget";
    case kCetusISCSIDextFetchTask:                  return "FetchTask";
    case kCetusISCSIDextCompleteTask:               return "CompleteTask";
    case kCetusISCSIDextGetTaskWriteData:           return "GetTaskWriteData";
    case kCetusISCSIDextSetTaskReadData:            return "SetTaskReadData";
    case kCetusISCSIDextCompleteScsiCmd:            return "CompleteScsiCmd";
    case kCetusISCSIDextCompleteTaskMgmt:           return "CompleteTaskMgmt";
    case kCetusISCSIDextSetRingBufferConfig:        return "SetRingBufferConfig(REMOVED)";
    case kCetusISCSIDextRegisterIoTaskCallback:     return "RegisterIoTaskCallback";
    case kCetusISCSIDextRegisterTaskMgmtCallback:   return "RegisterTaskMgmtCallback";
    case kCetusISCSIDextWakeCompletionDrainer:      return "WakeCompletionDrainer";
    case kCetusISCSIDextWakeSubmissionProducers:    return "WakeSubmissionProducers";
    case kCetusISCSIDextRegisterCompletionDrainedAction: return "RegisterCompletionDrainedAction";
    case kCetusISCSIDextRegisterSubmissionDrainedAction: return "RegisterSubmissionDrainedAction";
    case kCetusISCSIDextGetVhbaStats:               return "GetVhbaStats";
    case kCetusISCSIDextRegisterTaskCompletedAction: return "RegisterTaskCompletedAction";
    default:                                     return "Unknown";
    }
}

kern_return_t
CetusISCSIDextUserClient::ExternalMethod(
    uint64_t                            selector,
    IOUserClientMethodArguments *       arguments,
    const IOUserClientMethodDispatch *  dispatch,
    OSObject *                          target,
    void *                              reference)
{
    if (!ivars || !ivars->hba) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod — REJECTED: not ready "
               "(ivars=%p hba=%p) selector=%llu(%s)",
               ivars, ivars ? (void *)ivars->hba : nullptr,
               selector, selectorName(selector));
        return kIOReturnNotReady;
    }
    if (selector >= kCetusISCSIDextSelectorCount) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod — REJECTED: bad selector %llu",
               selector);
        return kIOReturnBadArgument;
    }

    /*
     * Serialise the entire
     * ExternalMethod handler onto VHBA's workQueue.  We arrive on
     * the UC's MIG context (a different thread), so DispatchSync
     * funnels the work through the canonical serial queue.  This is
     * the SimpleAudioDriver pattern (driverkit-sample-code/
     * CreatingAnAudioDeviceDriver/SimpleAudioDriver.cpp:140-150) —
     * it eliminates ALL DEXT-internal locks because every state-
     * mutating method runs serial on workQueue.  See
     * CetusISCSIDextInternal.h "No locks — single-work-queue
     * serialisation".
     *
     * SAFETY: workQueueRef() returns the borrowed queue captured by
     * VHBA::Start_Impl.  DispatchSync from this context (UC's MIG
     * thread) onto a DIFFERENT queue is safe — no self-deadlock.
     * The dispatched block captures by reference; ret is set inside
     * and visible after DispatchSync returns.
     */
    IODispatchQueue *wq = ivars->hba->workQueueRef();
    if (!wq) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod — REJECTED: workQueue NULL "
               "selector=%llu(%s)", selector, selectorName(selector));
        return kIOReturnNotReady;
    }
    /*
     * Calls that must not wait for workQueue.  A task management request
     * from the kernel holds workQueue until the app answers it (see
     * forwardTaskMgmt in CetusISCSIDextVHBA.cpp), so:
     *   - CompleteTaskMgmt delivers that answer directly; the pending-map
     *     bookkeeping follows on workQueue;
     *   - the two doorbells only schedule their work, so an app thread
     *     ringing one (e.g. while completing the very commands the reset
     *     terminated) is never blocked behind the request.
     */
    if (selector == kCetusISCSIDextCompleteTaskMgmt) {
        if (ivars->ucState.load(std::memory_order_acquire) == CetusISCSIDextUCState_Stopped) {
            return kIOReturnNotOpen;
        }
        if (!arguments || !arguments->structureInput
            || arguments->structureInput->getLength() < sizeof(CetusISCSIDextTaskMgmtCompletion)
            || !arguments->structureInput->getBytesNoCopy()) {
            return kIOReturnBadArgument;
        }
        CetusISCSIDextTaskMgmtCompletion comp;
        memcpy(&comp, arguments->structureInput->getBytesNoCopy(), sizeof(comp));
        ivars->hba->noteTaskMgmtResponse(comp.mgmtTag, comp.response);
        retain();
        wq->DispatchAsync(^{
            completeTaskMgmtFromApp(&comp, sizeof(comp));
            release();
        });
        return kIOReturnSuccess;
    }
    if (selector == kCetusISCSIDextWakeCompletionDrainer
        || selector == kCetusISCSIDextWakeSubmissionProducers) {
        CetusISCSIDextVHBA *hba = ivars->hba;
        hba->retain();
        wq->DispatchAsync(^{
            if (selector == kCetusISCSIDextWakeCompletionDrainer) {
                hba->drainCompletionRingFromMIG();
            } else {
                hba->wakeSubmissionProducers();
            }
            hba->release();
        });
        return kIOReturnSuccess;
    }

    __block kern_return_t externalRet = kIOReturnSuccess;
    wq->DispatchSync(^{
        externalRet = externalMethodOnWorkQueue(selector, arguments, dispatch,
                                                 target, reference);
    });
    return externalRet;
}

kern_return_t
CetusISCSIDextUserClient::externalMethodOnWorkQueue(
    uint64_t                            selector,
    IOUserClientMethodArguments *       arguments,
    const IOUserClientMethodDispatch *  dispatch,
    OSObject *                          target,
    void *                              reference)
{
    const void *inData   = nullptr;
    uint32_t    inSize   = 0;
    if (arguments->structureInput) {
        inSize = (uint32_t)arguments->structureInput->getLength();
        inData = arguments->structureInput->getBytesNoCopy();
        if (!inData) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(%s) — REJECTED: "
                   "structureInput has no bytes", selectorName(selector));
            return kIOReturnBadArgument;
        }
    }

    /* "Opened" derives from ucState != Stopped — no separate flag. */
    const bool opened =
        (ivars->ucState.load(std::memory_order_acquire) != CetusISCSIDextUCState_Stopped);

    if (selector <= kCetusISCSIDextRemoveTarget) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod — selector=%llu(%s) "
               "inSize=%u opened=%d clientId=%u",
               selector, selectorName(selector), inSize, opened, ivars->clientId);
    }

    switch (selector) {

    /* ---- kCetusISCSIDextOpen (0) ---- */
    case kCetusISCSIDextOpen:
        /* Open is implicit when Start_Impl runs (ucState=Started).
         * Keep the selector for ABI; just acknowledge. */
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(Open) — clientId=%u (state=%u)",
               ivars->clientId, ivars->ucState.load(std::memory_order_acquire));
        return kIOReturnSuccess;

    /* ---- kCetusISCSIDextClose (1) ---- */
    case kCetusISCSIDextClose:
        /* The bridge closes the IOServiceConnection which triggers
         * Stop_Impl; this selector path drains in case the bridge
         * keeps the connection but wants the queues empty. */
        drainPendingTasks();
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(Close) — clientId=%u drained",
               ivars->clientId);
        return kIOReturnSuccess;

    /* ---- kCetusISCSIDextCreateTarget (2) ---- */
    case kCetusISCSIDextCreateTarget:
        if (!opened) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(CreateTarget) — REJECTED: not open");
            return kIOReturnNotOpen;
        }
        if (inSize < sizeof(CetusISCSIDextCreateTargetArgs)) {
            return kIOReturnBadArgument;
        }
        return ivars->hba->userCreateTarget(inData, inSize, this);

    /* ---- kCetusISCSIDextRemoveTarget (3) ---- */
    case kCetusISCSIDextRemoveTarget:
        if (!opened) {
            return kIOReturnNotOpen;
        }
        if (inSize < sizeof(CetusISCSIDextRemoveTargetArgs)) {
            return kIOReturnBadArgument;
        }
        {
            const CetusISCSIDextRemoveTargetArgs *a =
                static_cast<const CetusISCSIDextRemoveTargetArgs *>(inData);
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(RemoveTarget) — targetId=%u clientId=%u",
                   a->targetId, ivars->clientId);
            return ivars->hba->userRemoveTarget(a->targetId, this);
        }

    /* ---- legacy no-ops (4 / 6 / 7) ---- */
    case kCetusISCSIDextFetchTask:
    case kCetusISCSIDextGetTaskWriteData:
    case kCetusISCSIDextSetTaskReadData:
        if (!opened) return kIOReturnNotOpen;
        return kIOReturnSuccess;

    /* ---- kCetusISCSIDextCompleteScsiCmd (8) — primary completion path ---- */
    case kCetusISCSIDextCompleteScsiCmd:
    /* ---- kCetusISCSIDextCompleteTask (5) — legacy alias ---- */
    case kCetusISCSIDextCompleteTask:
        if (!opened) return kIOReturnNotOpen;
        if (inSize < sizeof(CetusISCSIDextTaskCompletion)) {
            return kIOReturnBadArgument;
        }
        return completeTaskFromApp(inData, inSize);

    /* ---- kCetusISCSIDextCompleteTaskMgmt (9) ---- */
    case kCetusISCSIDextCompleteTaskMgmt:
    {
        if (!opened) return kIOReturnNotOpen;
        if (inSize < sizeof(CetusISCSIDextTaskMgmtCompletion)) {
            return kIOReturnBadArgument;
        }
        /* Normally handled before the workQueue hop in ExternalMethod. */
        {
            CetusISCSIDextTaskMgmtCompletion comp;
            memcpy(&comp, inData, sizeof(comp));
            ivars->hba->noteTaskMgmtResponse(comp.mgmtTag, comp.response);
        }
        return completeTaskMgmtFromApp(inData, inSize);
    }

    /* ---- kCetusISCSIDextSetRingBufferConfig (10) — REMOVED ---- */
    case kCetusISCSIDextSetRingBufferConfig:
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(SetRingBufferConfig) — REMOVED");
        return kIOReturnUnsupported;

    /* ---- kCetusISCSIDextRegisterIoTaskCallback (11) /
     *      kCetusISCSIDextRegisterTaskMgmtCallback (12) ---- *
     * Decommissioned.  Submission
     * flows through the shared submission ring instead of via
     * AsyncCompletion(asyncData[]).  Selector slots stay reserved
     * so a stale bridge calling them gets kIOReturnUnsupported
     * instead of accidentally hitting a different handler. */
    case kCetusISCSIDextRegisterIoTaskCallback:
    case kCetusISCSIDextRegisterTaskMgmtCallback:
        return kIOReturnUnsupported;

    /* ---- kCetusISCSIDextWakeCompletionDrainer (13) ---- *
     * Bridge fires this after enqueueing a completion entry into
     * the completion ring, IF it observed drainerRunning==0.  We
     * dispatch the actual drain onto ringQueue (NOT the MIG thread)
     * so this MIG round-trip is short. */
    case kCetusISCSIDextWakeCompletionDrainer:
    {
        if (ivars->hba) {
            CetusISCSIDextVHBA *capturedHba = ivars->hba;
            /* DispatchAsync on ringQueue — drainCompletionRing is the
             * real consumer; this MIG handler returns immediately. */
            (void)capturedHba; /* used inside the dispatched block */
            ivars->hba->drainCompletionRingFromMIG();
        }
        return kIOReturnSuccess;
    }

    /* ---- kCetusISCSIDextWakeSubmissionProducers (14) ---- *
     * Bridge fires this after dequeueing from the submission ring
     * to wake any DEXT-side producer parked on full-queue.  Wakes
     * ALL waiters; the IOLockSleep loop in submitToRing re-tests
     * head - tail < entryCount. */
    case kCetusISCSIDextWakeSubmissionProducers:
    {
        if (ivars->hba) {
            ivars->hba->wakeSubmissionProducers();
        }
        return kIOReturnSuccess;
    }

    /* ---- kCetusISCSIDextRegisterCompletionDrainedAction (15) ----
     *      kCetusISCSIDextRegisterSubmissionDrainedAction (16) ----
     *      kCetusISCSIDextRegisterTaskCompletedAction    (18) ---- *
     * Bridge calls IOConnectCallAsyncStructMethod to register the
     * OSAction* the DEXT will fire AsyncCompletion on after a
     * drain or framework task completion.  Stored on the VHBA
     * (rings and task tags are global). */
    case kCetusISCSIDextRegisterCompletionDrainedAction:
    case kCetusISCSIDextRegisterSubmissionDrainedAction:
    case kCetusISCSIDextRegisterTaskCompletedAction:
    {
        if (!opened) return kIOReturnNotOpen;
        if (!arguments->completion) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(%s) — REJECTED: "
                   "arguments->completion is NULL", selectorName(selector));
            return kIOReturnBadArgument;
        }
        if (!ivars->hba) return kIOReturnNotReady;
        if (selector == kCetusISCSIDextRegisterCompletionDrainedAction) {
            ivars->hba->setCompletionDrainedAction(this, arguments->completion);
        } else if (selector == kCetusISCSIDextRegisterTaskCompletedAction) {
            ivars->hba->setTaskCompletedAction(this, arguments->completion);
        } else {
            ivars->hba->setSubmissionDrainedAction(this, arguments->completion);
        }
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(%s) — async action registered",
               selectorName(selector));
        return kIOReturnSuccess;
    }

    /* ---- kCetusISCSIDextGetVhbaStats (17) ---- *
     * Bridge calls IOConnectCallStructMethod with output buffer sized to
     * CetusISCSIDextVhbaStatsSnapshot.  Copies the VHBA's atomic stats
     * counters into the output (lock-free std::atomic loads).  Tolerates
     * missing/short input buffers; the user wants a single read-only
     * snapshot per UI refresh.
     *
     * Note: this selector does NOT require the UC to be opened — the
     * Settings UI may want to display "—" placeholders even pre-Open.
     * Caller is the bridge, which owns the UC anyway.
     */
    case kCetusISCSIDextGetVhbaStats:
    {
        if (!ivars->hba) return kIOReturnNotReady;
        /*
         * DriverKit IOUserClientMethodArguments output protocol:
         *   - `structureOutput` is an OSData* the dext ASSIGNS (the
         *     framework reads the bytes and copies them across the IPC
         *     boundary on return).
         *   - `structureOutputMaximumSize` is the upper bound the
         *     userspace caller passed via IOConnectCallStructMethod.
         * We fill a stack snapshot, then wrap it in OSData::withBytes
         * (which copies the bytes into kernel-owned storage; the dext
         * relinquishes ownership on assignment).
         */
        if (arguments->structureOutputMaximumSize > 0
            && arguments->structureOutputMaximumSize <
                   sizeof(CetusISCSIDextVhbaStatsSnapshot)) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(GetVhbaStats) — "
                   "REJECTED: caller's output cap=%llu < snapshot=%zu",
                   (unsigned long long)arguments->structureOutputMaximumSize,
                   sizeof(CetusISCSIDextVhbaStatsSnapshot));
            return kIOReturnBadArgument;
        }
        CetusISCSIDextVhbaStatsSnapshot snap = {};
        ivars->hba->fillVhbaStats(&snap);
        OSData *out = OSData::withBytes(&snap, sizeof(snap));
        if (!out) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod(GetVhbaStats) — "
                   "REJECTED: OSData::withBytes failed");
            return kIOReturnNoMemory;
        }
        arguments->structureOutput = out;
        return kIOReturnSuccess;
    }

    default:
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "ExternalMethod — REJECTED: unhandled selector %llu",
               selector);
        return kIOReturnBadArgument;
    }
}

/* ------------------------------------------------------------------ */
/*  enqueueTask / enqueueTaskMgmt — VHBA → AsyncCompletion              */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextUserClient::enqueueTask(
    uint64_t targetID,
    uint64_t controllerTaskID,
    const uint8_t *cdb,
    uint8_t cdbLength,
    uint8_t dataDirection,
    uint32_t transferLength,
    uint32_t timeoutMs,
    uint64_t lun,
    uint64_t taggedTaskID,
    OSAction *completionAction,
    IOBufferMemoryDescriptor *dataBufDesc)
{
    if (!ivars) return kIOReturnNotReady;

    kern_return_t ret = postTask(this, ivars,
                                 targetID, controllerTaskID,
                                 cdb, cdbLength, dataDirection,
                                 transferLength, timeoutMs, lun, taggedTaskID,
                                 completionAction, dataBufDesc);
    if (ret != kIOReturnSuccess) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "enqueueTask — postTask FAILED ret=0x%x "
               "(target=%llu controllerTaskID=%llu xfer=%u)",
               ret, targetID, controllerTaskID, transferLength);
    }
    return ret;
}

kern_return_t
CetusISCSIDextUserClient::enqueueTaskMgmt(
    uint32_t mgmtTag,
    uint32_t targetID,
    uint64_t lun,
    uint8_t  function,
    uint32_t refTaskTag)
{
    if (!ivars) return kIOReturnNotReady;

    CetusISCSIDextTaskMgmtDescriptor desc;
    memset(&desc, 0, sizeof(desc));
    desc.mgmtTag    = mgmtTag;
    desc.targetId   = targetID;
    desc.lun        = lun;
    desc.function   = function;
    desc.refTaskTag = refTaskTag;

    return postTaskMgmt(this, ivars, &desc);
}

/* ------------------------------------------------------------------ */
/*  completeTaskFromApp — bridge → DEXT (sync MIG)                      */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextUserClient::completeTaskFromApp(const void *completion, uint32_t compSize)
{
    if (!ivars || !completion || compSize < sizeof(CetusISCSIDextTaskCompletion)) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "completeTaskFromApp — REJECTED: bad argument");
        return kIOReturnBadArgument;
    }
    const CetusISCSIDextTaskCompletion *c =
        static_cast<const CetusISCSIDextTaskCompletion *>(completion);

    /* Resolve the owned target.  Every UC owns one
     * target, and any tag in our pendingScsiCmds map originated from
     * postTask which used target->targetId in the encoding.  So the
     * ownedTarget is the only place to look. */
    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->ownedTarget;
    }
    if (!t) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "completeTaskFromApp — UC has no owned target; "
               "tag %u dropped", c->taskTag);
        if (ivars->hba) ivars->hba->notifyTaskCompleted(c->taskTag);
        return kIOReturnNotFound;
    }

    /* Sanity-check tag encoding: the tag's targetId nibble must
     * match our owned target.  A mismatch indicates a bridge bug or
     * a stale completion crossing UC boundaries. */
    const uint32_t tagTargetId = taskTagToTargetId(c->taskTag);
    if (tagTargetId != t->targetId) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "completeTaskFromApp — tag %u decodes targetId=%u, "
               "UC owns target=%u (mismatch; dropping)", c->taskTag, tagTargetId, t->targetId);
        if (ivars->hba) ivars->hba->notifyTaskCompleted(c->taskTag);
        return kIOReturnNotFound;
    }

    /* Find + erase under target->targetLock; map drops its
     * unique_ptr ownership into our local `cmd`. */
    std::unique_ptr<CetusISCSIDEXTVHBAPendingSCSICmd> cmd;
    IOBufferMemoryDescriptor *oldExportedDesc = nullptr;
    {
        /* No lock — workQueue serialises target state. */
        auto it = t->pendingScsiCmds.find(c->taskTag);
        if (it == t->pendingScsiCmds.end()) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX
                   "completeTaskFromApp — tag %u not in target's pending queue "
                   "(pendingCount=%zu) — already processed; ignoring",
                   c->taskTag, t->pendingScsiCmds.size());
            if (ivars->hba) ivars->hba->notifyTaskCompleted(c->taskTag);
            return kIOReturnSuccess;
        }
        if (it->second->dataBufDesc && it->second->dataBufDescExported) {
            it->second->dataBufDesc->retain();
            auto exportedIt = t->exportedScsiMemory.find(c->taskTag);
            if (exportedIt != t->exportedScsiMemory.end()) {
                oldExportedDesc = exportedIt->second.descriptor;
                exportedIt->second.descriptor = it->second->dataBufDesc;
                exportedIt->second.dataDirection = it->second->dataDirection;
            } else {
                t->exportedScsiMemory.emplace(
                    c->taskTag,
                    CetusISCSIDextExportedSCSIMemory{
                        it->second->dataBufDesc,
                        it->second->dataDirection
                    });
            }
        }
        cmd = std::move(it->second);
        t->pendingScsiCmds.erase(it);
    }
    if (oldExportedDesc) {
        oldExportedDesc->release();
    }

    /* Stats: paired decrement with postTask's emplace. */
    if (ivars->hba) {
        ivars->hba->noteScsiPendingDelta(-1);
    }

    /* Outside the lock — we own cmd exclusively. */

    /* Take ownership of completionAction so cmd's dtor doesn't
     * release it; completeParallelTask will balance the retain. */
    OSAction *action      = cmd->completionAction;
    cmd->completionAction = nullptr;

    /*
     * IOMD release on the correct queue.
     *
     * Steal dataBufDesc from cmd here so the cmd dtor (which runs
     * synchronously when the unique_ptr local goes out of scope at
     * the end of THIS function — on ringQueue, in the middle of
     * drainCompletionRing's batch loop) does NOT release the IOMD.
     *
     * Releasing dataBufDesc on ringQueue is dangerous:
     *
     *   1. ringQueue is the consumer of the completion ring.  It
     *      runs drainCompletionRing in a tight batch loop, calling
     *      completeTaskFromApp for each ring entry.  Holding it
     *      inside an IOMD release that may schedule kernel-side VM
     *      cleanup blocks the next entry's drain.
     *
     *   2. IOBufferMemoryDescriptor::release() at refcount→0
     *      invokes free() which can tear down VM mappings, IODMACommand
     *      preparations, and the underlying buf_t reference.  Any of
     *      these may need to schedule onto a queue we're contending
     *      with from ringQueue (Default Queue for new
     *      UserProcessParallelTask, the workloop gate via the
     *      framework, etc.).  If the released IOMD wraps a BSD buf_t,
     *      its free() path is what unblocks BSD's
     *      vnode-write-completion waiters — and BSD wakes the thread
     *      that's blocked in the read() syscall holding the vnode
     *      lock.  Doing this on ringQueue blocks the very ring we
     *      need to drain.
     *
     * Better: hand the +1 retain to the dispatched ParallelTaskCompletion
     * block on interruptQueue.  After ParallelTaskCompletion returns
     * (framework has released its fDextDataBuffer +1 in
     * IOSCSIParallelInterfaceController::CompleteParallelTask line
     * 1356), we release our +1 from the same context.  The bridge now
     * normally unmaps before posting completion; exportedScsiMemory is
     * only the fallback for mappings still live when completion arrives.
     */
    IOBufferMemoryDescriptor *dataBufToReleaseOnInterruptQueue = cmd->dataBufDesc;
    cmd->dataBufDesc = nullptr;

    SCSIUserParallelResponse resp = {};
    resp.version                   = kScsiUserParallelTaskResponseCurrentVersion1;
    resp.fTargetID                 = cmd->targetID;
    resp.fControllerTaskIdentifier = cmd->controllerTaskID;

    {
        uint32_t reportedTransfer = c->actualTransferLength;
        if (reportedTransfer > cmd->transferLength) {
            reportedTransfer = cmd->transferLength;
        }
        resp.fBytesTransferred = reportedTransfer;
    }

    const bool senseDataPresent = (c->senseLength > 0);
    switch (c->scsiStatus) {
    case kCetusISCSIDextTaskGood:
    case kCetusISCSIDextTaskCheckCondition:
    case kCetusISCSIDextTaskConditionMet:
    case kCetusISCSIDextTaskBusy:
    case 0x10:   /* INTERMEDIATE (obsolete) */
    case 0x14:   /* INTERMEDIATE-CONDITION MET (obsolete) */
    case kCetusISCSIDextTaskReservationConflict:
    case kCetusISCSIDextTaskTaskSetFull:
    case kCetusISCSIDextTaskACAActive:
    case kCetusISCSIDextTaskTaskAborted:
        /* A SCSI status from the target: the task completed; the kernel
         * decides what the status means (retry BUSY / TASK SET FULL,
         * fail RESERVATION CONFLICT, ...).  SCSITaskStatus uses the
         * SAM status codes, so the byte maps directly. */
        resp.fCompletionStatus = static_cast<SCSITaskStatus>(c->scsiStatus);
        resp.fServiceResponse  = kSCSIServiceResponse_TASK_COMPLETE;
        break;
    default:
        resp.fCompletionStatus = kSCSITaskStatus_DeliveryFailure;
        resp.fServiceResponse  = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
        break;
    }

    if (senseDataPresent) {
        size_t senseLen = static_cast<size_t>(c->senseLength);
        if (senseLen > static_cast<size_t>(kCetusISCSIDextMaxSenseLength)) {
            senseLen = static_cast<size_t>(kCetusISCSIDextMaxSenseLength);
        }
        if (senseLen > sizeof(resp.fSenseBuffer)) {
            senseLen = sizeof(resp.fSenseBuffer);
        }
        memcpy(resp.fSenseBuffer, c->sense, senseLen);
        resp.fSenseLength = static_cast<uint8_t>(senseLen);
    } else if (resp.fCompletionStatus == kSCSITaskStatus_CHECK_CONDITION) {
        /*
         * Autosense-trap defence.
         *
         * IOSCSIProtocolServices::ProcessCompletedTask
         * (IOSCSIProtocolServices.cpp:1283-1290) re-queues the task at
         * the head of the per-LUN queue in kSCSITaskMode_Autosense if:
         *   IsAutosenseRequested == true
         *   GetAutoSenseData(NULL, 0) == false   // no sense bytes attached
         *
         * The follow-up REQUEST SENSE then has to succeed with status
         * GOOD before the original task is allowed to complete
         * (IOSCSIProtocolServices.cpp:1302-1315: only TASK_COMPLETE +
         * GOOD sets fAutosenseIsValid).  If the REQUEST SENSE fails or
         * never returns, the original task — at the queue head —
         * wedges all subsequent I/O on this LUN, including filesystem
         * READs.
         *
         * iSCSI targets are permitted by RFC 7143 to return
         * CHECK_CONDITION with an empty sense data segment, expecting
         * the initiator to issue REQUEST SENSE separately.  Some
         * targets do this routinely.  Without this guard, every such
         * response costs an extra REQUEST SENSE round-trip at minimum,
         * and risks the autosense wedge if anything goes wrong on the
         * follow-up.
         *
         * Defence: when we report CHECK_CONDITION but the iSCSI layer
         * has no sense bytes for us, synthesise a minimal SPC fixed-
         * format sense block:
         *
         *   Byte 0: 0x70  (current error, response code, valid bit clear)
         *   Byte 1: 0x00  (reserved / segment number)
         *   Byte 2: 0x00  (sense key NO_SENSE, low 4 bits)
         *   Bytes 3-6: 0  (information field)
         *   Byte 7: 0x0A  (additional sense length = 10 → total 18 bytes)
         *   Bytes 8-11: 0 (command-specific information)
         *   Byte 12: 0x00 (ASC)
         *   Byte 13: 0x00 (ASCQ)
         *   Bytes 14-17: 0 (FRU code, sense-key specific)
         *
         * 18-byte minimum, RFC-compliant.  GetAutoSenseData returns
         * true (non-zero length) so the framework completes the task
         * without re-queueing.  The upper SCSI layer will treat this
         * as "device returned CHECK_CONDITION but had no useful sense"
         * — equivalent to the post-REQUEST-SENSE outcome when the
         * target's sense state has already been cleared.
         */
        memset(resp.fSenseBuffer, 0, sizeof(resp.fSenseBuffer));
        resp.fSenseBuffer[0] = 0x70;   // current error, response code
        resp.fSenseBuffer[2] = 0x00;   // sense key = NO_SENSE
        resp.fSenseBuffer[7] = 0x0A;   // additional sense length (= 10)
        resp.fSenseLength    = 18;     // header (8) + ASL (10)
    }

    CetusISCSIDextVHBA *hba = ivars->hba;
    if (action) {
        if (hba) {
            /*
             * Dispatch ParallelTaskCompletion
             * off the MIG context.  completeTaskFromApp is reached
             * via the synchronous IOConnectCallStructMethod
             * (kCetusISCSIDextCompleteScsiCmd) entry point — the bridge
             * thread is blocked in mach_msg_send waiting for our
             * return.  ParallelTaskCompletion(SUPERDISPATCH) hands the
             * call back to the SCSI framework which may synchronously
             * upcall into the DEXT.  Even where the dispatch queues
             * happen not to alias, keeping the framework upcall off
             * the MIG round-trip path means (a) the bridge unblocks
             * immediately, and (b) we eliminate any future risk of a
             * nested-dispatch deadlock if framework internals change.
             *
             * There is no
             * intermediate completionQueue — we call
             * completeParallelTaskAndRelease directly on workQueue.
             * That method internally DispatchAsyncs onto interruptQueue
             * for ParallelTaskCompletion (the framework synchronous-
             * upcall guard).  So workQueue is freed immediately after
             * the queue hop returns; the actual ParallelTaskCompletion
             * work happens on interruptQueue, and the IOMD release
             * follows on interruptQueue.  See completeParallelTaskAndRelease
             * for the queue-routing rationale.
             */
            hba->completeParallelTaskAndRelease(action,
                                                resp,
                                                c->taskTag,
                                                dataBufToReleaseOnInterruptQueue);
            dataBufToReleaseOnInterruptQueue = nullptr;
        } else {
            action->release();
        }
    } else if (hba) {
        if (dataBufToReleaseOnInterruptQueue) {
            dataBufToReleaseOnInterruptQueue->release();
            dataBufToReleaseOnInterruptQueue = nullptr;
        }
        hba->notifyTaskCompleted(c->taskTag);
    }
    /* If we still hold the IOMD (no action / no completion path
     * fired), release it inline.  Cmd dtor will see dataBufDesc
     * == nullptr and skip its own release. */
    if (dataBufToReleaseOnInterruptQueue) {
        dataBufToReleaseOnInterruptQueue->release();
        dataBufToReleaseOnInterruptQueue = nullptr;
    }
    /* unique_ptr<cmd> destructor runs as we exit, releasing retained
     * uc.  completionAction and dataBufDesc were already nulled. */
    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  drainPendingTasks                                                  */
/* ------------------------------------------------------------------ */

void
CetusISCSIDextUserClient::drainPendingTasks()
{
    if (!ivars) return;

    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->ownedTarget;
    }
    if (!t) return;

    /*
     * Transition target state to Draining so postTask refuses new
     * insertions.  After this point, the maps can only shrink.
     */
    t->state.store(CetusISCSIDextTargetState_Draining, std::memory_order_release);

    CetusISCSIDextVHBA *hba = ivars->hba;
    uint32_t scsiCount = 0;

    /*
     * Drain SCSI cmds: snapshot one entry under targetLock, erase it
     * from the map (transferring unique_ptr ownership to a local),
     * drop the lock, then complete with DeliveryFailure outside the
     * lock.  Idempotent: if a stray bridge completion races in, the
     * find-by-tag returns end() and the completion is dropped.
     */
    while (true) {
        std::unique_ptr<CetusISCSIDEXTVHBAPendingSCSICmd> cmd;
        IOBufferMemoryDescriptor *oldExportedDesc = nullptr;
        {
            /* No lock — workQueue serialises target state. */
            if (t->pendingScsiCmds.empty()) break;
            auto it = t->pendingScsiCmds.begin();
            if (it->second->dataBufDesc && it->second->dataBufDescExported) {
                it->second->dataBufDesc->retain();
                auto exportedIt = t->exportedScsiMemory.find(it->first);
                if (exportedIt != t->exportedScsiMemory.end()) {
                    oldExportedDesc = exportedIt->second.descriptor;
                    exportedIt->second.descriptor = it->second->dataBufDesc;
                    exportedIt->second.dataDirection = it->second->dataDirection;
                } else {
                    t->exportedScsiMemory.emplace(
                        it->first,
                        CetusISCSIDextExportedSCSIMemory{
                            it->second->dataBufDesc,
                            it->second->dataDirection
                        });
                }
            }
            cmd = std::move(it->second);
            t->pendingScsiCmds.erase(it);
        }
        if (oldExportedDesc) {
            oldExportedDesc->release();
        }

        /* Stats: paired decrement with postTask's emplace.  One per
         * drained cmd. */
        if (hba) {
            hba->noteScsiPendingDelta(-1);
        }

        OSAction *action      = cmd->completionAction;
        uint64_t  targetID    = cmd->targetID;
        uint64_t  ctrlTaskID  = cmd->controllerTaskID;
        IOBufferMemoryDescriptor *dataBufToRelease = cmd->dataBufDesc;
        cmd->completionAction = nullptr;
        cmd->dataBufDesc      = nullptr;
        scsiCount++;

        if (action) {
            if (hba) {
                SCSIUserParallelResponse resp = {};
                resp.version                   = kScsiUserParallelTaskResponseCurrentVersion1;
                resp.fTargetID                 = targetID;
                resp.fControllerTaskIdentifier = ctrlTaskID;
                // The target is going away: report the device as gone
                // (a plain delivery failure starts the SCSI family's
                // recovery, and the target device never finishes
                // terminating).
                resp.fCompletionStatus         = kSCSITaskStatus_DeviceNotPresent;
                resp.fServiceResponse          = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
                hba->completeParallelTaskAndRelease(action,
                                                    resp,
                                                    cmd->taskTag,
                                                    dataBufToRelease);
                dataBufToRelease = nullptr;
            } else {
                action->release();
            }
        }
        if (dataBufToRelease) {
            dataBufToRelease->release();
            dataBufToRelease = nullptr;
        }
        /* cmd unique_ptr dtor runs here, releasing retained uc. */
    }

    /*
     * Drain mgmt cmds.  No per-cmd completion path today (FUNCTION_COMPLETE
     * delivered inline at the VHBA), so just clear the map.  unique_ptr
     * dtors release each cmd's retained uc.
     */
    uint32_t mgmtCount = 0;
    {
        /* No lock — workQueue serialises target state. */
        mgmtCount = (uint32_t)t->pendingMgmtCmds.size();
        t->pendingMgmtCmds.clear();
    }

    /* Stats: bulk decrement paired with postTaskMgmt's emplace.
     * Safe outside the lock: state is Draining, no new emplace possible. */
    if (hba && mgmtCount > 0) {
        hba->noteMgmtPendingDelta(-static_cast<int32_t>(mgmtCount));
    }

    if (scsiCount > 0 || mgmtCount > 0) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "drainPendingTasks — drained %u SCSI / %u mgmt cmds, "
               "clientId=%u target=%u", scsiCount, mgmtCount, ivars->clientId, t->targetId);
    }
}

/* ------------------------------------------------------------------ */
/*  Task management completion                                         */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextUserClient::completeTaskMgmtFromApp(const void *completion, uint32_t compSize)
{
    if (!ivars || !completion || compSize < sizeof(CetusISCSIDextTaskMgmtCompletion)) {
        return kIOReturnBadArgument;
    }
    const CetusISCSIDextTaskMgmtCompletion *c =
        static_cast<const CetusISCSIDextTaskMgmtCompletion *>(completion);

    CetusISCSIDextTarget *t = nullptr;
    {
        /* No lock — workQueue serialises this state. */
        t = ivars->ownedTarget;
    }
    bool erased = false;
    if (t) {
        /* Erase any matching mgmt cmd; unique_ptr destructor runs dtor. */
        /* No lock — workQueue serialises target state. */
        erased = (t->pendingMgmtCmds.erase(c->mgmtTag) > 0);
    }

    /* Stats: paired decrement with postTaskMgmt's emplace.  Only when
     * an entry was actually erased — guard against stray completions. */
    if (erased && ivars->hba) {
        ivars->hba->noteMgmtPendingDelta(-1);
    }

    os_log(OS_LOG_DEFAULT, LOG_PREFIX "completeTaskMgmtFromApp — mgmtTag=%u response=0x%02x "
           "clientId=%u", c->mgmtTag, c->response, ivars->clientId);
    /* The SCSI framework's UserAbortTaskRequest etc. are completed
     * inline with FUNCTION_COMPLETE in CetusISCSIDextVHBA.cpp; nothing
     * more to do here today. */
    return kIOReturnSuccess;
}

/* ------------------------------------------------------------------ */
/*  Per-task data buffer mapping (CopyClientMemoryForType)             */
/* ------------------------------------------------------------------ */

kern_return_t
CetusISCSIDextUserClient::CopyClientMemoryForType_Impl(
    uint64_t                type,
    uint64_t *              options,
    IOMemoryDescriptor **   memory)
{
    if (!ivars || !memory) {
        os_log(OS_LOG_DEFAULT, LOG_PREFIX "CopyClientMemoryForType — REJECTED: not ready "
               "(ivars=%p memory=%p type=0x%llx)", ivars, memory, type);
        return kIOReturnNotReady;
    }
    if (!ivars->hba) {
        return kIOReturnNotReady;
    }

    /*
     * Serialise the inner
     * lookup on VHBA's workQueue.  See CetusISCSIDextInternal.h "No
     * locks — single-work-queue serialisation".
     */
    IODispatchQueue *wq = ivars->hba->workQueueRef();
    if (!wq) {
        return kIOReturnNotReady;
    }
    __block kern_return_t copyRet = kIOReturnSuccess;
    wq->DispatchSync(^{
        copyRet = copyClientMemoryForTypeOnWorkQueue(type, options, memory);
    });
    return copyRet;
}

kern_return_t
CetusISCSIDextUserClient::copyClientMemoryForTypeOnWorkQueue(
    uint64_t                type,
    uint64_t *              options,
    IOMemoryDescriptor **   memory)
{
    /* ----- Per-task data buffer (bit-31 encoded taskTag) ----- */
    if (type & kCetusISCSIDextMemPerTaskBase) {
        const uint32_t taskTag = (uint32_t)(type & kCetusISCSIDextMemPerTaskMask);

        /* Decode targetId from the encoded tag.  This avoids a global
         * scan across all targets and matches the encoding used by
         * postTask. */
        const uint32_t tagTargetId = taskTagToTargetId(taskTag);

        CetusISCSIDextTarget *t = nullptr;
        {
            /* No lock — workQueue serialises this state. */
            t = ivars->ownedTarget;
        }
        if (!t || t->targetId != tagTargetId) {
            return kIOReturnBadMessageID;
        }

        IOBufferMemoryDescriptor *perTaskDesc = nullptr;
        uint8_t dataDirection = kCetusISCSIDextDataNone;
        {
            /* No lock — workQueue serialises target state. */
            auto it = t->pendingScsiCmds.find(taskTag);
            if (it != t->pendingScsiCmds.end()) {
                if (it->second->dataBufDesc) {
                    perTaskDesc = it->second->dataBufDesc;
                    dataDirection = it->second->dataDirection;
                    /* IOUserClient calls this both for map and unmap.  The
                     * bridge keeps at most one live mapping per task, so this
                     * flag tracks whether completion still needs an exported
                     * descriptor retain for a later unmap lookup. */
                    it->second->dataBufDescExported =
                        !it->second->dataBufDescExported;
                    perTaskDesc->retain();
                }
            } else {
                auto exportedIt = t->exportedScsiMemory.find(taskTag);
                if (exportedIt != t->exportedScsiMemory.end()) {
                    perTaskDesc = exportedIt->second.descriptor;
                    dataDirection = exportedIt->second.dataDirection;
                    t->exportedScsiMemory.erase(exportedIt);
                }
            }
        }
        if (!perTaskDesc) {
            return kIOReturnBadMessageID;
        }
        if (options && dataDirection == kCetusISCSIDextDataWrite) {
            *options |= kCetusISCSIDextIOMapReadOnly;
        }
        *memory = perTaskDesc;
        return kIOReturnSuccess;
    }

    /* ----- Submission ring (DEXT → bridge) ----- */
    if (type == kCetusISCSIDextMemSubmissionRing) {
        if (!ivars->hba) return kIOReturnNotReady;
        IOBufferMemoryDescriptor *desc = ivars->hba->submissionRingIOMD();
        if (!desc) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "CopyClientMemoryForType — "
                   "submission ring IOMD not allocated");
            return kIOReturnNotReady;
        }
        desc->retain();
        *memory = desc;
        return kIOReturnSuccess;
    }

    /* ----- Completion ring (bridge → DEXT) ----- */
    if (type == kCetusISCSIDextMemCompletionRing) {
        if (!ivars->hba) return kIOReturnNotReady;
        IOBufferMemoryDescriptor *desc = ivars->hba->completionRingIOMD();
        if (!desc) {
            os_log(OS_LOG_DEFAULT, LOG_PREFIX "CopyClientMemoryForType — "
                   "completion ring IOMD not allocated");
            return kIOReturnNotReady;
        }
        desc->retain();
        *memory = desc;
        return kIOReturnSuccess;
    }

    return kIOReturnUnsupported;
}
