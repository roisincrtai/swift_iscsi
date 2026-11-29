#pragma once

#include "../../shared/iscsi/iscsi_auth.h"
#include "../../shared/iscsi/iscsi_pdu.h"
#include "../../shared/iscsi/iscsi_types.h"

#include <atomic>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct IscsiTargetInfo {
    std::string targetName;
    std::string portalAddress;
    uint16_t portalPort = ISCSI_DEFAULT_PORT;
    std::string portalGroup;
};

struct ScsiTaskResult {
    uint8_t status = 0;
    uint8_t response = 0;
    ByteArray senseData;
    ByteArray dataIn;
    bool success = false;
    std::string errorMessage;
    uint32_t readBytesReceived = 0;
    uint32_t residualCount = 0;
    bool hasResidualCount = false;
    bool underflow = false;
    bool overflow = false;
};

struct AuthCredentials {
    bool chapEnabled = false;
    std::string chapUsername;
    std::string chapSecret;
    bool mutualChapEnabled = false;
    std::string mutualChapUsername;
    std::string mutualChapSecret;
};

class IscsiSession {
public:
    using StateChangedCallback = std::function<void(SessionState)>;
    using LoginSucceededCallback = std::function<void()>;
    using LoginFailedCallback = std::function<void(const std::string&)>;
    using LogoutCompletedCallback = std::function<void()>;
    using ErrorCallback = std::function<void(const std::string&)>;
    using NopInCallback = std::function<void()>;

    using SendPduRequestedCallback = std::function<void(const IscsiPdu&)>;
    using DigestNegotiatedCallback = std::function<void(bool, bool)>;
    using DisconnectRequestedCallback = std::function<void()>;

    // Fired when the target returns a Login Response with status class
    // 0x01 (Redirection) OR when the session layer decides a recoverable
    // connection failure (ERL>=1 digest mismatch, target-requested logout
    // completion, etc.) should be serviced by re-establishing the session.
    //
    // The callback is responsible for tearing down the current transport,
    // updating the target portal address/port if requested (non-empty host
    // implies "switch to this portal"), and then driving a fresh
    // login() through the session's command thread.
    using ReconnectRequestedCallback =
        std::function<void(const std::string& host, uint16_t port)>;

    // Fired when the target sends AsyncEvent == 1 (Target requests logout).
    // The session layer invokes this BEFORE it drives logout() itself so
    // upper layers can take any pre-logout action they need (flushing I/O
    // queues, notifying UI).  The default wiring in SessionContext simply
    // posts logout() to the CMD thread.
    using TargetRequestedLogoutCallback = std::function<void()>;

    explicit IscsiSession();
    ~IscsiSession();

    void setTargetInfo(const IscsiTargetInfo& info);
    IscsiTargetInfo targetInfo() const;
    void setInitiatorName(const std::string& iqn);
    std::string initiatorName() const;
    void setSessionType(SessionType type);
    SessionType sessionType() const;
    void setAuthCredentials(const AuthCredentials& creds);

    uint32_t maxRecvDataSegmentLength() const;
    uint32_t maxBurstLength() const;
    uint32_t firstBurstLength() const;
    int errorRecoveryLevel() const;
    bool initialR2T() const;
    bool immediateData() const;

    void setMaxRecvDataSegmentLength(uint32_t val);
    void setMaxBurstLength(uint32_t val);
    void setFirstBurstLength(uint32_t val);
    void setErrorRecoveryLevel(int val);
    void setInitialR2T(bool val);
    void setImmediateData(bool val);
    void setNopInterval(int seconds);
    void setHeaderDigest(bool enabled);
    void setDataDigest(bool enabled);

    /*
     * RULE 1 zero-copy hook.
     *
     * The IscsiConnection's readPdu calls this on the I/O thread
     * for every Data-In PDU.  Returns the framework-provided IOMD
     * mapping pointer (per-task readTarget + bufferOffset) so the
     * connection can recv() bytes directly into the IOMD — no
     * intermediate ByteArray allocation, no PDU-internal data
     * storage, no memcpy.
     *
     * Returns nullptr if the taskTag is unknown or the (offset, len)
     * range exceeds the task's readTargetSize.  Connection layer
     * treats nullptr as a hard error and tears down the session
     * (Rule 1 forbids any fallback allocation).
     *
     * outRemainingCapacity is set to readTargetSize - bufferOffset.
     */
    uint8_t* lookupReadTargetForDataIn(uint32_t initiatorTaskTag,
                                       uint32_t bufferOffset,
                                       uint32_t dataLen,
                                       uint32_t* outRemainingCapacity);

