#include "iscsi_session.h"

#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <sstream>
#include <utility>

namespace {

static bool iequals(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

static std::vector<std::string> splitCsv(const std::string& value) {
    std::vector<std::string> result;
    size_t start = 0;
    while (start <= value.size()) {
        size_t comma = value.find(',', start);
        std::string token = (comma == std::string::npos)
            ? value.substr(start)
            : value.substr(start, comma - start);

        size_t left = 0;
        while (left < token.size() && std::isspace(static_cast<unsigned char>(token[left])) != 0) {
            ++left;
        }
        size_t right = token.size();
        while (right > left && std::isspace(static_cast<unsigned char>(token[right - 1])) != 0) {
            --right;
        }
        token = token.substr(left, right - left);
        if (!token.empty()) {
            result.push_back(token);
        }

        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    return result;
}

static bool containsTokenCI(const std::string& csv, const std::string& token) {
    const auto parts = splitCsv(csv);
    for (const auto& part : parts) {
        if (iequals(part, token)) {
            return true;
        }
    }
    return false;
}

static bool parseUInt32(const std::string& text, uint32_t& out) {
    try {
        size_t pos = 0;
        const unsigned long value = std::stoul(text, &pos);
        if (pos != text.size()) {
            return false;
        }
        out = static_cast<uint32_t>(value);
        return true;
    } catch (...) {
        return false;
    }
}

static bool parseInt(const std::string& text, int& out) {
    try {
        size_t pos = 0;
        const int value = std::stoi(text, &pos);
        if (pos != text.size()) {
            return false;
        }
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

// RFC 1982-style serial comparison for 32-bit sequence numbers.
static bool snLessOrEqual(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) <= 0;
}

static bool snLess(uint32_t a, uint32_t b) {
    return static_cast<int32_t>(a - b) < 0;
}

static constexpr uint8_t kScsiRspFlagOverflow = 0x04;
static constexpr uint8_t kScsiRspFlagUnderflow = 0x02;

static void decrementPendingTaskCount(std::atomic<int>& counter, int delta) {
    if (delta <= 0) {
        return;
    }

    int observed = counter.load(std::memory_order_relaxed);
    while (true) {
        int desired = observed - delta;
        if (desired < 0) {
            desired = 0;
        }
        if (counter.compare_exchange_weak(observed, desired, std::memory_order_relaxed)) {
            return;
        }
    }
}

static uint64_t steadyClockMillisNow() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

static constexpr uint64_t kTransportNoProgressTimeoutMs = 15000;

} // namespace

uint64_t IscsiSession::encodeLunSAM2(uint64_t flatLun) {
    uint16_t encoded = 0;
    if (flatLun <= 255) {
        encoded = static_cast<uint16_t>(flatLun);
    } else if (flatLun <= 16383) {
        encoded = static_cast<uint16_t>(0x4000 | flatLun);
    } else {
        encoded = static_cast<uint16_t>(0x4000 | (flatLun & 0x3FFF));
    }
    return static_cast<uint64_t>(encoded) << 48;
}

IscsiSession::IscsiSession()
    : m_sessionType(SessionType::Normal),
      m_state(static_cast<int>(SessionState::LoggedOut)),
      m_tsih(0),
      m_cid(0),
      m_cmdSN(1),
      m_expStatSN(0),
      m_maxCmdSN(0),
      m_maxRecvDataSegmentLength(65536),
      m_maxSendDataSegmentLength(65536),
      m_maxBurstLength(262144),
      m_firstBurstLength(65536),
      m_errorRecoveryLevel(0),
      m_initialR2T(true),
      m_immediateData(true),
      m_dataPDUInOrder(true),
      m_dataSequenceInOrder(true),
      m_defaultTime2Wait(DEFAULT_TIME2WAIT),
      m_defaultTime2Retain(DEFAULT_TIME2RETAIN),
      m_headerDigest(false),
      m_dataDigest(false),
      m_nopInterval(30),
      m_currentLoginStage(LoginStage::SecurityNegotiation),
      m_loginInProgress(false),
      m_nextTaskTag(1),
      m_nextPendingTaskSlot(0),
      m_pendingTaskCount(0),
      m_nopRunning(false),
      m_timeoutRunning(false),
      m_bytesRead(0),
      m_bytesWritten(0),
      m_pdusTransmitted(0),
      m_pdusReceived(0),
      m_readOps(0),
      m_writeOps(0),
      m_lastIoProgressTickMs(steadyClockMillisNow()),
      m_transportStallDisconnectIssued(false) {
    generateISID();
    initTimeoutMonitor();
}

IscsiSession::~IscsiSession() {
    shutdownTimeoutMonitor();
    shutdownNopTimer();
}

void IscsiSession::setTargetInfo(const IscsiTargetInfo& info) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_targetInfo = info;
}

IscsiTargetInfo IscsiSession::targetInfo() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_targetInfo;
}

void IscsiSession::setInitiatorName(const std::string& iqn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initiatorName = iqn;
}

std::string IscsiSession::initiatorName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_initiatorName;
}

void IscsiSession::setSessionType(SessionType type) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionType = type;
}

SessionType IscsiSession::sessionType() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_sessionType;
}

void IscsiSession::setAuthCredentials(const AuthCredentials& creds) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_authCreds = creds;
}

uint32_t IscsiSession::maxRecvDataSegmentLength() const {
    return m_maxRecvDataSegmentLength;
}

uint32_t IscsiSession::maxBurstLength() const {
    return m_maxBurstLength;
}

uint32_t IscsiSession::firstBurstLength() const {
    return m_firstBurstLength;
}

int IscsiSession::errorRecoveryLevel() const {
    return m_errorRecoveryLevel;
}

bool IscsiSession::initialR2T() const {
    return m_initialR2T;
}

bool IscsiSession::immediateData() const {
    return m_immediateData;
}

void IscsiSession::setMaxRecvDataSegmentLength(uint32_t val) {
    if (val > 0) {
        m_maxRecvDataSegmentLength = std::min(val, MAX_RECV_DATA_SEGMENT_LENGTH);
    }
}

void IscsiSession::setMaxBurstLength(uint32_t val) {
    if (val > 0) {
        m_maxBurstLength = std::min(val, MAX_BURST_LENGTH);
    }
}

void IscsiSession::setFirstBurstLength(uint32_t val) {
    if (val > 0) {
        m_firstBurstLength = val;
    }
}

void IscsiSession::setErrorRecoveryLevel(int val) {
    m_errorRecoveryLevel = std::max(0, std::min(val, 2));
}

void IscsiSession::setInitialR2T(bool val) {
    m_initialR2T = val;
}

void IscsiSession::setImmediateData(bool val) {
    m_immediateData = val;
}

void IscsiSession::setNopInterval(int seconds) {
    m_nopInterval = std::max(0, seconds);
}

void IscsiSession::setHeaderDigest(bool enabled) {
    m_headerDigest = enabled;
}

void IscsiSession::setDataDigest(bool enabled) {
    m_dataDigest = enabled;
}

uint8_t* IscsiSession::lookupReadTargetForDataIn(uint32_t initiatorTaskTag,
                                                  uint32_t bufferOffset,
                                                  uint32_t dataLen,
                                                  uint32_t* outRemainingCapacity) {
    /* Brief lock around the pending-task table lookup.  Held only
     * for the lookup + bounds check, NOT across any I/O — the
     * returned pointer is stable for the lifetime of the task
     * because the framework IOMD is retained by the DEXT cmd
     * struct from postTask emplace through completeTaskFromApp
     * erase. */
    if (outRemainingCapacity) *outRemainingCapacity = 0;
    std::lock_guard<std::mutex> lock(m_taskMutex);
    PendingTask *task = lookupPendingTaskLocked(initiatorTaskTag);
    if (!task || !task->readTarget) {
        return nullptr;
    }
    if (bufferOffset > task->readTargetSize) {
        return nullptr;
    }
    const uint32_t remaining = task->readTargetSize - bufferOffset;
    if (dataLen > remaining) {
        return nullptr;
    }
    if (outRemainingCapacity) *outRemainingCapacity = remaining;
    return task->readTarget + bufferOffset;
}

void IscsiSession::login() {
    const SessionState current = state();
    if (m_loginInProgress ||
        (current != SessionState::LoggedOut && current != SessionState::Failed)) {
        if (m_loginFailedCallback) {
            m_loginFailedCallback("Already logged in or login in progress");
        }
        return;
    }

    IscsiLogger::instance()->info("Session", "Login starting to " + m_targetInfo.targetName);

    // Every login() creates a new iSCSI session (ERL 0 recovery after a
    // dropped connection reuses this object).  Same ISID with TSIH 0 is
    // session reinstatement (RFC 7143 §6.3.5): the target retires any
    // half-dead session it still holds for us.  A stale TSIH would instead
    // ask to join the old session, and a stale ExpStatSN would make
    // updateWindowFromPduLocked() treat the new session's StatSNs as old.
    m_tsih = 0;
    m_mutualChapChallenge.clear();
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        m_expStatSN = 0;
        m_orderedTx.clear();
    }
    m_transportStallDisconnectIssued.store(false, std::memory_order_release);

    m_loginInProgress = true;
    m_currentLoginStage = LoginStage::SecurityNegotiation;
    setState(SessionState::LoginInProgress);
}

void IscsiSession::logout() {
    if (state() == SessionState::LoggedOut || state() == SessionState::LogoutInProgress) {
        return;
    }

    IscsiLogger::instance()->info("Session", "Logout requested");
    m_recovering = false;          // a requested logout is not a failure
    m_recoveryAttemptsLeft = 0;
    setState(SessionState::LogoutInProgress);

    IscsiPdu logoutPdu = IscsiPdu::createLogoutRequest();
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        assignCmdSNForOutboundPduLocked(logoutPdu);
        logoutPdu.setExpStatSN(m_expStatSN);
        queueOrderedTxLocked(logoutPdu);
    }
    drainOrderedTx();
}

SessionState IscsiSession::state() const {
    return static_cast<SessionState>(m_state.load(std::memory_order_acquire));
}

