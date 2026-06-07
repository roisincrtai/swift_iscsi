cmake_minimum_required(VERSION 3.25)

# Swift iSCSI Initiator Application
# - macOS: SwiftUI app bundle + C++ core
# - Linux/Windows: headless C++ entry point

set(INITIATOR_CPP_SOURCES
    src/config/config_manager.h
    src/config/config_manager.cpp
    # JSON I/O helpers — Apple impl (.mm) and non-Apple stub are
    # added below per-platform so only one is compiled per build.

    src/iscsi/iscsi_connection.h
    src/iscsi/iscsi_connection.cpp
    src/iscsi/iscsi_session.h
    src/iscsi/iscsi_session.cpp
    src/iscsi/iscsi_session_context.h
    src/iscsi/iscsi_session_context.cpp
    src/iscsi/iscsi_discovery.h
    src/iscsi/iscsi_discovery.cpp
    src/iscsi/iscsi_initiator.h
    src/iscsi/iscsi_initiator.cpp
    src/iscsi/scsi_cdb_decoder.h
    src/iscsi/scsi_cdb_decoder.cpp

    src/bridge/initiator_bridge.h
    src/bridge/initiator_bridge.cpp

    src/version.h
)

set(INITIATOR_SWIFT_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/ui/RealtimePlotView.swift
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/ui/FormatHelpers.swift
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/logging/LogFormatting.swift

    src/initiator_app.swift
    src/ui/mainwindow.swift
    src/ui/targetlistwidget.swift
    src/ui/discoverdialog.swift
    src/ui/add_target_dialog.swift
    src/ui/settings_dialog.swift
    src/ui/settingsdialog.swift
    src/ui/realtime_plot_widget.swift
    src/ui/initiator_stats_widget.swift
    src/ui/sessionwidget.swift
    src/ui/log_widget.swift

    # Bonjour (mDNS / DNS-SD) browser — 2026-04-24 feature.  Browses
    # _iscsi._tcp.local. and exposes resolved targets in the sidebar's
    # "Bonjour" node.  All three files are macOS-only (Darwin dns_sd).
    src/bonjour/BonjourTarget.swift
    src/bonjour/BonjourBrowser.swift
    src/bonjour/BonjourNodeView.swift
)

