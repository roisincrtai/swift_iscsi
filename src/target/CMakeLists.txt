cmake_minimum_required(VERSION 3.25)

# Cetus iSCSI Target Application
# - macOS: Swift UI + C++ core (use cmake -GXcode)
# - Linux/Windows: C++ headless server (use cmake -G "Unix Makefiles" or cmake -G "Visual Studio 17 2022")

# ============================================================================
# C++ sources (all platforms)
# ============================================================================

set(TARGET_CPP_SOURCES
    # Config layer
    src/config/iscsi_config.h
    src/config/iscsi_config.cpp
    src/config/target_config_manager.h
    src/config/target_config_manager.cpp
    # JSON I/O is platform-conditional — see the if(APPLE)/else() blocks
    # further down.  Apple builds link target_config_manager_json.mm
    # (NSJSONSerialization, same engine as Swift's JSONSerialization);
    # non-Apple headless builds link target_config_manager_json_stub.cpp.

    # iSCSI session layer (RFC 3720)
    src/iscsi/iscsi_target.h
    src/iscsi/iscsi_target.cpp
    src/iscsi/iscsi_target_session.h
    src/iscsi/iscsi_target_session.cpp
    src/iscsi/iscsi_target_connection.h
    src/iscsi/iscsi_target_connection.cpp
    src/iscsi/iscsi_portal.h
    src/iscsi/iscsi_portal.cpp
    src/iscsi/session_context.h
    src/iscsi/session_context.cpp

    # Storage/LUN layer
    src/lun/lun_manager.h
    src/lun/lun_manager.cpp
    src/storage/disk_manager.h
    src/storage/disk_manager.cpp
    src/storage/virtual_disk_store.h
    src/storage/virtual_disk_store.cpp

    # Version
    src/version.h

    # Swift bridge C API
    src/bridge/target_bridge.h
    src/bridge/target_bridge.cpp

    # Bonjour / mDNS target advertising (macOS uses <dns_sd.h>; a no-op
    # shim is compiled on non-Apple platforms so the C++ core keeps
    # building headless on Linux/Windows).
    src/bonjour/bonjour_publisher.h
    src/bonjour/bonjour_publisher.cpp
)

# ============================================================================
# Swift UI sources (macOS only)
# ============================================================================

set(TARGET_SWIFT_SOURCES
    # Shared UI helpers (used by both target and initiator)
    ${CMAKE_SOURCE_DIR}/src/common/ui/RealtimePlotView.swift
    ${CMAKE_SOURCE_DIR}/src/common/ui/FormatHelpers.swift
    ${CMAKE_SOURCE_DIR}/src/common/ui/StandardMenus.swift
    ${CMAKE_SOURCE_DIR}/src/common/logging/LogFormatting.swift

    # Config (Swift-side JSON persistence — matches Qt TargetConfigManager)
    src/ui/ConfigManager.swift

    # Bridge layer
    src/bridge/SessionManager.swift

    # App entry + main layout (port of target_mainwindow)
    src/ui/CetusISCSITargetApp.swift
    src/ui/ContentView.swift
    src/ui/TargetViewModel.swift

    # Dashboard views (ports of *_dashboard_widget / dashboard_widget)
    src/ui/DashboardView.swift
    src/ui/StorageDashboardView.swift
    src/ui/TargetsDashboardView.swift
    src/ui/LunsDashboardView.swift

    # Detail views (embedded in target_mainwindow stacked widget)
    src/ui/DiskDetailView.swift
    src/ui/TargetDetailView.swift
    src/ui/LunDetailView.swift

    # Session views (ports of session_monitor_widget / sessionsWidget)
    src/ui/SessionsView.swift
    src/ui/SessionMonitorView.swift

    # Stats panel (port of stats_panel_widget)
    src/ui/StatsPanelView.swift

    # LUN management (port of lun_widget)
    src/ui/LunManagementView.swift

    # Log view (port of log_widget)
    src/ui/LogView.swift

    # Settings & dialogs (ports of settings_dialog / target_settings_dialog / create_*_dialog)
    src/ui/SettingsView.swift
    src/ui/TargetSettingsSheet.swift
    src/ui/CreateTargetSheet.swift
    src/ui/CreateDiskSheet.swift
    src/ui/CreateLunSheet.swift
)

