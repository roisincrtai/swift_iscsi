#include "iscsi_discovery.h"

#include "iscsi_session_context.h"
#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <sstream>

namespace {
static constexpr int kDefaultDiscoveryTimeoutMs = 30000;
}

IscsiDiscovery::IscsiDiscovery()
    : m_running(false),
      m_cancelRequested(false),
      m_timeoutMs(kDefaultDiscoveryTimeoutMs) {}

IscsiDiscovery::~IscsiDiscovery() {
    cancel();
}

void IscsiDiscovery::setInitiatorName(const std::string& iqn) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_initiatorName = iqn;
}

void IscsiDiscovery::setTimeoutMs(int ms) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_timeoutMs = std::max(1000, ms);
}

void IscsiDiscovery::setTargetsDiscoveredCallback(TargetsDiscoveredCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_targetsDiscoveredCallback = std::move(callback);
}

void IscsiDiscovery::setDiscoveryFailedCallback(DiscoveryFailedCallback callback) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_discoveryFailedCallback = std::move(callback);
}

void IscsiDiscovery::discoverTargets(const std::string& host, uint16_t port) {
    discoverTargets(host, port, AuthCredentials{});
}

void IscsiDiscovery::discoverTargets(const std::string& host, uint16_t port, const AuthCredentials& creds) {
    if (host.empty()) {
        DiscoveryFailedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_discoveryFailedCallback;
        }
        if (callback) {
            callback("Discovery host is empty");
        }
        return;
    }

    bool expected = false;
    if (!m_running.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
        DiscoveryFailedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_discoveryFailedCallback;
        }
        if (callback) {
            callback("Discovery already in progress");
        }
        return;
    }

    m_cancelRequested.store(false, std::memory_order_release);

    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }

    IscsiLogger::instance()->info("Discovery",
        "Starting discovery to " + host + ":" + std::to_string(port));

    m_workerThread = std::thread(&IscsiDiscovery::runDiscovery, this, host, port, creds);
}

void IscsiDiscovery::cancel() {
    m_cancelRequested.store(true, std::memory_order_release);

    if (m_workerThread.joinable()) {
        m_workerThread.join();
    }

    m_running.store(false, std::memory_order_release);
}

bool IscsiDiscovery::isRunning() const {
    return m_running.load(std::memory_order_acquire);
}

void IscsiDiscovery::runDiscovery(const std::string& host, uint16_t port, const AuthCredentials& creds) {
    SessionContext context;
    context.start();

    IscsiSession* session = context.session();
    if (!session) {
        m_running.store(false, std::memory_order_release);
        DiscoveryFailedCallback callback;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            callback = m_discoveryFailedCallback;
        }
        if (callback) {
            callback("Failed to create discovery session");
        }
        return;
    }

    std::string iqn;
    int timeoutMs = kDefaultDiscoveryTimeoutMs;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        iqn = m_initiatorName;
        timeoutMs = m_timeoutMs;
    }

    session->setInitiatorName(iqn);
    session->setSessionType(SessionType::Discovery);

    IscsiTargetInfo targetInfo;
    targetInfo.portalAddress = host;
    targetInfo.portalPort = port;
    session->setTargetInfo(targetInfo);

    if (creds.chapEnabled) {
        session->setAuthCredentials(creds);
    }

    struct SharedState {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        std::vector<IscsiTargetInfo> targets;
        std::string error;
    } state;

    context.setLoginSucceededCallback([&]() {
        std::map<std::string, std::string> params;
        params["SendTargets"] = "All";

        session->sendTextRequest(params, [&](const ByteArray& data) {
            if (data.empty()) {
                {
                    std::lock_guard<std::mutex> lock(state.mutex);
                    if (state.error.empty()) {
                        state.error = "Empty SendTargets response";
                    }
                    state.done = true;
                }
                state.cv.notify_all();
                return;
            }

            auto parsedTargets = parseSendTargetsResponse(data, host);
            {
                std::lock_guard<std::mutex> lock(state.mutex);
                state.targets = std::move(parsedTargets);
                // Qt reference behavior: discovery completes on SendTargets response.
                // Do not block waiting for logout response, which may not arrive promptly.
                state.done = true;
            }
            state.cv.notify_all();

            session->logout();
        });
    });

    context.setLoginFailedCallback([&](const std::string& reason) {
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.error.empty()) {
                state.error = "Login failed: " + reason;
            }
            state.done = true;
        }
        state.cv.notify_all();
    });

    context.setErrorCallback([&](const std::string& error) {
        {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.error.empty()) {
                state.error = error;
            }
            state.done = true;
        }
        state.cv.notify_all();
    });

    context.setStateChangedCallback([&](SessionState sessionState) {
        if (sessionState == SessionState::LoggedOut) {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.done = true;
            state.cv.notify_all();
        } else if (sessionState == SessionState::Failed) {
            std::lock_guard<std::mutex> lock(state.mutex);
            if (state.error.empty()) {
                state.error = "Session failed during discovery";
            }
            state.done = true;
            state.cv.notify_all();
        }
    });

    context.activate();

    std::string failure;
    std::vector<IscsiTargetInfo> discoveredTargets;

    {
        std::unique_lock<std::mutex> lock(state.mutex);
        state.cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [&]() {
            return state.done || m_cancelRequested.load(std::memory_order_acquire);
        });

        if (m_cancelRequested.load(std::memory_order_acquire)) {
            failure = "Discovery cancelled";
        } else if (!state.done) {
            failure = "Discovery timed out";
        } else if (!state.error.empty()) {
            failure = state.error;
        } else {
            discoveredTargets = state.targets;
        }
    }

    context.stop();
    m_running.store(false, std::memory_order_release);

    TargetsDiscoveredCallback successCallback;
    DiscoveryFailedCallback failCallback;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        successCallback = m_targetsDiscoveredCallback;
        failCallback = m_discoveryFailedCallback;
    }

    if (failure.empty()) {
        IscsiLogger::instance()->info("Discovery",
            "Discovery completed: found " + std::to_string(discoveredTargets.size()) + " target(s)");
        if (successCallback) {
            successCallback(discoveredTargets);
        }
    } else {
        IscsiLogger::instance()->warn("Discovery", "Discovery failed: " + failure);
        if (failCallback) {
            failCallback(failure);
        }
    }
}

