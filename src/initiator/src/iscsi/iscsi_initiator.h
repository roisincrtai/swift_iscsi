#pragma once

#include "iscsi_discovery.h"
#include "iscsi_session.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

class SessionContext;

struct SessionInfo {
    std::string targetName;
    std::string portalAddress;
    uint16_t portalPort = 0;
    SessionState state = SessionState::LoggedOut;
    uint16_t tsih = 0;
    int activeTaskCount = 0;
};

class IscsiInitiator {
public:
    using TargetsDiscoveredCallback = std::function<void(const std::vector<IscsiTargetInfo>&)>;
    using DiscoveryFailedCallback = std::function<void(const std::string&)>;
    using SessionCreatedCallback = std::function<void(IscsiSession*)>;
    using SessionRemovedCallback = std::function<void(const std::string&)>;
    using SessionStateChangedCallback = std::function<void(IscsiSession*, SessionState)>;
    // Why a login was refused (e.g. "Login failed: status 2.1 (authentication failed ...)").
    using SessionLoginFailedCallback = std::function<void(IscsiSession*, const std::string&)>;
    using ScsiCommandCompletedCallback = std::function<void(ScsiTaskResult)>;

    IscsiInitiator();
    ~IscsiInitiator();

    void setInitiatorName(const std::string& iqn);
    std::string initiatorName() const;
    void setDiscoveryTimeoutMs(int timeoutMs);
    void cancelDiscovery();

    void discoverTargets(const std::string& host, uint16_t port = ISCSI_DEFAULT_PORT,
                         const AuthCredentials& creds = AuthCredentials());

    IscsiSession* createSession(const IscsiTargetInfo& target,
                                const AuthCredentials& creds = AuthCredentials());
    void loginSession(IscsiSession* session);
    void logoutSession(IscsiSession* session);
    void removeSession(IscsiSession* session);

    // Pass-through path used by VHBA integration: forward SCSI CDBs
    // directly to the remote iSCSI target.
    //
    // RULE 1: WRITE payload is passed by NON-OWNING pointer (writeSource,
    // writeSourceSize) into the framework IOMD mapping; READ destination
    // is the equally non-owning (readTarget, readTargetSize).  No
    // intermediate ByteArray copy on the data path.
    bool forwardScsiCommand(IscsiSession* session,
                            const ByteArray& cdb,
                            const uint8_t* writeSource,
                            uint32_t writeSourceSize,
                            uint32_t expectedDataLen,
                            bool read,
                            bool write,
                            uint64_t lun,
                            ScsiCommandCompletedCallback callback,
                            uint8_t* readTarget = nullptr,
                            uint32_t readTargetSize = 0);
    bool forwardScsiCommand(const std::string& targetName,
                            const ByteArray& cdb,
                            const uint8_t* writeSource,
                            uint32_t writeSourceSize,
                            uint32_t expectedDataLen,
                            bool read,
                            bool write,
                            uint64_t lun,
                            ScsiCommandCompletedCallback callback,
                            uint8_t* readTarget = nullptr,
                            uint32_t readTargetSize = 0);

    std::vector<IscsiSession*> sessions() const;
    IscsiSession* sessionForTarget(const std::string& targetName) const;
    SessionContext* sessionContextForTarget(const std::string& targetName) const;
    std::vector<SessionInfo> sessionInfoList() const;

    void setTargetsDiscoveredCallback(TargetsDiscoveredCallback callback);
    void setDiscoveryFailedCallback(DiscoveryFailedCallback callback);
    void setSessionCreatedCallback(SessionCreatedCallback callback);
    void setSessionRemovedCallback(SessionRemovedCallback callback);
    void setSessionStateChangedCallback(SessionStateChangedCallback callback);
    void setSessionLoginFailedCallback(SessionLoginFailedCallback callback);
    // Applied to sessions created afterwards and to existing ones.
    void setRecoveryPolicy(int maxAttempts, int intervalSec);

private:
    struct ManagedSession {
        std::unique_ptr<SessionContext> context;
        IscsiSession* session = nullptr;
    };

    mutable std::mutex m_mutex;

    std::string m_initiatorName;
    std::unordered_map<std::string, ManagedSession> m_sessionsByTarget;
    std::unique_ptr<IscsiDiscovery> m_discovery;

    TargetsDiscoveredCallback m_targetsDiscoveredCallback;
    DiscoveryFailedCallback m_discoveryFailedCallback;
    SessionCreatedCallback m_sessionCreatedCallback;
    SessionRemovedCallback m_sessionRemovedCallback;
    SessionStateChangedCallback m_sessionStateChangedCallback;
    SessionLoginFailedCallback m_sessionLoginFailedCallback;
    int m_recoveryMaxAttempts = 3;
    int m_recoveryIntervalSec = 5;

    SessionContext* contextForSession(IscsiSession* session) const;
    void wireDiscoveryCallbacks();
};
