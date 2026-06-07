// platform_paths.cpp — Windows implementation
// Uses USERPROFILE for home directory.

#ifdef _WIN32

#include "../platform_paths.h"
#include <filesystem>
#include <cstdlib>

namespace fs = std::filesystem;

namespace platform {

std::string getHomeDirectory() {
    // Primary: USERPROFILE (e.g. C:\Users\username)
    const char *profile = std::getenv("USERPROFILE");
    if (profile) {
        return std::string(profile);
    }
    // Fallback: HOMEDRIVE + HOMEPATH (e.g. C: + \Users\username)
    const char *drive = std::getenv("HOMEDRIVE");
    const char *path = std::getenv("HOMEPATH");
    if (drive && path) {
        return std::string(drive) + std::string(path);
    }
    return "C:\\";
}

std::string getConfigDirectory() {
    std::string dir = getHomeDirectory() + "\\.swiftiscsi";
    fs::create_directories(dir);
    return dir;
}

std::string getConfigFilePath() {
    return getConfigDirectory() + "\\iscsi_target.json";
}

std::string getDefaultDiskPath() {
    return getHomeDirectory() + "\\Documents\\VirtualDisks";
}

} // namespace platform

#endif // _WIN32