uint32_t IscsiSession::executeScsiCommand(const ByteArray& cdb,
                                      const uint8_t* writeSource,
                                      uint32_t writeSourceSize,
                                      uint32_t expectedDataLen, bool read, bool write,
                                      uint64_t lun, std::function<void(ScsiTaskResult)> callback,
                                      uint8_t* readTarget, uint32_t readTargetSize,
                                      int commandTimeoutMs) {
    if (state() != SessionState::LoggedIn) {
        if (callback) {
            ScsiTaskResult result;
            result.success = false;
            result.response = 1;
            result.errorMessage = "Session not logged in";
            callback(result);
        }
        return 0;
    }

    if (cdb.empty()) {
        if (callback) {
            ScsiTaskResult result;
            result.success = false;
            result.response = 1;
            result.errorMessage = "Empty CDB";
            callback(result);
        }
        return 0;
    }

    /*
     * RULE 1: NO data buffer allocation in the iSCSI session.  WRITE
     * payload bytes live in the framework IOMD mapping at
     * (writeSource, writeSourceSize); we reference them by non-owning
     * pointer + length and never copy.  READ destination is also a
     * non-owning pointer (readTarget, readTargetSize) — the connection
     * recv()s Data-In bytes directly there.
     */

    const uint32_t transferSize_log = writeSourceSize;
    {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "Execute command CDB[0]=0x%02x LUN=%llu ExpLen=%u DataOut=%u",
            static_cast<unsigned>(cdb[0]),
            static_cast<unsigned long long>(lun),
            expectedDataLen, transferSize_log);
        // [hot-path silenced] IscsiLogger::instance()->debug("SCSI", buf);
    }

    IscsiPdu scsiPdu = IscsiPdu::createScsiCommand();
    scsiPdu.setLun(encodeLunSAM2(lun));
    scsiPdu.setExpectedDataTransferLength(expectedDataLen);
    scsiPdu.setCommandData(cdb);

    uint8_t cmdFlags = 0;
    if (read) {
        cmdFlags |= 0x40;
        m_readOps.fetch_add(1, std::memory_order_relaxed);
    }
    if (write) {
        cmdFlags |= 0x20;
        m_writeOps.fetch_add(1, std::memory_order_relaxed);
        // Counted once here: immediate and unsolicited data go out zero-copy
        // (their PDUs carry no owned data segment) and solicited data in
        // several Data-Out paths.
        m_bytesWritten.fetch_add(expectedDataLen, std::memory_order_relaxed);
    }

    uint32_t immediateDataLen = 0;
    const uint32_t transferSize = writeSourceSize;
    const bool noWriteData = (!write || writeSourceSize == 0 || writeSource == nullptr);

    if (noWriteData) {
        cmdFlags |= 0x80;
    } else if (m_initialR2T && !m_immediateData) {
        cmdFlags |= 0x80;
    } else {
        if (m_immediateData) {
            const uint32_t immediateLimit = std::min(m_maxSendDataSegmentLength, m_firstBurstLength);
            immediateDataLen = std::min(immediateLimit, transferSize);
            /* Zero-copy attach: PDU references the framework IOMD
             * pointer for the immediate-data slice.  Send path pulls
             * bytes from there without any intermediate buffer. */
            scsiPdu.setDataSegmentSource(writeSource, immediateDataLen);
            if (m_initialR2T || immediateDataLen == transferSize) {
                cmdFlags |= 0x80;
            }
        }
    }

    scsiPdu.setFlags(cmdFlags);

    PendingTask task;
    task.originalPdu = scsiPdu;
    task.writeSource = writeSource;
    task.writeSourceSize = writeSourceSize;
    task.dataOutOffset = immediateDataLen;
    task.nextDataSN = 0;
    task.nextExpectedR2TSN = 0;
    task.nextExpectedDataInSN = 0;
    const int effectiveTimeoutMs = commandTimeoutMs > 0 ? commandTimeoutMs : 30000;
    task.hasDeadline = true;
    task.deadline = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(effectiveTimeoutMs);
    task.timeoutMs = static_cast<uint32_t>(effectiveTimeoutMs);
    task.lunEncoded = encodeLunSAM2(lun);
    task.callback = std::move(callback);
    task.readTarget = readTarget;
    task.readTargetSize = readTargetSize;
    /* RULE 1: there is no task->dataIn fallback.  READ commands
     * MUST present a framework-provided IOMD via readTarget; the
     * connection's Data-In zero-copy callback returns nullptr if
     * none is set, which surfaces as a hard-fail. */

    IscsiPdu commandToSend;
    DeferredDataOutBurst deferredBurst;
    bool commandScheduled = false;
    bool commandQueuedForWindow = false;
    uint32_t taskTag = 0;
    bool slotReserved = false;
    uint32_t queuedCmdSN = 0;
    uint32_t queuedMaxCmdSN = 0;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        PendingTask *pendingTaskSlot = nullptr;
        slotReserved = reservePendingTaskSlotLocked(&taskTag, &pendingTaskSlot);
        if (slotReserved && pendingTaskSlot) {
            task.originalPdu.setTaskTag(taskTag);
            *pendingTaskSlot = std::move(task);

            commandScheduled = scheduleTaskCommandLocked(taskTag, commandToSend, &deferredBurst);
            if (!commandScheduled) {
                m_pendingSendTaskTags.push_back(taskTag);
                commandQueuedForWindow = true;
                queuedCmdSN = m_cmdSN;
                queuedMaxCmdSN = m_maxCmdSN;
            }
        }
    }

    if (!slotReserved) {
        IscsiLogger::instance()->error("SCSI",
            "SLOT EXHAUSTION: all 1024 pending task slots active — rejecting SCSI command");
        ScsiTaskResult result;
        result.success = false;
        result.response = 1;
        result.errorMessage = "Too many pending SCSI tasks";
        if (task.callback) {
            task.callback(result);
        }
        return 0;
    }

    // Trace WRITE command dispatch
    if (write && transferSize_log > 0) {
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "WRITE cmd tag=0x%08x: totalXfer=%u immediateData=%u F=%d "
            "InitialR2T=%s ImmediateData=%s dataOutSize=%u",
            taskTag, transferSize_log, immediateDataLen,
            (cmdFlags & 0x80) ? 1 : 0,
            m_initialR2T ? "Yes" : "No",
            m_immediateData ? "Yes" : "No",
            transferSize_log);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    }

    m_pendingTaskCount.fetch_add(1, std::memory_order_relaxed);

    if (!m_sendPduRequestedCallback) {
        ScsiTaskResult result;
        result.success = false;
        result.response = 1;
        result.errorMessage = "No transport callback available";
        completePendingTask(taskTag, result);
        return 0;
    }

    if (!commandScheduled) {
        if (commandQueuedForWindow) {
            /* Logged at warn.  The CmdSN window closes only when the target's
             * MaxCmdSN advertisement falls behind the initiator's CmdSN
             * counter — i.e. the target is processing commands slower
             * than we're issuing them.  Under fio multi-job small-block
             * load this can be the precursor to a session timeout, so we
             * want it visible (rare under healthy load, ~0 logs/sec). */
            char buf[192];
            std::snprintf(buf, sizeof(buf),
                "CmdSN window closed: queued task tag=0x%08x (CmdSN=%u MaxCmdSN=%u)",
                taskTag, queuedCmdSN, queuedMaxCmdSN);
            IscsiLogger::instance()->warn("SCSI", buf);
        }
        return commandQueuedForWindow ? taskTag : 0;
    }

    // scheduleTaskCommandLocked() queued the stamped command; send it (and
    // anything stamped before it) in CmdSN order.
    drainOrderedTx();

    if (deferredBurst.length > 0) {
        {
            char buf[256];
            std::snprintf(buf, sizeof(buf),
                "WRITE unsolicited burst tag=0x%08x: offset=%u len=%u (firstBurstLen=%u)",
                deferredBurst.taskTag,
                deferredBurst.bufferOffset,
                deferredBurst.length,
                m_firstBurstLength);
            // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
        }

        /*
         * RULE 1: resolve sourcePtr from task->writeSource under the
         * task lock — the bridge slotReadPtr lifetime is what backs
         * task->writeSource and we never copy.
         */
        const uint8_t* sourcePtr = nullptr;
        uint32_t sourceLen = 0;
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            PendingTask *task = lookupPendingTaskLocked(deferredBurst.taskTag);
            if (task && task->writeSource != nullptr
                && static_cast<uint64_t>(deferredBurst.sourceOffset) + deferredBurst.length
                   <= static_cast<uint64_t>(task->writeSourceSize)) {
                sourcePtr = task->writeSource + deferredBurst.sourceOffset;
                sourceLen = deferredBurst.length;
            }
        }
        if (sourcePtr) {
            sendDataOutPDUs(deferredBurst.taskTag, deferredBurst.targetTransferTag,
                            sourcePtr, sourceLen,
                            deferredBurst.bufferOffset,
                            deferredBurst.initialDataSN,
                            deferredBurst.expStatSN, deferredBurst.lun);
        }
    }
    return taskTag;
}

void IscsiSession::abortTask(uint32_t taskTag, uint64_t lun) {
    requestTaskManagement(TaskManagementFunction::AbortTask, lun, taskTag, nullptr);
}

void IscsiSession::resetLun(uint64_t lun) {
    requestTaskManagement(TaskManagementFunction::LogicalUnitReset, lun, 0, nullptr);
}

bool IscsiSession::unqueuePendingSendLocked(uint32_t taskTag) {
    auto it = std::find(m_pendingSendTaskTags.begin(), m_pendingSendTaskTags.end(), taskTag);
    if (it == m_pendingSendTaskTags.end()) {
        return false;
    }
    m_pendingSendTaskTags.erase(it);
    return true;
}

// Task Management Function Request (RFC 7143 §11.5): immediate, F bit set,
// function in byte 1, RTT and RefCmdSN only for ABORT TASK.
IscsiPdu IscsiSession::buildTaskMgmtPduLocked(uint8_t function, uint64_t lunEncoded,
                                              uint32_t refTaskTag, uint32_t refCmdSN,
                                              uint32_t* ittOut) {
    IscsiPdu pdu = IscsiPdu::createTaskManagementRequest();
    pdu.setFlags(static_cast<uint8_t>(0x80 | (function & 0x7F)));
    pdu.setLun(lunEncoded);
    const uint32_t itt = nextTaskTag();
    pdu.setTaskTag(itt);
    const bool abortTask = (function == TaskManagementFunction::AbortTask);
    pdu.setReferencedTaskTag(abortTask ? refTaskTag : 0xFFFFFFFFU);
    assignCmdSNForOutboundPduLocked(pdu);       // immediate: carries CmdSN, does not advance it
    pdu.setExpStatSN(m_expStatSN);
    pdu.setFieldAt(12, abortTask ? refCmdSN : 0);   // RefCmdSN
    pdu.setFieldAt(16, 0);                          // ExpDataSN (recovery only)
    if (ittOut) {
        *ittOut = itt;
    }
    return pdu;
}

void IscsiSession::requestTaskManagement(uint8_t function, uint64_t lun, uint32_t refTaskTag,
                                         TaskMgmtCallback callback, int timeoutMs) {
    // Tasks this request terminates without involving the target (never
    // sent: still waiting for the CmdSN window).
    struct LocalCompletion {
        std::function<void(ScsiTaskResult)> callback;
        ScsiTaskResult result;
    };
    std::vector<LocalCompletion> local;

    if (state() != SessionState::LoggedIn) {
        if (callback) {
            callback(kTaskMgmtNoResponse);
        }
        return;
    }

    const uint64_t lunEncoded = encodeLunSAM2(lun);
    const bool abortTask = (function == TaskManagementFunction::AbortTask);
    const bool lunScoped = function == TaskManagementFunction::AbortTaskSet
                        || function == TaskManagementFunction::ClearTaskSet
                        || function == TaskManagementFunction::LogicalUnitReset;
    const bool targetScoped = function == TaskManagementFunction::TargetWarmReset
                           || function == TaskManagementFunction::TargetColdReset;
    bool sendToTarget = true;
    uint8_t localResponse = 0;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        PendingTaskMgmt tmf;
        tmf.function = function;
        tmf.refTaskTag = refTaskTag;
        tmf.deadline = std::chrono::steady_clock::now()
                     + std::chrono::milliseconds(timeoutMs > 0 ? timeoutMs : 10000);
        uint32_t refCmdSN = 0;

        auto terminateLocally = [&](uint32_t tag) {
            PendingTask* task = lookupPendingTaskLocked(tag);
            if (!task) {
                return;
            }
            LocalCompletion lc;
            lc.callback = std::move(task->callback);
            lc.result = taskAbortedResult();
            local.push_back(std::move(lc));
            unqueuePendingSendLocked(tag);
            removePendingTaskLocked(tag);
        };

        if (abortTask) {
            PendingTask* task = lookupPendingTaskLocked(refTaskTag);
            if (!task) {
                sendToTarget = false;           // already completed
                localResponse = 1;              // TASK DOES NOT EXIST
            } else if (!task->sent) {
                terminateLocally(refTaskTag);   // the target never saw it
                sendToTarget = false;
                localResponse = 0;
            } else {
                refCmdSN = task->cmdSN;
                tmf.affectedTags.push_back(refTaskTag);
            }
        } else if (lunScoped || targetScoped) {
            std::vector<uint32_t> unsent;
            for (uint32_t slotIndex = 0; slotIndex < kPendingTaskSlotCount; ++slotIndex) {
                PendingTaskSlot& slot = m_pendingTaskSlots[slotIndex];
                if (!slot.active) {
                    continue;
                }
                if (lunScoped && slot.task.lunEncoded != lunEncoded) {
                    continue;
                }
                const uint32_t tag = kPendingTaskTagMarker
                    | (static_cast<uint32_t>(slot.generation) << 16) | slotIndex;
                if (slot.task.sent) {
                    tmf.affectedTags.push_back(tag);
                } else {
                    unsent.push_back(tag);
                }
            }
            for (uint32_t tag : unsent) {
                terminateLocally(tag);
            }
        }

        if (sendToTarget) {
            uint32_t itt = 0;
            IscsiPdu pdu = buildTaskMgmtPduLocked(function, lunEncoded, refTaskTag, refCmdSN, &itt);
            tmf.callback = callback;
            callback = nullptr;
            m_pendingTaskMgmt[itt] = std::move(tmf);
            queueOrderedTxLocked(pdu);
        }
    }

    if (sendToTarget) {
        drainOrderedTx();
    }
    decrementPendingTaskCount(m_pendingTaskCount, static_cast<int>(local.size()));
    if (callback) {
        callback(localResponse);
    }
    for (auto& lc : local) {
        if (lc.callback) {
            lc.callback(lc.result);
        }
    }
}

ScsiTaskResult IscsiSession::taskAbortedResult() {
    ScsiTaskResult r;
    r.success = false;
    r.status = 0x40;            // TASK ABORTED
    r.response = 0;
    r.errorMessage = "task aborted by task management";
    return r;
}

ScsiTaskResult IscsiSession::taskTimedOutResult() {
    ScsiTaskResult r;
    r.success = false;
    r.status = 0xFF;
    r.response = 1;
    r.errorMessage = "SCSI command timed out";
    return r;
}

void IscsiSession::abortPendingCommands(const std::string& reason) {
    abortAllPendingTasks(reason.empty() ? "Pending commands aborted" : reason);
}

void IscsiSession::sendTextRequest(const std::map<std::string, std::string>& params,
                                   std::function<void(const ByteArray&)> callback) {
    if (state() != SessionState::LoggedIn) {
        if (callback) {
            callback(ByteArray{});
        }
        return;
    }

    m_textCallback = std::move(callback);

    IscsiPdu textPdu = IscsiPdu::createTextRequest();
    textPdu.setTargetTransferTag(0xFFFFFFFF);
    textPdu.setTaskTag(nextTaskTag());
    textPdu.setTextParameters(params);

    IscsiLogger::instance()->debug("Text",
        "Sending TEXT request with " + std::to_string(params.size()) + " params");

    if (m_sendPduRequestedCallback) {
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            assignCmdSNForOutboundPduLocked(textPdu);
            textPdu.setExpStatSN(m_expStatSN);
            queueOrderedTxLocked(textPdu);
        }
        drainOrderedTx();
    } else if (m_textCallback) {
        auto cb = std::move(m_textCallback);
        m_textCallback = nullptr;
        cb(ByteArray{});
    }
}

uint16_t IscsiSession::tsih() const {
    return m_tsih;
}

ByteArray IscsiSession::isid() const {
    return m_isid;
}

std::string IscsiSession::targetName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_targetInfo.targetName;
}