std::vector<IscsiTargetInfo> IscsiDiscovery::parseSendTargetsResponse(const ByteArray& data,
                                                                      const std::string& discoveryHost) const {
    std::vector<IscsiTargetInfo> targets;

    std::vector<std::string> entries;
    size_t pos = 0;
    while (pos < data.size()) {
        size_t nullPos = pos;
        while (nullPos < data.size() && data[nullPos] != 0) {
            ++nullPos;
        }
        if (nullPos > pos) {
            entries.emplace_back(reinterpret_cast<const char*>(data.data() + pos), nullPos - pos);
        }
        if (nullPos >= data.size()) {
            break;
        }
        pos = nullPos + 1;
    }

    IscsiTargetInfo currentTarget;
    bool hasTargetName = false;

    for (const auto& entry : entries) {
        if (entry.rfind("TargetName=", 0) == 0) {
            if (hasTargetName && !currentTarget.portalAddress.empty()) {
                targets.push_back(currentTarget);
            }

            currentTarget = IscsiTargetInfo{};
            currentTarget.targetName = entry.substr(11);
            hasTargetName = true;
        } else if (entry.rfind("TargetAddress=", 0) == 0) {
            std::string addressStr = entry.substr(14);

            std::string ipPort = addressStr;
            std::string tpgt;
            const size_t commaPos = addressStr.find(',');
            if (commaPos != std::string::npos) {
                ipPort = addressStr.substr(0, commaPos);
                tpgt = addressStr.substr(commaPos + 1);
            }

            const size_t lastColon = ipPort.rfind(':');
            if (lastColon != std::string::npos && lastColon > 0 && ipPort.find(']') == std::string::npos) {
                currentTarget.portalAddress = ipPort.substr(0, lastColon);
                try {
                    currentTarget.portalPort = static_cast<uint16_t>(std::stoul(ipPort.substr(lastColon + 1)));
                } catch (...) {
                    currentTarget.portalPort = ISCSI_DEFAULT_PORT;
                }
            } else {
                currentTarget.portalAddress = ipPort;
                currentTarget.portalPort = ISCSI_DEFAULT_PORT;
            }

            if (currentTarget.portalAddress == "0.0.0.0" ||
                currentTarget.portalAddress == "[::]" ||
                currentTarget.portalAddress == "::") {
                currentTarget.portalAddress = discoveryHost;
            }

            currentTarget.portalGroup = tpgt;
        }
    }

    if (hasTargetName && !currentTarget.portalAddress.empty()) {
        targets.push_back(currentTarget);
    }

    return targets;
}
