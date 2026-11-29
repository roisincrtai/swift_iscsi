#include "initiator_bridge.h"

#include "../config/config_manager.h"
#include "../iscsi/iscsi_initiator.h"
#include "../iscsi/iscsi_session_context.h"
#include "iscsi/iscsi_logger.h"
#include "scsi/scsi_command.h"

#ifdef __APPLE__
#include "../driver_loader/macos/dext_bridge.h"
#endif

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <exception>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

std::string discoveredTargetKey(const IscsiTargetInfo& info) {
    return info.targetName + "|" + info.portalAddress + "|" + std::to_string(info.portalPort);
}

struct InitiatorRuntime {
    ConfigManager config;
    std::mutex lock;
    std::condition_variable cv;
    IscsiInitiator initiator;

    std::vector<IscsiTargetInfo> discoveredTargets;
    std::string lastError;

    bool discoverDone = false;
    bool discoverSuccess = false;

    bool loginWait = false;
    bool loginSuccess = false;
    std::string loginTarget;

#ifdef __APPLE__
    uint32_t nextDextTargetId = 0;
    std::unordered_map<std::string, uint32_t> dextTargetIds;
#endif

    InitiatorRuntime() {
        config.load();
        InitiatorSettings settings = config.settings();
        initiator.setInitiatorName(settings.initiatorName);
        initiator.setRecoveryPolicy(settings.maxRetries, settings.retryInterval);

        // Restore persisted discovery results into the runtime list so Swift UI
        // can show previously discovered targets immediately on startup.
        {
            std::unordered_set<std::string> seen;
            const std::vector<DiscoveryPortal> portals = config.discoveryPortals();
            for (const auto& portal : portals) {
                for (const auto& target : portal.targets) {
                    const std::string key = discoveredTargetKey(target);
                    if (seen.insert(key).second) {
                        discoveredTargets.push_back(target);
                    }
                }
            }
        }

        initiator.setTargetsDiscoveredCallback([this](const std::vector<IscsiTargetInfo>& targets) {
            std::lock_guard<std::mutex> guard(lock);
            discoveredTargets = targets;
            discoverSuccess = true;
            discoverDone = true;
            lastError.clear();
            cv.notify_all();
        });

        initiator.setDiscoveryFailedCallback([this](const std::string& error) {
            std::lock_guard<std::mutex> guard(lock);
            discoverSuccess = false;
            discoverDone = true;
            lastError = error;
            cv.notify_all();
        });

        initiator.setSessionStateChangedCallback([this](IscsiSession* session, SessionState state) {
            if (!session) {
                return;
            }

            std::lock_guard<std::mutex> guard(lock);
            if (!loginWait) {
                return;
            }

            if (session->targetName() != loginTarget) {
                return;
            }

            if (state == SessionState::LoggedIn) {
                loginSuccess = true;
                loginWait = false;
                lastError.clear();
                cv.notify_all();
                return;
            }

            if (state == SessionState::Failed || state == SessionState::LoggedOut) {
                loginSuccess = false;
                loginWait = false;
                if (lastError.empty()) {
                    lastError = "Login failed";
                }
                cv.notify_all();
            }
        });

        initiator.setSessionLoginFailedCallback([this](IscsiSession* session, const std::string& reason) {
            std::lock_guard<std::mutex> guard(lock);
            if (loginWait && session && session->targetName() == loginTarget) {
                lastError = reason;     // reported when the session goes LoggedOut
            }
        });

        initiator.setSessionRemovedCallback([this](const std::string&) {
            std::lock_guard<std::mutex> guard(lock);
            cv.notify_all();
        });
    }

