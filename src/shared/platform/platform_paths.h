// platform_paths.h — Cross-platform path helpers
// On macOS with sandbox ON, NSHomeDirectory() returns the container path
// (e.g. ~/Library/Containers/com.cetuslab.cetusiscsi.target/Data), and this is automatic.
// On macOS with sandbox OFF, it returns the real home directory.
// On Linux, uses getpwuid(getuid())->pw_dir.
// On Windows, uses USERPROFILE environment variable or SHGetKnownFolderPath.

#ifndef PLATFORM_PATHS_H
#define PLATFORM_PATHS_H

#include <string>

namespace platform {

/// Returns the user's home directory.
/// - macOS: NSHomeDirectory() (respects sandbox container automatically)
/// - Linux: getpwuid(getuid())->pw_dir (fallback: $HOME)
/// - Windows: %USERPROFILE% (fallback: %HOMEDRIVE%%HOMEPATH%)
std::string getHomeDirectory();

/// Returns the application config directory.
/// Creates the directory if it does not exist.
/// Result:
/// - macOS: <home>/Documents/cetusiscsi/config/
/// - Linux/Windows: platform-specific app config dir
std::string getConfigDirectory();

/// Returns the full path to the config file.
/// Result:
/// - macOS: <home>/Documents/cetusiscsi/config/iscsi_target.json
/// - Linux/Windows: platform-specific config file path
std::string getConfigFilePath();

/// Returns the default virtual disk directory.
/// Result:
/// - macOS: <home>/Documents/cetusiscsi/virtual_disk/
/// - Linux/Windows: platform-specific default disk path
std::string getDefaultDiskPath();

} // namespace platform

#endif // PLATFORM_PATHS_H
