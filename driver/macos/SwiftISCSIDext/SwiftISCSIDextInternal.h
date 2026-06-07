/*
 * SwiftISCSIDextInternal.h
 *
 * DEXT-internal types — NOT shared with the bridge.  Holds C++ /
 * DriverKit types (std::atomic, IOLock*, std::unordered_map,
 * std::unique_ptr, OSObject pointers) which the bridge userspace cannot
 * consume.
 *
 * Design (2026-04-26 restructure, post architecture review):
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   State machine  (single atomic per object; no separate "active"/"toRelease" bools)
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     SwiftISCSIDextVHBAState     :  Stopped → Started → Draining → Stopped
 *     SwiftISCSIDextTargetState   :  Stopped → Started → Draining → Stopped
 *     SwiftISCSIDextUCState       :  Stopped → Started → Draining → Stopped
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   Concurrency rules
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     Lock  → protects MUTATIONS of a data structure (maps, slots).
 *     Atomic→ protects reads/writes of single scalars (state, counters).
 *     Refcnt→ protects RELEASE.  A resource is destroyed only when its
 *             refCnt reaches 0.  Draining means "no new references
 *             granted; wait for existing referencers to drop their
 *             holds, then destroy."
 *
 *     Pair discipline: every IOLockLock has its matching IOLockUnlock
 *     in the SAME function (RAII guard ScopedIOLock).  No
 *     lock-acquire-here / unlock-elsewhere.
 *
 *     Snapshot prohibition: we do NOT snapshot a struct out of a lock,
 *     drop the lock, and operate on the copy.  We hold the lock for
 *     the duration of any access that needs consistent state, OR we
 *     bump refCnt under the lock and release the lock — the reference
 *     itself extends the resource's lifetime.
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   Ownership chain (Option A — resolved 2026-04-26 architecture review)
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     One UserClient ←→ one SwiftISCSIDextTarget.  The target is OWNED by
 *     its UC: the UC's free() destroys the target.  No clients[] /
 *     targetToClient[] arrays in the VHBA — the VHBA holds a single
 *     "primary UC" pointer (set under hbaLock at first attachUserClient),
 *     and the UC reaches the VHBA via the singleton.
 *
 *     Target lookup by ID is done via the VHBA's targets[] array, which
 *     stores a SwiftISCSIDextTarget* (NOT a SwiftISCSIDextTargetInfo struct).
 *     Slot store/clear in userCreateTarget / userRemoveTarget is under
 *     the VHBA's hbaLock.  Concurrent SCSI submission paths
 *     (UserProcessParallelTask) acquire-and-retain (CAS-loop) under
 *     hbaLock to extend the target's lifetime past the lock release.
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   Lock lifetime
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     IOLock objects (targetLock, ucLock) are allocated ONCE in the
 *     owner's constructor and freed ONCE in the owner's destructor.
 *     They are NEVER freed at state transitions (Started → Draining →
 *     Stopped) — doing so creates a use-after-free against any thread
 *     that resolved the lock pointer just before the state change.
 *
 *     Locks are paired with the lifetime of the object they belong to;
 *     the object's lifetime is bounded by its atomic refCnt.
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   State-guarded refcount acquire (CAS pattern)
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     "Acquire a reference iff state == Started" must be atomic across
 *     state and refCnt — otherwise a thread can read state=Started, get
 *     preempted, the owner flips to Draining and sees refCnt=0, frees
 *     the resource, and the original thread bumps refCnt on a freed
 *     object.
 *
 *     Pattern (use targetTryRetain / targetRelease helpers):
 *
 *         uint32_t cur = obj->refCnt.load(std::memory_order_acquire);
 *         while (true) {
 *             if (obj->state.load(std::memory_order_acquire)
 *                     != SwiftISCSIDextTargetState_Started) {
 *                 return nullptr;        // not granted
 *             }
 *             if (obj->refCnt.compare_exchange_weak(
 *                     cur, cur + 1,
 *                     std::memory_order_acq_rel,
 *                     std::memory_order_acquire)) {
 *                 break;                 // granted
 *             }
 *             // cur was reloaded by CAS; loop and re-check state.
 *         }
 *
 *     The helpers below wrap this so the call site reads as
 *     "if (auto *t = targetTryRetain(slot)) { ... targetRelease(t); }".
 *
 *   ─────────────────────────────────────────────────────────────────────
 *   Per-task tag encoding
 *   ─────────────────────────────────────────────────────────────────────
 *
 *     A task's wire tag is:
 *          tag = (targetId << 24) | (perTargetCounter & 0x00FFFFFF)
 *
 *     This lets the DEXT recover targetId from a bare tag — used by
 *     completeTaskFromApp / CopyClientMemoryForType_Impl to find the
 *     owning target's pendingScsiCmds map without an ABI change to
 *     SwiftISCSIDextTaskCompletion.  Per-target counter is atomic so two
 *     framework threads can submit concurrently without colliding.
 *     16M-task wraparound is far beyond per-target in-flight count
 *     (capped at framework's MaximumTaskCount).
 */

