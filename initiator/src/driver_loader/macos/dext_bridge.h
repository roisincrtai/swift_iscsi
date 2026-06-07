#pragma once

#include <IOKit/IOKitLib.h>
#include <mach/mach.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "../../../../driver/macos/SwiftISCSIDext/SwiftISCSIDextSharedTypes.h"

struct DextTaskRequest {
    uint32_t taskTag = 0;
    uint32_t targetId = 0;
    uint64_t lun = 0;
    std::vector<uint8_t> cdb;
    uint8_t dataDirection = 0;
    uint32_t transferLength = 0;
    /* Vestigial under Option A — left in the struct for source compat with
     * upper iSCSI layers that still log it; bridge maps the data buffer
     * by full taskTag, not by slot. */
    uint32_t dataSlotIndex = 0;
    uint32_t timeoutMs = 0;
};

struct DextTaskMgmtRequest {
    uint32_t mgmtTag = 0;
    uint32_t targetId = 0;
    uint64_t lun = 0;
    uint8_t  function = 0;
    uint32_t refTaskTag = 0;
};

class DextBridge {
public:
    using ConnectedCallback = std::function<void()>;
    using DisconnectedCallback = std::function<void()>;
    using ErrorCallback = std::function<void(const std::string&)>;
    using TaskRequestedCallback = std::function<void(const DextTaskRequest&)>;
    using TaskMgmtRequestedCallback = std::function<void(const DextTaskMgmtRequest&)>;
    using CompletionCallback = std::function<void(bool)>;

    DextBridge();
    ~DextBridge();

    bool connectToDriver();
    void disconnectFromDriver();
    bool isConnected() const;

    /*
     * Ring buffer entry-count setters — kept for API stability with the
     * settings panel.  Under Option A there are no rings, so these are
     * no-ops; they survive only so the SwiftUI bindings don't fail to
     * compile.
     */
    void setIoRingEntryCount(uint32_t count);
    void setTaskMgmtRingEntryCount(uint32_t count);

    /*
     * iqn is the iSCSI Qualified Name of the remote target.  It is
     * forwarded verbatim to the DEXT, which stamps it into the per-target
     * "iSCSI Qualified Name" IORegistry key for introspection.  Pass an
     * empty string if the IQN is not known (the DEXT will then simply
     * skip publishing the key).
     *
     * RFC 3720 caps IQNs at 223 bytes; strings longer than that are
     * truncated to fit the fixed-size struct field.
     */
    bool createTarget(uint32_t targetId,
                      const std::string& iqn,
                      const std::string& vendorId,
                      const std::string& productId,
                      uint64_t capacityBlocks,
                      uint32_t blockSize,
                      uint8_t deviceType,
                      uint8_t removable,
                      uint8_t readOnly);
    bool removeTarget(uint32_t targetId);
    void removeAllTargets();

    /* SCSI command completion metadata producer.  Called from the iSCSI
     * worker thread once the response lands; payload remains zero-copy in
     * the per-task IOMD and the userspace mapping is released before the
     * completion is posted back to the DEXT. */
    bool completeScsiCmd(uint32_t taskTag,
                         uint8_t scsiStatus,
                         const std::vector<uint8_t>& senseData,
                         uint32_t actualTransferLength);

    /* Async wrapper — under Option A this just forwards to completeScsiCmd
     * and reports the real delivery result via the callback.  Kept for
     * source compat with callers that still wire the async API. */
    bool completeScsiCmdAsync(uint32_t taskTag,
                              uint8_t scsiStatus,
                              const std::vector<uint8_t>& senseData,
                              uint32_t actualTransferLength,
                              CompletionCallback completionCallback);

    /* Task management completion. */
    bool completeTaskMgmt(uint32_t mgmtTag, uint8_t response);

    /* No-op under Option A (no software queue to flush).  Kept for ABI. */
    void flushAsyncCompletions();

