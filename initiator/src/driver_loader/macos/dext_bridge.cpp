#include "dext_bridge.h"

#include "../../shared/iscsi/iscsi_logger.h"
#include "../../iscsi/scsi_cdb_decoder.h"

#include <dispatch/dispatch.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <exception>
#include <new>
#include <thread>
#include <utility>

namespace {

constexpr const char* kDriverServiceName = "SwiftISCSIDextVHBA";

char kIpcQueueKey;
/* kTaskCallbackQueueKey removed 2026-05-09: m_taskCallbackQueue
 * was deleted; callbacks now run inline on m_ipcQueue (the queue
 * IONotificationPort delivers onto), and unsafe failure paths
 * route to m_cleanupQueue. */
char kCleanupQueueKey;

void copyPadded(char* dst, size_t dstLen, const std::string& src) {
    if (!dst || dstLen == 0) {
        return;
    }
    std::memset(dst, 0, dstLen);
    const size_t copyLen = std::min(dstLen, src.size());
    if (copyLen > 0) {
        std::memcpy(dst, src.data(), copyLen);
    }
}

/*
 * Static C-style trampolines for IOKit's async callback ABI.  The generic
 * IOAsyncCallback form is used only for callbacks carrying more than two
 * scalars; one-scalar callbacks must use IOAsyncCallback1, where arg0 is
 * the scalar value itself, not a pointer to an array.
 */
extern "C" void DextIoTaskAsyncTrampoline(void* refcon, IOReturn result,
                                          void** args, uint32_t numArgs)
{
    auto* bridge = static_cast<DextBridge*>(refcon);
    if (!bridge) return;
    bridge->onIoTaskAsyncDecoded(result,
                                 reinterpret_cast<const uint64_t*>(args),
                                 numArgs);
}

extern "C" void DextTaskMgmtAsyncTrampoline(void* refcon, IOReturn result,
                                            void** args, uint32_t numArgs)
{
    auto* bridge = static_cast<DextBridge*>(refcon);
    if (!bridge) return;
    bridge->onTaskMgmtAsyncDecoded(result,
                                   reinterpret_cast<const uint64_t*>(args),
                                   numArgs);
}

/*
 * DEXT-fired wake when drainCompletionRing has freed slots in the
 * completion ring.  Wakes any bridge-side producer parked on
 * m_completionProducerCv (full-queue backpressure).
 */
extern "C" void DextCompletionDrainedTrampoline(void* refcon, IOReturn result,
                                                void* arg0)
{
    (void)arg0;
    auto* bridge = static_cast<DextBridge*>(refcon);
    if (!bridge) return;
    bridge->onCompletionDrained(result);
}

/*
 * DEXT-fired wake when submitToRing enqueued an entry into the
 * submission ring AND observed drainerRunning == 0.  Triggers
 * drainSubmissionRing on m_ipcQueue.  (Reuses the same
 * submissionDrainedAction OSAction registered via selector 16 —
 * "drained" is a misnomer here; this fires on submit-and-not-yet-
 * draining; either way it tells the bridge "wake up and dequeue".)
 */
extern "C" void DextSubmissionWakeTrampoline(void* refcon, IOReturn result,
                                             void* arg0)
{
    (void)arg0;
    auto* bridge = static_cast<DextBridge*>(refcon);
    if (!bridge) return;
    bridge->onSubmissionWake(result);
}

extern "C" void DextTaskCompletedTrampoline(void* refcon, IOReturn result,
                                            void* arg0)
{
    auto* bridge = static_cast<DextBridge*>(refcon);
    if (!bridge) return;
    bridge->onTaskCompletedAck(result, reinterpret_cast<uintptr_t>(arg0));
}

}  // namespace

/* ------------------------------------------------------------------ */
/*  Construction / connection                                          */
/* ------------------------------------------------------------------ */

DextBridge::DextBridge()
    : m_service(IO_OBJECT_NULL),
      m_connection(IO_OBJECT_NULL),
      m_ioNotifyPort(nullptr),
      m_taskMgmtNotifyPort(nullptr),
      m_ipcQueue(nullptr),
      m_cleanupQueue(nullptr),
      m_ioRingEntryCount(0),
      m_taskMgmtRingEntryCount(0) {
    /* m_slotMappings: dynamic std::unordered_map; default-constructs empty.
     *
     * The bridge owns no `std::thread`.  IONotificationPortRefs are
     * created in setupNotificationPorts() and wired to a DEDICATED
     * SERIAL libdispatch queue (m_ipcQueue) — not the main queue.
     * That keeps DEXT-side AsyncCompletion mach msg drainage running
     * independent of UI / Cocoa work; under high-IOPS workloads the
     * main queue can stall long enough for the kernel mach port queue
     * to fill, which makes DEXT's mach_msg_send block until slots
     * free up — that backpressure cascades through the SCSI framework
     * Default Queue and throughput collapses.  A dedicated queue
     * keeps the IPC drain on its own libdispatch worker. */
}

DextBridge::~DextBridge() {
    disconnectFromDriver();
}

bool DextBridge::isConnected() const {
    /*
     * Read of an atomic — no lock required.  The state machine
     * (Stopped/Started/Draining) gates access; we treat only Started
     * as "connected" so callers don't try to issue new requests
     * while a disconnect is in progress.
     */
    return m_state.load(std::memory_order_acquire) == DextBridgeState_Started;
}

void DextBridge::setIoRingEntryCount(uint32_t count) {
    /* Option A no-op — there are no rings to size.  Stored only for the
     * settings panel binding. */
    m_ioRingEntryCount = count;
}

void DextBridge::setTaskMgmtRingEntryCount(uint32_t count) {
    m_taskMgmtRingEntryCount = count;
}

io_service_t DextBridge::findDriverService() const {
    CFMutableDictionaryRef match = IOServiceNameMatching(kDriverServiceName);
    if (!match) {
        return IO_OBJECT_NULL;
    }
    return IOServiceGetMatchingService(kIOMainPortDefault, match);
}

kern_return_t DextBridge::callMethod(uint32_t selector,
                                     const void* input,
                                     size_t inputSize,
                                     void* output,
                                     size_t* outputSize) const {
    if (m_connection == IO_OBJECT_NULL) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "callMethod selector=%u rejected — connection closed", selector);
        IscsiLogger::instance()->warn("BRIDGE", buf);
        return kIOReturnNotOpen;
    }
    if (output && outputSize) {
        size_t outLen = *outputSize;
        kern_return_t kr = IOConnectCallStructMethod(m_connection,
                                                     selector,
                                                     input,
                                                     inputSize,
                                                     output,
                                                     &outLen);
        *outputSize = outLen;
        return kr;
    }
    return IOConnectCallStructMethod(m_connection,
                                     selector,
                                     input,
                                     inputSize,
                                     nullptr,
                                     nullptr);
}

/* ------------------------------------------------------------------ */
/*  Notification ports + async-callback registration                   */
/* ------------------------------------------------------------------ */

void DextBridge::raiseMachPortQueueLimit(mach_port_t port, const char* label) {
    if (port == MACH_PORT_NULL) {
        return;
    }
    mach_port_limits_t limits;
    std::memset(&limits, 0, sizeof(limits));
    limits.mpl_qlimit = MACH_PORT_QLIMIT_LARGE;
    kern_return_t kr = mach_port_set_attributes(
        mach_task_self(),
        port,
        MACH_PORT_LIMITS_INFO,
        reinterpret_cast<mach_port_info_t>(&limits),
        MACH_PORT_LIMITS_INFO_COUNT);
    if (kr != KERN_SUCCESS) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "mach_port_set_attributes(%s qlimit=LARGE) FAILED kr=0x%x",
            label, kr);
        IscsiLogger::instance()->warn("BRIDGE", buf);
    }
}