#ifndef SWIFTISCSIDEXT_INTERNAL_H
#define SWIFTISCSIDEXT_INTERNAL_H

#include <atomic>
#include <memory>
#include <unordered_map>

#include <DriverKit/IOLib.h>
#include <DriverKit/IOBufferMemoryDescriptor.h>
#include <DriverKit/IOMemoryDescriptor.h>
#include <DriverKit/OSAction.h>

#include "SwiftISCSIDextSharedTypes.h"

class SwiftISCSIDextUserClient;
class SwiftISCSIDextVHBA;

/* ------------------------------------------------------------------ */
/*  State enums                                                        */
/* ------------------------------------------------------------------ */

enum SwiftISCSIDextVHBAState : uint32_t {
    SwiftISCSIDextVHBAState_Stopped  = 0,
    SwiftISCSIDextVHBAState_Started  = 1,
    SwiftISCSIDextVHBAState_Draining = 2,
};

enum SwiftISCSIDextTargetState : uint32_t {
    SwiftISCSIDextTargetState_Stopped  = 0,
    SwiftISCSIDextTargetState_Started  = 1,
    SwiftISCSIDextTargetState_Draining = 2,
};

enum SwiftISCSIDextUCState : uint32_t {
    SwiftISCSIDextUCState_Stopped  = 0,
    SwiftISCSIDextUCState_Started  = 1,
    SwiftISCSIDextUCState_Draining = 2,
};

/* ------------------------------------------------------------------ */
/*  No locks — single-work-queue serialisation                         */
/* ------------------------------------------------------------------ */