    /*
     * Per-task data-slot access.  Under Option A the mapping is keyed by
     * full 32-bit taskTag (NOT slot index), so writeDataToSlot /
     * readDataFromSlot / slotWritePtr / slotReadPtr take taskTag.  The
     * existing call sites in the upper iSCSI layer pass dataSlotIndex
     * from DextTaskRequest, which is now treated as taskTag.
     *
     * (Renaming the parameter to `taskTag` would touch every call site;
     * we keep the slotIndex name for source compat — the value the
     * caller passes here is what enqueueCompletionToRing used to call
     * the slot index, but is in fact the full 32-bit taskTag, since
     * postTask wires entry.dataSlotIndex = slot but that field is
     * vestigial under Option A and the bridge instead reads
     * task.taskTag from the unpack.  The bridge's adapter layer passes
     * task.taskTag down here.)
     */
    bool writeDataToSlot(uint32_t taskTag, const std::vector<uint8_t>& data);
    std::vector<uint8_t> readDataFromSlot(uint32_t taskTag, uint32_t length);
    uint8_t* slotWritePtr(uint32_t taskTag);
    uint8_t* slotReadPtr(uint32_t taskTag);
    uint32_t slotSize(uint32_t taskTag);

    void setConnectedCallback(ConnectedCallback callback);
    void setDisconnectedCallback(DisconnectedCallback callback);
    void setErrorCallback(ErrorCallback callback);
    void setTaskRequestedCallback(TaskRequestedCallback callback);
    void setTaskMgmtRequestedCallback(TaskMgmtRequestedCallback callback);

    /* Most-recent error string. */
    std::string lastError() const;

    /*
     * Single read-only entry point for driver statistics.  The DEXT
     * side fills `SwiftISCSIDextVhbaStatsSnapshot` directly from atomic
     * counters in vhba ivars (and the shared-memory ring headers) —
     * no locks, non-blocking reads end-to-end.
     *
     * Returns true on success.  Returns false (and zero-initialises
     * `*out`) if the bridge is not connected to the DEXT, or if the
     * IPC selector fails.  Added 2026-04-27 for the Settings UI driver
     * stats section.
     */
    bool getVhbaStats(SwiftISCSIDextVhbaStatsSnapshot *out) const;

    /*
     * Internal — invoked from the static C-style trampoline when an
     * IO / task-mgmt AsyncCompletion mach message arrives.  Public only
     * because the trampoline is a free function in the .cpp file and
     * must reach back into the bridge instance.
     */
    void onIoTaskAsyncDecoded(IOReturn result,
                              const uint64_t* args,
                              uint32_t numArgs);
    void onTaskMgmtAsyncDecoded(IOReturn result,
                                const uint64_t* args,
                                uint32_t numArgs);

    /*
     * Fired by the DEXT (via AsyncCompletion on the
     * completionDrainedAction registered via selector 15) after
     * drainCompletionRing dequeues at least one entry.  Wakes any
     * producer parked on m_completionProducerCv waiting for a
     * full-queue slot to free up.
     */
    void onCompletionDrained(IOReturn result);

    /*
     * Fired by the DEXT (via AsyncCompletion on the
     * submissionDrainedAction registered via selector 16) after
     * submitToRing enqueues an entry AND observed
     * drainerRunning == 0.  Dispatches drainSubmissionRing onto
     * m_ipcQueue.  ("Drained" is a misnomer for this direction:
     * the action means "wake up and dequeue" regardless of
     * whether prior drain finished.)
     */
    void onSubmissionWake(IOReturn result);

    /*
     * Fired by the DEXT after ParallelTaskCompletion has returned for
     * a SCSI task.  The single scalar is the DEXT taskTag.  This is the
     * bridge-side boundary for retiring per-task bookkeeping; the data
     * mapping is normally unmapped before completion is posted.
     */
    void onTaskCompletedAck(IOReturn result, uintptr_t taskTagScalar);

    /*
     * Drain the DEXT → bridge submission ring on m_ipcQueue.
     * Sets drainerRunning=1 on entry, dequeues up to
     * kSwiftISCSIDextDrainBatchSize entries, hands each to
     * m_taskRequestedCallback.  Clears drainerRunning on exit;
     * fires kSwiftISCSIDextWakeSubmissionProducers (sync zero-payload
     * MIG to selector 14) IFF waitersWaiting was non-zero, to
     * wake DEXT-side producers parked on full-queue.
     * Re-dispatches itself if more work remains (epoch / head-tail
     * close the wake race).
     */
    void drainSubmissionRing();

public:
    /*
     * Bridge state machine — uniform with the DEXT side
     * (SwiftISCSIDextVHBAState etc., see
     * driver/macos/SwiftISCSIDext/SwiftISCSIDextInternal.h).  Three states:
     *
     *   Stopped  : not connected; connect can run
     *   Started  : connected; calls accepted
     *   Draining : disconnect in progress; new calls refused, in-flight
     *              calls allowed to complete
     *
     * Single atomic, three states.  Replaces the implicit two-state
     * encoding in m_connection (== IO_OBJECT_NULL or not).
     */
    enum DextBridgeState : uint32_t {
        DextBridgeState_Stopped  = 0,
        DextBridgeState_Started  = 1,
        DextBridgeState_Draining = 2,
    };

private:
    io_service_t m_service;
    io_connect_t m_connection;