int IscsiSession::activeTaskCount() const {
    return m_pendingTaskCount.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::bytesRead() const {
    return m_bytesRead.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::bytesWritten() const {
    return m_bytesWritten.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::pdusTransmitted() const {
    return m_pdusTransmitted.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::pdusReceived() const {
    return m_pdusReceived.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::readOps() const {
    return m_readOps.load(std::memory_order_relaxed);
}

uint64_t IscsiSession::writeOps() const {
    return m_writeOps.load(std::memory_order_relaxed);
}

void IscsiSession::notePduTransmitted() {
    m_pdusTransmitted.fetch_add(1, std::memory_order_relaxed);
    m_lastIoProgressTickMs.store(steadyClockMillisNow(), std::memory_order_release);
    m_transportStallDisconnectIssued.store(false, std::memory_order_release);
}

void IscsiSession::notePduReceived() {
    m_pdusReceived.fetch_add(1, std::memory_order_relaxed);
    m_lastIoProgressTickMs.store(steadyClockMillisNow(), std::memory_order_release);
    m_transportStallDisconnectIssued.store(false, std::memory_order_release);
}

void IscsiSession::initNopTimer() {
    shutdownNopTimer();
    if (m_nopInterval <= 0) {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_nopMutex);
        m_nopRunning = true;
    }

    m_nopThread = std::thread([this]() {
        std::unique_lock<std::mutex> lock(m_nopMutex);
        while (m_nopRunning) {
            const int interval = std::max(1, m_nopInterval);
            if (m_nopCv.wait_for(lock, std::chrono::seconds(interval), [this]() { return !m_nopRunning; })) {
                break;
            }
            lock.unlock();

            if (state() == SessionState::LoggedIn && m_sendPduRequestedCallback) {
                // An immediate PDU carries the current CmdSN without
                // advancing it, so it must reach the target before the
                // next command does; a strict target (istgt) drops the
                // connection otherwise.  The ordered queue guarantees it.
                IscsiPdu nopOut = IscsiPdu::createNopOut();
                nopOut.setTargetTransferTag(0xFFFFFFFF);
                {
                    std::lock_guard<std::mutex> taskLock(m_taskMutex);
                    assignCmdSNForOutboundPduLocked(nopOut);
                    nopOut.setExpStatSN(m_expStatSN);
                    queueOrderedTxLocked(nopOut);
                }
                drainOrderedTx();
            }

            lock.lock();
        }
    });
}

void IscsiSession::shutdownNopTimer() {
    {
        std::lock_guard<std::mutex> lock(m_nopMutex);
        m_nopRunning = false;
    }
    m_nopCv.notify_all();
    if (m_nopThread.joinable()) {
        m_nopThread.join();
    }
}

void IscsiSession::initTimeoutMonitor() {
    shutdownTimeoutMonitor();

    {
        std::lock_guard<std::mutex> lock(m_timeoutMutex);
        m_timeoutRunning = true;
    }

    m_timeoutThread = std::thread([this]() {
        std::unique_lock<std::mutex> lock(m_timeoutMutex);
        while (m_timeoutRunning) {
            if (m_timeoutCv.wait_for(lock,
                                     std::chrono::milliseconds(200),
                                     [this]() { return !m_timeoutRunning; })) {
                break;
            }
            lock.unlock();
            processCommandTimeouts();
            lock.lock();
        }
    });
}

void IscsiSession::shutdownTimeoutMonitor() {
    {
        std::lock_guard<std::mutex> lock(m_timeoutMutex);
        m_timeoutRunning = false;
    }
    m_timeoutCv.notify_all();
    if (m_timeoutThread.joinable()) {
        m_timeoutThread.join();
    }
}

void IscsiSession::processCommandTimeouts() {
    struct TimedOutEntry {
        std::function<void(ScsiTaskResult)> callback;
        ScsiTaskResult result;
    };

    // Grace period for the target to answer the ABORT TASK sent for a
    // timed-out command: 1.5 s, or 1/8 of the command's timeout if that is
    // shorter.  The session's deadline runs ahead of the kernel's (by
    // min(2 s, 25 %)), so the task still completes before the kernel
    // gives up on it.
    auto abortGrace = [](uint32_t timeoutMs) {
        return std::chrono::milliseconds(std::min<uint32_t>(1500, std::max<uint32_t>(100, timeoutMs / 8)));
    };

    std::vector<TimedOutEntry> timedOutEntries;
    std::vector<TaskMgmtCallback> expiredTaskMgmt;
    uint32_t timedOutCount = 0;
    bool sendAborts = false;
    const auto now = std::chrono::steady_clock::now();
    const bool loggedIn = (state() == SessionState::LoggedIn);

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);

        for (uint32_t slotIndex = 0; slotIndex < kPendingTaskSlotCount; ++slotIndex) {
            PendingTaskSlot& slot = m_pendingTaskSlots[slotIndex];
            if (!slot.active || !slot.task.hasDeadline || slot.task.deadline > now) {
                continue;
            }

            const uint32_t taskTag = kPendingTaskTagMarker
                | (static_cast<uint32_t>(slot.generation) << 16)
                | slotIndex;

            // A command the target has seen is aborted there before it is
            // failed upward, so it cannot run after the caller retries it.
            if (slot.task.sent && !slot.task.abortingAfterTimeout && loggedIn) {
                slot.task.abortingAfterTimeout = true;
                slot.task.deadline = now + abortGrace(slot.task.timeoutMs);
                uint32_t itt = 0;
                IscsiPdu pdu = buildTaskMgmtPduLocked(TaskManagementFunction::AbortTask,
                                                      slot.task.lunEncoded, taskTag,
                                                      slot.task.cmdSN, &itt);
                PendingTaskMgmt tmf;
                tmf.function = TaskManagementFunction::AbortTask;
                tmf.refTaskTag = taskTag;
                tmf.affectedTags.push_back(taskTag);
                tmf.deadline = slot.task.deadline;
                m_pendingTaskMgmt[itt] = std::move(tmf);
                queueOrderedTxLocked(pdu);
                sendAborts = true;

                char buf[128];
                std::snprintf(buf, sizeof(buf), "Timed out task tag=0x%08x; sending ABORT TASK", taskTag);
                IscsiLogger::instance()->warn("SCSI", buf);
                continue;
            }

            unqueuePendingSendLocked(taskTag);

            TimedOutEntry entry;
            entry.callback = std::move(slot.task.callback);
            entry.result = taskTimedOutResult();
            timedOutEntries.push_back(std::move(entry));

            slot.task = PendingTask{};
            slot.active = false;
            ++timedOutCount;

            char buf[128];
            std::snprintf(buf, sizeof(buf), "Timed out pending task tag=0x%08x", taskTag);
            IscsiLogger::instance()->warn("SCSI", buf);
        }

        for (auto it = m_pendingTaskMgmt.begin(); it != m_pendingTaskMgmt.end();) {
            if (it->second.deadline <= now) {
                if (it->second.callback) {
                    expiredTaskMgmt.push_back(std::move(it->second.callback));
                }
                it = m_pendingTaskMgmt.erase(it);
            } else {
                ++it;
            }
        }
    }

    if (sendAborts) {
        drainOrderedTx();
    }
    for (auto& cb : expiredTaskMgmt) {
        cb(kTaskMgmtNoResponse);
    }

    if (timedOutCount > 0) {
        decrementPendingTaskCount(m_pendingTaskCount, static_cast<int>(timedOutCount));
        for (auto& entry : timedOutEntries) {
            if (entry.callback) {
                entry.callback(entry.result);
            }
        }
    }

    const int pendingCount = m_pendingTaskCount.load(std::memory_order_relaxed);
    if (pendingCount <= 0 || state() != SessionState::LoggedIn) {
        return;
    }

    const uint64_t nowMs = steadyClockMillisNow();
    const uint64_t lastProgressMs = m_lastIoProgressTickMs.load(std::memory_order_acquire);
    if (nowMs < lastProgressMs || (nowMs - lastProgressMs) < kTransportNoProgressTimeoutMs) {
        return;
    }

    if (m_transportStallDisconnectIssued.exchange(true, std::memory_order_acq_rel)) {
        return;
    }

    char buf[224];
    std::snprintf(buf, sizeof(buf),
        "Transport stall detected: no PDU progress for %llums with %d pending tasks "
        "(tx=%llu rx=%llu) - disconnecting session",
        static_cast<unsigned long long>(nowMs - lastProgressMs),
        pendingCount,
        static_cast<unsigned long long>(m_pdusTransmitted.load(std::memory_order_relaxed)),
        static_cast<unsigned long long>(m_pdusReceived.load(std::memory_order_relaxed)));
    IscsiLogger::instance()->error("Connection", buf);

    if (m_disconnectRequestedCallback) {
        m_disconnectRequestedCallback();
    }
}

void IscsiSession::onConnectionStateChanged(ConnectionState connectionState) {
    if (connectionState == ConnectionState::Connected) {
        if (m_loginInProgress) {
            sendSecurityNegotiation();
        }
        return;
    }

    if (connectionState == ConnectionState::Disconnected || connectionState == ConnectionState::ConnError) {
        if (state() != SessionState::LoggedOut) {
            setState(SessionState::LoggedOut);
            m_loginInProgress = false;
            abortAllPendingTasks("I/O aborted: session disconnected");
        }
    }
}

void IscsiSession::onPduReceived(const IscsiPdu& pdu) {
    notePduReceived();

    switch (pdu.opcode()) {
    case IscsiOpcode::LOGIN_RESP:
        processLoginResponse(pdu);
        break;
    case IscsiOpcode::TEXT_RESP: {
        std::vector<IscsiPdu> queuedCommandPdus;
        std::vector<DeferredDataOutBurst> deferredBursts;
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            updateWindowFromPduLocked(pdu);
            flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
        }
        sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);
        if (m_textCallback) {
            auto callback = std::move(m_textCallback);
            m_textCallback = nullptr;
            callback(pdu.dataSegment());
        }
        break;
    }
    case IscsiOpcode::SCSI_RESP:
        handleScsiResponse(pdu);
        break;
    case IscsiOpcode::DATA_IN:
        handleDataIn(pdu);
        break;
    case IscsiOpcode::R2T:
        handleR2T(pdu);
        break;
    case IscsiOpcode::NOP_IN:
        handleNopIn(pdu);
        break;
    case IscsiOpcode::REJECT:
        handleReject(pdu);
        break;
    case IscsiOpcode::ASYNC_MSG:
        handleAsyncMessage(pdu);
        break;
    case IscsiOpcode::TASK_MGMT_RESP:
        handleTaskMgmtResponse(pdu);
        break;
    case IscsiOpcode::LOGOUT_RESP:
        handleLogoutResponse(pdu);
        break;
    default:
        IscsiLogger::instance()->warn("Session",
            "Unexpected PDU opcode: " + std::to_string(static_cast<int>(pdu.opcode())));
        break;
    }
}

void IscsiSession::onConnectionError(const std::string& error) {
    const SessionState current = state();
    if (current == SessionState::LoggedOut || current == SessionState::LogoutInProgress) {
        // The target closes the connection after a Logout Response.
        IscsiLogger::instance()->info("Connection", "closed after logout: " + error);
        return;
    }
    IscsiLogger::instance()->error("Connection", error);

    if (m_errorCallback) {
        m_errorCallback(error);
    }

    // ---- ERL>=1 digest-mismatch recovery ---------------------------------
    //
    // iscsi_connection tags digest-mismatch errors with the sentinel
    // "[recoverable]" suffix when the current ErrorRecoveryLevel is 1 or 2
    // (set on the connection by setDigestNegotiatedCallback / negotiation
    // result).  RFC 7143 § 6.1.4.1 says ERL>=1 MAY recover digest errors
    // via SNACK-based retransmission; we implement the simpler but
    // spec-compliant coarser alternative of closing the connection and
    // replaying through a fresh login — this always works, doesn't require
    // implementing SNACK state machines, and is what iSCSI reference
    // initiators fall back to when digest errors burst.  Pending tasks are
    // aborted so upper layers (DEXT → kernel SCSI stack) retry them as
    // fresh commands once we're back in FullFeaturePhase.
    //
    // At ERL=0 we preserve the old behaviour (hard session teardown) so
    // conservative deployments still see a failure surface.
    if (m_errorRecoveryLevel >= 1 &&
        (error.find("[recoverable]") != std::string::npos)) {
        requestSessionReconnect(std::string("recoverable: ") + error);
        return;
    }

    // Session recovery (ERL 0): a logged-in session whose connection drops
    // (target restart, network loss) logs in again; a failed attempt while
    // recovering schedules the next one until the attempts run out.
    if (current == SessionState::LoggedIn && m_recoveryMaxAttempts > 0) {
        m_recoveryAttemptsLeft = m_recoveryMaxAttempts;
        m_recovering = true;
    }
    if (m_recovering && m_recoveryAttemptsLeft > 0) {
        const int attempt = m_recoveryMaxAttempts - m_recoveryAttemptsLeft + 1;
        --m_recoveryAttemptsLeft;
        requestSessionReconnect("connection lost (" + error + "); reconnect attempt " +
                                std::to_string(attempt) + " of " +
                                std::to_string(m_recoveryMaxAttempts));
        return;
    }
    if (m_recovering) {
        IscsiLogger::instance()->error("Session", "Session recovery gave up: " + error);
        m_recovering = false;
    }

    setState(SessionState::LoggedOut);
    m_loginInProgress = false;
    abortAllPendingTasks("Connection error: " + error);
}

void IscsiSession::setStateChangedCallback(StateChangedCallback callback) {
    m_stateChangedCallback = std::move(callback);
}

void IscsiSession::setLoginSucceededCallback(LoginSucceededCallback callback) {
    m_loginSucceededCallback = std::move(callback);
}

void IscsiSession::setLoginFailedCallback(LoginFailedCallback callback) {
    m_loginFailedCallback = std::move(callback);
}

void IscsiSession::setLogoutCompletedCallback(LogoutCompletedCallback callback) {
    m_logoutCompletedCallback = std::move(callback);
}

void IscsiSession::setErrorCallback(ErrorCallback callback) {
    m_errorCallback = std::move(callback);
}

void IscsiSession::setNopInCallback(NopInCallback callback) {
    m_nopInCallback = std::move(callback);
}

void IscsiSession::setSendPduRequestedCallback(SendPduRequestedCallback callback) {
    m_sendPduRequestedCallback = std::move(callback);
}

void IscsiSession::setDigestNegotiatedCallback(DigestNegotiatedCallback callback) {
    m_digestNegotiatedCallback = std::move(callback);
}

void IscsiSession::setRecoveryPolicy(int maxAttempts, int intervalSec) {
    m_recoveryMaxAttempts = std::max(0, maxAttempts);
    m_recoveryIntervalSec = std::max(1, intervalSec);
}

void IscsiSession::setDisconnectRequestedCallback(DisconnectRequestedCallback callback) {
    m_disconnectRequestedCallback = std::move(callback);
}

void IscsiSession::setReconnectRequestedCallback(ReconnectRequestedCallback callback) {
    m_reconnectRequestedCallback = std::move(callback);
}

void IscsiSession::setTargetRequestedLogoutCallback(TargetRequestedLogoutCallback callback) {
    m_targetRequestedLogoutCallback = std::move(callback);
}