bool DextBridge::setupNotificationPorts() {
    /*
     * One IONotificationPortRef per async-callback path, wired to a
     * DEDICATED SERIAL libdispatch queue (m_ipcQueue) via
     * IONotificationPortSetDispatchQueue.
     *
     * Why not the main queue (NullDriver's choice): the main queue
     * serialises with UI / Cocoa / SwiftUI work.  Under high-IOPS
     * fio (iodepth=256 × jobs=8), the main thread cannot drain
     * AsyncCompletion mach messages fast enough; the kernel mach
     * port queue fills, the next AsyncCompletion in the DEXT BLOCKS
     * inside mach_msg_send until a slot frees up, and that
     * backpressure wedges the SCSI framework's serial Default Queue.
     * Visible symptom: throughput collapses to near-zero after a few
     * seconds of heavy load.
     *
     * The dedicated serial queue keeps the IPC drain on its own
     * libdispatch worker thread, independent of the main thread's
     * other work.  Serial preserves the "exactly one
     * onIoTaskAsyncDecoded at a time" invariant that the bridge
     * relies on (no extra mutex needed for IPC dispatch state).
     */
    if (!m_ipcQueue) {
        m_ipcQueue = dispatch_queue_create("com.swiftiscsi.bridge.ipc",
                                           DISPATCH_QUEUE_SERIAL);
        if (m_ipcQueue) {
            dispatch_queue_set_specific(m_ipcQueue,
                                        &kIpcQueueKey,
                                        &kIpcQueueKey,
                                        nullptr);
        } else {
            IscsiLogger::instance()->error("BRIDGE",
                "dispatch_queue_create(ipc) returned null");
            return false;
        }
    }
    /* m_taskCallbackQueue removed 2026-05-09 (single-thread
     * refactor): the upper-iSCSI-layer callback path runs inline
     * on m_ipcQueue (it just pushes into the iSCSI session's
     * m_cmdLowQueue and returns).  Failure paths that call
     * completeScsiCmd are routed to m_cleanupQueue to avoid
     * deadlocking m_ipcQueue against onCompletionDrained. */
    if (!m_cleanupQueue) {
        m_cleanupQueue = dispatch_queue_create("com.swiftiscsi.bridge.cleanup",
                                               DISPATCH_QUEUE_SERIAL);
        if (m_cleanupQueue) {
            dispatch_queue_set_specific(m_cleanupQueue,
                                        &kCleanupQueueKey,
                                        &kCleanupQueueKey,
                                        nullptr);
        } else {
            IscsiLogger::instance()->error("BRIDGE",
                "dispatch_queue_create(cleanup) returned null");
            return false;
        }
    }

    if (!m_ioNotifyPort) {
        m_ioNotifyPort = IONotificationPortCreate(kIOMainPortDefault);
        if (m_ioNotifyPort) {
            raiseMachPortQueueLimit(IONotificationPortGetMachPort(m_ioNotifyPort),
                                    "IO async");
            IONotificationPortSetDispatchQueue(m_ioNotifyPort, m_ipcQueue);
        } else {
            IscsiLogger::instance()->error("BRIDGE",
                "IONotificationPortCreate(IO async) returned null");
            return false;
        }
    }
    if (!m_taskMgmtNotifyPort) {
        m_taskMgmtNotifyPort = IONotificationPortCreate(kIOMainPortDefault);
        if (m_taskMgmtNotifyPort) {
            raiseMachPortQueueLimit(IONotificationPortGetMachPort(m_taskMgmtNotifyPort),
                                    "task-mgmt async");
            IONotificationPortSetDispatchQueue(m_taskMgmtNotifyPort, m_ipcQueue);
        } else {
            IscsiLogger::instance()->error("BRIDGE",
                "IONotificationPortCreate(task-mgmt async) returned null");
            return false;
        }
    }
    return m_ipcQueue && m_cleanupQueue
        && m_ioNotifyPort && m_taskMgmtNotifyPort;
}

void DextBridge::teardownNotificationPorts() {
    /*
     * Unhook each port from libdispatch (NULL queue) before destroying
     * so a callback in flight at the moment of teardown isn't left in
     * an inconsistent state.  IONotificationPortDestroy then releases
     * the underlying mach receive right.
     *
     * After no new async messages can arrive, drain the IPC queue before
     * draining the task and cleanup queues.  The IPC queue is the only
     * producer of new task/cleanup blocks, so this ordering prevents a
     * late block from holding a raw bridge pointer after teardown.
     */
    if (m_ioNotifyPort) {
        IONotificationPortSetDispatchQueue(m_ioNotifyPort, nullptr);
        IONotificationPortDestroy(m_ioNotifyPort);
        m_ioNotifyPort = nullptr;
    }
    if (m_taskMgmtNotifyPort) {
        IONotificationPortSetDispatchQueue(m_taskMgmtNotifyPort, nullptr);
        IONotificationPortDestroy(m_taskMgmtNotifyPort);
        m_taskMgmtNotifyPort = nullptr;
    }
    if (m_ipcQueue) {
        if (dispatch_get_specific(&kIpcQueueKey) != &kIpcQueueKey) {
            dispatch_sync(m_ipcQueue, ^{});
        }
        dispatch_release(m_ipcQueue);
        m_ipcQueue = nullptr;
    }
    /* m_taskCallbackQueue removed 2026-05-09 (single-thread refactor). */
    if (m_cleanupQueue) {
        if (dispatch_get_specific(&kCleanupQueueKey) != &kCleanupQueueKey) {
            dispatch_sync(m_cleanupQueue, ^{});
        }
        dispatch_release(m_cleanupQueue);
        m_cleanupQueue = nullptr;
    }
}

bool DextBridge::registerAsyncCallbacks() {
    io_connect_t conn = IO_OBJECT_NULL;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conn = m_connection;
    }
    if (conn == IO_OBJECT_NULL) {
        return false;
    }

    auto registerOne = [&](uint32_t selector,
                           mach_port_t wakePort,
                           auto trampoline,
                           const char* label) -> bool {
        if (wakePort == MACH_PORT_NULL) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "register %s async callback FAILED: wake port is null", label);
            IscsiLogger::instance()->error("BRIDGE", buf);
            return false;
        }
        io_async_ref64_t asyncRef = {};
        asyncRef[kIOAsyncCalloutFuncIndex] =
            (uint64_t)reinterpret_cast<uintptr_t>(trampoline);
        asyncRef[kIOAsyncCalloutRefconIndex] = (uint64_t)(uintptr_t)this;

        kern_return_t kr = IOConnectCallAsyncStructMethod(
            conn,
            selector,
            wakePort,
            asyncRef,
            kIOAsyncCalloutCount,
            /*inputStruct*/    nullptr,
            /*inputStructCnt*/ 0,
            /*outputStruct*/   nullptr,
            /*outputStructCnt*/nullptr);
        char buf[160];
        if (kr != KERN_SUCCESS) {
            std::snprintf(buf, sizeof(buf),
                "register %s async callback FAILED kr=0x%x", label, kr);
            IscsiLogger::instance()->error("BRIDGE", buf);
            return false;
        } else {
            std::snprintf(buf, sizeof(buf),
                "registered %s async callback", label);
            IscsiLogger::instance()->info("BRIDGE", buf);
        }
        return true;
    };

    /* Legacy IO/task-mgmt async callbacks (selectors 11/12) are
     * decommissioned with the ringbuf cutover — the DEXT now
     * returns kIOReturnUnsupported.  Submission travels through
     * the shared submission ring instead.  Trampolines and
     * onIoTaskAsyncDecoded / onTaskMgmtAsyncDecoded remain
     * compiled (referenced from other call sites if any) but are
     * never reached at runtime. */

    /* Register the completion-drained wake action.  The DEXT fires
     * AsyncCompletion on this OSAction after drainCompletionRing
     * dequeues at least one entry; the trampoline wakes any
     * producer parked on m_completionProducerCv.  Reuses the IO
     * notify port (we don't need a third dedicated port — the
     * trampoline is distinct, the data is empty). */
    bool ok = true;
    ok = registerOne(kSwiftISCSIDextRegisterCompletionDrainedAction,
                     m_ioNotifyPort ? IONotificationPortGetMachPort(m_ioNotifyPort)
                                    : MACH_PORT_NULL,
                     &DextCompletionDrainedTrampoline,
                     "completion-drained") && ok;

    /* Register the submission-wake action.  The DEXT fires this
     * after submitToRing enqueues an entry with drainerRunning==0;
     * the trampoline kicks drainSubmissionRing onto m_ipcQueue. */
    ok = registerOne(kSwiftISCSIDextRegisterSubmissionDrainedAction,
                     m_ioNotifyPort ? IONotificationPortGetMachPort(m_ioNotifyPort)
                                    : MACH_PORT_NULL,
                     &DextSubmissionWakeTrampoline,
                     "submission-wake") && ok;

    /* Register the task-completed ack.  The DEXT fires this only after
     * ParallelTaskCompletion returns for a tag; by then the bridge has
     * already released any zero-copy mapping and only retires bookkeeping. */
    ok = registerOne(kSwiftISCSIDextRegisterTaskCompletedAction,
                     m_ioNotifyPort ? IONotificationPortGetMachPort(m_ioNotifyPort)
                                    : MACH_PORT_NULL,
                     &DextTaskCompletedTrampoline,
                     "task-completed") && ok;
    return ok;
}