# ============================================================================
# Target executable
# ============================================================================

if(APPLE)
    # App icon resource
    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/cetusiscsi_target.icns")
    set_source_files_properties(${APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(APP_LICENSE "${CMAKE_SOURCE_DIR}/license.txt")
    set_source_files_properties(${APP_LICENSE} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(APP_PRIVACY "${CMAKE_SOURCE_DIR}/src/common/PrivacyInfo.xcprivacy")
    set_source_files_properties(${APP_PRIVACY} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")

    # Foundation-backed JSON I/O for target config.  Uses NSJSONSerialization
    # (the same JSON engine as Swift's JSONSerialization / JSONEncoder) so
    # files on disk are byte-for-byte interoperable with the Swift-side
    # reader in src/ui/ConfigManager.swift.
    list(APPEND TARGET_CPP_SOURCES
        src/config/target_config_manager_json.mm
    )

    # macOS: App bundle with Swift UI + C++ core
    add_executable(CetusISCSI-Target MACOSX_BUNDLE
        ${TARGET_CPP_SOURCES}
        ${TARGET_SWIFT_SOURCES}
        ${APP_ICON}
        ${APP_LICENSE}
        ${APP_PRIVACY}
    )
else()
    # Linux/Windows: Headless C++ server (no Swift, no UI)
    add_executable(CetusISCSI-Target
        ${TARGET_CPP_SOURCES}
        # No Foundation outside Apple — target config save/load becomes a
        # no-op and TargetConfigManager always starts from in-memory defaults.
        src/config/target_config_manager_json_stub.cpp
        # TODO: Add src/main_headless.cpp for CLI entry point on Linux/Windows
    )
endif()

# ============================================================================
# Compile settings
# ============================================================================

target_compile_features(CetusISCSI-Target PRIVATE cxx_std_17)

target_include_directories(CetusISCSI-Target PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    src
    src/bonjour
    src/config
    src/iscsi
    src/lun
    src/storage
    ${CMAKE_SOURCE_DIR}/src/common
    ${CMAKE_SOURCE_DIR}/src/common/iscsi
    ${CMAKE_SOURCE_DIR}/src/common/scsi
    ${CMAKE_SOURCE_DIR}/src/common/net
)

# Link against shared iSCSI library
target_link_libraries(CetusISCSI-Target PRIVATE iscsi_shared)

# ============================================================================
# Platform-specific settings
# ============================================================================

if(APPLE)
    # macOS frameworks
    target_link_libraries(CetusISCSI-Target PUBLIC
        "-framework Foundation"
        "-framework AppKit"
        "-framework SwiftUI"
        "-framework AppIntents"
        "-framework Security"
    )

    # Suppress duplicate libc++ linker noise from mixed Swift/C++ link steps.
    target_link_options(CetusISCSI-Target PRIVATE "-Wl,-no_warn_duplicate_libraries")

    # Swift module name
    set_target_properties(CetusISCSI-Target PROPERTIES
        Swift_MODULE_NAME CetusISCSITarget
    )

    # macOS app bundle + Swift/C++ interop
    set_target_properties(CetusISCSI-Target PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_FRAMEWORK_IDENTIFIER "com.cetuslab.cetusiscsi.target"
        OUTPUT_NAME "Cetus iSCSI Target"
        MACOSX_BUNDLE_EXECUTABLE_NAME "Cetus iSCSI Target"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.cetuslab.cetusiscsi.target"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.cetuslab.cetusiscsi.target"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        XCODE_ATTRIBUTE_MACOSX_DEPLOYMENT_TARGET "14.0"
        XCODE_ATTRIBUTE_SWIFT_VERSION "5.9"
        XCODE_ATTRIBUTE_CLANG_CXX_LANGUAGE_STANDARD "c++17"
        # Swift C++ Interoperability (Swift 5.9+)
        XCODE_ATTRIBUTE_SWIFT_OBJC_INTEROP_MODE "objcxx"
        XCODE_ATTRIBUTE_OTHER_SWIFT_FLAGS "-cxx-interoperability-mode=default -Xcc -fmodule-map-file=${CMAKE_CURRENT_SOURCE_DIR}/src/bridge/module.modulemap -Xcc -fmodule-map-file=${CMAKE_SOURCE_DIR}/src/common/module.modulemap"
    )

    # Entitlements — sandbox OFF (matches Qt reference)
    set_target_properties(CetusISCSI-Target PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_CURRENT_SOURCE_DIR}/CetusISCSI-Target.entitlements"
    )

    # Keep build/unsigned truly unsigned; deployment signing is handled by macdeploy.sh.
    set_target_properties(CetusISCSI-Target PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO"
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
    )

else()
    # Linux/Windows: pthreads
    find_package(Threads REQUIRED)
    target_link_libraries(CetusISCSI-Target PRIVATE Threads::Threads)

    if(WIN32)
        target_link_libraries(CetusISCSI-Target PRIVATE ws2_32 wsock32)
    endif()
endif()

# Output location (set per-config for Xcode multi-config generator)
set_target_properties(CetusISCSI-Target PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${BUILD_OUTPUT_ROOT}/unsigned"
)

# ============================================================================
# macOS Deploy Pipeline (sign + DMG)
# ============================================================================
#
# Layout (matches Qt reference project):
#   build/unsigned/ — unsigned build output
#   build/dist/    — signed app bundle + DMG installer
#
# Custom targets:
#   cmake --build build/artifacts --target sign   — sign app → build/dist/
#   cmake --build build --target dmg    — create DMG from signed app
#   cmake --build build --target deploy — sign + DMG (convenience)
#
# Auto-deploy: default build auto-runs sign + DMG (macOS only)
#
# Code signing:
#   Auto-detects certificate from keychain:
#     1. "Apple Development: ..."  (dev testing with provisioning profile)
#     2. "Developer ID Application: ..."  (distribution outside App Store)
#     3. Falls back to ad-hoc ("-") if no certificate found
#
#   Override: cmake --preset default -DCODE_SIGN_IDENTITY="Developer ID Application: You (TEAMID)"
#             cmake --preset default -DCODE_SIGN_IDENTITY="-"  # force ad-hoc
#

if(APPLE)
    set(DEPLOY_DIR "${BUILD_OUTPUT_ROOT}/dist")
    set(UNSIGNED_APP "${BUILD_OUTPUT_ROOT}/unsigned/Cetus iSCSI Target.app")
    set(UNSIGNED_BIN "${UNSIGNED_APP}/Contents/MacOS/Cetus iSCSI Target")
    set(SIGNED_APP "${DEPLOY_DIR}/Cetus iSCSI Target.app")
    set(DMG_OUTPUT "${DEPLOY_DIR}/Cetus iSCSI Target-${PROJECT_VERSION}.dmg")

    set(MACDEPLOY_SCRIPT "${CMAKE_SOURCE_DIR}/src/scripts/macos/macdeploy.sh")
    set(STRIP_SIGNATURE_SCRIPT "${CMAKE_SOURCE_DIR}/src/scripts/macos/strip_signature.sh")

    # --- sign target ---
    # Runs macdeploy.sh which copies unsigned .app to deploy/, codesigns with
    # auto-detected or user-specified identity, and creates DMG.
    # Mirrors Qt macdeploy.sh deploy_app() flow.
    add_custom_target(sign
        DEPENDS CetusISCSI-Target
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Signing Cetus iSCSI Target.app → build/dist/"
    )

    # --- dmg target (alias — macdeploy.sh always creates DMG) ---
    add_custom_target(dmg DEPENDS sign)

    # --- deploy target (convenience: sign + dmg) ---
    add_custom_target(deploy DEPENDS dmg)

    # --- Auto-deploy: POST_BUILD runs sign + DMG after every build ---
    add_custom_command(TARGET CetusISCSI-Target POST_BUILD
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Auto-deploy: sign + DMG"
    )
endif()