// -----------------------------------------------------------------------
// TargetAddress parsing — RFC 3720 § 12.8 / RFC 7143.
// Format: `domainname[:port][,portal_group_tag]`
//   domainname can be an IPv4 literal, an IPv6 literal in [square brackets],
//   or a DNS name.  Port defaults to ISCSI_DEFAULT_PORT (3260) when absent.
//   The portal_group_tag (decimal, after a comma) is accepted syntactically
//   but ignored — the initiator does not track multiple portal groups
//   distinctly.
// -----------------------------------------------------------------------
bool IscsiSession::parseTargetAddress(const std::string& value,
                                      std::string& outHost,
                                      uint16_t& outPort) {
    outHost.clear();
    outPort = ISCSI_DEFAULT_PORT;
    if (value.empty()) {
        return false;
    }

    // Strip an optional portal-group tag: `...,<digits>`
    std::string body = value;
    const auto comma = body.find(',');
    if (comma != std::string::npos) {
        body = body.substr(0, comma);
    }
    if (body.empty()) {
        return false;
    }

    // Bracketed IPv6 literal: `[addr]` or `[addr]:port`.
    if (body.front() == '[') {
        const auto close = body.find(']');
        if (close == std::string::npos) {
            return false;
        }
        outHost = body.substr(1, close - 1);
        if (close + 1 == body.size()) {
            return !outHost.empty();
        }
        if (body[close + 1] != ':') {
            return false;
        }
        const std::string portStr = body.substr(close + 2);
        if (portStr.empty()) {
            return false;
        }
        try {
            const int p = std::stoi(portStr);
            if (p <= 0 || p > 65535) return false;
            outPort = static_cast<uint16_t>(p);
        } catch (...) {
            return false;
        }
        return !outHost.empty();
    }

    // Bare host or host:port.  IPv4 and DNS names may contain only one ':'
    // (the port separator).  If multiple colons are present without brackets
    // we treat the whole thing as an unbracketed IPv6 literal with no port.
    const auto firstColon = body.find(':');
    const auto lastColon  = body.rfind(':');
    if (firstColon == std::string::npos) {
        outHost = body;
        return !outHost.empty();
    }
    if (firstColon != lastColon) {
        // Unbracketed IPv6 literal with no port.
        outHost = body;
        return !outHost.empty();
    }
    outHost = body.substr(0, firstColon);
    const std::string portStr = body.substr(firstColon + 1);
    if (outHost.empty() || portStr.empty()) {
        return false;
    }
    try {
        const int p = std::stoi(portStr);
        if (p <= 0 || p > 65535) return false;
        outPort = static_cast<uint16_t>(p);
    } catch (...) {
        return false;
    }
    return true;
}

// -----------------------------------------------------------------------
// requestSessionReconnect — shared reconnect-trigger used by:
//   • processLoginResponse()   for Login status class 0x01 Redirection
//   • onConnectionError()      for ERL>=1 digest-mismatch failures
//   • handleAsyncMessage()     for AsyncEvent == 2 (connection lost on
//                              another connection in the session)
//   • handleR2T()              for R2T sequence gaps at ERL>=2
//
// The central responsibility here is to make the session *safe to restart*
// before handing control off to the embedder.  That means:
//   1. State is knocked back to LoggedOut so the embedder's reconnect path
//      can drive a fresh login() without the "Already logged in or login
//      in progress" early return at the top of login().
//   2. m_loginInProgress is cleared for the same reason.
//   3. Pending tasks are aborted with the supplied reason — the upper
//      layers are expected to retry these as new commands after reconnect
//      rather than having them stranded forever.
//   4. If a redirect host was supplied, the embedder's ReconnectRequested
//      callback is invoked with the new portal.  Otherwise the callback is
//      fired with empty host so the embedder knows "same portal, fresh
//      connection".
//   5. Fall back to DisconnectRequested when no reconnect callback is
//      wired — older embedders still see a clean disconnect instead of a
//      wedged session.
// -----------------------------------------------------------------------
void IscsiSession::requestSessionReconnect(const std::string& reason,
                                           const std::string& redirectHost,
                                           uint16_t redirectPort) {
    IscsiLogger::instance()->warn("Session",
        "Session reconnect requested: " + reason +
        (redirectHost.empty()
             ? std::string()
             : (" -> " + redirectHost + ":" + std::to_string(redirectPort))));

    abortAllPendingTasks("Session reconnect: " + reason);

    if (!redirectHost.empty()) {
        // Record the redirected portal on the session immediately so that
        // if the embedder's callback synchronously calls back into
        // targetInfo() (e.g. to snapshot the new address for its I/O
        // thread), it sees the updated value.
        m_targetInfo.portalAddress = redirectHost;
        m_targetInfo.portalPort = redirectPort == 0 ? ISCSI_DEFAULT_PORT : redirectPort;
    }

    // Tear down session-level bookkeeping so the next login() call succeeds.
    m_loginInProgress = false;
    m_tsih = 0;
    setState(SessionState::LoggedOut);

    if (m_reconnectRequestedCallback) {
        m_reconnectRequestedCallback(redirectHost, redirectPort);
    } else if (m_disconnectRequestedCallback) {
        m_disconnectRequestedCallback();
    }
}

void IscsiSession::setState(SessionState newState) {
    const int oldState = m_state.exchange(static_cast<int>(newState), std::memory_order_acq_rel);
    if (oldState != static_cast<int>(newState)) {
        IscsiLogger::instance()->info("Session",
            "State: " + IscsiLogger::sessionStateToString(static_cast<SessionState>(oldState)) +
            " -> " + IscsiLogger::sessionStateToString(newState));
        if (m_stateChangedCallback) {
            m_stateChangedCallback(newState);
        }
    }
}

uint32_t IscsiSession::nextTaskTag() {
    // Atomic: called from sendTextRequest outside m_taskMutex.
    uint32_t current = m_nextTaskTag.fetch_add(1, std::memory_order_relaxed);
    if (current == 0) {
        // Skip 0 — reserved as "no tag".
        current = m_nextTaskTag.fetch_add(1, std::memory_order_relaxed);
    }
    return current;
}

uint32_t IscsiSession::nextCmdSN() {
    const uint32_t current = m_cmdSN;
    ++m_cmdSN;
    return current;
}

uint32_t IscsiSession::assignCmdSNForOutboundPduLocked(IscsiPdu& pdu) {
    const uint32_t cmdSN = m_cmdSN;
    pdu.setCmdSN(cmdSN);
    // RFC3720/open-iscsi behavior: immediate PDUs carry CmdSN but do not
    // consume the CmdSN sequence number.
    if (!pdu.isImmediate()) {
        ++m_cmdSN;
    }
    return cmdSN;
}

bool IscsiSession::cmdSnWindowOpenLocked() const {
    return snLessOrEqual(m_cmdSN, m_maxCmdSN);
}

void IscsiSession::updateWindowFromPduLocked(const IscsiPdu& pdu) {
    // RFC 3720 CmdSN/MaxCmdSN flow control — modelled after open-iscsi
    // iscsi_update_cmdsn().
    //
    // Key principle: stale control PDUs must not be allowed to re-close the
    // command window. The target's NOP timer may run on a separate thread
    // (not serialized with the CMD thread), causing older StatSN values to
    // arrive after newer SCSI responses. We therefore split the update path:
    // fresh status-bearing PDUs set the exact target-advertised window,
    // while stale/no-StatSN PDUs are only allowed to widen it.

    const uint32_t expCmdSN = pdu.expCmdSN();
    const uint32_t maxCmdSN = pdu.maxCmdSN();

    // RFC 3720 §3.2.2.1 sanity: MaxCmdSN must be >= ExpCmdSN - 1.
    // If violated, the PDU carries corrupted window info — skip update.
    if (snLess(maxCmdSN, expCmdSN - 1U)) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
            "WINDOW SANITY REJECT: pdu ExpCmdSN=%u MaxCmdSN=%u local CmdSN=%u MaxCmdSN=%u",
            expCmdSN, maxCmdSN, m_cmdSN, m_maxCmdSN);
        IscsiLogger::instance()->warn("SCSI", buf);
        return;
    }

    const uint32_t prevMaxCmdSN = m_maxCmdSN;
    const uint32_t statSN = pdu.statSN();
    const bool hasStatSN = (statSN != 0xFFFFFFFFU);
    const bool statIsFresh = hasStatSN
        && (m_expStatSN == 0 || !snLess(statSN, m_expStatSN - 1U));

    // Honor the target's advertised window on fresh status-bearing PDUs so we
    // do not overrun legitimate window shrinkage under load. For stale/non-
    // status PDUs (for example, NOPs arriving out of order), only widen the
    // window so old control traffic cannot re-close it.
    if (statIsFresh) {
        m_maxCmdSN = maxCmdSN;
    } else if (!snLess(maxCmdSN, m_maxCmdSN)) {
        m_maxCmdSN = maxCmdSN;
    }

    // Trace window state on every update so hangs can be diagnosed.
    {
        const bool windowOpen = snLessOrEqual(m_cmdSN, m_maxCmdSN);
        char buf[256];
        std::snprintf(buf, sizeof(buf),
            "WINDOW: CmdSN=%u MaxCmdSN=%u(was %u) pduMax=%u pduExp=%u open=%d queued=%zu",
            m_cmdSN, m_maxCmdSN, prevMaxCmdSN, maxCmdSN, expCmdSN,
            windowOpen ? 1 : 0,
            m_pendingSendTaskTags.size());
        // [hot-path silenced] IscsiLogger::instance()->debug("SCSI", buf);
    }

    // Track StatSN independently — for ExpStatSN in outbound PDUs only.
    if (statIsFresh) {
        m_expStatSN = statSN + 1U;
    }
}

bool IscsiSession::reservePendingTaskSlotLocked(uint32_t* taskTag, PendingTask** task) {
    if (!taskTag || !task) {
        return false;
    }

    for (uint32_t i = 0; i < kPendingTaskSlotCount; ++i) {
        const uint32_t slotIndex = (m_nextPendingTaskSlot + i) % kPendingTaskSlotCount;
        PendingTaskSlot& slot = m_pendingTaskSlots[slotIndex];
        if (slot.active) {
            continue;
        }

        ++slot.generation;
        if (slot.generation == 0 || slot.generation > kPendingTaskGenerationMax) {
            slot.generation = 1;
        }
        slot.active = true;
        slot.task = PendingTask{};

        m_nextPendingTaskSlot = (slotIndex + 1) % kPendingTaskSlotCount;
        *taskTag = kPendingTaskTagMarker
                   | (static_cast<uint32_t>(slot.generation) << 16)
                   | slotIndex;
        *task = &slot.task;
        return true;
    }

    return false;
}

IscsiSession::PendingTask* IscsiSession::lookupPendingTaskLocked(uint32_t taskTag) {
    if ((taskTag & kPendingTaskTagMarker) == 0) {
        return nullptr;
    }

    const uint32_t slotIndex = (taskTag & 0xFFFFU);
    const uint16_t generation = static_cast<uint16_t>((taskTag >> 16) & kPendingTaskGenerationMax);

    if (slotIndex >= kPendingTaskSlotCount || generation == 0) {
        return nullptr;
    }

    PendingTaskSlot& slot = m_pendingTaskSlots[slotIndex];
    if (!slot.active || slot.generation != generation) {
        return nullptr;
    }

    return &slot.task;
}

bool IscsiSession::removePendingTaskLocked(uint32_t taskTag) {
    if ((taskTag & kPendingTaskTagMarker) == 0) {
        return false;
    }

    const uint32_t slotIndex = (taskTag & 0xFFFFU);
    const uint16_t generation = static_cast<uint16_t>((taskTag >> 16) & kPendingTaskGenerationMax);

    if (slotIndex >= kPendingTaskSlotCount || generation == 0) {
        return false;
    }

    PendingTaskSlot& slot = m_pendingTaskSlots[slotIndex];
    if (!slot.active || slot.generation != generation) {
        return false;
    }

    slot.task = PendingTask{};
    slot.active = false;
    return true;
}

void IscsiSession::moveAllPendingTasksLocked(std::vector<PendingTask>& tasks) {
    for (auto& slot : m_pendingTaskSlots) {
        if (!slot.active) {
            continue;
        }
        tasks.push_back(std::move(slot.task));
        slot.task = PendingTask{};
        slot.active = false;
    }
}

void IscsiSession::queueOrderedTxLocked(const IscsiPdu& pdu) {
    m_orderedTx.push_back(pdu);
}

/*
 * Send every queued CmdSN-carrying PDU, oldest first.
 *
 * CmdSN is assigned under m_taskMutex but the socket write happens
 * outside it, and three threads produce such PDUs (the bridge thread for
 * new commands, the I/O thread when the CmdSN window reopens, the NOP
 * timer).  Sending each PDU from the thread that stamped it let a later
 * CmdSN overtake an earlier one on the wire; under load istgt then saw
 * an immediate NOP-Out with a CmdSN below its ExpCmdSN and closed the
 * connection.  Here the PDUs leave in stamp order: whoever
 * holds m_orderedTxSendMutex sends the head of the queue, and a caller
 * returns only after its own PDU has been written (by it or by the
 * thread that was sending before it).
 */
void IscsiSession::drainOrderedTx() {
    std::lock_guard<std::mutex> sendLock(m_orderedTxSendMutex);
    for (;;) {
        IscsiPdu pdu;
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            if (m_orderedTx.empty()) {
                return;
            }
            pdu = std::move(m_orderedTx.front());
            m_orderedTx.pop_front();
        }
        if (m_sendPduRequestedCallback) {
            m_sendPduRequestedCallback(pdu);
            notePduTransmitted();
        }
    }
}

bool IscsiSession::scheduleTaskCommandLocked(uint32_t taskTag,
                                             IscsiPdu& commandPdu,
                                             DeferredDataOutBurst* deferredBurst) {
    if (!buildTaskCommandLocked(taskTag, commandPdu, deferredBurst)) {
        return false;
    }
    if (PendingTask* task = lookupPendingTaskLocked(taskTag)) {
        task->sent = true;
        task->cmdSN = commandPdu.cmdSN();
    }
    queueOrderedTxLocked(commandPdu);
    return true;
}

