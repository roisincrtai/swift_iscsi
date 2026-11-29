cmake_minimum_required(VERSION 3.25)

# CetusISCSI — Cross-platform iSCSI Implementation
#
# Presets (recommended):
#   cmake --preset default                # configure macOS (Xcode) — default
#   cmake --build --preset default        # build + auto-sign + auto-DMG
#
# Other platforms:
#   cmake --preset linux                  # Linux (Makefiles)
#   cmake --preset windows                # Windows (VS 2022)
#   cmake --build --preset linux          # build Linux Release
#   cmake --build --preset windows        # build Windows Release
#
# macOS deploy targets (standalone):
#   cmake --build build/artifacts --target sign     # sign app → build/dist/
#   cmake --build build/artifacts --target dmg      # create DMG from signed app
#   cmake --build build/artifacts --target deploy   # sign + DMG (convenience)
#
# Output layout:
#   build/artifacts/  — CMake build intermediates (binaryDir)
#   build/unsigned/   — unsigned build output
#   build/dist/       — signed app + DMG installer
#   build/lib/        — static/shared libraries
#
# Code signing:
#   Auto-detects from keychain. Override:
#   cmake --preset default -DCODE_SIGN_IDENTITY="Developer ID Application: You (TEAMID)"
#   cmake --preset default -DCODE_SIGN_IDENTITY="-"   # force ad-hoc
#
# Manual (without presets):
#   cmake -S . -B build/artifacts -GXcode           # macOS
#   cmake -S . -B build/artifacts                   # Linux
#   cmake -S . -B build/artifacts -G "Visual Studio 17 2022"  # Windows
#   cmake --build build/artifacts --config Release
#
# Clean:
#   cmake --build build/artifacts --target clean    # clean artifacts
#   rm -rf build/                         # full clean

# ============================================================================
# In-source build guard — all generated files must stay under build/
# ============================================================================
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR
        "\nIn-source builds are not allowed.\n"
        "All CMake-generated files (CMakeCache.txt, CMakeFiles/, cmake_install.cmake)\n"
        "must go into the build/ directory, not the source tree.\n\n"
        "Run one of:\n"
        "  cmake --preset default           (macOS — recommended)\n"
        "  cmake -S . -B build -GXcode      (macOS manual)\n"
        "  cmake -S . -B build              (Linux/Windows manual)\n\n"
        "If you already ran cmake in the source root, clean up first:\n"
        "  rm -rf CMakeCache.txt CMakeFiles/ cmake_install.cmake\n"
    )
endif()

# On macOS, enable Swift for SwiftUI layer
if(APPLE)
    project(CetusISCSI VERSION 0.3.0 LANGUAGES C CXX Swift)
    set(CMAKE_Swift_LANGUAGE_VERSION 5.9)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS deployment target")
else()
    project(CetusISCSI VERSION 0.3.0 LANGUAGES C CXX)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Output directories — unsigned/ and dist/ go under build/, not build/artifacts/
# build/artifacts/ is the CMake binaryDir (intermediates only)
# build/unsigned/ — unsigned build output
# build/dist/    — signed app + DMG installer
# build/lib/     — static/shared libraries
set(BUILD_OUTPUT_ROOT "${CMAKE_SOURCE_DIR}/build")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${BUILD_OUTPUT_ROOT}/unsigned)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${BUILD_OUTPUT_ROOT}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${BUILD_OUTPUT_ROOT}/lib)

# Multi-config generators (Xcode) need per-config output directories
foreach(CONFIG Release Debug RelWithDebInfo MinSizeRel)
    string(TOUPPER ${CONFIG} CONFIG_UPPER)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${BUILD_OUTPUT_ROOT}/unsigned)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${BUILD_OUTPUT_ROOT}/lib)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${CONFIG_UPPER} ${BUILD_OUTPUT_ROOT}/lib)
endforeach()

# Shared C++ library (iSCSI/SCSI protocol + networking)
add_subdirectory(src/shared)

# DriverKit extension (standalone target)
add_subdirectory(src/driver)

# Target application (iSCSI server)
# - macOS: SwiftUI app bundle (cmake -GXcode)
# - Linux/Windows: Headless C++ server
add_subdirectory(src/target)

# Initiator application (iSCSI client)
add_subdirectory(src/initiator)

# posix-istgt — reference iSCSI target (istgt), ported to standard POSIX.
# Used only as an external oracle to verify our target and initiator;
# built into build/posix-istgt/. Ships its own minimal libevent replacement
# (poll(2)-based), so no 3rd-party libevent is required.
# Disabled on Windows — the port is POSIX-only.
# scsi-conformance — SCSI command conformance tests through the initiator's
# iSCSI core; built into build/bin/.
option(ENABLE_SCSI_CONFORMANCE "Build the scsi-conformance test tool" ON)
if(ENABLE_SCSI_CONFORMANCE)
    add_subdirectory(src/tools/scsi-conformance)
endif()

# iscsi-stress — concurrency, robustness and stability tests; build/bin/.
option(ENABLE_ISCSI_STRESS "Build the iscsi-stress test tool" ON)
if(ENABLE_ISCSI_STRESS AND NOT WIN32)
    add_subdirectory(src/tools/iscsi-stress)
endif()

option(ENABLE_POSIX_ISTGT "Build posix-istgt reference target (POSIX only)" ON)
if(ENABLE_POSIX_ISTGT AND NOT WIN32)
    add_subdirectory(src/tools/posix-istgt)
endif()