    void login();
    void logout();
    SessionState state() const;

    /*
     * RULE 1: WRITE payload is passed by NON-OWNING pointer + length
     * directly into the framework IOMD mapping (bridge slotReadPtr).
     * No ByteArray copy; the iSCSI session reads bytes from
     * (writeSource, writeSourceSize) via IscsiPdu::setDataSegmentSource
     * at PDU serialise time.
     *
     * For READ: pass writeSource=nullptr, writeSourceSize=0; the
     * Data-In bytes land directly in (readTarget, readTargetSize)
     * via IscsiConnection's setDataInTargetCallback wiring.
     */
    // Returns the command's initiator task tag (0 if it was not issued),
    // which requestTaskManagement() accepts as the referenced task.
    uint32_t executeScsiCommand(const ByteArray& cdb,
                            const uint8_t* writeSource,
                            uint32_t writeSourceSize,
                            uint32_t expectedDataLen, bool read, bool write,
                            uint64_t lun, std::function<void(ScsiTaskResult)> callback,
                            uint8_t* readTarget = nullptr,
                            uint32_t readTargetSize = 0,
                            int commandTimeoutMs = 0);
    void abortTask(uint32_t taskTag, uint64_t lun);
    void resetLun(uint64_t lun);

    // SCSI task management (RFC 7143 §11.5).  `function` is an iSCSI
    // Task Management Function code (TaskManagementFunction); `refTaskTag`
    // is the task tag for ABORT TASK and ignored otherwise.  The callback
    // receives the Task Management Function Response code (0 = function
    // complete, 1 = task does not exist, 2 = LUN does not exist, 5 =
    // function not supported, 255 = function rejected, ...) or
    // kTaskMgmtNoResponse.  When the function succeeds, the tasks it
    // terminated at the target are completed with TASK ABORTED status
    // after the callback has run.
    using TaskMgmtCallback = std::function<void(uint8_t response)>;
    static constexpr uint8_t kTaskMgmtNoResponse = 0xFE;   // timed out or session lost
    void requestTaskManagement(uint8_t function, uint64_t lun, uint32_t refTaskTag,
                               TaskMgmtCallback callback, int timeoutMs = 10000);
    void abortPendingCommands(const std::string& reason);

    void sendTextRequest(const std::map<std::string, std::string>& params,
                         std::function<void(const ByteArray&)> callback);

    uint16_t tsih() const;
    ByteArray isid() const;
    std::string targetName() const;
    int activeTaskCount() const;

    uint64_t bytesRead() const;
    uint64_t bytesWritten() const;
    uint64_t pdusTransmitted() const;
    uint64_t pdusReceived() const;

    /*
     * Cumulative SCSI command counts by direction.  Incremented once per
     * executeScsiCommand() dispatch — i.e. once per SCSI CDB, never per
     * DataOut chunk or DataIn PDU.  Read by the UI to compute per-second
     * IOPS rates for the aggregate dashboard, mirroring the target-side
     * virtual_disk_store readOperations()/writeOperations() pattern.
     */
    uint64_t readOps() const;
    uint64_t writeOps() const;

    void initNopTimer();
    void shutdownNopTimer();

    void onConnectionStateChanged(ConnectionState state);
    void onPduReceived(const IscsiPdu& pdu);
    void onConnectionError(const std::string& error);

    void setStateChangedCallback(StateChangedCallback callback);
    void setLoginSucceededCallback(LoginSucceededCallback callback);
    void setLoginFailedCallback(LoginFailedCallback callback);
    void setLogoutCompletedCallback(LogoutCompletedCallback callback);
    void setErrorCallback(ErrorCallback callback);
    void setNopInCallback(NopInCallback callback);