bool IscsiSession::buildTaskCommandLocked(uint32_t taskTag,
                                          IscsiPdu& commandPdu,
                                          DeferredDataOutBurst* deferredBurst) {
    PendingTask *task = lookupPendingTaskLocked(taskTag);
    if (!task) {
        return false;
    }

    if (!cmdSnWindowOpenLocked()) {
        return false;
    }

    commandPdu = task->originalPdu;
    assignCmdSNForOutboundPduLocked(commandPdu);
    commandPdu.setExpStatSN(m_expStatSN);

    if (deferredBurst) {
        deferredBurst->length = 0;
        deferredBurst->sourceOffset = 0;
    }

    /*
     * RULE 1: WRITE payload lives in the framework IOMD mapping at
     * task->writeSource[task->writeSourceSize].  No ByteArray copy.
     * The immediate data PDU was already attached via setDataSegmentSource
     * in executeScsiCommand; here we only decide whether an unsolicited
     * Data-Out burst is required to top up FirstBurstLength, and if so
     * we record (sourceOffset, length) into the deferred burst so the
     * later sendDataOutPDUs call can stream bytes directly from
     * task->writeSource without ever copying.
     */
    if (!commandPdu.getWriteBit()
        || task->writeSource == nullptr
        || task->writeSourceSize == 0) {
        return true;
    }

    const uint32_t transferSize = task->writeSourceSize;
    const uint32_t immediateDataLen = commandPdu.hasZeroCopyDataSegment()
        ? commandPdu.dataSegmentSourceLen()
        : static_cast<uint32_t>(commandPdu.dataSegment().size());

    task->dataOutOffset = immediateDataLen;
    task->nextDataSN = 0;
    task->nextExpectedR2TSN = 0;
    task->nextExpectedDataInSN = 0;

    if (m_initialR2T || immediateDataLen >= transferSize || immediateDataLen >= m_firstBurstLength) {
        return true;
    }

    const uint32_t unsolicitedOffset = immediateDataLen;
    const uint32_t unsolicitedLen = std::min(
        m_firstBurstLength - immediateDataLen,
        transferSize - immediateDataLen);
    if (unsolicitedLen == 0) {
        return true;
    }

    task->dataOutOffset = unsolicitedOffset + unsolicitedLen;
    task->nextDataSN = static_cast<uint32_t>(
        (unsolicitedLen + m_maxSendDataSegmentLength - 1) / m_maxSendDataSegmentLength);

    if (deferredBurst) {
        deferredBurst->taskTag = taskTag;
        deferredBurst->targetTransferTag = 0xFFFFFFFF;
        deferredBurst->bufferOffset = unsolicitedOffset;
        deferredBurst->initialDataSN = 0;
        deferredBurst->expStatSN = m_expStatSN;
        deferredBurst->lun = task->lunEncoded;
        deferredBurst->sourceOffset = unsolicitedOffset;
        deferredBurst->length = unsolicitedLen;
    }

    return true;
}

void IscsiSession::flushQueuedTaskCommandsLocked(std::vector<IscsiPdu>& queuedCommandPdus,
                                                 std::vector<DeferredDataOutBurst>& deferredBursts) {
    const size_t queuedBefore = m_pendingSendTaskTags.size();
    size_t flushedCount = 0;
    while (!m_pendingSendTaskTags.empty() && cmdSnWindowOpenLocked()) {
        const uint32_t queuedTag = m_pendingSendTaskTags.front();
        m_pendingSendTaskTags.pop_front();

        IscsiPdu queuedPdu;
        DeferredDataOutBurst deferredBurst;
        if (!scheduleTaskCommandLocked(queuedTag, queuedPdu, &deferredBurst)) {
            continue;
        }

        queuedCommandPdus.push_back(std::move(queuedPdu));
        if (deferredBurst.length > 0) {
            deferredBursts.push_back(std::move(deferredBurst));
        }
        ++flushedCount;
    }
    if (queuedBefore > 0 || flushedCount > 0) {
        char buf[192];
        std::snprintf(buf, sizeof(buf),
            "FLUSH: flushed=%zu remaining=%zu CmdSN=%u MaxCmdSN=%u windowOpen=%d",
            flushedCount, m_pendingSendTaskTags.size(),
            m_cmdSN, m_maxCmdSN,
            cmdSnWindowOpenLocked() ? 1 : 0);
        // [hot-path silenced] IscsiLogger::instance()->debug("SCSI", buf);
    }
}

void IscsiSession::sendQueuedTaskCommands(const std::vector<IscsiPdu>& queuedCommandPdus,
                                          const std::vector<DeferredDataOutBurst>& deferredBursts) {
    if (!m_sendPduRequestedCallback) {
        return;
    }

    // The commands themselves were queued (in CmdSN order) by
    // scheduleTaskCommandLocked(); queuedCommandPdus is kept for the
    // statistics and to know whether there is anything to send.
    if (!queuedCommandPdus.empty()) {
        drainOrderedTx();
    }

    for (const auto& burst : deferredBursts) {
        if (burst.length == 0) {
            continue;
        }
        /*
         * RULE 1: resolve burst -> sourcePtr lazily under the task lock.
         * The PendingTask's writeSource may have been retired in a race
         * with task completion (extremely unlikely but possible if the
         * target ACKed before this flush ran).  Drop the burst silently
         * in that case; sendQueuedTaskCommands has no way to fail a
         * partially-issued WRITE here, and the SCSI Response handler
         * will surface the real status.
         */
        const uint8_t* sourcePtr = nullptr;
        uint32_t sourceLen = 0;
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            PendingTask *task = lookupPendingTaskLocked(burst.taskTag);
            if (!task || task->writeSource == nullptr) {
                continue;
            }
            if (static_cast<uint64_t>(burst.sourceOffset) + burst.length
                > static_cast<uint64_t>(task->writeSourceSize)) {
                continue;
            }
            sourcePtr = task->writeSource + burst.sourceOffset;
            sourceLen = burst.length;
        }
        sendDataOutPDUs(burst.taskTag, burst.targetTransferTag,
                        sourcePtr, sourceLen,
                        burst.bufferOffset, burst.initialDataSN,
                        burst.expStatSN, burst.lun);
    }
}

void IscsiSession::generateISID() {
    // RFC 3720 §10.12.5: the first byte is T(2) || A(6) where T selects the
    // naming authority format.  T = 10b = "random"; in that mode bytes 0..5
    // are simply a random 46-bit blob (the upper two bits of byte 0 are the
    // T field, the low 6 bits plus bytes 1..5 are random).  Using a random
    // ISID avoids claiming an OUI or IANA EN we do not own, and gives a
    // collision space large enough for simultaneous initiator restarts.
    m_isid.clear();
    m_isid.resize(6);

    std::random_device rd;
    std::array<uint32_t, 2> rnd{rd(), rd()};
    const auto* rb = reinterpret_cast<const uint8_t*>(rnd.data());
    for (size_t i = 0; i < 6; ++i) {
        m_isid[i] = rb[i];
    }

    // Force T = 10b (Random) in the top two bits of byte 0, preserving the
    // random low 6 bits.
    m_isid[0] = static_cast<uint8_t>((m_isid[0] & 0x3F) | 0x80);
}

void IscsiSession::sendLoginRequest() {
    sendSecurityNegotiation();
}

void IscsiSession::sendSecurityNegotiation() {
    IscsiLogger::instance()->debug("Login", "Sending security negotiation");
    if (!m_sendPduRequestedCallback) {
        setState(SessionState::Failed);
        m_loginInProgress = false;
        if (m_loginFailedCallback) {
            m_loginFailedCallback("No transport callback available for login");
        }
        return;
    }

    IscsiPdu loginPdu = IscsiPdu::createLoginRequest();
    loginPdu.setCurrentStage(static_cast<uint8_t>(LoginStage::SecurityNegotiation));
    loginPdu.setNextStage(static_cast<uint8_t>(LoginStage::OperationalNegotiation));
    loginPdu.setTransitBit(true);

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        assignCmdSNForOutboundPduLocked(loginPdu);
        loginPdu.setExpStatSN(0);
    }

    loginPdu.setISID(m_isid);
    loginPdu.setCID(m_cid);

    std::map<std::string, std::string> params;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        params["InitiatorName"] = m_initiatorName;
        if (!m_targetInfo.targetName.empty()) {
            params["TargetName"] = m_targetInfo.targetName;
        }
        params["SessionType"] = (m_sessionType == SessionType::Discovery) ? "Discovery" : "Normal";
    }

    if (m_authCreds.chapEnabled) {
        // Discovery sessions also accept None: most targets do not
        // authenticate SendTargets, and the credentials are for the targets
        // found.  Normal sessions insist on CHAP.
        params["AuthMethod"] = (m_sessionType == SessionType::Discovery) ? "CHAP,None" : "CHAP";
        params["CHAP_A"] = "5";
    } else {
        params["AuthMethod"] = "None";
    }

    loginPdu.setTextParameters(params);
    m_sendPduRequestedCallback(loginPdu);
    notePduTransmitted();
}

void IscsiSession::sendOperationalNegotiation() {
    IscsiLogger::instance()->debug("Login", "Sending operational negotiation");
    if (!m_sendPduRequestedCallback) {
        return;
    }

    IscsiPdu loginPdu = IscsiPdu::createLoginRequest();
    loginPdu.setCurrentStage(static_cast<uint8_t>(LoginStage::OperationalNegotiation));
    loginPdu.setNextStage(static_cast<uint8_t>(LoginStage::FullFeaturePhase));
    loginPdu.setTransitBit(true);

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        assignCmdSNForOutboundPduLocked(loginPdu);
        loginPdu.setExpStatSN(m_expStatSN);
    }

    loginPdu.setISID(m_isid);
    loginPdu.setCID(m_cid);
    loginPdu.setTSIH(m_tsih);

    loginPdu.setTextParameters(buildOperationalParams());
    m_sendPduRequestedCallback(loginPdu);
    notePduTransmitted();
}

void IscsiSession::processLoginResponse(const IscsiPdu& pdu) {
    const uint8_t statusClass = pdu.statusClass();
    const uint8_t statusDetail = pdu.statusDetail();

    IscsiLogger::instance()->debug("Login",
        "Login response: status " + std::to_string(statusClass) + "." + std::to_string(statusDetail));

    if (statusClass == 1) {
        // -------------------------------------------------------------
        // Status Class 0x01 — Redirection (RFC 3720 § 10.13.5 / § 12.8)
        // -------------------------------------------------------------
        //
        // Detail 0x01  "Target moved temporarily"
        // Detail 0x02  "Target moved permanently"
        //
        // The target response MUST carry a TargetAddress key telling us
        // where to go.  Parse it; if it's well-formed, drive a full
        // reconnect.  If parsing fails we fall through to the failure path
        // so upper layers can surface a clear error.
        const auto params = pdu.textParameters();
        const auto it = params.find("TargetAddress");
        if (it != params.end()) {
            std::string newHost;
            uint16_t newPort = ISCSI_DEFAULT_PORT;
            if (parseTargetAddress(it->second, newHost, newPort)) {
                IscsiLogger::instance()->info("Login",
                    "Redirection (status " + std::to_string(statusClass) + "." +
                    std::to_string(statusDetail) + ") -> " + it->second +
                    " — reconnecting to " + newHost + ":" + std::to_string(newPort));
                requestSessionReconnect("login redirection", newHost, newPort);
                return;
            }
            IscsiLogger::instance()->error("Login",
                "Redirection response had malformed TargetAddress='" + it->second + "'");
        } else {
            IscsiLogger::instance()->error("Login",
                "Redirection response (status class 0x01) missing TargetAddress key");
        }
        // fall through: treat as failure
    }

    if (statusClass != 0) {
        m_loginInProgress = false;
        m_recovering = false;       // a refused login is not a transport problem
        if (m_loginFailedCallback) {
            // RFC 7143 §11.13.5
            const char* reason = "";
            if (statusClass == 2) {
                switch (statusDetail) {
                case 1: reason = " (authentication failed: check the CHAP credentials)"; break;
                case 2: reason = " (this initiator is not authorized for the target)"; break;
                case 3: reason = " (target not found)"; break;
                case 4: reason = " (target removed)"; break;
                case 7: reason = " (missing parameter)"; break;
                default: reason = " (initiator error)"; break;
                }
            } else if (statusClass == 3) {
                reason = statusDetail == 2 ? " (target out of resources)" : " (target error)";
            }
            std::ostringstream oss;
            oss << "Login failed: status " << static_cast<int>(statusClass)
                << "." << static_cast<int>(statusDetail) << reason;
            m_loginFailedCallback(oss.str());
        }
        if (m_disconnectRequestedCallback) {
            m_disconnectRequestedCallback();
        }
        return;
    }

    const auto params = pdu.textParameters();
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }
    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    auto tsihIt = params.find("TSIH");
    if (tsihIt != params.end()) {
        uint32_t tsihValue = 0;
        if (parseUInt32(tsihIt->second, tsihValue)) {
            m_tsih = static_cast<uint16_t>(tsihValue & 0xFFFF);
        }
    }

    if (m_currentLoginStage == LoginStage::SecurityNegotiation) {
        if (params.find("CHAP_I") != params.end()) {
            processChapChallenge(params);
            return;
        }

        const auto authMethodIt = params.find("AuthMethod");
        const bool authNone = (authMethodIt != params.end() && iequals(authMethodIt->second, "None"));

        const bool discovery = (m_sessionType == SessionType::Discovery);
        if (m_authCreds.chapEnabled && authNone && !discovery) {
            // We offered only CHAP; a target may not choose None.
            IscsiLogger::instance()->error("Login", "Target did not accept CHAP authentication");
            failLogin("Target did not accept CHAP authentication");
            return;
        }

        // Mutual CHAP: the target must answer our challenge before we go on.
        if (m_authCreds.chapEnabled && m_authCreds.mutualChapEnabled
            && !(discovery && authNone) && (authNone || pdu.transitBit())) {
            auto nameIt = params.find("CHAP_N");
            auto respIt = params.find("CHAP_R");
            bool targetOk = false;
            if (nameIt != params.end() && respIt != params.end() && !m_mutualChapChallenge.empty()) {
                const ByteArray answer = IscsiChapAuth::hexStringToBytes(respIt->second);
                const ByteArray expected = IscsiChapAuth::md5Hash(
                    m_mutualChapIdentifier, m_authCreds.mutualChapSecret, m_mutualChapChallenge);
                const bool nameOk = m_authCreds.mutualChapUsername.empty()
                    || nameIt->second == m_authCreds.mutualChapUsername;
                targetOk = nameOk && !answer.empty() && answer == expected;
            }
            if (!targetOk) {
                IscsiLogger::instance()->error("Login", "Target failed mutual CHAP authentication");
                failLogin("Target failed mutual CHAP authentication");
                return;
            }
            IscsiLogger::instance()->info("Login", "Mutual CHAP: target authenticated");
        }

        if (authNone || (params.find("CHAP_I") == params.end() && pdu.transitBit())) {
            m_currentLoginStage = LoginStage::OperationalNegotiation;
            sendOperationalNegotiation();
            return;
        }
    } else if (m_currentLoginStage == LoginStage::OperationalNegotiation) {
        applyNegotiatedParams(params);
        m_currentLoginStage = LoginStage::FullFeaturePhase;
        if (m_recovering.exchange(false)) {
            IscsiLogger::instance()->info("Session", "Session recovered");
        }
        m_tsih = pdu.tsih();
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            // Align CmdSN with target expectation when entering full feature
            // phase. Login negotiation can legitimately consume/update CmdSN
            // differently across targets.
            uint32_t expCmdSN = pdu.expCmdSN();
            if (expCmdSN == 0) {
                expCmdSN = 1;
            }
            m_cmdSN = expCmdSN;
            m_maxCmdSN = pdu.maxCmdSN();
        }
        setState(SessionState::LoggedIn);
        m_loginInProgress = false;

        if (m_loginSucceededCallback) {
            m_loginSucceededCallback();
        }
        return;
    }

    failLogin("Unexpected login stage transition");
}

