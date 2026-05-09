#pragma once

#include "../iscsi/iscsi_session.h"
#include <cstdint>
#include <string>
#include <vector>

struct PersistentTarget {
    IscsiTargetInfo targetInfo;
    AuthCredentials authCreds;
    bool autoConnect = false;
    std::string alias;
};

struct DiscoveryPortal {
    std::string address;
    uint16_t port = ISCSI_DEFAULT_PORT;
    std::vector<IscsiTargetInfo> targets;
};

struct InitiatorSettings {
    std::string initiatorName;
    uint32_t maxRecvDataSegmentLength = 262144;
    uint32_t maxBurstLength = 1048576;
    uint32_t firstBurstLength = 65536;
    int errorRecoveryLevel = 0;
    bool headerDigest = false;
    bool dataDigest = false;
    int nopInterval = 30;
    int loginTimeout = 10;
    bool immediateData = true;
    bool initialR2T = false;
    int maxRetries = 3;
    int retryInterval = 5;
};

class ConfigManager {
public:
    ConfigManager();
    ~ConfigManager();

    InitiatorSettings settings() const;
    void setSettings(const InitiatorSettings& settings);
    void resetToDefaults();

    std::vector<PersistentTarget> persistentTargets() const;
    void addPersistentTarget(const PersistentTarget& target);
    void removePersistentTarget(const std::string& targetName);
    void updatePersistentTarget(const PersistentTarget& target);
    PersistentTarget* findTarget(const std::string& targetName);

    std::vector<DiscoveryPortal> discoveryPortals() const;
    void saveDiscoveryResult(const std::string& address, uint16_t port,
                             const std::vector<IscsiTargetInfo>& targets);
    void removeDiscoveryPortal(const std::string& address, uint16_t port);
    void clearDiscoveryPortals();

    static std::string generateDefaultIQN();

    void save();
    void load();

private:
    InitiatorSettings m_initiatorSettings;
    std::vector<PersistentTarget> m_targets;
    std::vector<DiscoveryPortal> m_discoveryPortals;

    void initDefaults();
};

// JSON I/O helpers — Apple impl in config_manager_json.mm
// (NSJSONSerialization), non-Apple stub in config_manager_json_stub.cpp.
namespace initiator_config_json {

bool saveConfigToJsonFile(const std::string& path,
                          int configVersion,
                          const InitiatorSettings& settings,
                          const std::vector<PersistentTarget>& targets,
                          const std::vector<DiscoveryPortal>& portals);

bool loadConfigFromJsonFile(const std::string& path,
                            int expectedVersion,
                            InitiatorSettings& outSettings,
                            std::vector<PersistentTarget>& outTargets,
                            std::vector<DiscoveryPortal>& outPortals);

} // namespace initiator_config_json