void DextBridge::dispatchTaskRequest(const DextTaskRequest& task,
                                     TaskRequestedCallback callback) {
    if (!callback) {
        return;
    }

    /*
     * 2026-05-09 single-thread refactor: removed the dispatch_async hop
     * via m_taskCallbackQueue.  The callback path is:
     *
     *   onDextTaskRequested -> postTaskToCmd
     *
     * postTaskToCmd is a non-blocking push under m_cmdMutex into
     * m_cmdLowQueue and returns immediately; the actual TCP send
     * runs on the iSCSI session's per-target m_cmdThread, which is
     * a separate worker.  Calling the callback inline on the queue
     * we are already on (m_ipcQueue, set by IONotificationPortSet
     * DispatchQueue) is therefore safe AND saves one queue hop per
     * SCSI cmd.
     *
     * Deadlock guard: if the callback throws, the catch block calls
     * completeScsiCmd which can block on m_completionProducerCv when
     * the completion ring is full.  The wake (onCompletionDrained)
     * arrives on m_ipcQueue, so blocking on m_ipcQueue waiting for
     * the wake would deadlock.  Route the exception-path
     * completeScsiCmd onto m_cleanupQueue (separate from m_ipcQueue)
     * to avoid that.
     */
    try {
        callback(task);
    } catch (const std::exception& ex) {
        emitError(std::string("DEXT task callback exception: ") + ex.what());
        const uint32_t failedTag = task.taskTag;
        if (m_cleanupQueue) {
            dispatch_async(m_cleanupQueue, ^{
                (void)this->completeScsiCmd(failedTag,
                                            kSwiftISCSIDextTaskFailed,
                                            {},
                                            0);
            });
        } else {
            (void)completeScsiCmd(failedTag, kSwiftISCSIDextTaskFailed, {}, 0);
        }
    } catch (...) {
        emitError("DEXT task callback threw an exception");
        const uint32_t failedTag = task.taskTag;
        if (m_cleanupQueue) {
            dispatch_async(m_cleanupQueue, ^{
                (void)this->completeScsiCmd(failedTag,
                                            kSwiftISCSIDextTaskFailed,
                                            {},
                                            0);
            });
        } else {
            (void)completeScsiCmd(failedTag, kSwiftISCSIDextTaskFailed, {}, 0);
        }
    }
}

void DextBridge::dispatchTaskMgmtRequest(const DextTaskMgmtRequest& task,
                                         TaskMgmtRequestedCallback callback) {
    if (!callback) {
        return;
    }

    /*
     * 2026-05-09 single-thread refactor: removed the dispatch_async hop
     * via m_taskCallbackQueue.  Mgmt callback path mirrors the SCSI
     * task path — it just queues into the iSCSI session and returns.
     * No completion-ring write on exception, so no deadlock guard is
     * required for this variant.
     */
    try {
        callback(task);
    } catch (const std::exception& ex) {
        emitError(std::string("DEXT task mgmt callback exception: ") + ex.what());
    } catch (...) {
        emitError("DEXT task mgmt callback threw an exception");
    }
}

void DextBridge::dispatchFailedTaskCompletion(uint32_t taskTag,
                                              uint8_t scsiStatus) {
    if (taskTag == 0) {
        return;
    }
    /*
     * 2026-05-09 single-thread refactor: route to m_cleanupQueue
     * (was m_taskCallbackQueue before the refactor).  We must NOT
     * inline this on m_ipcQueue because completeScsiCmd writes to
     * the completion ring and can block on m_completionProducerCv
     * when the ring is full; the wake (onCompletionDrained) arrives
     * on m_ipcQueue, so blocking on m_ipcQueue would deadlock.
     * m_cleanupQueue is a separate serial libdispatch queue.
     */
    if (m_cleanupQueue) {
        dispatch_async(m_cleanupQueue, ^{
            (void)this->completeScsiCmd(taskTag, scsiStatus, {}, 0);
        });
        return;
    }
    (void)completeScsiCmd(taskTag, scsiStatus, {}, 0);
}

/* ------------------------------------------------------------------ */
/*  AsyncCompletion message decode + dispatch                           */
/* ------------------------------------------------------------------ */

void DextBridge::onIoTaskAsyncDecoded(IOReturn result,
                                      const uint64_t* args,
                                      uint32_t numArgs)
{
    if (result != kIOReturnSuccess) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "onIoTaskAsync — result=0x%x numArgs=%u (skipping)",
            result, numArgs);
        IscsiLogger::instance()->warn("BRIDGE", buf);
        return;
    }
    if (numArgs < kSwiftISCSIDextTaskAsyncSlotCount || !args) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "onIoTaskAsync — short payload numArgs=%u expected>=%u",
            numArgs, (unsigned)kSwiftISCSIDextTaskAsyncSlotCount);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return;
    }

    /* Unpack — wire layout matches packTaskDescriptorScalars() in the DEXT. */
    DextTaskRequest task;
    task.taskTag        = (uint32_t)(args[0] & 0xFFFFFFFFull);
    task.targetId       = (uint32_t)(args[0] >> 32);
    task.lun            = args[1];
    task.transferLength = (uint32_t)(args[2] & 0xFFFFFFFFull);
    task.timeoutMs      = (uint32_t)(args[2] >> 32);
    const uint8_t cdbLength       = (uint8_t)(args[3] & 0xFFu);
    task.dataDirection            = (uint8_t)((args[3] >> 8) & 0xFFu);
    task.dataSlotIndex            = task.taskTag;   /* vestigial — keep set to taskTag */

    {
        uint8_t cdbBuf[kSwiftISCSIDextMaxCDBLength];
        std::memcpy(cdbBuf,     &args[4], sizeof(uint64_t));
        std::memcpy(cdbBuf + 8, &args[5], sizeof(uint64_t));
        const uint8_t copyLen = std::min<uint8_t>(cdbLength, kSwiftISCSIDextMaxCDBLength);
        task.cdb.assign(cdbBuf, cdbBuf + copyLen);
    }

    /* Log non-IO/non-TUR CDBs to the launching terminal. */
    if (!task.cdb.empty()) {
        const uint8_t op = task.cdb[0];
        const bool isTur = (op == 0x00);
        const bool isIo  = (op == 0x08 || op == 0x0A ||
                            op == 0x28 || op == 0x2A ||
                            op == 0xA8 || op == 0xAA ||
                            op == 0x88 || op == 0x8A);
        if (!isTur && !isIo) {
            std::string decoded =
                scsi_decoder::decodeCdb(task.cdb.data(), (uint8_t)task.cdb.size());
            char line[256];
            std::snprintf(line, sizeof(line),
                "[tag=%u target=%u lun=%llu] %s",
                (unsigned)task.taskTag,
                (unsigned)task.targetId,
                (unsigned long long)task.lun,
                decoded.c_str());
            IscsiLogger::instance()->info("BRIDGE", line);
        }
    }

    /*
     * Cache the in-flight task context so failure paths
     * (acquireSlotMapping FAILED, completeScsiCmd MIG FAILED) can
     * log the full SCSI command details — buffer length, CDB
     * decoding, direction, LUN, targetId — instead of only the
     * taskTag.
     */
    {
        std::lock_guard<std::mutex> lock(m_inFlightMutex);
        const auto inserted = m_inFlightTasks.emplace(task.taskTag, task);
        if (inserted.second) {
            m_inFlightCount.fetch_add(1, std::memory_order_relaxed);
        }
    }

    TaskRequestedCallback callback;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        callback = m_taskRequestedCallback;
    }
    if (!callback) {
        /* Drop — the upper layer is not listening yet.  Fail the task back
         * to the framework so the SCSI stack doesn't time out. */
        IscsiLogger::instance()->warn("BRIDGE",
            "onIoTaskAsync — no callback registered, failing task");
        dispatchFailedTaskCompletion(task.taskTag, kSwiftISCSIDextTaskFailed);
        return;
    }

    /*
     * Bridge → iSCSI session lock chain (concurrency contract for high-IOPS
     * filesystem workloads):
     *
     *   1. Mach messages from the DEXT are delivered to m_ipcQueue,
     *      which must stay free to receive completion-drained and
     *      task-completed async callbacks.
     *   2. The callback below is the upper iSCSI layer's
     *      `[this](const DextTaskRequest&){ onDextTaskRequested(req); }`
     *      lambda.  onDextTaskRequested in turn calls
     *      SessionContext::postTaskToCmd, which takes
     *      SessionContext::m_cmdMutex around the m_cmdLowQueue push.
     *   3. The CMD-loop consumer (commandLoop) reads m_cmdLowQueue under
     *      the same m_cmdMutex.  Producer/consumer atomicity on the
     *      session queue is therefore fully covered.
     *
     * 2026-05-09 single-thread refactor: dispatchTaskRequest now runs
     * the callback INLINE on m_ipcQueue (the queue we are already on,
     * since IONotificationPort delivers here).  This is safe because
     * the callback path is onDextTaskRequested -> postTaskToCmd, a
     * non-blocking push into the iSCSI session's m_cmdLowQueue under
     * its own mutex.  The callback returns immediately; the actual
     * iSCSI work (CDB build, TCP send) runs on the session's
     * per-target m_cmdThread.
     *
     * Deadlock guard preserved: dispatchTaskRequest's exception
     * handler routes any synchronous completeScsiCmd onto
     * m_cleanupQueue (separate from m_ipcQueue) so a full completion
     * ring cannot deadlock m_ipcQueue against onCompletionDrained.
     */
    dispatchTaskRequest(task, std::move(callback));
}