    ~InitiatorRuntime() {
        // Make teardown deterministic: stop discovery/session callbacks first,
        // then drop all sessions/bridges before the runtime object is destroyed.
        initiator.cancelDiscovery();
        initiator.setTargetsDiscoveredCallback({});
        initiator.setDiscoveryFailedCallback({});
        initiator.setSessionStateChangedCallback({});
        initiator.setSessionRemovedCallback({});

#ifdef __APPLE__
        std::string ignoredError;
        cleanupForDriverUninstall(&ignoredError);
#else
        const std::vector<IscsiSession*> activeSessions = initiator.sessions();
        for (IscsiSession* session : activeSessions) {
            if (!session) {
                continue;
            }
            initiator.logoutSession(session);
            initiator.removeSession(session);
        }
#endif
    }

#ifdef __APPLE__
    bool runScsiCommandSync(IscsiSession* session,
                            const ByteArray& cdb,
                            uint32_t expectedDataLen,
                            bool read,
                            bool write,
                            uint64_t lun,
                            int timeoutMs,
                            ScsiTaskResult* outResult,
                            std::string* outError) {
        if (!session) {
            if (outError) {
                *outError = "Invalid session";
            }
            return false;
        }

        // The session-level command timeout is scanned at ~200 ms granularity
        // by processCommandTimeouts and always delivers a callback — but the
        // callback may arrive AFTER our CV wait times out if the two expire
        // near-simultaneously.  We therefore:
        //   1. Put the shared state on the heap behind a shared_ptr captured
        //      by value by the callback, so a late callback cannot dereference
        //      a destroyed stack frame.
        //   2. Wait slightly longer than the session timeout in the CV so the
        //      session has a chance to deliver the timeout callback before we
        //      give up, which keeps outResult populated with the true result.
        struct Shared {
            std::mutex mutex;
            std::condition_variable cv;
            bool done = false;
            ScsiTaskResult result;
            /*
             * RULE 1 — runScsiCommandSync is the bridge-internal
             * synchronous path used for INQUIRY / READ CAPACITY /
             * REPORT LUNS at session bring-up.  These small responses
             * are NOT framework IOMD-backed (no DEXT slot is involved),
             * so the bridge owns this scratch buffer.  The session
             * recv()s Data-In bytes directly into `readBuffer.data()`
             * via setDataInTargetCallback — still zero-copy from the
             * iSCSI layer's perspective; the bridge layer owns the
             * destination, not the iSCSI session.
             */
            ByteArray readBuffer;
        };
        auto shared = std::make_shared<Shared>();
        if (read && expectedDataLen > 0) {
            shared->readBuffer.resize(expectedDataLen);
        }

        const int sessionTimeoutMs = timeoutMs <= 0 ? 15000 : timeoutMs;
        const int waitTimeoutMs = sessionTimeoutMs + 2000;

        uint8_t* readTarget = shared->readBuffer.empty()
            ? nullptr
            : reinterpret_cast<uint8_t*>(shared->readBuffer.data());
        const uint32_t readTargetSize = static_cast<uint32_t>(shared->readBuffer.size());

        session->executeScsiCommand(cdb,
                                    /*writeSource*/ nullptr,
                                    /*writeSourceSize*/ 0,
                                    expectedDataLen, read, write, lun,
            [shared](ScsiTaskResult callbackResult) {
                {
                    std::lock_guard<std::mutex> lock(shared->mutex);
                    /*
                     * Synthesize result.dataIn from the bridge-owned
                     * readBuffer (truncated to the count of bytes the
                     * session actually delivered) so existing callers
                     * — parseInquiryData, parseReadCapacity{10,16},
                     * logScsiResponseDetails decoders — keep working
                     * unchanged.  This copy lives entirely in the
                     * bridge layer; iSCSI session does no allocation.
                     */
                    if (callbackResult.success && callbackResult.readBytesReceived > 0) {
                        const uint32_t n = std::min(callbackResult.readBytesReceived,
                                                    static_cast<uint32_t>(shared->readBuffer.size()));
                        callbackResult.dataIn.assign(shared->readBuffer.begin(),
                                                     shared->readBuffer.begin() + n);
                    }
                    shared->result = std::move(callbackResult);
                    shared->done = true;
                }
                shared->cv.notify_one();
            },
            readTarget,
            readTargetSize,
            sessionTimeoutMs);

        std::unique_lock<std::mutex> lock(shared->mutex);
        const bool completed = shared->cv.wait_for(
            lock,
            std::chrono::milliseconds(waitTimeoutMs),
            [&shared]() { return shared->done; }
        );

        if (!completed) {
            // Session didn't deliver even past its own timeout + grace.  The
            // shared state lives on until the late callback releases its
            // shared_ptr reference, so no UAF regardless.
            if (outError) {
                *outError = "SCSI command timed out";
            }
            return false;
        }

        if (outResult) {
            *outResult = shared->result;
        }

        if (!shared->result.success) {
            if (outError) {
                if (!shared->result.errorMessage.empty()) {
                    *outError = shared->result.errorMessage;
                } else if (!shared->result.senseData.empty()) {
                    *outError = ScsiCommand::parseSenseData(shared->result.senseData);
                } else {
                    *outError = "SCSI command failed";
                }
            }
            return false;
        }

        return true;
    }

    bool probeRemoteLun0(IscsiSession* session,
                         InquiryData* outInquiry,
                         CapacityData* outCapacity,
                         std::string* outError) {
        if (!session) {
            if (outError) {
                *outError = "Invalid session";
            }
            return false;
        }

        ScsiTaskResult inquiryResult;
        if (!runScsiCommandSync(session,
                                ScsiCommand::inquiry(96),
                                96,
                                true,
                                false,
                                0,
                                10000,
                                &inquiryResult,
                                outError)) {
            return false;
        }

        InquiryData inquiry = ScsiCommand::parseInquiryData(inquiryResult.dataIn);

        ScsiTaskResult capacityResult;
        CapacityData capacity{};
        bool capacityOk = runScsiCommandSync(session,
                                             ScsiCommand::readCapacity16(32),
                                             32,
                                             true,
                                             false,
                                             0,
                                             10000,
                                             &capacityResult,
                                             outError);
        if (capacityOk) {
            capacity = ScsiCommand::parseReadCapacity16(capacityResult.dataIn);
        }

        if (!capacityOk || capacity.totalBlocks == 0 || capacity.blockSize == 0) {
            capacityOk = runScsiCommandSync(session,
                                            ScsiCommand::readCapacity10(),
                                            8,
                                            true,
                                            false,
                                            0,
                                            10000,
                                            &capacityResult,
                                            outError);
            if (capacityOk) {
                capacity = ScsiCommand::parseReadCapacity10(capacityResult.dataIn);
            }
        }

        if (!capacityOk || capacity.totalBlocks == 0 || capacity.blockSize == 0) {
            if (outError && outError->empty()) {
                *outError = "Failed to probe remote capacity";
            }
            return false;
        }

        if (outInquiry) {
            *outInquiry = inquiry;
        }
        if (outCapacity) {
            *outCapacity = capacity;
        }
        return true;
    }

