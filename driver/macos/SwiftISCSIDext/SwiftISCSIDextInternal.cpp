/*
 * SwiftISCSIDextInternal.cpp
 *
 * Out-of-line definitions for the types declared in SwiftISCSIDextInternal.h.
 *
 * Why out-of-line:
 *   The dtors for SwiftISCSIDEXTVHBAPendingSCSICmd / SwiftISCSIDEXTVHBAPendingMgmtCmd
 *   call `release()` on the retained members `uc` (SwiftISCSIDextUserClient*),
 *   `completionAction` (OSAction*), and `dataBufDesc` (IOBufferMemoryDescriptor*).
 *   SwiftISCSIDextUserClient is only forward-declared in SwiftISCSIDextInternal.h
 *   to avoid a circular include with SwiftISCSIDextUserClient.h, so the dtor
 *   implementation lives here where the full UC type is visible.
 *
 *   Same reasoning for SwiftISCSIDextTarget::~SwiftISCSIDextTarget — the
 *   pending maps unique_ptr<>s store cmd structs whose dtors call into UC,
 *   and the target dtor frees targetLock.
 */

#include <os/log.h>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/OSAction.h>

#include "SwiftISCSIDextInternal.h"
#include "SwiftISCSIDextUserClient.h"

/* ------------------------------------------------------------------ */
/*  SwiftISCSIDEXTVHBAPendingSCSICmd dtor                                 */
/* ------------------------------------------------------------------ */

SwiftISCSIDEXTVHBAPendingSCSICmd::~SwiftISCSIDEXTVHBAPendingSCSICmd()
{
    if (completionAction) {
        completionAction->release();
        completionAction = nullptr;
    }
    if (uc) {
        uc->release();
        uc = nullptr;
    }
    if (dataBufDesc) {
        dataBufDesc->release();
        dataBufDesc = nullptr;
    }
}

/* ------------------------------------------------------------------ */
/*  SwiftISCSIDEXTVHBAPendingMgmtCmd dtor                                 */
/* ------------------------------------------------------------------ */

SwiftISCSIDEXTVHBAPendingMgmtCmd::~SwiftISCSIDEXTVHBAPendingMgmtCmd()
{
    if (completionAction) {
        completionAction->release();
        completionAction = nullptr;
    }
    if (uc) {
        uc->release();
        uc = nullptr;
    }
}

/* ------------------------------------------------------------------ */
/*  SwiftISCSIDextTarget ctor / dtor                                      */
/* ------------------------------------------------------------------ */

/*
 * 2026-05-09 single-work-queue refactor: SwiftISCSIDextTarget no longer
 * carries a per-target lock.  ALL pending-map mutations + state
 * transitions are serialised by the VHBA's work queue — see the
 * "No locks — single-work-queue serialisation" comment block in
 * SwiftISCSIDextInternal.h for the architectural rationale.
 *
 * The constructor only zero-initialises atomic counters and trivial
 * fields.  No lock allocation, no failure path.
 */
SwiftISCSIDextTarget::SwiftISCSIDextTarget()
    : refCnt(0)
    , state(SwiftISCSIDextTargetState_Stopped)
    , nextTaskTag(1)
    , targetId(0)
    , capacityBlocks(0)
    , blockSize(0)
    , deviceType(0)
    , removable(0)
    , readOnly(0)
    , uc(nullptr)
{
    /* zero-initialise fixed-size char arrays — the in-class default
     * initialisers in the struct definition handle this, listed here
     * for clarity. */
}

/*
 * Free targetLock; pending maps are emptied automatically by the
 * unique_ptr destructors which run in turn the cmd dtors above.  The
 * caller's contract is that BOTH pending maps are empty at this point — the
 * drain step in userRemoveTarget / Stop_Impl is what makes that true.
 *
 * Architecture-review fix #10: log loudly if the contract is violated.
 * An empty map at delete time is the only correct state; non-empty
 * means a drain path was skipped or had a bug, and silently letting
 * unique_ptr dtors run masks the underlying logic error (and may
 * even cause undefined behaviour if the cmd dtors call into a UC
 * that's also being torn down).
 */
SwiftISCSIDextTarget::~SwiftISCSIDextTarget()
{
    if (!pendingScsiCmds.empty() || !pendingMgmtCmds.empty()) {
        os_log(OS_LOG_DEFAULT,
               "SwiftISCSIDextTarget::~ — CONTRACT VIOLATION: target %u being "
               "destroyed with non-empty pending maps (scsi=%zu mgmt=%zu); "
               "drain path was skipped or buggy. unique_ptr dtors will run "
               "and recover memory but completions for these tags are LOST.",
               targetId,
               pendingScsiCmds.size(),
               pendingMgmtCmds.size());
        /* unique_ptr dtors run on the unordered_map dtor below; cmd
         * dtors release retained UC + IOMD + OSAction.  No double-free
         * because each cmd is owned by exactly one unique_ptr. */
    }
    if (!exportedScsiMemory.empty()) {
        os_log(OS_LOG_DEFAULT,
               "SwiftISCSIDextTarget::~ — target %u releasing %zu exported "
               "SCSI memory descriptors left after client disconnect",
               targetId,
               exportedScsiMemory.size());
        for (auto &kv : exportedScsiMemory) {
            if (kv.second.descriptor) {
                kv.second.descriptor->release();
            }
        }
        exportedScsiMemory.clear();
    }
    /* No targetLock to free — the single-work-queue refactor removed
     * all DEXT-internal locks.  See SwiftISCSIDextInternal.h "No locks
     * — single-work-queue serialisation" comment block. */
}