    void setSendPduRequestedCallback(SendPduRequestedCallback callback);
    void setDigestNegotiatedCallback(DigestNegotiatedCallback callback);
    void setDisconnectRequestedCallback(DisconnectRequestedCallback callback);
    void setReconnectRequestedCallback(ReconnectRequestedCallback callback);

    // Session recovery: after the connection of a logged-in session is lost,
    // log in again up to maxAttempts times, intervalSec apart (0 disables).
    void setRecoveryPolicy(int maxAttempts, int intervalSec);
    bool isRecovering() const { return m_recovering.load(); }
    int recoveryIntervalSec() const { return m_recoveryIntervalSec; }
    void setTargetRequestedLogoutCallback(TargetRequestedLogoutCallback callback);

    // RFC 3720/7143 "TargetAddress" key format: host[:port][,portal_group_tag]
    // Returns true on successful parse.  IPv6 literals may be bracketed as
    // [addr]:port.  The portal group tag, if present, is ignored by the
    // initiator (we don't implement target portal groups distinctly).
    static bool parseTargetAddress(const std::string& value,
                                   std::string& outHost,
                                   uint16_t& outPort);

private:
    static constexpr uint32_t kPendingTaskSlotCount = 1024;
    static constexpr uint32_t kPendingTaskTagMarker = 0x80000000U;
    static constexpr uint16_t kPendingTaskGenerationMax = 0x7FFF;

    struct PendingTask {
        IscsiPdu originalPdu;
        /*
         * RULE 1: NO data payload buffers in PendingTask.
         *
         * For READ:  the framework IOMD mapping is published via
         *            (readTarget, readTargetSize); IscsiConnection
         *            recv()s Data-In bytes directly into it.
         * For WRITE: the framework IOMD mapping is published via
         *            (writeSource, writeSourceSize); the PDU send
         *            path reads bytes from there directly via
         *            IscsiPdu::setDataSegmentSource — no copy.
         *
         * Both pointers are NON-OWNING.  The bridge holds the slot
         * mapping retain (acquireSlotMapping) for the lifetime of
         * the task; we just reference it.
         */
        const uint8_t* writeSource = nullptr;
        uint32_t       writeSourceSize = 0;
        uint32_t dataOutOffset = 0;
        uint32_t nextDataSN = 0;
        uint32_t nextExpectedR2TSN = 0;
        uint32_t nextExpectedDataInSN = 0;
        bool hasDeadline = false;
        std::chrono::steady_clock::time_point deadline;
        uint64_t lunEncoded = 0;
        std::function<void(ScsiTaskResult)> callback;
        uint8_t* readTarget = nullptr;
        uint32_t readTargetSize = 0;
        uint32_t readBytesReceived = 0;
        // Set when the command PDU is stamped and queued for sending.
        bool sent = false;
        uint32_t cmdSN = 0;
        // The local deadline passed and an ABORT TASK is outstanding; the
        // task completes (as timed out) when the target answers or after
        // a short grace period.
        bool abortingAfterTimeout = false;
        uint32_t timeoutMs = 0;
    };

    struct PendingTaskMgmt {
        uint8_t function = 0;
        uint32_t refTaskTag = 0;
        std::vector<uint32_t> affectedTags;     // terminated if the function succeeds
        TaskMgmtCallback callback;
        std::chrono::steady_clock::time_point deadline;
    };

    struct PendingTaskSlot {
        bool active = false;
        uint16_t generation = 0;
        PendingTask task;
    };

    struct DeferredDataOutBurst {
        uint32_t taskTag = 0;
        uint32_t targetTransferTag = 0xFFFFFFFF;
        /*
         * RULE 1: NO data buffer in DeferredDataOutBurst.
         *
         * The burst is a (offset, length) reference into the
         * task's writeSource (the framework IOMD mapping).  The
         * sendDataOutPDUs path reads bytes from
         * task->writeSource + sourceOffset, [length] at PDU
         * serialise time via setDataSegmentSource — no copy.
         */
        uint32_t sourceOffset = 0;
        uint32_t length = 0;
        uint32_t bufferOffset = 0;
        uint32_t initialDataSN = 0;
        uint32_t expStatSN = 0;
        uint64_t lun = 0;
    };

    mutable std::mutex m_mutex;
    mutable std::mutex m_taskMutex;

