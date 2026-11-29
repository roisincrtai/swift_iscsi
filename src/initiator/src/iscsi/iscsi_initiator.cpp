#include "iscsi_initiator.h"

#include "iscsi_session_context.h"
#include "../../shared/iscsi/iscsi_logger.h"

#include <utility>

IscsiInitiator::IscsiInitiator()
    : m_discovery(std::make_unique<IscsiDiscovery>()) {
    wireDiscoveryCallbacks();
}

IscsiInitiator::~IscsiInitiator() {
    std::vector<std::unique_ptr<SessionContext>> contexts;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        for (auto& kv : m_sessionsByTarget) {
            contexts.push_back(std::move(kv.second.context));
        }
        m_sessionsByTarget.clear();
    }

    for (auto& context : contexts) {
        if (context) {
            context->stop();
        }
    }

    if (m_discovery) {
        m_discovery->cancel();
    }
}

void IscsiInitiator::setInitiatorName(const std::string& iqn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initiatorName = iqn;
    if (m_discovery) {
        m_discovery->setInitiatorName(iqn);
    }
}

std::string IscsiInitiator::initiatorName() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_initiatorName;
}

void IscsiInitiator::setDiscoveryTimeoutMs(int timeoutMs) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_discovery) {
        m_discovery->setTimeoutMs(timeoutMs);
    }
}

void IscsiInitiator::cancelDiscovery() {
    IscsiDiscovery* discovery = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        discovery = m_discovery.get();
    }

    if (discovery) {
        discovery->cancel();
    }
}

void IscsiInitiator::discoverTargets(const std::string& host, uint16_t port, const AuthCredentials& creds) {
    std::string iqn;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        iqn = m_initiatorName;
    }

    if (m_discovery) {
        m_discovery->setInitiatorName(iqn);
        m_discovery->discoverTargets(host, port, creds);
    }
}

IscsiSession* IscsiInitiator::createSession(const IscsiTargetInfo& target, const AuthCredentials& creds) {
    SessionCreatedCallback createdCallback;
    IscsiSession* createdSession = nullptr;

    {
        std::lock_guard<std::mutex> lock(m_mutex);

        auto existing = m_sessionsByTarget.find(target.targetName);
        if (existing != m_sessionsByTarget.end()) {
            // Still registered after its connection dropped: the caller logs
            // the same session in again (keeping its DEXT target, i.e. the
            // disk the system already has).
            IscsiSession* session = existing->second.session;
            if (session && session->state() == SessionState::LoggedIn) {
                IscsiLogger::instance()->info("Initiator",
                    "Already connected to target: " + target.targetName);
            } else {
                IscsiLogger::instance()->info("Initiator",
                    "Reconnecting existing session for target: " + target.targetName);
            }
            return session;
        }

        auto context = std::make_unique<SessionContext>();
        context->start();

        IscsiSession* session = context->session();
        if (!session) {
            return nullptr;
        }

        session->setInitiatorName(m_initiatorName);
        session->setTargetInfo(target);
        session->setSessionType(SessionType::Normal);
        session->setRecoveryPolicy(m_recoveryMaxAttempts, m_recoveryIntervalSec);
        if (creds.chapEnabled) {
            session->setAuthCredentials(creds);
        }

        context->setStateChangedCallback([this, session](SessionState state) {
            SessionStateChangedCallback callback;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                callback = m_sessionStateChangedCallback;
            }
            if (callback) {
                callback(session, state);
            }
        });

        context->setLoginFailedCallback([this, session](const std::string& reason) {
            SessionLoginFailedCallback callback;
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                callback = m_sessionLoginFailedCallback;
            }
            if (callback) {
                callback(session, reason);
            }
        });

        ManagedSession managed;
        managed.session = session;
        managed.context = std::move(context);
        m_sessionsByTarget[target.targetName] = std::move(managed);

        createdSession = session;
        createdCallback = m_sessionCreatedCallback;
    }

    if (createdCallback) {
        createdCallback(createdSession);
    }

    return createdSession;
}

void IscsiInitiator::loginSession(IscsiSession* session) {
    SessionContext* context = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        context = contextForSession(session);
    }

    if (context) {
        context->activate();
    }
}

void IscsiInitiator::logoutSession(IscsiSession* session) {
    if (!session) {
        return;
    }

    session->abortPendingCommands("I/O aborted: logout requested");
    session->logout();
}

void IscsiInitiator::removeSession(IscsiSession* session) {
    if (!session) {
        return;
    }

    std::string removedTarget;
    std::unique_ptr<SessionContext> context;
    SessionRemovedCallback removedCallback;

    {
        std::lock_guard<std::mutex> lock(m_mutex);

        for (auto it = m_sessionsByTarget.begin(); it != m_sessionsByTarget.end(); ++it) {
            if (it->second.session == session) {
                removedTarget = it->first;
                context = std::move(it->second.context);
                m_sessionsByTarget.erase(it);
                break;
            }
        }

        removedCallback = m_sessionRemovedCallback;
    }

    if (context) {
        context->stop();
    }

    if (!removedTarget.empty() && removedCallback) {
        removedCallback(removedTarget);
    }
}