// A login the initiator itself gives up on (bad authentication data from
// the target, protocol violation): report it and close the connection, as
// for a login the target rejects.
void IscsiSession::failLogin(const std::string& reason) {
    m_loginInProgress = false;
    if (m_loginFailedCallback) {
        m_loginFailedCallback(reason);
    }
    if (m_disconnectRequestedCallback) {
        m_disconnectRequestedCallback();
    }
}

void IscsiSession::processChapChallenge(const std::map<std::string, std::string>& params) {
    IscsiLogger::instance()->debug("Login", "Processing CHAP challenge");
    auto chapIIt = params.find("CHAP_I");
    auto chapCIt = params.find("CHAP_C");
    if (chapIIt == params.end() || chapCIt == params.end()) {
        failLogin("Invalid CHAP challenge");
        return;
    }

    int identifier = -1;
    try {
        identifier = std::stoi(chapIIt->second, nullptr, 0);   // decimal or 0x hex
    } catch (...) {
        identifier = -1;
    }
    ByteArray challenge = IscsiChapAuth::hexStringToBytes(chapCIt->second);
    if (identifier < 0 || identifier > 255 || challenge.empty()) {
        IscsiLogger::instance()->error("Login", "Malformed CHAP challenge from target");
        failLogin("Malformed CHAP challenge");
        return;
    }
    m_chapAuth.setTargetChallenge(static_cast<uint8_t>(identifier & 0xFF), challenge);
    const ByteArray response = m_chapAuth.computeResponse(m_authCreds.chapSecret);

    IscsiPdu loginPdu = IscsiPdu::createLoginRequest();
    loginPdu.setCurrentStage(static_cast<uint8_t>(LoginStage::SecurityNegotiation));
    loginPdu.setNextStage(static_cast<uint8_t>(LoginStage::OperationalNegotiation));
    loginPdu.setTransitBit(true);

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        assignCmdSNForOutboundPduLocked(loginPdu);
        loginPdu.setExpStatSN(m_expStatSN);
    }

    loginPdu.setISID(m_isid);
    loginPdu.setCID(m_cid);
    loginPdu.setTSIH(m_tsih);

    std::map<std::string, std::string> responseParams;
    responseParams["CHAP_N"] = m_authCreds.chapUsername;
    responseParams["CHAP_R"] = IscsiChapAuth::bytesToHexString(response);

    if (m_authCreds.mutualChapEnabled) {
        m_mutualChapChallenge = m_chapAuth.generateChallenge();
        m_mutualChapIdentifier = m_chapAuth.generateIdentifier();
        responseParams["CHAP_I"] = std::to_string(m_mutualChapIdentifier);
        responseParams["CHAP_C"] = IscsiChapAuth::bytesToHexString(m_mutualChapChallenge);
    }

    loginPdu.setTextParameters(responseParams);

    if (m_sendPduRequestedCallback) {
        m_sendPduRequestedCallback(loginPdu);
        notePduTransmitted();
    }
}

std::map<std::string, std::string> IscsiSession::buildOperationalParams() const {
    std::map<std::string, std::string> params;

    params["HeaderDigest"] = m_headerDigest ? "CRC32C,None" : "None";
    params["DataDigest"] = m_dataDigest ? "CRC32C,None" : "None";
    params["MaxRecvDataSegmentLength"] = std::to_string(m_maxRecvDataSegmentLength);
    params["MaxBurstLength"] = std::to_string(m_maxBurstLength);
    params["FirstBurstLength"] = std::to_string(m_firstBurstLength);
    params["InitialR2T"] = m_initialR2T ? "Yes" : "No";
    params["ImmediateData"] = m_immediateData ? "Yes" : "No";
    params["DataPDUInOrder"] = m_dataPDUInOrder ? "Yes" : "No";
    params["DataSequenceInOrder"] = m_dataSequenceInOrder ? "Yes" : "No";
    params["ErrorRecoveryLevel"] = std::to_string(m_errorRecoveryLevel);
    params["DefaultTime2Wait"] = std::to_string(m_defaultTime2Wait);
    params["DefaultTime2Retain"] = std::to_string(m_defaultTime2Retain);

    return params;
}

void IscsiSession::applyNegotiatedParams(const std::map<std::string, std::string>& params) {
    uint32_t u32 = 0;
    int i32 = 0;

    auto it = params.find("MaxRecvDataSegmentLength");
    if (it != params.end() && parseUInt32(it->second, u32) && u32 > 0) {
        m_maxSendDataSegmentLength = u32;
        IscsiLogger::instance()->debug("Login",
            "Target MaxRecvDataSegmentLength (our send limit): " + std::to_string(u32));
    }

    it = params.find("MaxBurstLength");
    if (it != params.end() && parseUInt32(it->second, u32) && u32 > 0 && u32 < m_maxBurstLength) {
        m_maxBurstLength = u32;
        IscsiLogger::instance()->debug("Login", "MaxBurstLength: " + std::to_string(u32));
    }

    it = params.find("FirstBurstLength");
    if (it != params.end() && parseUInt32(it->second, u32) && u32 > 0 && u32 < m_firstBurstLength) {
        m_firstBurstLength = u32;
        IscsiLogger::instance()->debug("Login", "FirstBurstLength: " + std::to_string(u32));
    }

    it = params.find("InitialR2T");
    if (it != params.end()) {
        m_initialR2T = iequals(it->second, "Yes");
        IscsiLogger::instance()->debug("Login",
            std::string("InitialR2T: ") + (m_initialR2T ? "Yes" : "No"));
    }

    it = params.find("ImmediateData");
    if (it != params.end()) {
        m_immediateData = iequals(it->second, "Yes");
        IscsiLogger::instance()->debug("Login",
            std::string("ImmediateData: ") + (m_immediateData ? "Yes" : "No"));
    }

    it = params.find("DataPDUInOrder");
    if (it != params.end()) {
        m_dataPDUInOrder = iequals(it->second, "Yes");
        IscsiLogger::instance()->debug("Login",
            std::string("DataPDUInOrder: ") + (m_dataPDUInOrder ? "Yes" : "No"));
    }

    it = params.find("DataSequenceInOrder");
    if (it != params.end()) {
        m_dataSequenceInOrder = iequals(it->second, "Yes");
        IscsiLogger::instance()->debug("Login",
            std::string("DataSequenceInOrder: ") + (m_dataSequenceInOrder ? "Yes" : "No"));
    }

    it = params.find("ErrorRecoveryLevel");
    if (it != params.end() && parseInt(it->second, i32)) {
        m_errorRecoveryLevel = std::max(0, std::min(i32, 2));
        IscsiLogger::instance()->debug("Login",
            "ErrorRecoveryLevel: " + std::to_string(m_errorRecoveryLevel));
    }

    it = params.find("DefaultTime2Wait");
    if (it != params.end() && parseInt(it->second, i32)) {
        m_defaultTime2Wait = std::max(0, i32);
        IscsiLogger::instance()->debug("Login",
            "DefaultTime2Wait: " + std::to_string(m_defaultTime2Wait));
    }

    it = params.find("DefaultTime2Retain");
    if (it != params.end() && parseInt(it->second, i32)) {
        m_defaultTime2Retain = std::max(0, i32);
        IscsiLogger::instance()->debug("Login",
            "DefaultTime2Retain: " + std::to_string(m_defaultTime2Retain));
    }

    it = params.find("HeaderDigest");
    if (it != params.end()) {
        m_headerDigest = containsTokenCI(it->second, "CRC32C");
    }

    it = params.find("DataDigest");
    if (it != params.end()) {
        m_dataDigest = containsTokenCI(it->second, "CRC32C");
    }

    // Summary of all negotiated parameters
    IscsiLogger::instance()->info("Login",
        "=== Negotiated Parameters Summary ===\n"
        "  InitialR2T=" + std::string(m_initialR2T ? "Yes" : "No") +
        "  ImmediateData=" + std::string(m_immediateData ? "Yes" : "No") + "\n"
        "  MaxSendDataSegmentLength=" + std::to_string(m_maxSendDataSegmentLength) +
        "  MaxRecvDataSegmentLength=" + std::to_string(m_maxRecvDataSegmentLength) + "\n"
        "  MaxBurstLength=" + std::to_string(m_maxBurstLength) +
        "  FirstBurstLength=" + std::to_string(m_firstBurstLength) + "\n"
        "  DataPDUInOrder=" + std::string(m_dataPDUInOrder ? "Yes" : "No") +
        "  DataSequenceInOrder=" + std::string(m_dataSequenceInOrder ? "Yes" : "No") + "\n"
        "  HeaderDigest=" + std::string(m_headerDigest ? "Yes" : "No") +
        "  DataDigest=" + std::string(m_dataDigest ? "Yes" : "No"));

    if (m_digestNegotiatedCallback) {
        m_digestNegotiatedCallback(m_headerDigest, m_dataDigest);
    }
}

void IscsiSession::handleScsiResponse(const IscsiPdu& pdu) {
    const uint32_t taskTag = pdu.getTaskTag();
    const uint8_t scsiStatus = pdu.getScsiStatus();
    const uint8_t response = pdu.getResponse();
    const uint8_t rspFlags = pdu.flags();
    const bool underflow = (rspFlags & kScsiRspFlagUnderflow) != 0;
    const bool overflow = (rspFlags & kScsiRspFlagOverflow) != 0;
    const uint32_t residualCount = (underflow || overflow) ? pdu.getFieldAt(24) : 0;

    // Peek opcode from the pending task so we can suppress TUR (too frequent).
    uint8_t respOpcode = 0xFF;
    {
        std::lock_guard<std::mutex> peekLock(m_taskMutex);
        PendingTask *peekTask = lookupPendingTaskLocked(taskTag);
        if (peekTask) {
            ByteArray c = peekTask->originalPdu.getCommandData();
            if (!c.empty()) respOpcode = static_cast<uint8_t>(c[0]);
        }
    }
    if (respOpcode != 0x00) {
        const char* statusStr = "UNKNOWN";
        switch (scsiStatus) {
        case 0x00: statusStr = "GOOD"; break;
        case 0x02: statusStr = "CHECK_CONDITION"; break;
        case 0x04: statusStr = "CONDITION_MET"; break;
        case 0x08: statusStr = "BUSY"; break;
        case 0x18: statusStr = "RESERVATION_CONFLICT"; break;
        case 0x28: statusStr = "TASK_SET_FULL"; break;
        case 0x30: statusStr = "ACA_ACTIVE"; break;
        case 0x40: statusStr = "TASK_ABORTED"; break;
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "SCSI Response tag=0x%08x: status=0x%02x(%s) response=0x%02x%s",
            taskTag, scsiStatus, statusStr, response,
            scsiStatus == 0 ? "" : " *** NON-GOOD STATUS ***");
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);

        /* Diagnostic — surface the rare failure signals.
         *
         *   response != 0     : iSCSI Service Response is anything other
         *                       than TASK_COMPLETE — the target reported
         *                       a delivery / target failure.  When this
         *                       fires it means the target is unhealthy
         *                       in a way that cascades to ENXIO at the
         *                       BSD device layer.
         *
         *   scsiStatus in     : BUSY / RESERVATION_CONFLICT / TASK_SET_FULL /
         *   {0x08, 0x18,        ACA_ACTIVE / TASK_ABORTED — uncommon
         *    0x28, 0x30, 0x40}  application-layer conditions that don't
         *                       happen on a healthy idle stack.  Log so we
         *                       can correlate with target / DEXT logs.
         *
         * CHECK_CONDITION (0x02) is intentionally NOT in the list — it's
         * the SCSI normal channel for sense data (e.g. INQUIRY of an
         * unknown VPD page) and would flood the log under regular
         * discovery / mode-sense sweeps.  GOOD (0x00), CONDITION_MET
         * (0x04) are not failures.
         */
        const bool isRareBadStatus = (scsiStatus == 0x08 || scsiStatus == 0x18 ||
                                      scsiStatus == 0x28 || scsiStatus == 0x30 ||
                                      scsiStatus == 0x40);
        if (response != 0 || isRareBadStatus) {
            IscsiLogger::instance()->error("SCSI", buf);
        }
    }

    ScsiTaskResult result;
    std::function<void(ScsiTaskResult)> callback;
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);

        PendingTask *task = lookupPendingTaskLocked(taskTag);
        if (task) {
            result.status = pdu.getScsiStatus();
            result.response = pdu.getResponse();
            result.underflow = underflow;
            result.overflow = overflow;
            result.hasResidualCount = (underflow || overflow);
            result.residualCount = residualCount;
            /*
             * RULE 1: every READ presents a framework readTarget.
             * task->dataIn no longer exists; readBytesReceived is the
             * sole channel for the count of bytes the connection
             * recv()'d directly into the IOMD mapping.
             */
            result.readBytesReceived = task->readBytesReceived;
            // Overflow (RFC 7143 §11.4.5.1) only says the target had more
            // data than the expected length (e.g. an allocation length
            // smaller than the full answer); the expected length moved.
            result.success = (result.status == 0 && result.response == 0);
            if (result.underflow) {
                const uint32_t expectedLength = task->originalPdu.expectedDataTransferLength();
                if (result.residualCount > expectedLength) {
                    result.success = false;
                    result.errorMessage = "Target reported invalid residual underflow";
                }
            }

            if (pdu.hasSenseData()) {
                /*
                 * Sense-data parsing.
                 *
                 * IscsiPdu::getSenseData() returns the SCSI Response PDU's
                 * full data segment as-is.  Per RFC 7143 §11.4.7.1 that
                 * segment is wrapped:
                 *
                 *   [SenseLength_hi][SenseLength_lo][actual sense bytes ...]
                 *
                 * — a 2-byte big-endian length prefix followed by the
                 * fixed-format sense data.  All downstream consumers of
                 * `senseData` (the CHECK_CONDITION warn line in
                 * iscsi_session_context.cpp; UI sense-key extraction)
                 * use offsets that assume `senseData[0]` is the first
                 * byte of fixed sense.  Strip the 2-byte prefix here so
                 * those offsets line up.
                 *
                 * Symptom that motivated the fix: target correctly sent
                 * sense=05/25/00 (ILLEGAL REQUEST / LOGICAL UNIT NOT
                 * SUPPORTED) for INQUIRY VPD on a non-existent LUN, but
                 * the initiator displayed sense=00/00/00 because it was
                 * reading bytes 2/12/13 of the wrapped segment instead
                 * of the unwrapped sense.
                 */
                ByteArray seg = pdu.getSenseData();
                if (seg.size() >= 2) {
                    uint16_t senseLen = (static_cast<uint16_t>(static_cast<uint8_t>(seg[0])) << 8)
                                      |  static_cast<uint16_t>(static_cast<uint8_t>(seg[1]));
                    size_t avail = seg.size() - 2;
                    size_t take = (senseLen <= avail) ? senseLen : avail;
                    result.senseData.assign(seg.begin() + 2, seg.begin() + 2 + take);
                } else {
                    // Malformed: too short even for the length prefix.
                    // Pass through the raw bytes so the caller can still
                    // see something for diagnostics.
                    result.senseData = std::move(seg);
                }
            }

            callback = std::move(task->callback);
            removePendingTaskLocked(taskTag);
        }
    }

    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    if (!callback) {
        return;
    }

    decrementPendingTaskCount(m_pendingTaskCount, 1);

    callback(result);
}

