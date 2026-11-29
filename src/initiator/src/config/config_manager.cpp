#include "config_manager.h"

#include "../../shared/iscsi/iscsi_logger.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <unistd.h>
#include <sys/types.h>
#include <pwd.h>
#endif

namespace {

constexpr int kConfigVersion = 1;

// On macOS under sandbox, CFFIXED_USER_HOME is the app's container path
// (e.g. ~/Library/Containers/com.cetuslab.cetusiscsi.initiator/Data).  We use that
// so the config lands inside the sandbox's Documents subtree, which the
// app always has POSIX access to.  Outside the sandbox the env var is
// unset and we fall through to getpwuid / $HOME.
std::string effectiveHomeDirectory() {
#ifdef __APPLE__
    const char* fixedHome = std::getenv("CFFIXED_USER_HOME");
    if (fixedHome && fixedHome[0] != '\0') {
        return std::string(fixedHome);
    }
#endif

#if !defined(_WIN32)
    struct passwd* pw = getpwuid(getuid());
    if (pw && pw->pw_dir && pw->pw_dir[0] != '\0') {
        return std::string(pw->pw_dir);
    }
#endif

    const char* home = std::getenv("HOME");
    if (home && home[0] != '\0') {
        return std::string(home);
    }

    return std::filesystem::current_path().string();
}

std::filesystem::path preferredConfigDirPath() {
    return std::filesystem::path(effectiveHomeDirectory()) / "Documents" / "cetusiscsi" / "config";
}

std::filesystem::path legacyConfigDirPath() {
    const char* home = std::getenv("HOME");
    if (!home || home[0] == '\0') {
        return std::filesystem::current_path() / ".cetusiscsi";
    }
    return std::filesystem::path(home) / ".cetusiscsi";
}

std::filesystem::path preferredConfigFilePath() {
    return preferredConfigDirPath() / "iscsi_initiator.json";
}

std::filesystem::path legacyConfigFilePath() {
    return legacyConfigDirPath() / "iscsi_initiator.json";
}

std::vector<std::filesystem::path> configReadPaths() {
    const std::filesystem::path preferred = preferredConfigFilePath();
    const std::filesystem::path legacy = legacyConfigFilePath();
    if (preferred == legacy) {
        return { preferred };
    }
    return { preferred, legacy };
}

std::vector<std::filesystem::path> configWritePaths() {
    const std::filesystem::path preferred = preferredConfigFilePath();
    const std::filesystem::path legacy = legacyConfigFilePath();
    if (preferred == legacy) {
        return { preferred };
    }
    return { preferred, legacy };
}

} // namespace

ConfigManager::ConfigManager() {
    initDefaults();
}

ConfigManager::~ConfigManager() = default;

InitiatorSettings ConfigManager::settings() const {
    return m_initiatorSettings;
}

void ConfigManager::setSettings(const InitiatorSettings& settings) {
    m_initiatorSettings = settings;
}

void ConfigManager::resetToDefaults() {
    initDefaults();
}

std::vector<PersistentTarget> ConfigManager::persistentTargets() const {
    return m_targets;
}

void ConfigManager::addPersistentTarget(const PersistentTarget& target) {
    auto it = std::find_if(m_targets.begin(), m_targets.end(), [&](const PersistentTarget& existing) {
        return existing.targetInfo.targetName == target.targetInfo.targetName;
    });
    if (it == m_targets.end()) {
        m_targets.push_back(target);
    }
}

void ConfigManager::removePersistentTarget(const std::string& targetName) {
    m_targets.erase(
        std::remove_if(m_targets.begin(), m_targets.end(), [&](const PersistentTarget& target) {
            return target.targetInfo.targetName == targetName;
        }),
        m_targets.end()
    );
}

void ConfigManager::updatePersistentTarget(const PersistentTarget& target) {
    auto it = std::find_if(m_targets.begin(), m_targets.end(), [&](const PersistentTarget& existing) {
        return existing.targetInfo.targetName == target.targetInfo.targetName;
    });
    if (it != m_targets.end()) {
        *it = target;
    } else {
        m_targets.push_back(target);
    }
}

PersistentTarget* ConfigManager::findTarget(const std::string& targetName) {
    auto it = std::find_if(m_targets.begin(), m_targets.end(), [&](const PersistentTarget& target) {
        return target.targetInfo.targetName == targetName;
    });
    return it == m_targets.end() ? nullptr : &(*it);
}

std::vector<DiscoveryPortal> ConfigManager::discoveryPortals() const {
    return m_discoveryPortals;
}