    IscsiTargetInfo m_targetInfo;
    std::string m_initiatorName;
    SessionType m_sessionType;
    std::atomic<int> m_state;
    AuthCredentials m_authCreds;
    IscsiChapAuth m_chapAuth;
    // Mutual CHAP: our challenge to the target, kept to verify its answer.
    uint8_t m_mutualChapIdentifier = 0;
    ByteArray m_mutualChapChallenge;

    ByteArray m_isid;
    uint16_t m_tsih;
    uint16_t m_cid;
    uint32_t m_cmdSN;
    uint32_t m_expStatSN;
    uint32_t m_maxCmdSN;
    uint32_t m_maxRecvDataSegmentLength;
    uint32_t m_maxSendDataSegmentLength;
    uint32_t m_maxBurstLength;
    uint32_t m_firstBurstLength;
    int m_errorRecoveryLevel;
    bool m_initialR2T;
    bool m_immediateData;
    bool m_dataPDUInOrder;
    bool m_dataSequenceInOrder;
    int m_defaultTime2Wait;
    int m_defaultTime2Retain;
    bool m_headerDigest;
    bool m_dataDigest;
    int m_nopInterval;

    LoginStage m_currentLoginStage;
    bool m_loginInProgress;
    int m_recoveryMaxAttempts = 0;
    int m_recoveryIntervalSec = 5;
    int m_recoveryAttemptsLeft = 0;
    std::atomic<bool> m_recovering{false};

    std::atomic<uint32_t> m_nextTaskTag;
    uint32_t m_nextPendingTaskSlot;
    std::array<PendingTaskSlot, kPendingTaskSlotCount> m_pendingTaskSlots;
    std::deque<uint32_t> m_pendingSendTaskTags;
    // Outbound PDUs that carry a CmdSN, in the order the CmdSN was assigned.
    // Pushed under m_taskMutex in the same critical section that assigns the
    // CmdSN; sent only by drainOrderedTx(), one thread at a time.  The order
    // on the wire therefore always equals the CmdSN order, whichever thread
    // (bridge, I/O, NOP timer) produced the PDU.
    std::deque<IscsiPdu> m_orderedTx;      // guarded by m_taskMutex
    std::map<uint32_t, PendingTaskMgmt> m_pendingTaskMgmt;   // by TMF ITT; guarded by m_taskMutex
    std::mutex m_orderedTxSendMutex;       // one sender at a time
    std::atomic<int> m_pendingTaskCount;

    std::thread m_nopThread;
    std::mutex m_nopMutex;
    std::condition_variable m_nopCv;
    bool m_nopRunning;
    std::thread m_timeoutThread;
    std::mutex m_timeoutMutex;
    std::condition_variable m_timeoutCv;
    bool m_timeoutRunning;

    std::function<void(const ByteArray&)> m_textCallback;

    StateChangedCallback m_stateChangedCallback;
    LoginSucceededCallback m_loginSucceededCallback;
    LoginFailedCallback m_loginFailedCallback;
    LogoutCompletedCallback m_logoutCompletedCallback;
    ErrorCallback m_errorCallback;
    NopInCallback m_nopInCallback;

    SendPduRequestedCallback m_sendPduRequestedCallback;
    DigestNegotiatedCallback m_digestNegotiatedCallback;
    DisconnectRequestedCallback m_disconnectRequestedCallback;
    ReconnectRequestedCallback m_reconnectRequestedCallback;
    TargetRequestedLogoutCallback m_targetRequestedLogoutCallback;

    std::atomic<uint64_t> m_bytesRead;
    std::atomic<uint64_t> m_bytesWritten;
    std::atomic<uint64_t> m_pdusTransmitted;
    std::atomic<uint64_t> m_pdusReceived;
    std::atomic<uint64_t> m_readOps;    // incremented once per READ SCSI command dispatch
    std::atomic<uint64_t> m_writeOps;   // incremented once per WRITE SCSI command dispatch
    std::atomic<uint64_t> m_lastIoProgressTickMs;
    std::atomic<bool> m_transportStallDisconnectIssued;