void IscsiSession::handleDataIn(const IscsiPdu& pdu) {
    const uint32_t taskTag = pdu.getTaskTag();
    const bool statusBitSet = pdu.getStatusBit();
    const uint8_t dataInFlags = pdu.flags();
    const bool underflow = (dataInFlags & kScsiRspFlagUnderflow) != 0;
    const bool overflow = (dataInFlags & kScsiRspFlagOverflow) != 0;
    const uint32_t residualCount = (underflow || overflow) ? pdu.getFieldAt(24) : 0;
    const uint32_t dataSN = pdu.dataSN();

    /*
     * RULE 1 zero-copy READ.
     *
     * The PDU's data segment was streamed directly into the framework
     * IOMD mapping by IscsiConnection::readPdu (see setDataInTargetCallback
     * wiring in SessionContext::createIoThread).  The number of bytes
     * actually delivered is on the BHS data-segment-length field —
     * pdu.dataSegmentLength() — NOT pdu.dataSegment().size(), which is
     * 0 in the zero-copy path.
     */
    const uint32_t dataSize = pdu.dataSegmentLength();

    {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "DataIn for tag 0x%08x: %u bytes (DataSN=%u)", taskTag, dataSize, dataSN);
        // [hot-path silenced] IscsiLogger::instance()->trace("SCSI", buf);
    }

    bool shouldCallback = false;
    bool taskFound = true;
    ScsiTaskResult result;
    std::function<void(ScsiTaskResult)> callback;
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);

        if (statusBitSet) {
            updateWindowFromPduLocked(pdu);
            flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
        }

        PendingTask *task = lookupPendingTaskLocked(taskTag);
        if (!task) {
            taskFound = false;
        }

        if (taskFound) {
            const uint32_t expectedLength = task->originalPdu.expectedDataTransferLength();

            if (statusBitSet && !pdu.getFinalBit()) {
                result.status = 0;
                result.response = 1;
                result.success = false;
                result.errorMessage = "DataIn status arrived without final bit";
                callback = std::move(task->callback);
                removePendingTaskLocked(taskTag);
                shouldCallback = true;
            } else if (dataSN != task->nextExpectedDataInSN) {
                result.status = 0;
                result.response = 1;
                result.success = false;
                result.errorMessage = "DataIn DataSN sequence mismatch";
                callback = std::move(task->callback);
                removePendingTaskLocked(taskTag);
                shouldCallback = true;
            } else {
                task->nextExpectedDataInSN = dataSN + 1;

                const uint32_t bufferOffset = pdu.bufferOffset();
                const uint64_t endOffset64 = static_cast<uint64_t>(bufferOffset)
                                           + static_cast<uint64_t>(dataSize);

                /*
                 * RULE 1: zero-copy READ — every READ command MUST
                 * present a framework readTarget IOMD mapping.  The
                 * iSCSI connection recv()s Data-In bytes directly into
                 * task->readTarget + bufferOffset via the
                 * setDataInTargetCallback wiring in
                 * SessionContext::createIoThread.  No fallback ByteArray;
                 * if a target sends Data-In for a task that lacks a
                 * readTarget, the connection drops the bytes and we
                 * fail the task here.
                 */
                if (task->readTarget == nullptr) {
                    result.status = 0;
                    result.response = 1;
                    result.success = false;
                    result.errorMessage = "DataIn for task without readTarget (RULE 1)";
                    callback = std::move(task->callback);
                    removePendingTaskLocked(taskTag);
                    shouldCallback = true;
                } else if (bufferOffset > task->readTargetSize
                           || endOffset64 > static_cast<uint64_t>(task->readTargetSize)) {
                    result.status = 0;
                    result.response = 1;
                    result.success = false;
                    result.errorMessage = "DataIn overflow on zero-copy readTarget";
                    callback = std::move(task->callback);
                    removePendingTaskLocked(taskTag);
                    shouldCallback = true;
                } else {
                    const uint32_t realizedBytes = static_cast<uint32_t>(endOffset64);
                    if (realizedBytes > task->readBytesReceived) {
                        task->readBytesReceived = realizedBytes;
                    }
                    m_bytesRead.fetch_add(dataSize, std::memory_order_relaxed);

                    if (statusBitSet) {
                        result.status = pdu.getScsiStatus();
                        result.response = pdu.getResponse();
                        result.underflow = underflow;
                        result.overflow = overflow;
                        result.hasResidualCount = (underflow || overflow);
                        result.residualCount = residualCount;
                        result.success = (result.status == 0 && result.response == 0);
                        if (result.underflow && result.residualCount > expectedLength) {
                            result.success = false;
                            result.errorMessage = "Target reported invalid residual underflow";
                        }
                        result.readBytesReceived = task->readBytesReceived;
                        callback = std::move(task->callback);
                        removePendingTaskLocked(taskTag);
                        shouldCallback = true;
                    }
                }
            }
        }
    }

    if (!queuedCommandPdus.empty() || !deferredBursts.empty()) {
        sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);
    }

    if (shouldCallback) {
        decrementPendingTaskCount(m_pendingTaskCount, 1);
        if (callback) {
            callback(result);
        }
    }
}

uint32_t IscsiSession::sendDataOutPDUs(uint32_t taskTag, uint32_t targetTransferTag,
                                       const uint8_t* sourcePtr, uint32_t length,
                                       uint32_t bufferOffset,
                                       uint32_t initialDataSN, uint32_t expStatSN, uint64_t lun) {
    /*
     * RULE 1 zero-copy WRITE.
     *
     * `sourcePtr` is a non-owning pointer into the framework IOMD
     * mapping (bridge slotReadPtr).  We chunk it into MaxSendDataSegmentLength
     * Data-Out PDUs and attach each chunk to the PDU via
     * setDataSegmentSource — IscsiConnection::sendPdu reads bytes
     * directly from the IOMD when serialising the wire frame, no
     * intermediate ByteArray, no memcpy.
     */
    const uint32_t totalLen = length;
    uint32_t offset = 0;
    uint32_t dataSN = initialDataSN;
    uint32_t pduCount = 0;

    {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "DataOut burst tag=0x%08x TTT=0x%08x: totalLen=%u bufOff=%u segSize=%u",
            taskTag, targetTransferTag, totalLen, bufferOffset, m_maxSendDataSegmentLength);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    }

    if (sourcePtr == nullptr && totalLen > 0) {
        IscsiLogger::instance()->error("SCSI",
            "sendDataOutPDUs: NULL sourcePtr with non-zero length — dropping burst");
        return dataSN;
    }

    while (offset < totalLen) {
        const uint32_t chunkLen = std::min(m_maxSendDataSegmentLength, totalLen - offset);
        const bool isFinalPdu = (offset + chunkLen) >= totalLen;

        IscsiPdu dataOutPdu = IscsiPdu::createDataOut();
        dataOutPdu.setLun(lun);
        dataOutPdu.setExpStatSN(expStatSN);
        dataOutPdu.setTaskTag(taskTag);
        dataOutPdu.setTargetTransferTag(targetTransferTag);
        dataOutPdu.setBufferOffset(bufferOffset + offset);
        dataOutPdu.setDataSN(dataSN);
        dataOutPdu.setDataSegmentSource(sourcePtr + offset, chunkLen);
        if (isFinalPdu) {
            dataOutPdu.setFinalBit(true);
        }

        {
            char buf[128];
            std::snprintf(buf, sizeof(buf),
                "  DataOut PDU tag=0x%08x: dataSN=%u bufOff=%u len=%u F=%d",
                taskTag, dataSN, bufferOffset + offset, chunkLen, isFinalPdu ? 1 : 0);
            // [hot-path silenced] IscsiLogger::instance()->debug("SCSI", buf);
        }

        if (m_sendPduRequestedCallback) {
            m_sendPduRequestedCallback(dataOutPdu);
            notePduTransmitted();
        }

        offset += chunkLen;
        ++dataSN;
        ++pduCount;
    }

    {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "DataOut burst complete tag=0x%08x: sent %u PDUs, %u bytes total",
            taskTag, pduCount, totalLen);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    }

    return dataSN;
}

