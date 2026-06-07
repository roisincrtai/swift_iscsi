// platform_paths.cpp — Linux implementation
// Uses getpwuid() for reliable home directory lookup.

#ifdef __linux__

#include "../platform_paths.h"
#include <filesystem>
#include <cstdlib>
#include <pwd.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace platform {

std::string getHomeDirectory() {
    // Prefer getpwuid for reliability (HOME can be overridden)
    struct passwd *pw = getpwuid(getuid());
    if (pw && pw->pw_dir) {
        return std::string(pw->pw_dir);
    }
    // Fallback to HOME environment variable
    const char *env = std::getenv("HOME");
    return env ? std::string(env) : "/tmp";
}

std::string getConfigDirectory() {
    std::string dir = getHomeDirectory() + "/.swiftiscsi";
    fs::create_directories(dir);
    return dir;
}

std::string getConfigFilePath() {
    return getConfigDirectory() + "/iscsi_target.json";
}

std::string getDefaultDiskPath() {
    return getHomeDirectory() + "/Documents/VirtualDisks";
}

} // namespace platform

#endif // __linux__