    /*
     * Atomic state — read on every public method's gate; written on
     * connect / disconnect transitions.  m_mutex is reserved for
     * mutations of compound data (m_createdTargets, m_lastError,
     * etc.).
     */
    std::atomic<uint32_t> m_state{DextBridgeState_Stopped};

    /*
     * Atomic refcount — incremented on entry to each public call that
     * runs for non-trivial duration; decremented on exit.
     * disconnectFromDriver transitions state→Draining first, then
     * waits for m_refCnt to reach 0 before tearing down the
     * connection.  This is NOT a "use lock as signal" pattern — the
     * lock is never held across the wait; m_state has already
     * guaranteed (under release semantics) that no new caller can
     * pass the gate, and m_refCnt is just the quiesce indicator for
     * existing in-flight calls.
     *
     * Wired via ScopedCall RAII (declared below).  A ScopedCall whose
     * `ok()` returns false means the bridge's state was != Started
     * at the time of construction — the caller must NOT proceed.
     */
    std::atomic<uint32_t> m_refCnt{0};

    /*
     * RAII guard for state-gated, refcount-bracketed public calls.
     *
     *   1. Speculatively bump m_refCnt under fetch_add(acq_rel).
     *   2. Re-load m_state under acquire.  If state != Started,
     *      decrement m_refCnt and mark guard inactive.
     *
     * The acq_rel on fetch_add and the acquire on the state load
     * give us the cross-thread "happens before" relation against
     * disconnectFromDriver's release-store on m_state →
     * acquire-load of m_refCnt.  If our bump is visible to disconnect's
     * poll, then disconnect's state flip is visible to our load.
     * Disconnect's wait will observe the +1 → -1 transient and poll
     * one more iteration — a benign extra cycle, not a stall.
     */
    class ScopedCall {
    public:
        explicit ScopedCall(DextBridge* bridge) : m_bridge(nullptr) {
            if (!bridge) return;
            bridge->m_refCnt.fetch_add(1, std::memory_order_acq_rel);
            if (bridge->m_state.load(std::memory_order_acquire) != DextBridgeState_Started) {
                bridge->m_refCnt.fetch_sub(1, std::memory_order_acq_rel);
                return;
            }
            m_bridge = bridge;
        }
        ~ScopedCall() {
            if (m_bridge) {
                m_bridge->m_refCnt.fetch_sub(1, std::memory_order_acq_rel);
            }
        }
        bool ok() const { return m_bridge != nullptr; }

        ScopedCall(const ScopedCall&) = delete;
        ScopedCall& operator=(const ScopedCall&) = delete;
    private:
        DextBridge* m_bridge;
    };

    /*
     * Two notification ports — one per async-callback registration
     * (kSwiftISCSIDextRegisterIoTaskCallback / kSwiftISCSIDextRegisterTaskMgmtCallback).
     *
     * The bridge owns NO `std::thread`.  Each port is an
     * IONotificationPortRef wired to a DEDICATED SERIAL libdispatch
     * queue (`m_ipcQueue`) via IONotificationPortSetDispatchQueue.
     *
     * The NullDriver sample uses dispatch_get_main_queue(); for
     * high-IOPS workloads (e.g. fio iodepth=256 × jobs=8) the main
     * queue is not viable as the IPC drain — it competes with UI /
     * Cocoa / SwiftUI / Bonjour work, and any stall lets the DEXT
     * mach port queue fill, which causes DEXT's mach_msg_send (called
     * by AsyncCompletion) to BLOCK until the port has free slots.
     * That blocking cascades to the framework's serial Default Queue
     * and throughput collapses.
     *
     * The dedicated serial queue preserves the "exactly one
     * onIoTaskAsyncDecoded at a time" invariant the bridge depends on
     * (no mutex needed for IPC dispatch state) while letting
     * libdispatch keep this consumer running independent of the main
     * thread's other work.
     *
     * IONotificationPortGetMachPort(port) yields the underlying
     * mach_port_t we pass as the wakePort to IOConnectCallAsyncStructMethod.
     */
    IONotificationPortRef m_ioNotifyPort;
    IONotificationPortRef m_taskMgmtNotifyPort;
    dispatch_queue_t      m_ipcQueue;     /* serial; both notify ports
                                            * share it; SCSI callback
                                            * runs INLINE on this queue
                                            * post-2026-05-09 single-
                                            * thread refactor */
    dispatch_queue_t      m_cleanupQueue; /* serial; map/unmap cleanup
                                            * + deferred completeScsiCmd
                                            * for failure paths (must
                                            * not run on m_ipcQueue) */