void IscsiSession::handleR2T(const IscsiPdu& pdu) {
    const uint32_t taskTag = pdu.getTaskTag();
    const uint32_t targetTransferTag = pdu.targetTransferTag();
    const uint32_t bufferOffset = pdu.bufferOffset();
    const uint32_t desiredDataTransferLength = pdu.getFieldAt(24);
    const uint32_t r2tSN = pdu.getFieldAt(16);

    {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "R2T received tag=0x%08x: r2tSN=%u TTT=0x%08x bufOff=%u desiredLen=%u",
            taskTag, r2tSN, targetTransferTag, bufferOffset, desiredDataTransferLength);
        // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
    }

    /*
     * RULE 1 zero-copy R2T burst.
     *
     * Instead of slicing task->dataOut into a ByteArray, we record
     * (sourcePtr, length) — a non-owning reference into the framework
     * IOMD mapping (task->writeSource) — and let sendDataOutPDUs
     * stream bytes directly via setDataSegmentSource.  No memcpy
     * between R2T arrival and Data-Out transmit.
     */
    const uint8_t* burstSourcePtr = nullptr;
    uint32_t burstLength = 0;
    uint32_t expStatSN = 0;
    uint32_t initialDataSN = 0;
    uint64_t lunEncoded = 0;
    bool shouldSendDataOut = true;
    bool failTask = false;
    std::string failReason;
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;

    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        // R2T does not carry StatSN/ExpCmdSN/MaxCmdSN fields.
        // Do not update CmdSN window from R2T payload fields.
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);

        PendingTask *task = lookupPendingTaskLocked(taskTag);
        if (!task) {
            char buf[80];
            std::snprintf(buf, sizeof(buf),
                "R2T for unknown/completed tag=0x%08x — ignoring", taskTag);
            IscsiLogger::instance()->warn("SCSI", buf);
            shouldSendDataOut = false;
        }

        if (shouldSendDataOut) {
            if (r2tSN < task->nextExpectedR2TSN) {
                char buf[160];
                std::snprintf(buf, sizeof(buf),
                    "R2T duplicate/old tag=0x%08x: r2tSN=%u expected=%u — ignoring",
                    taskTag, r2tSN, task->nextExpectedR2TSN);
                IscsiLogger::instance()->warn("SCSI", buf);
                shouldSendDataOut = false;
            } else if (r2tSN > task->nextExpectedR2TSN) {
                // --------------------------------------------------------
                // R2T sequence gap.  RFC 7143 § 6.9:
                //
                //   • ERL=0 (Session Recovery):   a gap is unrecoverable on
                //                                 this connection — the
                //                                 session must be torn down
                //                                 and reconstituted.  We
                //                                 fail the task and ALSO
                //                                 trigger a reconnect so the
                //                                 remaining pending tasks
                //                                 don't wedge the LUN.
                //   • ERL=1 (Digest Recovery):    gap handling is the same
                //                                 as ERL=0 for R2T — digest
                //                                 recovery covers digest
                //                                 errors only, not R2T
                //                                 sequence errors.
                //   • ERL=2 (Connection Recovery):we SHOULD send an R2T
                //                                 SNACK (RFC 7143 § 11.16
                //                                 SNACK type=3) to ask the
                //                                 target to retransmit the
                //                                 missing R2T(s).  Our
                //                                 implementation doesn't
                //                                 yet build SNACK PDUs; as
                //                                 a spec-compliant coarser
                //                                 fallback we reset the
                //                                 connection and let the
                //                                 replay path re-issue the
                //                                 command.  Pending tasks
                //                                 are preserved as "to be
                //                                 retried" by upper layers.
                // --------------------------------------------------------
                char buf[192];
                std::snprintf(buf, sizeof(buf),
                    "R2T sequence gap tag=0x%08x: r2tSN=%u expected=%u (ERL=%d)",
                    taskTag, r2tSN, task->nextExpectedR2TSN, m_errorRecoveryLevel);
                IscsiLogger::instance()->error("SCSI", buf);
                shouldSendDataOut = false;
                failTask = true;
                failReason = "R2T sequence mismatch";
            } else {
                task->nextExpectedR2TSN = r2tSN + 1;
            }
        }

        if (shouldSendDataOut) {
            if (task->writeSource == nullptr || task->writeSourceSize == 0) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                    "R2T tag=0x%08x: task has no writeSource (RULE 1 missing IOMD)",
                    taskTag);
                IscsiLogger::instance()->error("SCSI", buf);
                shouldSendDataOut = false;
                failTask = true;
                failReason = "R2T but task has no WRITE source";
            } else if (bufferOffset >= task->writeSourceSize) {
                char buf[128];
                std::snprintf(buf, sizeof(buf),
                    "R2T tag=0x%08x: bufferOffset=%u >= writeSourceSize=%u — "
                    "target requested data beyond WRITE buffer!",
                    taskTag, bufferOffset, task->writeSourceSize);
                IscsiLogger::instance()->error("SCSI", buf);
                shouldSendDataOut = false;
                failTask = true;
                failReason = "R2T requested data beyond buffer";
            }
        }

        if (shouldSendDataOut) {
            const uint32_t totalDataOutSize = task->writeSourceSize;
            const uint32_t dataLength = std::min(desiredDataTransferLength, totalDataOutSize - bufferOffset);

            {
                char buf[192];
                std::snprintf(buf, sizeof(buf),
                    "R2T tag=0x%08x: writeSourceSize=%u prevOffset=%u extracting data[%u..%u] (%u bytes)",
                    taskTag, task->writeSourceSize, task->dataOutOffset,
                    bufferOffset, bufferOffset + dataLength, dataLength);
                // [hot-path silenced] IscsiLogger::instance()->info("SCSI", buf);
            }

            /*
             * RULE 1: hand the burst as a non-owning pointer + length
             * into the framework IOMD mapping.  No ByteArray copy.
             */
            burstSourcePtr = task->writeSource + bufferOffset;
            burstLength = dataLength;

            expStatSN = m_expStatSN;
            // RFC 7143 § 11.7.1: DataSN is sequence-scoped, not
            // command-scoped.  Each R2T begins a new output sequence
            // (identified by its TargetTransferTag); DataSN within that
            // sequence starts at 0 and increments per Data-Out PDU.  The
            // previous code kept `task->nextDataSN` across R2Ts, which
            // produced monotonically-increasing DataSN values across
            // sequence boundaries — many targets (posix-istgt included,
            // plus open-iscsi-style targets) treat that as a sequence
            // mismatch and either silently drop the Data-Out or fail the
            // whole command.  Under `diskutil eraseDisk` the erase phase
            // emits many consecutive R2Ts as part of a WRITE SAME(16)
            // fan-out; the cumulative DataSN mismatch manifests as
            // diskutil error 69825 "Wiping volume data to prevent future
            // accidental probing failed".  Resetting to 0 per R2T is the
            // RFC-compliant behaviour and is what both Linux open-iscsi
            // and Microsoft iSCSI initiator emit on the wire.
            initialDataSN = 0;
            lunEncoded = task->lunEncoded;
        }
    }

    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    if (failTask) {
        ScsiTaskResult result;
        result.success = false;
        result.status = 0xFF;
        result.response = 1;
        result.errorMessage = failReason.empty() ? "R2T handling failure" : failReason;
        completePendingTask(taskTag, result);

        // At ERL>=2 an R2T sequence gap is a recoverable per-connection
        // error — we fall back to reconnect-and-replay (see the big block
        // comment at the gap detection above for why we don't implement
        // SNACK yet).  At ERL<=1 the task's failure is the terminal signal
        // for upper layers and no session-wide action is required.
        if (failReason == "R2T sequence mismatch" && m_errorRecoveryLevel >= 2) {
            requestSessionReconnect("R2T sequence gap (ERL>=2)");
        }
        return;
    }

    if (!shouldSendDataOut) {
        return;
    }

    if (burstLength == 0 || burstSourcePtr == nullptr) {
        if (desiredDataTransferLength > 0) {
            ScsiTaskResult result;
            result.success = false;
            result.status = 0xFF;
            result.response = 1;
            result.errorMessage = "R2T produced empty data segment";
            completePendingTask(taskTag, result);
        }
        char buf[128];
        std::snprintf(buf, sizeof(buf),
            "R2T tag=0x%08x: extracted empty data segment! bufOff=%u",
            taskTag, bufferOffset);
        IscsiLogger::instance()->error("SCSI", buf);
        return;
    }

    const uint32_t lastDataSN = sendDataOutPDUs(taskTag, targetTransferTag,
                                                burstSourcePtr, burstLength,
                                                bufferOffset, initialDataSN,
                                                expStatSN, lunEncoded);

    std::lock_guard<std::mutex> lock(m_taskMutex);
    PendingTask *task = lookupPendingTaskLocked(taskTag);
    if (task) {
        // task->nextDataSN is retained only for diagnostics now — each
        // incoming R2T resets the DataSN window to 0 (see the explanatory
        // block in handleR2T where `initialDataSN = 0`).  We still assign
        // it here so a log-tap on this field shows the count of PDUs the
        // most recent R2T burst actually emitted, which has been useful
        // for diagnosing under-sized FirstBurstLength at targets with
        // unusual advertised windows.
        task->nextDataSN = lastDataSN;
        task->dataOutOffset = bufferOffset + burstLength;
    }
}

void IscsiSession::handleNopIn(const IscsiPdu& pdu) {
    const uint32_t targetTransferTag = pdu.targetTransferTag();
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;

    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "NOP-In TTT=0x%08x", targetTransferTag);
        IscsiLogger::instance()->trace("Session", buf);
    }

    if (targetTransferTag != 0xFFFFFFFF) {
        IscsiPdu nopOutPdu = IscsiPdu::createNopOut();
        nopOutPdu.setTargetTransferTag(targetTransferTag);
        {
            std::lock_guard<std::mutex> lock(m_taskMutex);
            updateWindowFromPduLocked(pdu);
            flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
            assignCmdSNForOutboundPduLocked(nopOutPdu);
            nopOutPdu.setExpStatSN(m_expStatSN);
            queueOrderedTxLocked(nopOutPdu);
        }
        drainOrderedTx();
    } else {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }

    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    if (m_nopInCallback) {
        m_nopInCallback();
    }
}

void IscsiSession::handleReject(const IscsiPdu& pdu) {
    const uint8_t reason = pdu.getReason();
    std::string reasonStr;
    switch (reason) {
    case 0x01: reasonStr = "Reserved"; break;
    case 0x02: reasonStr = "Initiator Error (e.g., invalid opcode)"; break;
    case 0x03: reasonStr = "Logical Unit not accessible"; break;
    default:   reasonStr = "Unknown reject reason"; break;
    }
    IscsiLogger::instance()->warn("Session", "PDU Reject: " + reasonStr);

    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }
    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);
}

void IscsiSession::handleAsyncMessage(const IscsiPdu& pdu) {
    const uint8_t asyncEvent = pdu.getAsyncEvent();
    std::string eventMsg;
    switch (asyncEvent) {
    case 0: eventMsg = "SCSI asynchronous event"; break;
    case 1: eventMsg = "Target requests logout"; break;
    case 2: eventMsg = "Connection lost on another connection in session"; break;
    case 3: eventMsg = "Connection recoverable error"; break;
    case 4: eventMsg = "Target operational parameters renegotiation required"; break;
    default: eventMsg = "Unknown event " + std::to_string(asyncEvent); break;
    }
    IscsiLogger::instance()->warn("Session", "Async: " + eventMsg);

    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }
    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    // ---- Actionable async events ----------------------------------------
    //
    // Event 0: SCSI async event — opaque to the transport; logged for humans
    //           and otherwise ignored (upper SCSI layers handle Unit
    //           Attention through the normal sense-data channel).
    //
    // Event 1: Target requests logout.  RFC 7143 § 11.9.4 gives us a window
    //           (typically Time2Wait/Time2Retain) to drain in-flight tasks
    //           and send our own Logout Request.  We honour it immediately:
    //           fire the upper-layer TargetRequestedLogout callback so UI
    //           can respond, then drive logout() — the session will
    //           transition to LogoutInProgress and the target's eventual
    //           Logout Response will complete the shutdown cleanly rather
    //           than leaving the connection in an ambiguous state that
    //           would otherwise time out under our transport-stall
    //           detector.
    //
    // Event 2: "Connection lost on another connection in session" — in a
    //           multi-connection session this tells us a sibling connection
    //           died.  Our initiator only supports single-connection
    //           sessions today (MaxConnections=1), so this should never
    //           appear; if it does we treat it as a session reconnect
    //           request to be safe.
    //
    // Event 3: Connection-recoverable error.  The target is telling us a
    //           connection-level blip happened but recovery is possible at
    //           ERL>=1.  We bounce the session via the reconnect path —
    //           simpler than implementing SNACK and correct regardless of
    //           which task(s) were affected.
    //
    // Event 4: Target renegotiation required.  The spec's intent is that
    //           the initiator SHOULD send a Text Request to renegotiate.
    //           We don't implement mid-session renegotiation yet; the
    //           safest fallback is to reconnect, which re-runs operational
    //           negotiation as part of fresh login.
    switch (asyncEvent) {
    case 1:
        if (m_targetRequestedLogoutCallback) {
            m_targetRequestedLogoutCallback();
        }
        // Drive our own Logout Request.  logout() is idempotent if we're
        // already in LogoutInProgress or LoggedOut.
        logout();
        break;
    case 2:
    case 3:
    case 4:
        requestSessionReconnect(std::string("async event ") +
                                std::to_string(asyncEvent) + " — " + eventMsg);
        break;
    default:
        break;
    }
}

void IscsiSession::handleTaskMgmtResponse(const IscsiPdu& pdu) {
    const uint8_t response = pdu.getResponse();
    const uint32_t itt = pdu.getTaskTag();
    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;
    struct Terminated {
        std::function<void(ScsiTaskResult)> callback;
        ScsiTaskResult result;
    };
    std::vector<Terminated> terminated;
    TaskMgmtCallback callback;
    bool known = false;
    uint8_t function = 0;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);

        auto it = m_pendingTaskMgmt.find(itt);
        if (it != m_pendingTaskMgmt.end()) {
            known = true;
            PendingTaskMgmt tmf = std::move(it->second);
            m_pendingTaskMgmt.erase(it);
            function = tmf.function;
            callback = std::move(tmf.callback);
            // FUNCTION COMPLETE: the target terminated the affected tasks
            // and sends no response for them (RFC 7143 §11.5.1).  For ABORT
            // TASK, TASK DOES NOT EXIST means the target no longer has it
            // either; a response that already arrived removed it here.
            const bool terminatedAtTarget = response == 0x00
                || (function == TaskManagementFunction::AbortTask && response == 0x01);
            if (terminatedAtTarget) {
                for (uint32_t tag : tmf.affectedTags) {
                    PendingTask* task = lookupPendingTaskLocked(tag);
                    if (!task) {
                        continue;
                    }
                    Terminated t;
                    t.callback = std::move(task->callback);
                    t.result = task->abortingAfterTimeout ? taskTimedOutResult() : taskAbortedResult();
                    terminated.push_back(std::move(t));
                    removePendingTaskLocked(tag);
                }
            }
        }
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }
    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
            "Task management response itt=0x%08x function=%u response=%u%s terminated=%zu",
            itt, function, response, known ? "" : " (unknown request)", terminated.size());
        IscsiLogger::instance()->info("Session", buf);
    }

    // The requester first (the driver is waiting on it), then the tasks.
    if (callback) {
        callback(response);
    }
    decrementPendingTaskCount(m_pendingTaskCount, static_cast<int>(terminated.size()));
    for (auto& t : terminated) {
        if (t.callback) {
            t.callback(t.result);
        }
    }
}

void IscsiSession::handleLogoutResponse(const IscsiPdu& pdu) {
    const uint8_t resp = pdu.getResponse();
    IscsiLogger::instance()->info("Session",
        "Logout response: " + std::to_string(resp));

    std::vector<IscsiPdu> queuedCommandPdus;
    std::vector<DeferredDataOutBurst> deferredBursts;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        updateWindowFromPduLocked(pdu);
        flushQueuedTaskCommandsLocked(queuedCommandPdus, deferredBursts);
    }
    sendQueuedTaskCommands(queuedCommandPdus, deferredBursts);

    setState(SessionState::LoggedOut);
    m_loginInProgress = false;

    if (m_disconnectRequestedCallback) {
        m_disconnectRequestedCallback();
    }
    if (m_logoutCompletedCallback) {
        m_logoutCompletedCallback();
    }
}

void IscsiSession::completePendingTask(uint32_t taskTag, const ScsiTaskResult& result) {
    std::function<void(ScsiTaskResult)> callback;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        PendingTask *task = lookupPendingTaskLocked(taskTag);
        if (!task) {
            return;
        }
        callback = std::move(task->callback);
        removePendingTaskLocked(taskTag);
    }
    decrementPendingTaskCount(m_pendingTaskCount, 1);

    if (callback) {
        callback(result);
    }
}

void IscsiSession::abortAllPendingTasks(const std::string& reason) {
    std::vector<PendingTask> tasks;
    std::vector<TaskMgmtCallback> taskMgmtCallbacks;
    {
        std::lock_guard<std::mutex> lock(m_taskMutex);
        moveAllPendingTasksLocked(tasks);
        m_pendingSendTaskTags.clear();
        // Queued commands point into the tasks' write buffers.
        m_orderedTx.clear();
        for (auto& kv : m_pendingTaskMgmt) {
            if (kv.second.callback) {
                taskMgmtCallbacks.push_back(std::move(kv.second.callback));
            }
        }
        m_pendingTaskMgmt.clear();
    }
    for (auto& cb : taskMgmtCallbacks) {
        cb(kTaskMgmtNoResponse);
    }
    decrementPendingTaskCount(m_pendingTaskCount, static_cast<int>(tasks.size()));

    for (auto& task : tasks) {
        if (task.callback) {
            ScsiTaskResult result;
            result.success = false;
            result.status = 0xFF;
            result.response = 1;
            result.errorMessage = reason;
            task.callback(result);
        }
    }

    if (!tasks.empty()) {
        IscsiLogger::instance()->info("Session",
            "Aborted " + std::to_string(tasks.size()) + " pending tasks on disconnect");
    }
}
