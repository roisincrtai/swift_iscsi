#pragma once

#include "iscsi_session.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class IscsiDiscovery {
public:
    using TargetsDiscoveredCallback = std::function<void(const std::vector<IscsiTargetInfo>&)>;
    using DiscoveryFailedCallback = std::function<void(const std::string&)>;

    IscsiDiscovery();
    ~IscsiDiscovery();

    void setInitiatorName(const std::string& iqn);

    void discoverTargets(const std::string& host, uint16_t port = ISCSI_DEFAULT_PORT);
    void discoverTargets(const std::string& host, uint16_t port, const AuthCredentials& creds);

    void cancel();
    bool isRunning() const;

    void setTimeoutMs(int ms);

    void setTargetsDiscoveredCallback(TargetsDiscoveredCallback callback);
    void setDiscoveryFailedCallback(DiscoveryFailedCallback callback);

private:
    mutable std::mutex m_mutex;

    std::string m_initiatorName;
    std::atomic<bool> m_running;
    std::atomic<bool> m_cancelRequested;
    int m_timeoutMs;

    std::thread m_workerThread;

    TargetsDiscoveredCallback m_targetsDiscoveredCallback;
    DiscoveryFailedCallback m_discoveryFailedCallback;

    void runDiscovery(const std::string& host, uint16_t port, const AuthCredentials& creds);
    std::vector<IscsiTargetInfo> parseSendTargetsResponse(const ByteArray& data,
                                                          const std::string& discoveryHost) const;
};