    /*
     * Submission ring (DEXT → bridge) and completion ring (bridge →
     * DEXT) shared-memory views.  Each ring is allocated DEXT-side as
     * an IOBufferMemoryDescriptor (see SwiftISCSIDextVHBA::
     * allocateRingBuffers); the bridge maps it via IOConnectMapMemory64
     * with memoryType = kSwiftISCSIDextMemSubmissionRing /
     * kSwiftISCSIDextMemCompletionRing.
     *
     * Layout: SwiftISCSIDextRingHeader at offset 0, entry array at
     * offset header.headerBytes.
     *
     * Lifetime: mapped on connectToDriver, unmapped on
     * disconnectFromDriver.
     */
    mach_vm_address_t           m_submissionRingAddr      = 0;
    mach_vm_size_t              m_submissionRingSize      = 0;
    SwiftISCSIDextRingHeader      *m_submissionHdr           = nullptr;
    SwiftISCSIDextSubmissionEntry *m_submissionEntries       = nullptr;

    mach_vm_address_t           m_completionRingAddr      = 0;
    mach_vm_size_t              m_completionRingSize      = 0;
    SwiftISCSIDextRingHeader      *m_completionHdr           = nullptr;
    SwiftISCSIDextCompletionEntry *m_completionEntries       = nullptr;

    /* Producer-side wait primitive for the completion ring (bridge is
     * the producer there).  Used when the ring is full at enqueue
     * time — the bridge thread blocks until the DEXT fires the
     * completionDrainedAction OSAction (registered via selector 12)
     * after dequeueing a batch. */
    mutable std::mutex           m_completionProducerMutex;
    std::condition_variable      m_completionProducerCv;

    /*
     * Per-task data-slot mapping cache — DYNAMIC hashmap keyed by full
     * 32-bit taskTag.  No fixed-size array, no preallocation.
     *
     * Each in-flight task's SCSI-framework IOMemoryDescriptor is mapped
     * on demand via IOConnectMapMemory64(memType = 0x80000000 | taskTag).
     * Mappings stay live only while the userspace iSCSI command is touching
     * the buffer.  The bridge unmaps before posting framework completion so
     * filesystem-cache pages are not pinned through the completion callback.
     */
    struct SlotMapping {
        mach_vm_address_t addr;
        mach_vm_size_t    size;
        uint32_t          mapOptions;
    };
    std::unordered_map<uint32_t, SlotMapping> m_slotMappings;
    mutable std::mutex                        m_slotMapMutex;

    /*
     * In-flight task context cache (2026-04-26 enhancement).
     *
     * Populated in onIoTaskAsyncDecoded after unpacking the wire
     * descriptor; consumed by failure paths (acquireSlotMapping
     * FAILED, completeScsiCmd MIG FAILED) so log lines can carry
     * the full SCSI context — opcode, CDB hex, transferLength, LUN,
     * targetId, dataDirection — instead of just the bare taskTag.
     *
     * Erased when the DEXT's task-completed ack arrives; lookups on
     * the failure paths return a snapshot that's logged before the
     * entry is removed.
     *
     * Memory: bounded by in-flight task count (capped by the SCSI
     * framework's MaximumTaskCount).  std::unordered_map keyed by
     * taskTag — same shape as m_slotMappings.
     */
    std::unordered_map<uint32_t, DextTaskRequest> m_inFlightTasks;
    mutable std::mutex                            m_inFlightMutex;
    /* Atomic mirror of m_inFlightTasks.size() — kept in lockstep with
     * inserts/erases under m_inFlightMutex.  UI / diagnostics read this
     * counter atomically so the read path does NOT contend on the
     * I/O hot-path mutex. */
    std::atomic<uint32_t>                         m_inFlightCount{0};

    /* Helper: format an in-flight task's SCSI context for logging.
     * Returns empty string if the tag is not in the cache. */
    std::string formatInFlightContext(uint32_t taskTag) const;