void DextBridge::onCompletionDrained(IOReturn result) {
    (void)result;
    /* DEXT just freed at least one slot in the completion ring.
     * Wake all producers that may be parked on
     * m_completionProducerCv waiting to enqueue.  notify_all is
     * safe even if no waiters exist. */
    std::lock_guard<std::mutex> lock(m_completionProducerMutex);
    m_completionProducerCv.notify_all();
}

void DextBridge::onSubmissionWake(IOReturn result) {
    (void)result;
    /*
     * 2026-05-09 single-thread refactor: this callback is delivered
     * by IONotificationPort, which is wired to m_ipcQueue via
     * IONotificationPortSetDispatchQueue.  We are therefore ALREADY
     * running on m_ipcQueue when this fires, so the previous
     * dispatch_async(m_ipcQueue, ^{ drainSubmissionRing(); }) was a
     * no-op self-redispatch.  Call drainSubmissionRing directly.
     */
    drainSubmissionRing();
}

void DextBridge::onTaskCompletedAck(IOReturn result, uintptr_t taskTagScalar) {
    const uint32_t taskTag = static_cast<uint32_t>(taskTagScalar);
    if (taskTag == 0) {
        IscsiLogger::instance()->warn("BRIDGE",
            "task-completed ack missing/zero taskTag");
        return;
    }
    if (result != kIOReturnSuccess) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "task-completed ack result=0x%x taskTag=%u; retiring context",
            result, taskTag);
        IscsiLogger::instance()->warn("BRIDGE", buf);
    }

    retireTaskContextAfterFrameworkAckAsync(taskTag);
}

void DextBridge::drainSubmissionRing() {
    if (!m_submissionHdr || !m_submissionEntries) {
        return;
    }
    SwiftISCSIDextRingHeader      *hdr     = m_submissionHdr;
    SwiftISCSIDextSubmissionEntry *entries = m_submissionEntries;
    const uint32_t              cap     = hdr->entryCount;

    __atomic_store_n(&hdr->drainerRunning, 1, __ATOMIC_RELEASE);
    const uint32_t epoch_at_start =
        __atomic_load_n(&hdr->producerEpoch, __ATOMIC_ACQUIRE);

    uint32_t drained = 0;
    while (drained < kSwiftISCSIDextDrainBatchSize) {
        const uint32_t head = __atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE);
        const uint32_t tail = __atomic_load_n(&hdr->tail, __ATOMIC_RELAXED);
        if (head == tail) break;

        /* Copy entry out before advancing tail. */
        SwiftISCSIDextSubmissionEntry e = entries[tail % cap];
        __atomic_store_n(&hdr->tail, tail + 1, __ATOMIC_RELEASE);

        /* Dispatch to the upper iSCSI layer.  SCSI vs mgmt is
         * discriminated by entryType. */
        if (e.entryType == kSwiftISCSIDextSubmissionScsi) {
            DextTaskRequest req;
            req.taskTag        = e.taskTag;
            req.targetId       = e.targetId;
            req.lun            = e.lun;
            req.dataDirection  = e.dataDirection;
            req.transferLength = e.transferLength;
            req.timeoutMs      = e.timeoutMs;
            req.dataSlotIndex  = e.taskTag;   /* legacy alias */
            const uint8_t cdbLen =
                std::min<uint8_t>(e.cdbLength, kSwiftISCSIDextMaxCDBLength);
            req.cdb.assign(e.cdb, e.cdb + cdbLen);

            /* Cache for diagnostics on later acquireSlotMapping
             * failures (matches the pre-ringbuf cache the
             * onIoTaskAsyncDecoded path populated). */
            {
                std::lock_guard<std::mutex> lock(m_inFlightMutex);
                const auto inserted = m_inFlightTasks.emplace(req.taskTag, req);
                if (inserted.second) {
                    m_inFlightCount.fetch_add(1, std::memory_order_relaxed);
                }
            }

            TaskRequestedCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                cb = m_taskRequestedCallback;
            }
            if (cb) {
                dispatchTaskRequest(req, std::move(cb));
            } else {
                dispatchFailedTaskCompletion(req.taskTag, kSwiftISCSIDextTaskFailed);
            }
        } else if (e.entryType == kSwiftISCSIDextSubmissionMgmt) {
            DextTaskMgmtRequest req;
            req.mgmtTag    = e.taskTag;     /* mgmt path stores mgmtTag in taskTag slot */
            req.targetId   = e.targetId;
            req.lun        = e.lun;
            req.function   = e.mgmtFunction;
            req.refTaskTag = e.refTaskTag;

            TaskMgmtRequestedCallback cb;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                cb = m_taskMgmtRequestedCallback;
            }
            if (cb) {
                dispatchTaskMgmtRequest(req, std::move(cb));
            }
        }
        drained++;
    }

    __atomic_store_n(&hdr->drainerRunning, 0, __ATOMIC_RELEASE);

    /* Wake DEXT-side producers parked on full-queue, but ONLY if
     * any are waiting (waitersWaiting > 0) — coalesces the
     * doorbell so we don't send a sync MIG on every drain.  */
    const uint32_t waiters =
        __atomic_load_n(&hdr->waitersWaiting, __ATOMIC_ACQUIRE);
    if (drained > 0 && waiters > 0) {
        io_connect_t conn = IO_OBJECT_NULL;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            conn = m_connection;
        }
        if (conn != IO_OBJECT_NULL) {
            (void)IOConnectCallScalarMethod(conn,
                                            kSwiftISCSIDextWakeSubmissionProducers,
                                            nullptr, 0,
                                            nullptr, nullptr);
        }
    }

    /* Close the wake race: redrain if epoch advanced, ring still
     * non-empty, or batch limit hit. */
    const uint32_t cur_head =
        __atomic_load_n(&hdr->head, __ATOMIC_ACQUIRE);
    const uint32_t cur_tail =
        __atomic_load_n(&hdr->tail, __ATOMIC_RELAXED);
    const uint32_t cur_epoch =
        __atomic_load_n(&hdr->producerEpoch, __ATOMIC_ACQUIRE);
    const bool more = (cur_head != cur_tail)
                   || (cur_epoch != epoch_at_start)
                   || (drained == kSwiftISCSIDextDrainBatchSize);
    if (more && m_ipcQueue) {
        dispatch_async(m_ipcQueue, ^{
            this->drainSubmissionRing();
        });
    }
}

void DextBridge::onTaskMgmtAsyncDecoded(IOReturn result,
                                        const uint64_t* args,
                                        uint32_t numArgs)
{
    if (result != kIOReturnSuccess) {
        return;
    }
    if (numArgs < kSwiftISCSIDextTaskMgmtAsyncSlotCount || !args) {
        IscsiLogger::instance()->error("BRIDGE",
            "onTaskMgmtAsync — short payload");
        return;
    }
    DextTaskMgmtRequest req;
    req.mgmtTag    = (uint32_t)(args[0] & 0xFFFFFFFFull);
    req.targetId   = (uint32_t)(args[0] >> 32);
    req.lun        = args[1];
    req.function   = (uint8_t)(args[2] & 0xFFu);
    req.refTaskTag = (uint32_t)(args[2] >> 32);

    TaskMgmtRequestedCallback callback;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        callback = m_taskMgmtRequestedCallback;
    }
    if (!callback) {
        return;
    }
    dispatchTaskMgmtRequest(req, std::move(callback));
}

/* No bridge-owned thread, no bridge-owned dispatch source.
 * IONotificationPortRef (set up in setupNotificationPorts) wired to
 * libdispatch's main queue (the NullDriver pattern) does the entire
 * delivery: each AsyncCompletion mach message arriving from the kernel
 * wakes the main queue, IOKit calls IODispatchCalloutFromMessage
 * internally, and that fires the IOAsyncCallback trampoline embedded
 * in our asyncRef. */

void DextBridge::emitError(const std::string& message) {
    ErrorCallback callback;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_lastError = message;
        callback = m_errorCallback;
    }
    if (callback) {
        callback(message);
    }
}

std::string DextBridge::lastError() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_lastError;
}

/* ------------------------------------------------------------------ */
/*  Driver statistics — single IPC entry point                          */
/* ------------------------------------------------------------------ */
/*
 * One selector, one snapshot.  The DEXT's fillVhbaStats() does atomic
 * loads on every counter (lock-free) and writes them into the supplied
 * output buffer; this method just calls the selector and zero-fills on
 * any failure path so the UI's "—" placeholders stay consistent.
 */
