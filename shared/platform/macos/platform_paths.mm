// platform_paths.mm — macOS implementation (Objective-C++ for Foundation framework)
// Uses NSHomeDirectory() which automatically respects sandbox:
//   - Sandbox ON:  ~/Library/Containers/<bundle-id>/Data
//   - Sandbox OFF: /Users/<username>

#ifdef __APPLE__

#include "../platform_paths.h"
#include <filesystem>
#include <Foundation/Foundation.h>

namespace fs = std::filesystem;

namespace platform {

std::string getHomeDirectory() {
    @autoreleasepool {
        NSString *home = NSHomeDirectory();
        if (home) {
            return std::string([home UTF8String]);
        }
    }
    // Fallback (should never happen on macOS)
    const char *env = std::getenv("HOME");
    return env ? std::string(env) : "/tmp";
}

std::string getConfigDirectory() {
    std::string dir = getHomeDirectory() + "/Documents/swiftiscsi/config";
    fs::create_directories(dir);
    return dir;
}

std::string getConfigFilePath() {
    return getConfigDirectory() + "/iscsi_target.json";
}

std::string getDefaultDiskPath() {
    std::string dir = getHomeDirectory() + "/Documents/swiftiscsi/virtual_disk";
    fs::create_directories(dir);
    return dir;
}

} // namespace platform

#endif // __APPLE__