/*
 * 2026-05-09 architectural change: this DEXT now serialises ALL
 * state-mutating work onto a single IODispatchQueue (the IOService's
 * default work queue, returned by GetWorkQueue()).  This follows the
 * pattern used by Apple's SimpleAudioDriver sample
 * (driverkit-sample-code/CreatingAnAudioDeviceDriver/).
 *
 * Apple's WWDC 2019 Session 702 (System Extensions and DriverKit):
 *   "For synchronization, every IOService has a default DispatchQueue
 *    and all methods are invoked on a queue including interrupts,
 *    timers, and completions."
 *
 * Apple's IODispatchQueue documentation:
 *   "An object that manages the serial execution of blocks."
 *
 * Combined: if every state-mutating path is funnelled through ONE
 * serial queue (via DispatchSync from any other context), there is
 * no concurrency on that state, and locks are unnecessary.
 *
 * Practical rules in this DEXT:
 *
 *   1. VHBA::ivars->workQueue is set in Start() to GetWorkQueue().
 *      It is the canonical serialiser for ALL DEXT-internal state.
 *
 *   2. Methods invoked by the framework on the VHBA's default queue
 *      (UserProcessParallelTask, UserCompleteParallelTask, etc.) are
 *      ALREADY on workQueue when entered — run their body inline,
 *      no DispatchSync (DispatchSync onto the queue you're already
 *      running on is a deadlock).
 *
 *   3. Methods invoked on a DIFFERENT queue must DispatchSync onto
 *      workQueue at the entry point:
 *         - UserCreateTargetForID (framework AuxiliaryQueue)
 *         - UC ExternalMethod (UC's default queue, distinct from
 *           VHBA's default queue)
 *         - UC CopyClientMemoryForType (same)
 *
 *   4. LOCALONLY helpers called from inside workQueue context run
 *      inline (no DispatchSync).
 *
 *   5. The ONLY exception to the single-queue rule is the
 *      interruptQueue used for ParallelTaskCompletion (and the IOMD
 *      release that follows).  The framework's CompleteParallelTask
 *      synchronously upcalls into the upper SCSI layer which can
 *      synchronously re-issue UserProcessParallelTask onto our work
 *      queue — if we did this on workQueue itself we'd deadlock the
 *      head-of-line.  ParallelTaskCompletion is therefore
 *      DispatchAsync'd onto a separate interruptQueue.  See
 *      SwiftISCSIDextVHBA::completeParallelTaskAndRelease for the
 *      annotated rationale.
 *
 * Result: zero IOLocks, zero IORecursiveLocks, zero atomic-flag
 * spinlocks in the DEXT.  All cross-method synchronisation is
 * provided by the work queue's serial nature.  std::atomic<> is
 * still used for lock-free counters (refCnt, state) where atomic
 * primitives are simpler than queue-routed accessors.
 */

/* ------------------------------------------------------------------ */
/*  ScopedIOLock — legacy RAII guard for IOLock (currently unused)     */
/* ------------------------------------------------------------------ */

/*
 * Retained for the rare code path that might pass around a raw
 * IOLock* from a framework callback.  No DEXT-internal code uses
 * IOLock after the single-work-queue refactor.
 */
class ScopedIOLock {
public:
    explicit ScopedIOLock(IOLock *lk) : m_lk(lk) {
        if (m_lk) IOLockLock(m_lk);
    }
    ~ScopedIOLock() {
        if (m_lk) IOLockUnlock(m_lk);
    }
    ScopedIOLock(const ScopedIOLock &) = delete;
    ScopedIOLock &operator=(const ScopedIOLock &) = delete;
private:
    IOLock *m_lk;
};

/* ------------------------------------------------------------------ */
/*  Per-task pending-cmd handles                                       */
/* ------------------------------------------------------------------ */

/*
 * SwiftISCSIDEXTVHBAPendingSCSICmd — owned by SwiftISCSIDextTarget::pendingScsiCmds.
 * The map stores std::unique_ptr<...> so erase() runs the dtor
 * automatically.  IOKit-refcounted members (OSAction, UC, IOMD) are
 * retained in the constructor and released by ~SwiftISCSIDEXTVHBAPendingSCSICmd
 * when unique_ptr destroys the cmd.
 */
struct SwiftISCSIDEXTVHBAPendingSCSICmd {
    uint32_t                    taskTag          = 0;        /* encoded (targetId<<24)|counter */
    uint32_t                    targetID         = 0;        /* decoded for fast access */
    uint64_t                    controllerTaskID = 0;
    uint32_t                    transferLength   = 0;
    uint8_t                     dataDirection    = kSwiftISCSIDextDataNone;
    OSAction                   *completionAction = nullptr;  /* retained */
    SwiftISCSIDextUserClient      *uc               = nullptr;  /* retained */
    IOBufferMemoryDescriptor   *dataBufDesc      = nullptr;  /* retained (nullable) */
    bool                        dataBufDescExported = false; /* bridge mapping currently live */

    ~SwiftISCSIDEXTVHBAPendingSCSICmd();
};

/*
 * SwiftISCSIDEXTVHBAPendingMgmtCmd — owned by SwiftISCSIDextTarget::pendingMgmtCmds.
 */