bool DextBridge::getVhbaStats(SwiftISCSIDextVhbaStatsSnapshot *out) const {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));

    if (m_state.load(std::memory_order_acquire) != DextBridgeState_Started) {
        return false;
    }

    io_connect_t conn = IO_OBJECT_NULL;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conn = m_connection;
    }
    if (conn == IO_OBJECT_NULL) return false;

    size_t outSize = sizeof(*out);
    const kern_return_t kr = IOConnectCallStructMethod(conn,
                                                       kSwiftISCSIDextGetVhbaStats,
                                                       /* input  */ nullptr, 0,
                                                       /* output */ out, &outSize);
    if (kr != KERN_SUCCESS || outSize < sizeof(*out)) {
        std::memset(out, 0, sizeof(*out));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/*  Connection lifecycle                                               */
/* ------------------------------------------------------------------ */

bool DextBridge::connectToDriver() {
    ConnectedCallback connectedCallback;
    std::string errorMessage;
    bool ok = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        /* Idempotent: state==Started already means connected. */
        if (m_state.load(std::memory_order_acquire) == DextBridgeState_Started) {
            return true;
        }
        if (m_connection != IO_OBJECT_NULL) {
            return true;
        }
        m_service = findDriverService();
        if (m_service == IO_OBJECT_NULL) {
            errorMessage = "DEXT HBA service not found";
        } else {
            kern_return_t kr = IOServiceOpen(m_service, mach_task_self(), 0, &m_connection);
            if (kr != KERN_SUCCESS) {
                IOObjectRelease(m_service);
                m_service = IO_OBJECT_NULL;
                errorMessage = "IOServiceOpen failed";
            } else {
                kr = callMethod(kSwiftISCSIDextOpen, nullptr, 0);
                if (kr != KERN_SUCCESS) {
                    IOServiceClose(m_connection);
                    m_connection = IO_OBJECT_NULL;
                    IOObjectRelease(m_service);
                    m_service = IO_OBJECT_NULL;
                    errorMessage = "DEXT open selector failed";
                } else {
                    connectedCallback = m_connectedCallback;
                    ok = true;
                }
            }
        }
    }

    if (!ok) {
        if (!errorMessage.empty()) {
            emitError(errorMessage);
        }
        return false;
    }

    /* Set up the two IONotificationPortRefs + wire each to libdispatch's
     * main queue BEFORE we register the async callbacks — the kernel may
     * deliver an AsyncCompletion the instant the registration call
     * returns, so the receivers need to already be live.  This is the
     * The bridge owns no poll thread; IONotificationPortSetDispatchQueue
     * wires delivery to the dedicated IPC queue. */
    if (!setupNotificationPorts() || !registerAsyncCallbacks()) {
        emitError("async callback setup FAILED — disconnecting");
        teardownNotificationPorts();
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_connection != IO_OBJECT_NULL) {
            IOServiceClose(m_connection);
            m_connection = IO_OBJECT_NULL;
        }
        if (m_service != IO_OBJECT_NULL) {
            IOObjectRelease(m_service);
            m_service = IO_OBJECT_NULL;
        }
        return false;
    }

    /* Map the two ring buffers.  Failure here is fatal — without
     * the rings we cannot move SCSI traffic in either direction. */
    if (!mapRingBuffers()) {
        emitError("mapRingBuffers FAILED — disconnecting");
        teardownNotificationPorts();
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_connection != IO_OBJECT_NULL) {
            IOServiceClose(m_connection);
            m_connection = IO_OBJECT_NULL;
        }
        if (m_service != IO_OBJECT_NULL) {
            IOObjectRelease(m_service);
            m_service = IO_OBJECT_NULL;
        }
        return false;
    }

    /* All wiring up done — state→Started gates new public calls. */
    m_state.store(DextBridgeState_Started, std::memory_order_release);

    if (connectedCallback) {
        connectedCallback();
    }
    return true;
}

/*
 * Map both ring buffers via IOConnectMapMemory64 with the fixed
 * memoryTypes the DEXT's CopyClientMemoryForType_Impl recognises.
 * Layout: SwiftISCSIDextRingHeader at offset 0; entry array at
 * offset header.headerBytes.
 */
bool DextBridge::mapRingBuffers() {
    io_connect_t conn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conn = m_connection;
    }
    if (conn == IO_OBJECT_NULL) {
        emitError("mapRingBuffers — connection closed");
        return false;
    }

    /* Submission ring (DEXT → bridge). */
    {
        mach_vm_address_t addr = 0;
        mach_vm_size_t    sz   = 0;
        kern_return_t kr = IOConnectMapMemory64(conn,
                                                kSwiftISCSIDextMemSubmissionRing,
                                                mach_task_self(),
                                                &addr, &sz,
                                                kIOMapAnywhere);
        if (kr != KERN_SUCCESS || addr == 0) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "mapRingBuffers — submission map FAILED kr=0x%x sz=%llu",
                kr, (unsigned long long)sz);
            emitError(buf);
            return false;
        }
        m_submissionRingAddr = addr;
        m_submissionRingSize = sz;
        m_submissionHdr      = reinterpret_cast<SwiftISCSIDextRingHeader *>(addr);
        m_submissionEntries  = reinterpret_cast<SwiftISCSIDextSubmissionEntry *>(
            reinterpret_cast<uint8_t *>(addr) + m_submissionHdr->headerBytes);

        char buf[200];
        std::snprintf(buf, sizeof(buf),
            "mapRingBuffers — submission ring mapped: addr=0x%llx size=%llu "
            "entryCount=%u entryBytes=%u headerBytes=%u",
            (unsigned long long)addr, (unsigned long long)sz,
            m_submissionHdr->entryCount,
            m_submissionHdr->entryBytes,
            m_submissionHdr->headerBytes);
        IscsiLogger::instance()->info("BRIDGE", buf);
    }

    /* Completion ring (bridge → DEXT). */
    {
        mach_vm_address_t addr = 0;
        mach_vm_size_t    sz   = 0;
        kern_return_t kr = IOConnectMapMemory64(conn,
                                                kSwiftISCSIDextMemCompletionRing,
                                                mach_task_self(),
                                                &addr, &sz,
                                                kIOMapAnywhere);
        if (kr != KERN_SUCCESS || addr == 0) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "mapRingBuffers — completion map FAILED kr=0x%x sz=%llu",
                kr, (unsigned long long)sz);
            emitError(buf);
            /* Roll back the submission mapping. */
            IOConnectUnmapMemory64(conn,
                                   kSwiftISCSIDextMemSubmissionRing,
                                   mach_task_self(),
                                   m_submissionRingAddr);
            m_submissionRingAddr = 0;
            m_submissionRingSize = 0;
            m_submissionHdr      = nullptr;
            m_submissionEntries  = nullptr;
            return false;
        }
        m_completionRingAddr = addr;
        m_completionRingSize = sz;
        m_completionHdr      = reinterpret_cast<SwiftISCSIDextRingHeader *>(addr);
        m_completionEntries  = reinterpret_cast<SwiftISCSIDextCompletionEntry *>(
            reinterpret_cast<uint8_t *>(addr) + m_completionHdr->headerBytes);

        char buf[200];
        std::snprintf(buf, sizeof(buf),
            "mapRingBuffers — completion ring mapped: addr=0x%llx size=%llu "
            "entryCount=%u entryBytes=%u headerBytes=%u",
            (unsigned long long)addr, (unsigned long long)sz,
            m_completionHdr->entryCount,
            m_completionHdr->entryBytes,
            m_completionHdr->headerBytes);
        IscsiLogger::instance()->info("BRIDGE", buf);
    }

    return true;
}

void DextBridge::unmapRingBuffers(io_connect_t conn) {
    if (conn != IO_OBJECT_NULL) {
        if (m_submissionRingAddr != 0) {
            IOConnectUnmapMemory64(conn,
                                   kSwiftISCSIDextMemSubmissionRing,
                                   mach_task_self(),
                                   m_submissionRingAddr);
        }
        if (m_completionRingAddr != 0) {
            IOConnectUnmapMemory64(conn,
                                   kSwiftISCSIDextMemCompletionRing,
                                   mach_task_self(),
                                   m_completionRingAddr);
        }
    }
    m_submissionRingAddr = 0;
    m_submissionRingSize = 0;
    m_submissionHdr      = nullptr;
    m_submissionEntries  = nullptr;
    m_completionRingAddr = 0;
    m_completionRingSize = 0;
    m_completionHdr      = nullptr;
    m_completionEntries  = nullptr;
}

void DextBridge::unmapAllSlotMappings(io_connect_t conn) {
    std::lock_guard<std::mutex> slotLock(m_slotMapMutex);
    if (conn == IO_OBJECT_NULL) {
        m_slotMappings.clear();
        return;
    }
    for (auto& kv : m_slotMappings) {
        const uint32_t  tag     = kv.first;
        const uint64_t  memType = (uint64_t)kSwiftISCSIDextMemPerTaskBase | (uint64_t)tag;
        IOConnectUnmapMemory64(conn,
                               (uint32_t)memType,
                               mach_task_self(),
                               kv.second.addr);
    }
    m_slotMappings.clear();
}