    /*
     * Acquire (map-if-needed) or release the mapping for one task.
     * acquireSlotMapping returns nullptr if the DEXT rejects the map
     * call (no PendingTask node with the requested taskTag in its
     * dynamic linked list).  Both functions are MP-safe via
     * m_slotMapMutex.  The map is keyed on full taskTag and only ever
     * holds entries for currently-mapped tasks — there is no fixed-
     * capacity bucket array, so a stale entry for a different task can
     * never be returned.
     */
    uint8_t* acquireSlotMapping(uint32_t taskTag,
                                mach_vm_size_t* outSize,
                                uint32_t mapOptions);
    void     releaseSlotMapping(uint32_t taskTag);
    void     retireTaskContextAfterFrameworkAck(uint32_t taskTag);
    void     retireTaskContextAfterFrameworkAckAsync(uint32_t taskTag);
    void     dispatchTaskRequest(const DextTaskRequest& task,
                                 TaskRequestedCallback callback);
    void     dispatchTaskMgmtRequest(const DextTaskMgmtRequest& task,
                                     TaskMgmtRequestedCallback callback);
    void     dispatchFailedTaskCompletion(uint32_t taskTag,
                                          uint8_t scsiStatus);

    /* Settings panel storage — Option A no-ops the underlying use. */
    uint32_t m_ioRingEntryCount;
    uint32_t m_taskMgmtRingEntryCount;

    std::set<uint32_t> m_createdTargets;

    mutable std::mutex m_mutex;

    ConnectedCallback m_connectedCallback;
    DisconnectedCallback m_disconnectedCallback;
    ErrorCallback m_errorCallback;
    TaskRequestedCallback m_taskRequestedCallback;
    TaskMgmtRequestedCallback m_taskMgmtRequestedCallback;

    /* Last error message for callers that did not wire ErrorCallback. */
    std::string m_lastError;

    io_service_t findDriverService() const;
    kern_return_t callMethod(uint32_t selector,
                             const void* input,
                             size_t inputSize,
                             void* output = nullptr,
                             size_t* outputSize = nullptr) const;

    /*
     * setupNotificationPorts creates the IONotificationPortRefs and
     * wires them to the bridge IPC dispatch queue.  After
     * registerAsyncCallbacks returns, the kernel can
     * fire the registered callbacks at any time; libdispatch's main
     * queue dispatches them via IODispatchCalloutFromMessage
     * automatically.
     *
     * teardownNotificationPorts unhooks each port from the main queue
     * (IONotificationPortSetDispatchQueue with a null queue) and
     * destroys the IONotificationPortRefs.
     */
    bool setupNotificationPorts();
    void teardownNotificationPorts();

    /*
     * Raise a mach receive port's queue depth from the default
     * (MACH_PORT_QLIMIT_DEFAULT = 5) to MACH_PORT_QLIMIT_LARGE (1024).
     * Used so a burst of AsyncCompletion mach messages from the DEXT
     * does not overrun the port before the poll thread drains them.
     */
    static void raiseMachPortQueueLimit(mach_port_t port, const char* label);

    /*
     * Register the bridge's async callback (NullDriver pattern):
     * IOConnectCallAsyncStructMethod with the ports the poll threads
     * already wait on.  The kernel hands the DEXT an OSAction*; later
     * AsyncCompletion(action, status, scalars, count) calls in the DEXT
     * deliver mach messages to those ports carrying the descriptor.
     */
    bool registerAsyncCallbacks();

    void emitError(const std::string& message);

    /*
     * Unmap any per-task mappings still live at disconnect.  In steady
     * state every mapping is released with the matching completion;
     * this catches mid-task disconnects.
     */
    void unmapAllSlotMappings(io_connect_t conn);

    /*
     * Map / unmap the two ring buffers (submission + completion).
     *
     * mapRingBuffers calls IOConnectMapMemory64 twice with the
     * fixed memoryTypes kSwiftISCSIDextMemSubmissionRing /
     * kSwiftISCSIDextMemCompletionRing.  The DEXT's
     * CopyClientMemoryForType_Impl returns the matching IOMD.  After
     * mapping, m_submissionHdr / m_completionHdr point at the live
     * ring headers and the entry pointers are derived from
     * header.headerBytes.
     *
     * unmapRingBuffers calls IOConnectUnmapMemory64 to release each
     * mapping and clears the ivars.  Called from disconnectFromDriver.
     *
     * Both functions are MP-safe via m_mutex.
     */
    bool mapRingBuffers();
    void unmapRingBuffers(io_connect_t conn);
};