    // NOTE on locking: dextTargetIds + nextDextTargetId are only mutated from
    // the Swift-facing C ABI entry points, which the UI serialises de facto.
    // We still take runtime->lock around each map read/write so that two
    // entry points racing on different targets can't corrupt the map, and so
    // a later reader on a background thread sees a consistent value.  We
    // deliberately release the lock across the long-running DEXT mach calls
    // (connectToDriver / createTarget / disconnectFromDriver) so an unrelated
    // entry point is not blocked behind kernel IPC.
    bool ensureDextBridgeForTarget(const std::string& targetName,
                                   IscsiSession* session,
                                   std::string* outError) {
        SessionContext* ctx = initiator.sessionContextForTarget(targetName);
        if (!ctx) {
            if (outError) {
                *outError = "Session context not found";
            }
            return false;
        }

        if (ctx->dextBridge()) {
            return true;
        }

        std::unique_ptr<DextBridge> bridge = std::make_unique<DextBridge>();
        if (!bridge->connectToDriver()) {
            if (outError) {
                const std::string cached = bridge->lastError();
                *outError = cached.empty() ? "DEXT HBA not loaded" : cached;
            }
            return false;
        }

        InquiryData inquiry{};
        CapacityData capacity{};
        std::string probeError;
        if (!probeRemoteLun0(session, &inquiry, &capacity, &probeError)) {
            bridge->disconnectFromDriver();
            if (outError) {
                *outError = probeError.empty() ? "Remote LUN probe failed" : probeError;
            }
            return false;
        }

        const std::string vendor = inquiry.vendorIdentification.substr(0, 8);
        const std::string product = inquiry.productIdentification.substr(0, 16);
        const uint8_t deviceType = inquiry.peripheralDeviceType;

        // Round-robin over the driver's target IDs: never the controller's
        // own SCSI ID (the framework refuses it), never one still in use,
        // and not the one just freed (its teardown may still be running).
        uint32_t targetId = 0;
        {
            std::lock_guard<std::mutex> guard(lock);
            bool found = false;
            for (uint32_t step = 0; step < kCetusISCSIDextMaxTargets; step++) {
                uint32_t candidate = nextDextTargetId % kCetusISCSIDextMaxTargets;
                nextDextTargetId = (candidate + 1) % kCetusISCSIDextMaxTargets;
                if (candidate == kCetusISCSIDextInitiatorID) continue;
                bool inUse = false;
                for (const auto& kv : dextTargetIds) {
                    if (kv.second == candidate) { inUse = true; break; }
                }
                if (inUse) continue;
                targetId = candidate;
                found = true;
                break;
            }
            if (!found) {
                if (outError) *outError = "No free target ID in the virtual HBA";
                return false;
            }
        }

        /*
         * targetName is the remote target's IQN (iSCSI Qualified Name).
         * We forward it so the DEXT can stamp it into the per-target
         * "iSCSI Qualified Name" IORegistry key — purely introspective,
         * matching ref/iSCSIInitiator behaviour.
         */
        if (!bridge->createTarget(targetId,
                                  targetName,
                                  vendor,
                                  product,
                                  capacity.totalBlocks,
                                  capacity.blockSize,
                                  deviceType,
                                  0,
                                  0)) {
            bridge->disconnectFromDriver();
            if (outError) {
                *outError = "Failed to create DEXT target";
            }
            return false;
        }

        ctx->setDextBridge(bridge.release());
        {
            std::lock_guard<std::mutex> guard(lock);
            dextTargetIds[targetName] = targetId;
        }
        return true;
    }

    void detachDextBridgeForTarget(const std::string& targetName) {
        SessionContext* ctx = initiator.sessionContextForTarget(targetName);
        if (ctx) {
            // removeDextBridge is allowed to block on kernel IPC while draining
            // inflight tasks, so we must not hold runtime->lock across it.
            ctx->removeDextBridge();
        }
        {
            std::lock_guard<std::mutex> guard(lock);
            dextTargetIds.erase(targetName);
        }
    }

    void cleanupForDriverUninstall(std::string* outError) {
        initiator.cancelDiscovery();

        std::vector<std::string> targetNames;
        {
            std::lock_guard<std::mutex> guard(lock);
            discoverDone = true;
            discoverSuccess = false;
            loginWait = false;
            loginSuccess = false;
            loginTarget.clear();
            lastError.clear();
            cv.notify_all();

            // Snapshot target names under the lock so we can release it
            // before any of the long-running teardown work below.
            targetNames.reserve(dextTargetIds.size() + initiator.sessions().size());
            for (const auto& entry : dextTargetIds) {
                targetNames.push_back(entry.first);
            }
        }

        const std::vector<IscsiSession*> activeSessions = initiator.sessions();
        for (IscsiSession* session : activeSessions) {
            if (session) {
                const std::string targetName = session->targetName();
                if (std::find(targetNames.begin(), targetNames.end(), targetName) == targetNames.end()) {
                    targetNames.push_back(targetName);
                }
            }
        }

        for (const std::string& targetName : targetNames) {
            IscsiSession* session = initiator.sessionForTarget(targetName);
            if (!session) {
                continue;
            }
            session->abortPendingCommands("I/O aborted: driver uninstall requested");
        }

        for (const std::string& targetName : targetNames) {
            detachDextBridgeForTarget(targetName);
        }

        for (const std::string& targetName : targetNames) {
            IscsiSession* session = initiator.sessionForTarget(targetName);
            if (!session) {
                continue;
            }
            initiator.logoutSession(session);
            initiator.removeSession(session);
        }

        {
            std::lock_guard<std::mutex> guard(lock);
            dextTargetIds.clear();
        }

        if (outError) {
            outError->clear();
        }
    }
#endif
};

static const char* sessionStateToCString(SessionState state) {
    switch (state) {
    case SessionState::LoggedOut:
        return "LoggedOut";
    case SessionState::LoginInProgress:
        return "LoginInProgress";
    case SessionState::LoggedIn:
        return "LoggedIn";
    case SessionState::LogoutInProgress:
        return "LogoutInProgress";
    case SessionState::Failed:
        return "Failed";
    default:
        return "Unknown";
    }
}

static void copyToBuffer(const std::string& src, char* buf, int bufLen) {
    if (!buf || bufLen <= 0) {
        return;
    }

    const size_t maxCopy = static_cast<size_t>(bufLen - 1);
    const size_t n = std::min(src.size(), maxCopy);
    if (n > 0) {
        std::memcpy(buf, src.data(), n);
    }
    buf[n] = '\0';
}