if(APPLE)
    list(APPEND INITIATOR_CPP_SOURCES
        src/driver_loader/macos/dext_bridge.h
        src/driver_loader/macos/dext_bridge.cpp

        # NSJSONSerialization-based config persistence (Foundation).
        # Mirrors target/src/config/target_config_manager_json.mm.
        src/config/config_manager_json.mm
    )

    list(APPEND INITIATOR_SWIFT_SOURCES
        src/driver_loader/macos/DriverLoader.swift
    )

    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/swiftiscsi_initiator.icns")
    set_source_files_properties(${APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(APP_LICENSE "${CMAKE_CURRENT_SOURCE_DIR}/../license.txt")
    set_source_files_properties(${APP_LICENSE} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")

    add_executable(SwiftISCSI-Initiator MACOSX_BUNDLE
        ${INITIATOR_CPP_SOURCES}
        ${INITIATOR_SWIFT_SOURCES}
        ${APP_ICON}
        ${APP_LICENSE}
    )
else()
    # Non-Apple builds get a stub that returns false for both save/load,
    # so ConfigManager falls back to in-memory defaults (headless smoke
    # tests don't need persisted config).
    list(APPEND INITIATOR_CPP_SOURCES
        src/config/config_manager_json_stub.cpp
    )

    add_executable(SwiftISCSI-Initiator
        ${INITIATOR_CPP_SOURCES}
        src/main_headless.cpp
    )
endif()

target_compile_features(SwiftISCSI-Initiator PRIVATE cxx_std_17)

target_include_directories(SwiftISCSI-Initiator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    src
    src/config
    src/iscsi
    src/bridge
    src/bonjour
    src/driver_loader/macos
    ${CMAKE_CURRENT_SOURCE_DIR}/../driver/macos/SwiftISCSIDext
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/iscsi
    ${CMAKE_CURRENT_SOURCE_DIR}/../shared/net
)

target_link_libraries(SwiftISCSI-Initiator PRIVATE iscsi_shared)

if(APPLE)
    # DriverKit DEXT must be built/staged before initiator deploy embeds it.
    add_dependencies(SwiftISCSI-Initiator SwiftISCSIDext)

    target_link_libraries(SwiftISCSI-Initiator PUBLIC
        "-framework Foundation"
        "-framework AppKit"
        "-framework SwiftUI"
        "-framework AppIntents"
        "-framework Security"
    )

    # Suppress duplicate libc++ linker noise from mixed Swift/C++ link steps.
    target_link_options(SwiftISCSI-Initiator PRIVATE "-Wl,-no_warn_duplicate_libraries")

    set_target_properties(SwiftISCSI-Initiator PROPERTIES
        Swift_MODULE_NAME SwiftISCSIInitiator
    )

    set_target_properties(SwiftISCSI-Initiator PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_ICON_FILE "swiftiscsi_initiator.icns"
        MACOSX_FRAMEWORK_IDENTIFIER "com.swiftiscsi.initiator"
        OUTPUT_NAME "Swift iSCSI Initiator"
        MACOSX_BUNDLE_EXECUTABLE_NAME "Swift iSCSI Initiator"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.swiftiscsi.initiator"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.swiftiscsi.initiator"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        XCODE_ATTRIBUTE_MACOSX_DEPLOYMENT_TARGET "14.0"
        XCODE_ATTRIBUTE_SWIFT_VERSION "5.9"
        XCODE_ATTRIBUTE_CLANG_CXX_LANGUAGE_STANDARD "c++17"
        XCODE_ATTRIBUTE_SWIFT_OBJC_INTEROP_MODE "objcxx"
        XCODE_ATTRIBUTE_OTHER_SWIFT_FLAGS "-cxx-interoperability-mode=default -Xcc -fmodule-map-file=${CMAKE_CURRENT_SOURCE_DIR}/src/bridge/module.modulemap -Xcc -fmodule-map-file=${CMAKE_CURRENT_SOURCE_DIR}/../shared/module.modulemap"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_CURRENT_SOURCE_DIR}/SwiftISCSI-Initiator.entitlements"
    )

    # Keep build/unsigned truly unsigned; deployment signing is handled by macdeploy.sh.
    set_target_properties(SwiftISCSI-Initiator PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO"
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(SwiftISCSI-Initiator PRIVATE Threads::Threads)

    if(WIN32)
        target_link_libraries(SwiftISCSI-Initiator PRIVATE ws2_32 wsock32)
    endif()
endif()

set_target_properties(SwiftISCSI-Initiator PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${BUILD_OUTPUT_ROOT}/unsigned"
)

if(APPLE)
    set(DEPLOY_DIR "${BUILD_OUTPUT_ROOT}/dist")
    set(UNSIGNED_APP "${BUILD_OUTPUT_ROOT}/unsigned/Swift iSCSI Initiator.app")
    set(UNSIGNED_BIN "${UNSIGNED_APP}/Contents/MacOS/Swift iSCSI Initiator")
    set(MACDEPLOY_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/macos/macdeploy.sh")
    set(STRIP_SIGNATURE_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/../scripts/macos/strip_signature.sh")

    # Sign + bundle initiator into build/dist (build/unsigned remains unsigned).
    add_custom_target(sign-initiator
        DEPENDS SwiftISCSI-Initiator
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Signing Swift iSCSI Initiator.app -> build/dist/"
    )

    add_custom_target(deploy-initiator DEPENDS sign-initiator)

    # Auto-deploy: copy unsigned app from build/unsigned to build/dist, then sign/package there.
    add_custom_command(TARGET SwiftISCSI-Initiator POST_BUILD
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Auto-deploy initiator: sign + DMG"
    )
endif()