void ConfigManager::saveDiscoveryResult(const std::string& address, uint16_t port,
                                        const std::vector<IscsiTargetInfo>& targets) {
    auto it = std::find_if(m_discoveryPortals.begin(), m_discoveryPortals.end(),
                           [&](const DiscoveryPortal& portal) {
                               return portal.address == address && portal.port == port;
                           });
    if (it == m_discoveryPortals.end()) {
        DiscoveryPortal portal;
        portal.address = address;
        portal.port = port;
        portal.targets = targets;
        m_discoveryPortals.push_back(portal);
    } else {
        it->targets = targets;
    }
}

void ConfigManager::removeDiscoveryPortal(const std::string& address, uint16_t port) {
    m_discoveryPortals.erase(
        std::remove_if(m_discoveryPortals.begin(), m_discoveryPortals.end(), [&](const DiscoveryPortal& portal) {
            return portal.address == address && portal.port == port;
        }),
        m_discoveryPortals.end()
    );
}

void ConfigManager::clearDiscoveryPortals() {
    m_discoveryPortals.clear();
}

std::string ConfigManager::generateDefaultIQN() {
    char hostname[256] = {0};
#ifdef _WIN32
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        std::snprintf(hostname, sizeof(hostname), "host");
    }
#else
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        std::snprintf(hostname, sizeof(hostname), "host");
    }
#endif

    auto now = std::chrono::system_clock::now();
    std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif

    // RFC 3720 §3.2.6.3.1 / RFC 3722: "iqn.yyyy-mm.<reversed domain>:<name>",
    // lowercase, with only letters, digits, '-', '.' and ':'.
    std::string name;
    for (const char* p = hostname; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (std::isalnum(c)) name += static_cast<char>(std::tolower(c));
        else if (c == '-' || c == '.') name += static_cast<char>(c);
        else name += '-';
    }
    if (name.empty()) name = "host";

    std::ostringstream iqn;
    iqn << "iqn."
        << (tm.tm_year + 1900)
        << '-' << std::setw(2) << std::setfill('0') << (tm.tm_mon + 1)
        << ".com.cetuslab:"
        << name;
    return iqn.str();
}

void ConfigManager::save() {
    try {
        const auto writePaths = configWritePaths();
        for (const auto& path : writePaths) {
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            if (ec) {
                IscsiLogger::instance()->warn("Config",
                    "Skipping write — could not create directory " +
                    path.parent_path().string() + ": " + ec.message());
                continue;
            }

            // Surface the resolved path so the user can verify in the
            // protocol log where the config actually lives.
            IscsiLogger::instance()->info("Config",
                "Saving initiator config to: " + path.string());

            // JSON serialization is delegated to config_manager_json.mm
            // (NSJSONSerialization on Apple) or config_manager_json_stub.cpp
            // (no-op elsewhere).  Mirrors target's JSON pattern in
            // target_config_manager_json.mm.
            const bool ok = initiator_config_json::saveConfigToJsonFile(
                path.string(),
                kConfigVersion,
                m_initiatorSettings,
                m_targets,
                m_discoveryPortals);
            if (ok) {
                return;
            }

            IscsiLogger::instance()->warn("Config",
                "JSON write failed for " + path.string() + " — trying next path if any");
        }
    } catch (...) {
        // Best-effort persistence; ignore I/O failures.
    }
}

void ConfigManager::load() {
    initDefaults();

    const auto readPaths = configReadPaths();
    for (const auto& path : readPaths) {
        InitiatorSettings loadedSettings;
        std::vector<PersistentTarget> loadedTargets;
        std::vector<DiscoveryPortal> loadedPortals;

        if (initiator_config_json::loadConfigFromJsonFile(
                path.string(),
                kConfigVersion,
                loadedSettings,
                loadedTargets,
                loadedPortals)) {
            // Commit the parsed state.
            m_initiatorSettings = loadedSettings;
            m_targets           = std::move(loadedTargets);
            m_discoveryPortals  = std::move(loadedPortals);
            IscsiLogger::instance()->info("Config",
                "Loaded initiator config from: " + path.string());
            return;
        }

        // Reset defaults before trying the next fallback config path.
        // A config that fails to load is reset to defaults.
        initDefaults();
    }
}

void ConfigManager::initDefaults() {
    m_initiatorSettings = InitiatorSettings{};
    m_initiatorSettings.initiatorName = generateDefaultIQN();
    m_targets.clear();
    m_discoveryPortals.clear();
}