static std::string safeString(const char* s) {
    if (!s) {
        return std::string();
    }
    return std::string(s);
}

static AuthCredentials buildAuth(bool chapEnabled,
                                 const char* chapUser,
                                 const char* chapSecret,
                                 bool mutualChapEnabled,
                                 const char* mutualUser,
                                 const char* mutualSecret) {
    AuthCredentials creds;
    creds.chapEnabled = chapEnabled;
    creds.chapUsername = safeString(chapUser);
    creds.chapSecret = safeString(chapSecret);
    creds.mutualChapEnabled = mutualChapEnabled;
    creds.mutualChapUsername = safeString(mutualUser);
    creds.mutualChapSecret = safeString(mutualSecret);
    return creds;
}

static void applySessionSettings(IscsiSession* session, const InitiatorSettings& settings) {
    if (!session) {
        return;
    }

    session->setMaxRecvDataSegmentLength(settings.maxRecvDataSegmentLength);
    session->setMaxBurstLength(settings.maxBurstLength);
    session->setFirstBurstLength(settings.firstBurstLength);
    session->setErrorRecoveryLevel(settings.errorRecoveryLevel);
    session->setInitialR2T(settings.initialR2T);
    session->setImmediateData(settings.immediateData);
    session->setNopInterval(settings.nopInterval);
    session->setHeaderDigest(settings.headerDigest);
    session->setDataDigest(settings.dataDigest);
}

} // namespace

extern "C" void* cetusiscsi_initiator_runtime_create(void) {
    try {
        return new InitiatorRuntime();
    } catch (...) {
        return nullptr;
    }
}

extern "C" void cetusiscsi_initiator_runtime_destroy(void* handle) {
    if (!handle) {
        return;
    }
    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    delete runtime;
}

