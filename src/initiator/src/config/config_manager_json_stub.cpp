// config_manager_json_stub.cpp
// Non-Apple stub for the initiator's JSON I/O helpers.  The headless
// Linux/Windows initiator build is used only for protocol smoke tests
// and doesn't need persisted configuration — both functions return
// false so ConfigManager::load() falls back to in-memory defaults and
// ConfigManager::save() becomes a no-op (write fails harmlessly).

#include "config_manager.h"

namespace initiator_config_json {

bool saveConfigToJsonFile(const std::string& /*path*/,
                          int /*configVersion*/,
                          const InitiatorSettings& /*settings*/,
                          const std::vector<PersistentTarget>& /*targets*/,
                          const std::vector<DiscoveryPortal>& /*portals*/) {
    return false;
}

bool loadConfigFromJsonFile(const std::string& /*path*/,
                            int /*expectedVersion*/,
                            InitiatorSettings& /*outSettings*/,
                            std::vector<PersistentTarget>& /*outTargets*/,
                            std::vector<DiscoveryPortal>& /*outPortals*/) {
    return false;
}

} // namespace initiator_config_json