bool IscsiInitiator::forwardScsiCommand(IscsiSession* session,
                                        const ByteArray& cdb,
                                        const uint8_t* writeSource,
                                        uint32_t writeSourceSize,
                                        uint32_t expectedDataLen,
                                        bool read,
                                        bool write,
                                        uint64_t lun,
                                        ScsiCommandCompletedCallback callback,
                                        uint8_t* readTarget,
                                        uint32_t readTargetSize) {
    if (!session) {
        return false;
    }

    session->executeScsiCommand(cdb, writeSource, writeSourceSize,
                                expectedDataLen, read, write, lun,
                                std::move(callback), readTarget, readTargetSize);
    return true;
}

bool IscsiInitiator::forwardScsiCommand(const std::string& targetName,
                                        const ByteArray& cdb,
                                        const uint8_t* writeSource,
                                        uint32_t writeSourceSize,
                                        uint32_t expectedDataLen,
                                        bool read,
                                        bool write,
                                        uint64_t lun,
                                        ScsiCommandCompletedCallback callback,
                                        uint8_t* readTarget,
                                        uint32_t readTargetSize) {
    IscsiSession* session = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_sessionsByTarget.find(targetName);
        if (it != m_sessionsByTarget.end()) {
            session = it->second.session;
        }
    }

    return forwardScsiCommand(session, cdb, writeSource, writeSourceSize,
                              expectedDataLen, read, write, lun,
                              std::move(callback),
                              readTarget, readTargetSize);
}

std::vector<IscsiSession*> IscsiInitiator::sessions() const {
    std::vector<IscsiSession*> result;

    std::lock_guard<std::mutex> lock(m_mutex);
    result.reserve(m_sessionsByTarget.size());
    for (const auto& kv : m_sessionsByTarget) {
        result.push_back(kv.second.session);
    }

    return result;
}

IscsiSession* IscsiInitiator::sessionForTarget(const std::string& targetName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessionsByTarget.find(targetName);
    if (it == m_sessionsByTarget.end()) {
        return nullptr;
    }
    return it->second.session;
}

SessionContext* IscsiInitiator::sessionContextForTarget(const std::string& targetName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_sessionsByTarget.find(targetName);
    if (it == m_sessionsByTarget.end()) {
        return nullptr;
    }
    return it->second.context.get();
}

std::vector<SessionInfo> IscsiInitiator::sessionInfoList() const {
    std::vector<SessionInfo> infos;

    std::lock_guard<std::mutex> lock(m_mutex);
    infos.reserve(m_sessionsByTarget.size());

    for (const auto& kv : m_sessionsByTarget) {
        IscsiSession* session = kv.second.session;
        if (!session) {
            continue;
        }

        SessionInfo info;
        info.targetName = session->targetName();
        info.portalAddress = session->targetInfo().portalAddress;
        info.portalPort = session->targetInfo().portalPort;
        info.state = session->state();
        info.tsih = session->tsih();
        info.activeTaskCount = session->activeTaskCount();

        infos.push_back(info);
    }

    return infos;
}

void IscsiInitiator::setTargetsDiscoveredCallback(TargetsDiscoveredCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_targetsDiscoveredCallback = std::move(callback);
}

void IscsiInitiator::setDiscoveryFailedCallback(DiscoveryFailedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_discoveryFailedCallback = std::move(callback);
}

void IscsiInitiator::setSessionCreatedCallback(SessionCreatedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionCreatedCallback = std::move(callback);
}

void IscsiInitiator::setSessionRemovedCallback(SessionRemovedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionRemovedCallback = std::move(callback);
}

void IscsiInitiator::setSessionStateChangedCallback(SessionStateChangedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionStateChangedCallback = std::move(callback);
}

void IscsiInitiator::setRecoveryPolicy(int maxAttempts, int intervalSec) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_recoveryMaxAttempts = maxAttempts;
    m_recoveryIntervalSec = intervalSec;
    for (auto& [name, managed] : m_sessionsByTarget) {
        if (managed.session) {
            managed.session->setRecoveryPolicy(maxAttempts, intervalSec);
        }
    }
}

void IscsiInitiator::setSessionLoginFailedCallback(SessionLoginFailedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_sessionLoginFailedCallback = std::move(callback);
}

SessionContext* IscsiInitiator::contextForSession(IscsiSession* session) const {
    if (!session) {
        return nullptr;
    }

    for (const auto& kv : m_sessionsByTarget) {
        if (kv.second.session == session) {
            return kv.second.context.get();
        }
    }

    return nullptr;
}

void IscsiInitiator::wireDiscoveryCallbacks() {
    if (!m_discovery) {
        return;
    }

    m_discovery->setTargetsDiscoveredCallback([this](const std::vector<IscsiTargetInfo>& targets) {
        TargetsDiscoveredCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_targetsDiscoveredCallback;
        }
        if (callback) {
            callback(targets);
        }
    });

    m_discovery->setDiscoveryFailedCallback([this](const std::string& error) {
        DiscoveryFailedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_discoveryFailedCallback;
        }
        if (callback) {
            callback(error);
        }
    });
}