extern "C" bool cetusiscsi_initiator_set_initiator_name(void* handle, const char* iqn) {
    if (!handle || !iqn || iqn[0] == '\0') {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    runtime->initiator.setInitiatorName(iqn);

    InitiatorSettings s = runtime->config.settings();
    s.initiatorName = iqn;
    runtime->config.setSettings(s);
    runtime->config.save();

    return true;
}

extern "C" bool cetusiscsi_initiator_get_initiator_name(void* handle, char* iqn_buf, int iqn_buf_len) {
    if (!handle || !iqn_buf || iqn_buf_len <= 0) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    copyToBuffer(runtime->initiator.initiatorName(), iqn_buf, iqn_buf_len);
    return true;
}

extern "C" bool cetusiscsi_initiator_get_settings(void* handle,
                                                 char* iqn_buf,
                                                 int iqn_buf_len,
                                                 uint32_t* max_recv_data_segment_length,
                                                 uint32_t* max_burst_length,
                                                 uint32_t* first_burst_length,
                                                 int* error_recovery_level,
                                                 bool* header_digest,
                                                 bool* data_digest,
                                                 int* nop_interval,
                                                 int* login_timeout,
                                                 bool* immediate_data,
                                                 bool* initial_r2t,
                                                 int* max_retries,
                                                 int* retry_interval) {
    if (!handle) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    const InitiatorSettings settings = runtime->config.settings();

    copyToBuffer(settings.initiatorName, iqn_buf, iqn_buf_len);
    if (max_recv_data_segment_length) {
        *max_recv_data_segment_length = settings.maxRecvDataSegmentLength;
    }
    if (max_burst_length) {
        *max_burst_length = settings.maxBurstLength;
    }
    if (first_burst_length) {
        *first_burst_length = settings.firstBurstLength;
    }
    if (error_recovery_level) {
        *error_recovery_level = settings.errorRecoveryLevel;
    }
    if (header_digest) {
        *header_digest = settings.headerDigest;
    }
    if (data_digest) {
        *data_digest = settings.dataDigest;
    }
    if (nop_interval) {
        *nop_interval = settings.nopInterval;
    }
    if (login_timeout) {
        *login_timeout = settings.loginTimeout;
    }
    if (immediate_data) {
        *immediate_data = settings.immediateData;
    }
    if (initial_r2t) {
        *initial_r2t = settings.initialR2T;
    }
    if (max_retries) {
        *max_retries = settings.maxRetries;
    }
    if (retry_interval) {
        *retry_interval = settings.retryInterval;
    }

    return true;
}

extern "C" bool cetusiscsi_initiator_set_settings(void* handle,
                                                 const char* iqn,
                                                 uint32_t max_recv_data_segment_length,
                                                 uint32_t max_burst_length,
                                                 uint32_t first_burst_length,
                                                 int error_recovery_level,
                                                 bool header_digest,
                                                 bool data_digest,
                                                 int nop_interval,
                                                 int login_timeout,
                                                 bool immediate_data,
                                                 bool initial_r2t,
                                                 int max_retries,
                                                 int retry_interval) {
    if (!handle) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    InitiatorSettings settings = runtime->config.settings();

    const std::string requestedIQN = safeString(iqn);
    if (!requestedIQN.empty()) {
        settings.initiatorName = requestedIQN;
        runtime->initiator.setInitiatorName(requestedIQN);
    }

    settings.maxRecvDataSegmentLength = std::max<uint32_t>(512, max_recv_data_segment_length);
    settings.maxBurstLength = std::max<uint32_t>(512, max_burst_length);
    settings.firstBurstLength = std::max<uint32_t>(512, first_burst_length);
    settings.errorRecoveryLevel = std::max(0, std::min(error_recovery_level, 2));
    settings.headerDigest = header_digest;
    settings.dataDigest = data_digest;
    settings.nopInterval = std::max(0, nop_interval);
    settings.loginTimeout = std::max(1, login_timeout);
    settings.immediateData = immediate_data;
    settings.initialR2T = initial_r2t;
    settings.maxRetries = std::max(0, max_retries);
    settings.retryInterval = std::max(1, retry_interval);

    runtime->config.setSettings(settings);
    runtime->config.save();
    runtime->initiator.setRecoveryPolicy(settings.maxRetries, settings.retryInterval);
    return true;
}

extern "C" bool cetusiscsi_initiator_discover_targets(void* handle,
                                                     const char* host,
                                                     uint16_t port,
                                                     int timeout_ms,
                                                     bool chap_enabled,
                                                     const char* chap_username,
                                                     const char* chap_secret,
                                                     bool mutual_chap_enabled,
                                                     const char* mutual_chap_username,
                                                     const char* mutual_chap_secret) {
    if (!handle || !host || host[0] == '\0') {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->discoverDone = false;
        runtime->discoverSuccess = false;
        runtime->lastError.clear();
    }

    const AuthCredentials creds = buildAuth(chap_enabled,
                                            chap_username,
                                            chap_secret,
                                            mutual_chap_enabled,
                                            mutual_chap_username,
                                            mutual_chap_secret);

    const int waitMs = (timeout_ms <= 0) ? 30000 : timeout_ms;
    const uint16_t discoveryPort = (port == 0 ? ISCSI_DEFAULT_PORT : port);
    runtime->initiator.setDiscoveryTimeoutMs(waitMs);
    runtime->initiator.discoverTargets(host, discoveryPort, creds);

    std::unique_lock<std::mutex> lock(runtime->lock);
    const bool completed = runtime->cv.wait_for(lock,
                                                std::chrono::milliseconds(waitMs),
                                                [&runtime]() {
                                                    return runtime->discoverDone;
                                                });
    if (!completed) {
        runtime->lastError = "Discovery timed out";
        return false;
    }

    const bool success = runtime->discoverSuccess;
    const std::vector<IscsiTargetInfo> discovered = runtime->discoveredTargets;
    lock.unlock();

    if (success) {
        runtime->config.saveDiscoveryResult(host, discoveryPort, discovered);
        runtime->config.save();
    }

    return success;
}

extern "C" int cetusiscsi_initiator_get_discovered_target_count(void* handle) {
    if (!handle) {
        return 0;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    return static_cast<int>(runtime->discoveredTargets.size());
}

extern "C" bool cetusiscsi_initiator_get_discovered_target_info(void* handle,
                                                               int index,
                                                               char* target_name_buf,
                                                               int target_name_buf_len,
                                                               char* portal_address_buf,
                                                               int portal_address_buf_len,
                                                               uint16_t* portal_port,
                                                               char* portal_group_buf,
                                                               int portal_group_buf_len) {
    if (!handle || index < 0) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);

    const size_t idx = static_cast<size_t>(index);
    if (idx >= runtime->discoveredTargets.size()) {
        return false;
    }

    const IscsiTargetInfo& info = runtime->discoveredTargets[idx];

    copyToBuffer(info.targetName, target_name_buf, target_name_buf_len);
    copyToBuffer(info.portalAddress, portal_address_buf, portal_address_buf_len);
    copyToBuffer(info.portalGroup, portal_group_buf, portal_group_buf_len);

    if (portal_port) {
        *portal_port = info.portalPort;
    }

    return true;
}

extern "C" bool cetusiscsi_initiator_connect_target(void* handle,
                                                   const char* target_name,
                                                   const char* portal_address,
                                                   uint16_t portal_port,
                                                   int timeout_ms,
                                                   bool chap_enabled,
                                                   const char* chap_username,
                                                   const char* chap_secret,
                                                   bool mutual_chap_enabled,
                                                   const char* mutual_chap_username,
                                                   const char* mutual_chap_secret) {
    if (!handle || !target_name || target_name[0] == '\0' || !portal_address || portal_address[0] == '\0') {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    IscsiTargetInfo target;
    target.targetName = target_name;
    target.portalAddress = portal_address;
    target.portalPort = (portal_port == 0) ? ISCSI_DEFAULT_PORT : portal_port;

    const AuthCredentials creds = buildAuth(chap_enabled,
                                            chap_username,
                                            chap_secret,
                                            mutual_chap_enabled,
                                            mutual_chap_username,
                                            mutual_chap_secret);

    // A session that is still registered (its connection dropped) is logged
    // in again rather than replaced, so its DEXT target and the disk the
    // system already has survive the reconnect.
    const bool reconnecting = runtime->initiator.sessionForTarget(target.targetName) != nullptr;

    IscsiSession* session = runtime->initiator.createSession(target, creds);
    if (!session) {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->lastError = "Failed to create session";
        return false;
    }

    // After a failed login: drop a new session, but keep a reconnecting one
    // whose disk is attached (its I/O already fails back to the kernel while
    // logged out), so a later Connect can retry without losing the disk.
    // Only once the attempt has ended: a login still running is torn down.
    auto dropFailedSession = [&]() {
#ifdef __APPLE__
        const SessionState st = session->state();
        SessionContext* ctx = runtime->initiator.sessionContextForTarget(target.targetName);
        if (reconnecting && ctx && ctx->dextBridge() &&
            (st == SessionState::LoggedOut || st == SessionState::Failed)) {
            IscsiLogger::instance()->warn("Initiator",
                "Reconnect to " + target.targetName + " failed; keeping the disk attached");
            return;
        }
#endif
        runtime->initiator.removeSession(session);
    };

    applySessionSettings(session, runtime->config.settings());

    if (session->state() == SessionState::LoggedIn) {
#ifdef __APPLE__
        std::string dextError;
        if (!runtime->ensureDextBridgeForTarget(target.targetName, session, &dextError)) {
            {
                std::lock_guard<std::mutex> guard(runtime->lock);
                runtime->lastError = dextError;
            }
            runtime->initiator.removeSession(session);
            return false;
        }
#endif
        return true;
    }

    {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->loginWait = true;
        runtime->loginSuccess = false;
        runtime->loginTarget = target.targetName;
        runtime->lastError.clear();
    }

    runtime->initiator.loginSession(session);

    const int waitMs = (timeout_ms <= 0) ? 15000 : timeout_ms;
    std::unique_lock<std::mutex> lock(runtime->lock);
    const bool completed = runtime->cv.wait_for(lock,
                                                std::chrono::milliseconds(waitMs),
                                                [&runtime]() {
                                                    return !runtime->loginWait;
                                                });

    if (!completed) {
        runtime->loginWait = false;
        runtime->lastError = "Login timed out";
        lock.unlock();
        dropFailedSession();
        return false;
    }

    if (!runtime->loginSuccess) {
        lock.unlock();
        dropFailedSession();
        return false;
    }

#ifdef __APPLE__
    lock.unlock();
    std::string dextError;
    if (!runtime->ensureDextBridgeForTarget(target.targetName, session, &dextError)) {
        {
            std::lock_guard<std::mutex> guard(runtime->lock);
            runtime->lastError = dextError;
        }
        runtime->initiator.removeSession(session);
        return false;
    }
#endif

    return true;
}

extern "C" bool cetusiscsi_initiator_disconnect_target(void* handle, const char* target_name) {
    if (!handle || !target_name || target_name[0] == '\0') {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    IscsiSession* session = runtime->initiator.sessionForTarget(target_name);
    if (!session) {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->lastError = "Target is not connected";
        return false;
    }

    session->abortPendingCommands("I/O aborted: disconnect requested");

#ifdef __APPLE__
    runtime->detachDextBridgeForTarget(target_name);
#endif

    runtime->initiator.logoutSession(session);
    runtime->initiator.removeSession(session);
    return true;
}

extern "C" bool cetusiscsi_initiator_cleanup_for_driver_uninstall(void* handle) {
    if (!handle) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    std::string cleanupError;
    try {
#ifdef __APPLE__
        runtime->cleanupForDriverUninstall(&cleanupError);
#else
        (void)cleanupError;
#endif
    } catch (const std::exception& ex) {
        cleanupError = ex.what();
    } catch (...) {
        cleanupError = "Unknown cleanup error";
    }

    std::lock_guard<std::mutex> guard(runtime->lock);
    if (cleanupError.empty()) {
        runtime->lastError.clear();
        return true;
    }

    runtime->lastError = cleanupError;
    return false;
}

extern "C" bool cetusiscsi_initiator_clear_discovered_targets(void* handle) {
    if (!handle) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->discoveredTargets.clear();
        runtime->discoverDone = true;
        runtime->discoverSuccess = true;
        runtime->lastError.clear();
    }

    runtime->config.clearDiscoveryPortals();
    runtime->config.save();
    return true;
}

// Reset the initiator to a freshly-installed state.  Settings are
// auto-saved on every change (there is no "Apply Changes" button);
// "Reset to Defaults" is the only manual action.
//
// Steps (each per-session call individually try/catched so a single
// failing target never blocks the rest of the reset):
//   1. Snapshot all currently-connected sessions.
//   2. For each session: abort pending I/O, detach DEXT bridge (Apple),
//      send LOGOUT, remove the session from the initiator.
//   3. Clear the in-memory discovered-target list (UI mirror).
//   4. Reset ConfigManager — wipes persistent targets + discovery
//      portals + InitiatorSettings (initDefaults regenerates IQN).
//   5. Re-seed the live initiator's IQN so the iSCSI engine matches the
//      freshly-defaulted config.
//   6. Persist the new defaults to disk via config.save().
//
// The whole body is wrapped in a try/catch so any std::exception from
// the C++ machinery never propagates across the C boundary into Swift
// (which is undefined behaviour).
extern "C" bool cetusiscsi_initiator_reset_to_defaults(void* handle) {
    if (!handle) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    try {
        IscsiLogger::instance()->info("Reset",
            "Reset to defaults: starting (disconnecting active sessions)");

        const auto activeSessions = runtime->initiator.sessions();
        IscsiLogger::instance()->info("Reset",
            "Reset to defaults: " +
            std::to_string(activeSessions.size()) + " session(s) to tear down");

        for (IscsiSession* session : activeSessions) {
            if (!session) continue;

            const std::string targetName = session->targetName();

            try {
                session->abortPendingCommands("I/O aborted: reset to defaults");
            } catch (...) { /* best-effort */ }

#ifdef __APPLE__
            if (!targetName.empty()) {
                try {
                    runtime->detachDextBridgeForTarget(targetName);
                } catch (...) { /* best-effort */ }
            }
#endif

            try {
                runtime->initiator.logoutSession(session);
            } catch (...) { /* best-effort */ }

            try {
                runtime->initiator.removeSession(session);
            } catch (...) { /* best-effort */ }
        }

        // 3. Clear the in-memory discovered-target list visible to the UI.
        {
            std::lock_guard<std::mutex> guard(runtime->lock);
            runtime->discoveredTargets.clear();
            runtime->lastError.clear();
        }

        // 4. Reset config — wipes settings, persistent targets, discovery
        //    portals.  ConfigManager::initDefaults() regenerates a fresh IQN.
        runtime->config.resetToDefaults();

        // 5. Re-seed the live initiator's IQN so it matches the freshly-
        //    defaulted settings.
        const std::string newIQN = runtime->config.settings().initiatorName;
        if (!newIQN.empty()) {
            IscsiLogger::instance()->info("Reset",
                "Reset to defaults: re-seeding initiator IQN: " + newIQN);
            runtime->initiator.setInitiatorName(newIQN);
        }

        // 6. Persist.
        runtime->config.save();

        IscsiLogger::instance()->info("Reset",
            "Reset to defaults: completed successfully");
        return true;
    } catch (const std::exception& ex) {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->lastError = std::string("Reset to defaults failed: ") + ex.what();
        IscsiLogger::instance()->error("Reset", runtime->lastError);
        return false;
    } catch (...) {
        std::lock_guard<std::mutex> guard(runtime->lock);
        runtime->lastError = "Reset to defaults failed: unknown exception";
        IscsiLogger::instance()->error("Reset", runtime->lastError);
        return false;
    }
}

extern "C" int cetusiscsi_initiator_get_session_count(void* handle) {
    if (!handle) {
        return 0;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    const auto sessions = runtime->initiator.sessions();
    return static_cast<int>(sessions.size());
}

extern "C" bool cetusiscsi_initiator_get_session_info(void* handle,
                                                     int index,
                                                     char* target_name_buf,
                                                     int target_name_buf_len,
                                                     char* portal_address_buf,
                                                     int portal_address_buf_len,
                                                     uint16_t* portal_port,
                                                     char* state_buf,
                                                     int state_buf_len,
                                                     uint16_t* tsih,
                                                     int* active_task_count,
                                                     uint64_t* bytes_read,
                                                     uint64_t* bytes_written,
                                                     uint64_t* pdus_transmitted,
                                                     uint64_t* pdus_received,
                                                     uint64_t* read_ops,
                                                     uint64_t* write_ops) {
    if (!handle || index < 0) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    const auto sessions = runtime->initiator.sessions();

    const size_t idx = static_cast<size_t>(index);
    if (idx >= sessions.size()) {
        return false;
    }

    IscsiSession* session = sessions[idx];
    if (!session) {
        return false;
    }

    const IscsiTargetInfo info = session->targetInfo();

    copyToBuffer(session->targetName(), target_name_buf, target_name_buf_len);
    copyToBuffer(info.portalAddress, portal_address_buf, portal_address_buf_len);
    copyToBuffer(sessionStateToCString(session->state()), state_buf, state_buf_len);

    if (portal_port) {
        *portal_port = info.portalPort;
    }
    if (tsih) {
        *tsih = session->tsih();
    }
    if (active_task_count) {
        *active_task_count = session->activeTaskCount();
    }
    if (bytes_read) {
        *bytes_read = session->bytesRead();
    }
    if (bytes_written) {
        *bytes_written = session->bytesWritten();
    }
    if (pdus_transmitted) {
        *pdus_transmitted = session->pdusTransmitted();
    }
    if (pdus_received) {
        *pdus_received = session->pdusReceived();
    }
    if (read_ops) {
        *read_ops = session->readOps();
    }
    if (write_ops) {
        *write_ops = session->writeOps();
    }

    return true;
}

extern "C" void cetusiscsi_initiator_set_log_callback(void* handle, cetusiscsi_initiator_log_callback_t callback) {
    (void)handle;  // callback is registered on the global singleton logger

    if (callback == nullptr) {
        IscsiLogger::instance()->setLogCallback(nullptr);
        return;
    }

    IscsiLogger::instance()->setLogCallback([callback](const LogEntry& entry) {
        std::string levelStr = IscsiLogger::levelToString(entry.level);

        // No fprintf-to-stderr here.  src/common/iscsi/iscsi_logger.cpp already
        // mirrors every log() call to stderr (shared/ logging is the
        // single source for the launching terminal), so writing again
        // here would produce two identical lines per log entry.
        //
        // The Swift-bound `callback` still fires below to feed the
        // in-app log widget; that path is independent of stderr.
        callback(levelStr.c_str(),
                 entry.category.c_str(),
                 entry.direction.c_str(),
                 entry.message.c_str());
    });
}

extern "C" bool cetusiscsi_initiator_get_last_error(void* handle, char* error_buf, int error_buf_len) {
    if (!handle || !error_buf || error_buf_len <= 0) {
        return false;
    }

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);
    std::lock_guard<std::mutex> guard(runtime->lock);
    copyToBuffer(runtime->lastError, error_buf, error_buf_len);
    return true;
}

#ifdef __APPLE__
/*
 * Driver ringbuffer statistics.  Snapshots the submission and completion
 * ring header counters from any currently-connected DEXT bridge.  The
 * VHBA's rings live in shared kernel/user memory so reads are atomic
 * loads, no locks held against the I/O hot path.
 *
 * If no target is connected (no bridge), returns true with
 * out_connected=false and counter outputs zeroed — UI shows "—".
 */
/*
 * Single read-only entry point for driver statistics.  Internally
 * gets the snapshot from any active bridge and unpacks the fields
 * into the supplied scalar output pointers (project convention:
 * @_silgen_name + scalar passing, no bridging header).  When no
 * DEXT bridge is connected, every output is zeroed — UI shows "—".
 */
extern "C" bool cetusiscsi_initiator_get_vhba_stats(void* handle,
                                                  uint32_t* out_version,
                                                  uint32_t* out_submission_capacity,
                                                  uint32_t* out_completion_capacity,
                                                  uint32_t* out_target_count,
                                                  uint64_t* out_scsi_from_framework,
                                                  uint64_t* out_scsi_completed,
                                                  uint64_t* out_scsi_rejected,
                                                  uint64_t* out_scsi_dropped,
                                                  uint32_t* out_scsi_pending,
                                                  uint64_t* out_mgmt_from_framework,
                                                  uint64_t* out_mgmt_completed,
                                                  uint32_t* out_mgmt_pending,
                                                  uint32_t* out_sub_head,
                                                  uint32_t* out_sub_tail,
                                                  uint32_t* out_sub_drainer_running,
                                                  uint32_t* out_sub_waiters,
                                                  uint32_t* out_sub_producer_epoch,
                                                  uint32_t* out_cmp_head,
                                                  uint32_t* out_cmp_tail,
                                                  uint32_t* out_cmp_drainer_running,
                                                  uint32_t* out_cmp_waiters,
                                                  uint32_t* out_cmp_producer_epoch) {
    auto setU32 = [](uint32_t* p, uint32_t v) { if (p) *p = v; };
    auto setU64 = [](uint64_t* p, uint64_t v) { if (p) *p = v; };

    /* Zero every output up-front so partial-fill paths still leave
     * the UI with consistent "—" placeholders. */
    setU32(out_version,                 0);
    setU32(out_submission_capacity,     0);
    setU32(out_completion_capacity,     0);
    setU32(out_target_count,            0);
    setU64(out_scsi_from_framework,     0);
    setU64(out_scsi_completed,          0);
    setU64(out_scsi_rejected,           0);
    setU64(out_scsi_dropped,            0);
    setU32(out_scsi_pending,            0);
    setU64(out_mgmt_from_framework,     0);
    setU64(out_mgmt_completed,          0);
    setU32(out_mgmt_pending,            0);
    setU32(out_sub_head,                0);
    setU32(out_sub_tail,                0);
    setU32(out_sub_drainer_running,     0);
    setU32(out_sub_waiters,             0);
    setU32(out_sub_producer_epoch,      0);
    setU32(out_cmp_head,                0);
    setU32(out_cmp_tail,                0);
    setU32(out_cmp_drainer_running,     0);
    setU32(out_cmp_waiters,             0);
    setU32(out_cmp_producer_epoch,      0);

    if (!handle) return false;

    InitiatorRuntime* runtime = static_cast<InitiatorRuntime*>(handle);

    /* Locate any active DEXT bridge — all bridges connect to the same
     * VHBA, so any one bridge's getVhbaStats() returns the authoritative
     * snapshot. */
    std::vector<std::string> targetNames;
    {
        std::lock_guard<std::mutex> guard(runtime->lock);
        targetNames.reserve(runtime->dextTargetIds.size());
        for (const auto& kv : runtime->dextTargetIds) {
            targetNames.push_back(kv.first);
        }
    }

    CetusISCSIDextVhbaStatsSnapshot snap = {};
    bool got = false;
    for (const auto& name : targetNames) {
        SessionContext* ctx = runtime->initiator.sessionContextForTarget(name);
        if (!ctx) continue;
        DextBridge* b = ctx->dextBridge();
        if (!b) continue;
        if (b->getVhbaStats(&snap)) { got = true; break; }
    }

    if (!got) {
        /* No connected bridge — outputs already zeroed. */
        return true;
    }

    setU32(out_version,                 snap.version);
    setU32(out_submission_capacity,     snap.submissionRingCapacity);
    setU32(out_completion_capacity,     snap.completionRingCapacity);
    setU32(out_target_count,            snap.targetCount);
    setU64(out_scsi_from_framework,     snap.scsiFromFramework);
    setU64(out_scsi_completed,          snap.scsiCompleted);
    setU64(out_scsi_rejected,           snap.scsiRejected);
    setU64(out_scsi_dropped,            snap.scsiDropped);
    setU32(out_scsi_pending,            snap.scsiPending);
    setU64(out_mgmt_from_framework,     snap.mgmtFromFramework);
    setU64(out_mgmt_completed,          snap.mgmtCompleted);
    setU32(out_mgmt_pending,            snap.mgmtPending);
    setU32(out_sub_head,                snap.submissionHead);
    setU32(out_sub_tail,                snap.submissionTail);
    setU32(out_sub_drainer_running,     snap.submissionDrainerRunning);
    setU32(out_sub_waiters,             snap.submissionWaitersWaiting);
    setU32(out_sub_producer_epoch,      snap.submissionProducerEpoch);
    setU32(out_cmp_head,                snap.completionHead);
    setU32(out_cmp_tail,                snap.completionTail);
    setU32(out_cmp_drainer_running,     snap.completionDrainerRunning);
    setU32(out_cmp_waiters,             snap.completionWaitersWaiting);
    setU32(out_cmp_producer_epoch,      snap.completionProducerEpoch);
    return true;
}
#else
extern "C" bool cetusiscsi_initiator_get_ring_stats(void* handle,
                                                  bool*     out_connected,
                                                  uint32_t* out_sub_capacity,
                                                  uint32_t* out_sub_head,
                                                  uint32_t* out_sub_tail,
                                                  uint32_t* out_sub_pending,
                                                  uint32_t* out_sub_drainer_running,
                                                  uint32_t* out_sub_producer_epoch,
                                                  uint32_t* out_sub_waiters,
                                                  uint32_t* out_cmp_capacity,
                                                  uint32_t* out_cmp_head,
                                                  uint32_t* out_cmp_tail,
                                                  uint32_t* out_cmp_pending,
                                                  uint32_t* out_cmp_drainer_running,
                                                  uint32_t* out_cmp_producer_epoch,
                                                  uint32_t* out_cmp_waiters,
                                                  uint32_t* out_bridge_in_flight,
                                                  uint32_t* out_target_count) {
    (void)handle; (void)out_connected;
    (void)out_sub_capacity; (void)out_sub_head; (void)out_sub_tail;
    (void)out_sub_pending; (void)out_sub_drainer_running;
    (void)out_sub_producer_epoch; (void)out_sub_waiters;
    (void)out_cmp_capacity; (void)out_cmp_head; (void)out_cmp_tail;
    (void)out_cmp_pending; (void)out_cmp_drainer_running;
    (void)out_cmp_producer_epoch; (void)out_cmp_waiters;
    (void)out_bridge_in_flight; (void)out_target_count;
    return false;
}
#endif