void DextBridge::disconnectFromDriver() {
    /*
     * Step 1: state→Draining.  After this point, isConnected() and
     * any state-gated public method observe Draining (≠ Started)
     * and refuse new submissions.  In-flight calls that already
     * passed the gate are allowed to complete naturally; their
     * m_refCnt holds count down to 0.
     */
    uint32_t prev = m_state.exchange(DextBridgeState_Draining,
                                      std::memory_order_acq_rel);
    if (prev == DextBridgeState_Stopped) {
        /* Already disconnected; restore Stopped and return. */
        m_state.store(DextBridgeState_Stopped, std::memory_order_release);
        return;
    }

    /* Wake bridge-side producers before the quiesce wait.  A producer
     * parked on a full completion ring holds m_refCnt and must be woken
     * now so it can observe Draining and exit. */
    m_completionProducerCv.notify_all();

    /*
     * Step 2: tear down the IONotificationPortRefs.  No further
     * AsyncCompletion mach messages can be delivered after this.
     * No threads to join — the bridge owns none.
     */
    teardownNotificationPorts();

    /* Step 3: tell the DEXT to remove all our targets — drain at
     * source so any tags in the per-target maps over there get a
     * DeliveryFailure completion sequence. */
    removeAllTargets();

    DisconnectedCallback disconnectedCallback;
    io_connect_t savedConn = IO_OBJECT_NULL;

    /*
     * Step 4: quiesce wait — let any in-flight bridge-side calls
     * (those that passed the m_state gate before we flipped to
     * Draining) finish.  Brief poll; the gated calls cap out at the
     * mach-msg round-trip time.  This is a quiesce indicator, NOT a
     * lock-as-signal — the lock isn't held across the poll, and
     * m_state has already guaranteed no new entries are possible.
     */
    while (m_refCnt.load(std::memory_order_acquire) > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        savedConn = m_connection;
        m_connection = IO_OBJECT_NULL;
    }

    if (savedConn != IO_OBJECT_NULL) {
        /*
         * No quiesce wait.  m_connection was set to IO_OBJECT_NULL above
         * under m_mutex, so any new IPC entry point sees the closed
         * connection and bails out.  In-flight Mach IPC calls already
         * issued against `savedConn` will complete on their own and
         * IOServiceClose() handles the natural cleanup of in-flight
         * MIG state.  No counter, no condition variable, no busy-wait.
         */
        unmapAllSlotMappings(savedConn);
        {
            std::lock_guard<std::mutex> lock(m_inFlightMutex);
            m_inFlightTasks.clear();
            m_inFlightCount.store(0, std::memory_order_relaxed);
        }
        unmapRingBuffers(savedConn);

        (void)IOConnectCallStructMethod(savedConn,
                                         kSwiftISCSIDextClose,
                                         nullptr, 0, nullptr, nullptr);
        IOServiceClose(savedConn);
    }

    /* (Notification ports were already torn down at the top of this
     * function, before removeAllTargets, to stop further AsyncCompletion
     * deliveries while we unwind.) */

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_service != IO_OBJECT_NULL) {
            IOObjectRelease(m_service);
            m_service = IO_OBJECT_NULL;
        }
        m_createdTargets.clear();
        disconnectedCallback = m_disconnectedCallback;
    }

    /* Final transition: Draining → Stopped.  A subsequent
     * connectToDriver() can run from Stopped. */
    m_state.store(DextBridgeState_Stopped, std::memory_order_release);

    if (disconnectedCallback) {
        disconnectedCallback();
    }
}

/* ------------------------------------------------------------------ */
/*  Target management                                                  */
/* ------------------------------------------------------------------ */

bool DextBridge::createTarget(uint32_t targetId,
                              const std::string& iqn,
                              const std::string& vendorId,
                              const std::string& productId,
                              uint64_t capacityBlocks,
                              uint32_t blockSize,
                              uint8_t deviceType,
                              uint8_t removable,
                              uint8_t readOnly) {
    /* Architecture-review fix #3: gate via state + refcount.  If the
     * bridge is not Started (Stopped or Draining), refuse the call;
     * disconnectFromDriver's quiesce-wait now actually waits on this
     * counter, so an in-flight createTarget delays disconnect by its
     * MIG round-trip duration. */
    ScopedCall guard(this);
    if (!guard.ok()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "createTarget FAILED — bridge not Started (targetId=%u)", targetId);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return false;
    }

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_connection == IO_OBJECT_NULL) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "createTarget FAILED — not connected (targetId=%u)", targetId);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return false;
    }

    SwiftISCSIDextCreateTargetArgs args;
    std::memset(&args, 0, sizeof(args));
    args.targetId = targetId;
    args.capacityBlocks = capacityBlocks;
    args.blockSize = blockSize;
    args.deviceType = deviceType;
    args.removable = removable;
    args.readOnly = readOnly;
    copyPadded(args.vendorId, sizeof(args.vendorId), vendorId);
    copyPadded(args.productId, sizeof(args.productId), productId);

    if (!iqn.empty()) {
        std::strncpy(args.iqn, iqn.c_str(), sizeof(args.iqn) - 1);
        args.iqn[sizeof(args.iqn) - 1] = '\0';
    }

    kern_return_t kr = callMethod(kSwiftISCSIDextCreateTarget, &args, sizeof(args));
    if (kr != KERN_SUCCESS) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "createTarget MIG FAILED targetId=%u kr=0x%x", targetId, kr);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return false;
    }
    m_createdTargets.insert(targetId);
    return true;
}

bool DextBridge::removeTarget(uint32_t targetId) {
    /*
     * removeTarget is called both from external callers (gated by
     * state) AND from disconnectFromDriver itself (which has already
     * flipped state→Draining).  We accept BOTH Started and Draining
     * here so the disconnect path can flush its targets; the dual
     * acceptance is safe because disconnect runs single-threaded
     * on the call stack that owns the state transition.
     */
    const uint32_t st = m_state.load(std::memory_order_acquire);
    if (st != DextBridgeState_Started && st != DextBridgeState_Draining) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "removeTarget FAILED — bridge state=%u (targetId=%u)", st, targetId);
        IscsiLogger::instance()->warn("BRIDGE", buf);
        return false;
    }
    /* Refcount the call so disconnectFromDriver's quiesce-wait waits
     * for us — the wait runs AFTER the Draining transition but on
     * the same thread, so there's no self-deadlock when removeAllTargets
     * is invoked from disconnect.  We bump+decrement explicitly here
     * (not via ScopedCall, which gates on Started). */
    m_refCnt.fetch_add(1, std::memory_order_acq_rel);
    struct RefCntDecOnExit {
        std::atomic<uint32_t>& counter;
        ~RefCntDecOnExit() { counter.fetch_sub(1, std::memory_order_acq_rel); }
    } refDec{m_refCnt};

    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_connection == IO_OBJECT_NULL) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "removeTarget FAILED — not connected (targetId=%u)", targetId);
        IscsiLogger::instance()->warn("BRIDGE", buf);
        return false;
    }
    SwiftISCSIDextRemoveTargetArgs args;
    args.targetId = targetId;
    kern_return_t kr = callMethod(kSwiftISCSIDextRemoveTarget, &args, sizeof(args));
    if (kr != KERN_SUCCESS) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "removeTarget MIG FAILED targetId=%u kr=0x%x", targetId, kr);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return false;
    }
    m_createdTargets.erase(targetId);
    return true;
}

void DextBridge::removeAllTargets() {
    std::vector<uint32_t> targetIds;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        targetIds.assign(m_createdTargets.begin(), m_createdTargets.end());
    }
    for (uint32_t id : targetIds) {
        removeTarget(id);
    }
}

/* ------------------------------------------------------------------ */
/*  SCSI command completion — ringbuf producer                         */
/* ------------------------------------------------------------------ */