    void setState(SessionState state);
    void notePduTransmitted();
    void notePduReceived();
    uint32_t nextTaskTag();
    uint32_t nextCmdSN();
    uint32_t assignCmdSNForOutboundPduLocked(IscsiPdu& pdu);
    bool cmdSnWindowOpenLocked() const;
    bool scheduleTaskCommandLocked(uint32_t taskTag,
                                   IscsiPdu& commandPdu,
                                   DeferredDataOutBurst* deferredBurst);
    bool buildTaskCommandLocked(uint32_t taskTag,
                                IscsiPdu& commandPdu,
                                DeferredDataOutBurst* deferredBurst);
    void queueOrderedTxLocked(const IscsiPdu& pdu);
    IscsiPdu buildTaskMgmtPduLocked(uint8_t function, uint64_t lunEncoded, uint32_t refTaskTag,
                                    uint32_t refCmdSN, uint32_t* ittOut);
    bool unqueuePendingSendLocked(uint32_t taskTag);
    static ScsiTaskResult taskAbortedResult();
    static ScsiTaskResult taskTimedOutResult();
    void drainOrderedTx();
    void flushQueuedTaskCommandsLocked(std::vector<IscsiPdu>& queuedCommandPdus,
                                       std::vector<DeferredDataOutBurst>& deferredBursts);
    void sendQueuedTaskCommands(const std::vector<IscsiPdu>& queuedCommandPdus,
                                const std::vector<DeferredDataOutBurst>& deferredBursts);
    void updateWindowFromPduLocked(const IscsiPdu& pdu);
    bool reservePendingTaskSlotLocked(uint32_t* taskTag, PendingTask** task);
    PendingTask* lookupPendingTaskLocked(uint32_t taskTag);
    bool removePendingTaskLocked(uint32_t taskTag);
    void moveAllPendingTasksLocked(std::vector<PendingTask>& tasks);
    void generateISID();

    static uint64_t encodeLunSAM2(uint64_t flatLun);

    void processLoginResponse(const IscsiPdu& pdu);
    void sendLoginRequest();
    void sendSecurityNegotiation();
    void sendOperationalNegotiation();
    void failLogin(const std::string& reason);
    void processChapChallenge(const std::map<std::string, std::string>& params);

    std::map<std::string, std::string> buildOperationalParams() const;
    void applyNegotiatedParams(const std::map<std::string, std::string>& params);

    void handleScsiResponse(const IscsiPdu& pdu);
    void handleDataIn(const IscsiPdu& pdu);
    void handleR2T(const IscsiPdu& pdu);
    /*
     * RULE 1: data is passed as a non-owning pointer + length into
     * the framework IOMD mapping (task->writeSource + sourceOffset).
     * Data-Out PDUs reference the bytes via setDataSegmentSource and
     * the connection sends them directly from sourcePtr.  No copy.
     */
    uint32_t sendDataOutPDUs(uint32_t taskTag, uint32_t targetTransferTag,
                             const uint8_t* sourcePtr, uint32_t length,
                             uint32_t bufferOffset,
                             uint32_t initialDataSN, uint32_t expStatSN, uint64_t lun);
    void handleNopIn(const IscsiPdu& pdu);
    void handleReject(const IscsiPdu& pdu);
    void handleAsyncMessage(const IscsiPdu& pdu);
    void handleTaskMgmtResponse(const IscsiPdu& pdu);
    void handleLogoutResponse(const IscsiPdu& pdu);

    // Common path for anything that should trigger a session-level
    // reconnect (digest mismatch at ERL>=1, connection reset at ERL>=2
    // after an R2T gap, etc.).  Moves pending tasks to the abort path,
    // resets login bookkeeping, and fires m_reconnectRequestedCallback if
    // it's wired; otherwise falls back to m_disconnectRequestedCallback so
    // old embedders that don't know about reconnect still see a clean
    // disconnect rather than a hang.
    void requestSessionReconnect(const std::string& reason,
                                 const std::string& redirectHost = "",
                                 uint16_t redirectPort = 0);

    void completePendingTask(uint32_t taskTag, const ScsiTaskResult& result);
    void abortAllPendingTasks(const std::string& reason);
    void initTimeoutMonitor();
    void shutdownTimeoutMonitor();
    void processCommandTimeouts();
};