struct SwiftISCSIDEXTVHBAPendingMgmtCmd {
    uint32_t                    mgmtTag          = 0;
    uint32_t                    targetID         = 0;
    uint64_t                    lun              = 0;
    uint8_t                     function         = 0;
    uint32_t                    refTaskTag       = 0;
    OSAction                   *completionAction = nullptr;  /* retained */
    SwiftISCSIDextUserClient      *uc               = nullptr;  /* retained */

    ~SwiftISCSIDEXTVHBAPendingMgmtCmd();
};

struct SwiftISCSIDextExportedSCSIMemory {
    IOBufferMemoryDescriptor *descriptor = nullptr;
    uint8_t dataDirection = kSwiftISCSIDextDataNone;
};

/* ------------------------------------------------------------------ */
/*  Per-target state — the renamed SwiftISCSIDextTargetInfo               */
/* ------------------------------------------------------------------ */

/*
 * SwiftISCSIDextTarget — DEXT-internal per-target state.  Plain struct,
 * not OSObject; lifetime governed by explicit atomic refCnt + state.
 *
 * Allocation site: userCreateTarget (new SwiftISCSIDextTarget).  Stored
 * in VHBA::ivars->targets[targetId].  Released when:
 *   1. userRemoveTarget flips state Started → Draining,
 *   2. all in-flight references drop refCnt to 0,
 *   3. the last releaser sets state to Stopped and `delete`s the struct
 *      (after IOLockFree(targetLock)).
 *
 * Fields fall into three classes:
 *
 *   1. Lifecycle (atomic — no lock required):
 *        refCnt, state, nextTaskTag
 *
 *   2. Mutation under targetLock (IOLock sleeping mutex):
 *        pendingScsiCmds, pendingMgmtCmds, exportedScsiMemory
 *
 *   3. Set-once at userCreateTarget; read-only after (no lock):
 *        targetId, vendorId, productId, capacityBlocks, blockSize,
 *        deviceType, removable, readOnly, iqn, uc
 *
 * targetLock is allocated once in the constructor and freed once in
 * the destructor.  It is NEVER torn down at state transitions.
 */
struct SwiftISCSIDextTarget {
    /* ----- Lifecycle (all atomic) ----- */
    std::atomic<uint32_t>  refCnt{0};
    std::atomic<uint32_t>  state{SwiftISCSIDextTargetState_Stopped};
    std::atomic<uint32_t>  nextTaskTag{1};   /* per-target counter; encoded with targetId on use */

    /* ----- No lock — all mutations are serialised on the VHBA's
     *       work queue.  See "No locks — single-work-queue
     *       serialisation" comment block above for the rationale. ----- */

    /* ----- Identity (set-once) ----- */
    uint32_t               targetId                                = 0;

    /* ----- INQUIRY metadata (set-once at create, read-only) ----- */
    char                   vendorId[kSwiftISCSIDextVendorIdLength]   = {0};
    char                   productId[kSwiftISCSIDextProductIdLength] = {0};
    uint64_t               capacityBlocks                          = 0;
    uint32_t               blockSize                               = 0;
    uint8_t                deviceType                              = 0;
    uint8_t                removable                               = 0;
    uint8_t                readOnly                                = 0;
    char                   iqn[kSwiftISCSIDextMaxIQNLength]           = {0};

    /* ----- Per-target pending queues (mutated under targetLock) ----- */
    std::unordered_map<uint32_t, std::unique_ptr<SwiftISCSIDEXTVHBAPendingSCSICmd>>  pendingScsiCmds;
    std::unordered_map<uint32_t, std::unique_ptr<SwiftISCSIDEXTVHBAPendingMgmtCmd>>  pendingMgmtCmds;
    /*
     * Per-task descriptors exported through CopyClientMemoryForType and
     * retained after SCSI completion so IOConnectUnmapMemory64 can look up
     * the same IOMemoryDescriptor instance with kIOMapReference.  The map
     * owns one retain per entry and transfers it to the unmap lookup.
     */
    std::unordered_map<uint32_t, SwiftISCSIDextExportedSCSIMemory> exportedScsiMemory;