bool DextBridge::completeScsiCmd(uint32_t taskTag,
                                uint8_t scsiStatus,
                                const std::vector<uint8_t>& senseData,
                                uint32_t actualTransferLength) {
    ScopedCall guard(this);
    if (!guard.ok()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "completeScsiCmd FAILED — bridge not Started "
            "tag=%u status=0x%02x", taskTag, scsiStatus);
        IscsiLogger::instance()->error("BRIDGE", buf);
        retireTaskContextAfterFrameworkAck(taskTag);
        return false;
    }

    if (!m_completionHdr || !m_completionEntries) {
        IscsiLogger::instance()->error("BRIDGE",
            "completeScsiCmd FAILED — completion ring not mapped");
        retireTaskContextAfterFrameworkAck(taskTag);
        return false;
    }

    /* Build the completion entry (small fixed-size metadata; no data
     * payload — payload stays on the per-task IOMD). */
    SwiftISCSIDextCompletionEntry entry;
    std::memset(&entry, 0, sizeof(entry));
    entry.taskTag              = taskTag;
    entry.scsiStatus           = scsiStatus;
    entry.actualTransferLength = actualTransferLength;
    if (!senseData.empty()) {
        const uint8_t senseLen = static_cast<uint8_t>(
            std::min<size_t>(senseData.size(), sizeof(entry.sense)));
        entry.senseLength = senseLen;
        std::memcpy(entry.sense, senseData.data(), senseLen);
    }

    /*
     * The iSCSI data transfer is finished before this completion is posted,
     * so the userspace view of the framework data buffer is no longer needed.
     * Unmap it now, before the DEXT calls ParallelTaskCompletion, so BSD/VM
     * filesystem-cache buffers are not pinned by our mapping while the
     * framework completion path tries to release those same buffers.
     */
    releaseSlotMapping(taskTag);

    /* Producer protocol on the completion ring:
     *
     *   1. Lock m_completionProducerMutex (serialises producers
     *      with each other; no contention with the consumer).
     *   2. Re-test (head - tail) < entryCount; if full, wait on
     *      m_completionProducerCv.  DEXT fires
     *      AsyncCompletion(completionDrainedAction) after a drain
     *      to wake us; the dispatcher's onCompletionDrained handler
     *      notify_all's the CV.
     *   3. Write entry into entries[head % entryCount].
     *   4. Bump head + producerEpoch atomically.
     *   5. Snapshot drainerRunning under producerMutex; release
     *      lock; if drainerRunning was 0 fire the wake doorbell.
     */
    SwiftISCSIDextRingHeader      *hdr     = m_completionHdr;
    SwiftISCSIDextCompletionEntry *entries = m_completionEntries;
    const uint32_t              cap     = hdr->entryCount;

    bool needDoorbell = false;
    {
        std::unique_lock<std::mutex> lock(m_completionProducerMutex);
        while (true) {
            const uint32_t head = __atomic_load_n(&hdr->head, __ATOMIC_RELAXED);
            const uint32_t tail = __atomic_load_n(&hdr->tail, __ATOMIC_ACQUIRE);
            if ((head - tail) < cap) {
                /*
                 * Slot available — write + bump head.
                 *
                 * Architect-review fix G (HIGH performance):
                 * producerEpoch uses RELEASE only.  The DEXT consumer
                 * is the sole reader at drain end (under ACQUIRE) so
                 * the acquire half of fetch_add is unnecessary.
                 */
                entries[head % cap] = entry;
                __atomic_store_n(&hdr->head, head + 1, __ATOMIC_RELEASE);
                __atomic_fetch_add(&hdr->producerEpoch, 1, __ATOMIC_RELEASE);
                needDoorbell =
                    (__atomic_load_n(&hdr->drainerRunning, __ATOMIC_ACQUIRE) == 0);
                break;
            }
            /* Ring full — wait for DEXT to drain.  m_state has
             * already gated the call (ScopedCall above); a
             * concurrent disconnect notifies the CV so we exit. */
            if (m_state.load(std::memory_order_acquire) != DextBridgeState_Started) {
                IscsiLogger::instance()->warn("BRIDGE",
                    "completeScsiCmd — bridge state changed while waiting; aborting");
                lock.unlock();
                retireTaskContextAfterFrameworkAck(taskTag);
                return false;
            }
            m_completionProducerCv.wait_for(lock, std::chrono::seconds(1));
            /* Re-test head - tail on next loop iteration. */
        }
    }

    if (needDoorbell) {
        /* Fire the zero-payload sync doorbell to tell the DEXT to
         * start drainCompletionRing.  Coalesced: under sustained
         * load drainerRunning stays at 1 and this branch rarely
         * fires. */
        io_connect_t conn = IO_OBJECT_NULL;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            conn = m_connection;
        }
        if (conn != IO_OBJECT_NULL) {
            kern_return_t wakeKr = KERN_FAILURE;
            for (uint32_t attempt = 0; attempt < 3; attempt++) {
                wakeKr = IOConnectCallScalarMethod(conn,
                                                   kSwiftISCSIDextWakeCompletionDrainer,
                                                   nullptr, 0,
                                                   nullptr, nullptr);
                if (wakeKr == KERN_SUCCESS) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (wakeKr != KERN_SUCCESS) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                    "wake completion drainer FAILED tag=%u kr=0x%x",
                    taskTag, wakeKr);
                IscsiLogger::instance()->error("BRIDGE", buf);
            }
        }
    }

    return true;
}

bool DextBridge::completeScsiCmdAsync(uint32_t taskTag,
                                      uint8_t scsiStatus,
                                      const std::vector<uint8_t>& senseData,
                                      uint32_t actualTransferLength,
                                      CompletionCallback completionCallback) {
    const bool delivered = completeScsiCmd(taskTag, scsiStatus,
                                           senseData, actualTransferLength);
    if (completionCallback) {
        completionCallback(delivered);
    }
    return true;
}

void DextBridge::flushAsyncCompletions() {
    /* Option A no-op — there is no software queue or shared-memory ring
     * to flush.  Each completeScsiCmd is a synchronous Mach call. */
}

/* ------------------------------------------------------------------ */
/*  Task management completion                                         */
/* ------------------------------------------------------------------ */

bool DextBridge::completeTaskMgmt(uint32_t mgmtTag, uint8_t response) {
    /* Architecture-review fix #3: state + refcount gate. */
    ScopedCall guard(this);
    if (!guard.ok()) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "completeTaskMgmt FAILED — bridge not Started "
            "mgmtTag=%u response=0x%02x", mgmtTag, response);
        IscsiLogger::instance()->error("BRIDGE", buf);
        return false;
    }

    io_connect_t conn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_connection == IO_OBJECT_NULL) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "completeTaskMgmt FAILED — connection closed "
                "mgmtTag=%u response=0x%02x", mgmtTag, response);
            IscsiLogger::instance()->error("BRIDGE", buf);
            return false;
        }
        conn = m_connection;
    }

    SwiftISCSIDextTaskMgmtCompletion completion;
    std::memset(&completion, 0, sizeof(completion));
    completion.mgmtTag = mgmtTag;
    completion.response = response;

    const kern_return_t kr = IOConnectCallStructMethod(conn,
                                                        kSwiftISCSIDextCompleteTaskMgmt,
                                                        &completion,
                                                        sizeof(completion),
                                                        nullptr,
                                                        nullptr);

    if (kr == KERN_SUCCESS) {
        return true;
    }
    char buf[128];
    std::snprintf(buf, sizeof(buf),
        "completeTaskMgmt Mach FAILED mgmtTag=%u kr=0x%x", mgmtTag, kr);
    IscsiLogger::instance()->error("BRIDGE", buf);
    return false;
}

/* ------------------------------------------------------------------ */
/*  Per-task data buffer mapping (Option A: keyed by full 32-bit tag)  */
/* ------------------------------------------------------------------ */

/*
 * Snapshot the cached in-flight task context for `taskTag` and format
 * it as a single descriptive line.  Returns an empty string if the
 * tag isn't in the cache (i.e. the task was never seen via
 * onIoTaskAsyncDecoded, or the cache was already cleared).
 *
 * Format includes: dataDirection, transferLength (the buffer length
 * the framework asked for), LUN, targetId, CDB hex bytes, and the
 * decoded CDB description.  This is the diagnostic envelope that
 * accompanies every "FAILED" log line on the IPC paths so we don't
 * have to correlate by tag alone.
 */
std::string DextBridge::formatInFlightContext(uint32_t taskTag) const {
    DextTaskRequest snap;
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(m_inFlightMutex);
        auto it = m_inFlightTasks.find(taskTag);
        if (it != m_inFlightTasks.end()) {
            snap = it->second;
            found = true;
        }
    }
    if (!found) {
        return std::string();
    }

    /* CDB hex bytes (up to kSwiftISCSIDextMaxCDBLength = 16). */
    char cdbHex[64] = {0};
    {
        size_t off = 0;
        for (size_t i = 0; i < snap.cdb.size() && off + 3 < sizeof(cdbHex); i++) {
            int n = std::snprintf(cdbHex + off, sizeof(cdbHex) - off,
                                  "%02x ", (unsigned)snap.cdb[i]);
            if (n <= 0) break;
            off += (size_t)n;
        }
        if (off > 0 && cdbHex[off - 1] == ' ') cdbHex[off - 1] = '\0';
    }

    /* Decoded CDB description (READ(10) LBA=... etc). */
    std::string decoded = snap.cdb.empty()
        ? std::string("(no CDB)")
        : scsi_decoder::decodeCdb(snap.cdb.data(),
                                  (uint8_t)snap.cdb.size());

    const char* dirStr = "?";
    switch (snap.dataDirection) {
        case kSwiftISCSIDextDataNone:  dirStr = "NONE";  break;
        case kSwiftISCSIDextDataRead:  dirStr = "READ";  break;
        case kSwiftISCSIDextDataWrite: dirStr = "WRITE"; break;
        default: break;
    }

    char ctx[512];
    std::snprintf(ctx, sizeof(ctx),
        "[tag=%u target=%u lun=%llu xferLen=%u dir=%s timeoutMs=%u "
        "cdbLen=%zu cdb=[%s] decoded=\"%s\"]",
        (unsigned)snap.taskTag,
        (unsigned)snap.targetId,
        (unsigned long long)snap.lun,
        (unsigned)snap.transferLength,
        dirStr,
        (unsigned)snap.timeoutMs,
        snap.cdb.size(),
        cdbHex,
        decoded.c_str());
    return std::string(ctx);
}

uint8_t* DextBridge::acquireSlotMapping(uint32_t taskTag,
                                        mach_vm_size_t* outSize,
                                        uint32_t mapOptions) {
    if (taskTag == 0) {
        IscsiLogger::instance()->warn("BRIDGE",
            "acquireSlotMapping called with taskTag=0 (caller bug?)");
        return nullptr;
    }
    io_connect_t conn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conn = m_connection;
    }
    if (conn == IO_OBJECT_NULL) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "acquireSlotMapping FAILED — connection closed (tag=%u)", taskTag);
        IscsiLogger::instance()->warn("BRIDGE", buf);
        return nullptr;
    }

    /*
     * Architect-review fix J (HIGH other): hold m_slotMapMutex across
     * the entire acquire path — cache check, map call, insert.  The
     * previous lock-release-map-relock pattern allowed two threads to
     * miss the cache concurrently, both call IOConnectMapMemory64,
     * then race to insert; the second insert overwrote the first and
     * leaked the first's mapping.
     *
     * IOConnectMapMemory64 is called under the lock — yes that
     * serialises slot acquisitions across the bridge, but: (a) the
     * common case is cache hit (no map call), and (b) per-task
     * mapping is one-shot per task lifecycle so the contention is
     * bounded by the in-flight task count divided by the rate at
     * which acquireSlotMapping runs (very low).
     */
    const uint64_t memType =
        (uint64_t)kSwiftISCSIDextMemPerTaskBase | (uint64_t)taskTag;

    std::lock_guard<std::mutex> slotLock(m_slotMapMutex);

    /* Cache hit on the dynamic map?  Return without re-mapping. */
    auto it = m_slotMappings.find(taskTag);
    if (it != m_slotMappings.end() && it->second.addr != 0) {
        if (outSize) *outSize = it->second.size;
        return reinterpret_cast<uint8_t*>(it->second.addr);
    }

    /*
     * Map the per-task IOMemoryDescriptor.  memType = 0x80000000 | taskTag
     * (full 32-bit) — the DEXT's CopyClientMemoryForType_Impl decodes the
     * bit-31 prefix and walks its pendingTasks linked list looking for an
     * exact taskTag match.
     */
    mach_vm_address_t addr = 0;
    mach_vm_size_t    size = 0;
    kern_return_t kr = IOConnectMapMemory64(conn,
                                            (uint32_t)memType,
                                            mach_task_self(),
                                            &addr,
                                            &size,
                                            mapOptions);
    if (kr != KERN_SUCCESS || addr == 0) {
        /*
         * kIOReturnBadMessageID (0xe00002c2) is the DEXT's "this task
         * has no dataBufDesc / no longer has that pending tag" return.
         * It is expected for no-data commands and can also show up while
         * unwinding stale requests.  Keep this path silent: filesystem
         * mount probes can hit it often, and logging here is hot-path
         * backpressure.
         */
        const bool isBadMsg = (kr == kIOReturnBadMessageID);
        if (!isBadMsg) {
            const std::string ctx = formatInFlightContext(taskTag);
            char buf[768];
            std::snprintf(buf, sizeof(buf),
                "TRANSPORT-acquireSlotMapping FAILED tag=%u memType=0x%llx kr=0x%x %s%s",
                taskTag, (unsigned long long)memType, kr,
                ctx.empty() ? "(no in-flight context)" : "ctx=",
                ctx.c_str());
            IscsiLogger::instance()->warn("BRIDGE", buf);
        }
        return nullptr;
    }

    m_slotMappings[taskTag] = SlotMapping{addr, size, mapOptions};
    if (outSize) *outSize = size;
    return reinterpret_cast<uint8_t*>(addr);
}

void DextBridge::releaseSlotMapping(uint32_t taskTag) {
    if (taskTag == 0) {
        return;
    }
    io_connect_t conn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        conn = m_connection;
    }

    mach_vm_address_t addr = 0;
    {
        std::lock_guard<std::mutex> slotLock(m_slotMapMutex);
        auto it = m_slotMappings.find(taskTag);
        if (it != m_slotMappings.end()) {
            addr = it->second.addr;
        }
    }
    if (addr != 0 && conn != IO_OBJECT_NULL) {
        const uint64_t memType =
            (uint64_t)kSwiftISCSIDextMemPerTaskBase | (uint64_t)taskTag;
        const kern_return_t kr =
            IOConnectUnmapMemory64(conn,
                                   (uint32_t)memType,
                                   mach_task_self(),
                                   addr);
        if (kr != KERN_SUCCESS) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                "releaseSlotMapping — unmap FAILED tag=%u kr=0x%x; keeping mapping for retry",
                taskTag, kr);
            IscsiLogger::instance()->warn("BRIDGE", buf);
            return;
        }
        std::lock_guard<std::mutex> slotLock(m_slotMapMutex);
        auto it = m_slotMappings.find(taskTag);
        if (it != m_slotMappings.end() && it->second.addr == addr) {
            m_slotMappings.erase(it);
        }
    }
}

void DextBridge::retireTaskContextAfterFrameworkAck(uint32_t taskTag) {
    if (taskTag == 0) {
        return;
    }

    releaseSlotMapping(taskTag);

    std::lock_guard<std::mutex> lock(m_inFlightMutex);
    const size_t erased = m_inFlightTasks.erase(taskTag);
    if (erased) {
        m_inFlightCount.fetch_sub(1, std::memory_order_relaxed);
    }
}

void DextBridge::retireTaskContextAfterFrameworkAckAsync(uint32_t taskTag) {
    if (taskTag == 0) {
        return;
    }

    dispatch_queue_t queue = m_cleanupQueue;
    if (queue) {
        dispatch_async(queue, ^{
            this->retireTaskContextAfterFrameworkAck(taskTag);
        });
        return;
    }
    retireTaskContextAfterFrameworkAck(taskTag);
}

bool DextBridge::writeDataToSlot(uint32_t taskTag, const std::vector<uint8_t>& data) {
    mach_vm_size_t size = 0;
    uint8_t* slot = acquireSlotMapping(taskTag, &size, kIOMapAnywhere);
    if (!slot) {
        return false;
    }
    const uint32_t copyLen = static_cast<uint32_t>(
        std::min<size_t>(data.size(), static_cast<size_t>(size)));
    if (copyLen > 0) {
        std::memcpy(slot, data.data(), copyLen);
    }
    __sync_synchronize();
    return true;
}

std::vector<uint8_t> DextBridge::readDataFromSlot(uint32_t taskTag, uint32_t length) {
    mach_vm_size_t size = 0;
    uint8_t* slot = acquireSlotMapping(taskTag, &size,
                                       kIOMapAnywhere | kIOMapReadOnly);
    if (!slot) {
        return {};
    }
    __sync_synchronize();
    const uint32_t copyLen = static_cast<uint32_t>(
        std::min<uint64_t>(length, static_cast<uint64_t>(size)));
    return std::vector<uint8_t>(slot, slot + copyLen);
}

uint8_t* DextBridge::slotWritePtr(uint32_t taskTag) {
    return acquireSlotMapping(taskTag, nullptr, kIOMapAnywhere);
}

uint8_t* DextBridge::slotReadPtr(uint32_t taskTag) {
    uint8_t* p = acquireSlotMapping(taskTag, nullptr,
                                    kIOMapAnywhere | kIOMapReadOnly);
    if (p) {
        __sync_synchronize();
    }
    return p;
}

uint32_t DextBridge::slotSize(uint32_t taskTag) {
    {
        std::lock_guard<std::mutex> slotLock(m_slotMapMutex);
        auto it = m_slotMappings.find(taskTag);
        if (it != m_slotMappings.end() && it->second.size != 0) {
            return static_cast<uint32_t>(
                std::min<mach_vm_size_t>(it->second.size, 0xFFFFFFFFull));
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_inFlightMutex);
        auto it = m_inFlightTasks.find(taskTag);
        if (it != m_inFlightTasks.end() && it->second.transferLength != 0) {
            return it->second.transferLength;
        }
    }
    return 16u * 1024u * 1024u;
}

/* ------------------------------------------------------------------ */
/*  Callback setters                                                   */
/* ------------------------------------------------------------------ */

void DextBridge::setConnectedCallback(ConnectedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_connectedCallback = std::move(callback);
}

void DextBridge::setDisconnectedCallback(DisconnectedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_disconnectedCallback = std::move(callback);
}

void DextBridge::setErrorCallback(ErrorCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_errorCallback = std::move(callback);
}

void DextBridge::setTaskRequestedCallback(TaskRequestedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_taskRequestedCallback = std::move(callback);
}

void DextBridge::setTaskMgmtRequestedCallback(TaskMgmtRequestedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_taskMgmtRequestedCallback = std::move(callback);
}