    /* ----- Owning UC (retained while target is Started/Draining) ----- */
    SwiftISCSIDextUserClient *uc = nullptr;

    /* Constructor: zero-initialises atomic counters and trivial fields.
     * Returns with state = Stopped.  No lock allocation needed. */
    SwiftISCSIDextTarget();
    /* Destructor: clears pending maps (must be empty by contract). */
    ~SwiftISCSIDextTarget();

    SwiftISCSIDextTarget(const SwiftISCSIDextTarget &) = delete;
    SwiftISCSIDextTarget &operator=(const SwiftISCSIDextTarget &) = delete;
};

/* ------------------------------------------------------------------ */
/*  Tag encoding helpers (per-task wire tag <-> targetId/counter)     */
/* ------------------------------------------------------------------ */

static constexpr uint32_t kTagTargetIdShift = 24;
static constexpr uint32_t kTagCounterMask   = 0x00FFFFFFu;
static constexpr uint32_t kTagTargetIdMask  = 0xFFu;

static inline uint32_t encodeTaskTag(uint32_t targetId, uint32_t counter) {
    return ((targetId & kTagTargetIdMask) << kTagTargetIdShift)
         | (counter & kTagCounterMask);
}
static inline uint32_t taskTagToTargetId(uint32_t tag) {
    return (tag >> kTagTargetIdShift) & kTagTargetIdMask;
}

/* ------------------------------------------------------------------ */
/*  State-guarded retain helpers (CAS pattern)                         */
/* ------------------------------------------------------------------ */

/*
 * targetTryRetain — atomic "if state==Started, refCnt++".  Returns the
 * target on success, nullptr if the target is Stopped/Draining (the
 * caller MUST treat nullptr as "this target is going away; do not
 * touch it").
 *
 * Implemented as a CAS loop on refCnt with state re-read inside the
 * loop — required because state and refCnt are independent atomics
 * and a non-atomic check-then-increment leaves a window in which
 * the owner can flip Started→Draining, observe refCnt==0, and free
 * the struct between our state read and our refCnt bump.
 */
static inline SwiftISCSIDextTarget *targetTryRetain(SwiftISCSIDextTarget *t) {
    if (!t) return nullptr;
    uint32_t cur = t->refCnt.load(std::memory_order_acquire);
    while (true) {
        if (t->state.load(std::memory_order_acquire)
                != SwiftISCSIDextTargetState_Started) {
            return nullptr;
        }
        /*
         * Architecture-review fix #9: compare_exchange_STRONG (no
         * spurious failures).  Under high contention, a weak CAS
         * combined with state thrashing could in principle spin
         * indefinitely without progress; the strong variant guarantees
         * that a CAS failure means cur != actual refCnt — a real
         * concurrent retainer — so the loop terminates after a
         * bounded number of iterations equal to the contention
         * count.
         */
        if (t->refCnt.compare_exchange_strong(
                cur, cur + 1,
                std::memory_order_acq_rel,
                std::memory_order_acquire)) {
            return t;
        }
        /* cur was reloaded by CAS; loop and re-check state. */
    }
}

/*
 * targetRelease — drops a reference grabbed by targetTryRetain.
 * Returns the new refCnt value.  When state==Draining and the
 * returned value is 0, the LAST releaser is responsible for
 * destroying the target (set state=Stopped, delete t).
 */
static inline uint32_t targetRelease(SwiftISCSIDextTarget *t) {
    /* fetch_sub returns the OLD value; new value = old - 1. */
    uint32_t old = t->refCnt.fetch_sub(1, std::memory_order_acq_rel);
    return old - 1;
}

#endif /* SWIFTISCSIDEXT_INTERNAL_H */
