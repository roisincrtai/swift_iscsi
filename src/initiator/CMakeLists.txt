cmake_minimum_required(VERSION 3.25)

# Cetus iSCSI Initiator Application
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
    ${CMAKE_SOURCE_DIR}/src/common/ui/RealtimePlotView.swift
    ${CMAKE_SOURCE_DIR}/src/common/ui/FormatHelpers.swift
    ${CMAKE_SOURCE_DIR}/src/common/ui/StandardMenus.swift
    ${CMAKE_SOURCE_DIR}/src/common/logging/LogFormatting.swift

    src/initiator_app.swift
    src/ui/mainwindow.swift
    src/ui/targetlistwidget.swift
    src/ui/discoverdialog.swift
    src/ui/chap_keychain.swift
    src/ui/add_target_dialog.swift
    src/ui/settings_dialog.swift
    src/ui/settingsdialog.swift
    src/ui/realtime_plot_widget.swift
    src/ui/initiator_stats_widget.swift
    src/ui/sessionwidget.swift
    src/ui/log_widget.swift

    # Bonjour (mDNS / DNS-SD) browser.  Browses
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
        # Mirrors src/target/src/config/target_config_manager_json.mm.
        src/config/config_manager_json.mm
    )

    list(APPEND INITIATOR_SWIFT_SOURCES
        src/driver_loader/macos/DriverLoader.swift
    )

    set(APP_ICON "${CMAKE_CURRENT_SOURCE_DIR}/resources/cetusiscsi_initiator.icns")
    set_source_files_properties(${APP_ICON} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(APP_LICENSE "${CMAKE_SOURCE_DIR}/license.txt")
    set_source_files_properties(${APP_LICENSE} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")
    set(APP_PRIVACY "${CMAKE_SOURCE_DIR}/src/common/PrivacyInfo.xcprivacy")
    set_source_files_properties(${APP_PRIVACY} PROPERTIES MACOSX_PACKAGE_LOCATION "Resources")

    add_executable(CetusISCSI-Initiator MACOSX_BUNDLE
        ${INITIATOR_CPP_SOURCES}
        ${INITIATOR_SWIFT_SOURCES}
        ${APP_ICON}
        ${APP_LICENSE}
        ${APP_PRIVACY}
    )
else()
    # Non-Apple builds get a stub that returns false for both save/load,
    # so ConfigManager falls back to in-memory defaults (headless smoke
    # tests don't need persisted config).
    list(APPEND INITIATOR_CPP_SOURCES
        src/config/config_manager_json_stub.cpp
    )

    add_executable(CetusISCSI-Initiator
        ${INITIATOR_CPP_SOURCES}
        src/main_headless.cpp
    )
endif()

target_compile_features(CetusISCSI-Initiator PRIVATE cxx_std_17)

target_include_directories(CetusISCSI-Initiator PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    src
    src/config
    src/iscsi
    src/bridge
    src/bonjour
    src/driver_loader/macos
    ${CMAKE_SOURCE_DIR}/src/driver/macos/CetusISCSIDext
    ${CMAKE_SOURCE_DIR}/src/common
    ${CMAKE_SOURCE_DIR}/src/common/iscsi
    ${CMAKE_SOURCE_DIR}/src/common/net
)

target_link_libraries(CetusISCSI-Initiator PRIVATE iscsi_shared)

if(APPLE)
    # DriverKit DEXT must be built/staged before initiator deploy embeds it.
    add_dependencies(CetusISCSI-Initiator CetusISCSIDext)

    target_link_libraries(CetusISCSI-Initiator PUBLIC
        "-framework Foundation"
        "-framework AppKit"
        "-framework SwiftUI"
        "-framework AppIntents"
        "-framework Security"
    )

    # Suppress duplicate libc++ linker noise from mixed Swift/C++ link steps.
    target_link_options(CetusISCSI-Initiator PRIVATE "-Wl,-no_warn_duplicate_libraries")

    set_target_properties(CetusISCSI-Initiator PROPERTIES
        Swift_MODULE_NAME CetusISCSIInitiator
    )

    set_target_properties(CetusISCSI-Initiator PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_ICON_FILE "cetusiscsi_initiator.icns"
        MACOSX_FRAMEWORK_IDENTIFIER "com.cetuslab.cetusiscsi.initiator"
        OUTPUT_NAME "Cetus iSCSI Initiator"
        MACOSX_BUNDLE_EXECUTABLE_NAME "Cetus iSCSI Initiator"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.cetuslab.cetusiscsi.initiator"
        XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.cetuslab.cetusiscsi.initiator"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        XCODE_ATTRIBUTE_MACOSX_DEPLOYMENT_TARGET "14.0"
        XCODE_ATTRIBUTE_SWIFT_VERSION "5.9"
        XCODE_ATTRIBUTE_CLANG_CXX_LANGUAGE_STANDARD "c++17"
        XCODE_ATTRIBUTE_SWIFT_OBJC_INTEROP_MODE "objcxx"
        XCODE_ATTRIBUTE_OTHER_SWIFT_FLAGS "-cxx-interoperability-mode=default -Xcc -fmodule-map-file=${CMAKE_CURRENT_SOURCE_DIR}/src/bridge/module.modulemap -Xcc -fmodule-map-file=${CMAKE_SOURCE_DIR}/src/common/module.modulemap"
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS "${CMAKE_CURRENT_SOURCE_DIR}/CetusISCSI-Initiator.entitlements"
    )

    # Keep build/unsigned truly unsigned; deployment signing is handled by macdeploy.sh.
    set_target_properties(CetusISCSI-Initiator PROPERTIES
        XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED "NO"
        XCODE_ATTRIBUTE_CODE_SIGNING_REQUIRED "NO"
        XCODE_ATTRIBUTE_CODE_SIGN_IDENTITY "-"
    )
else()
    find_package(Threads REQUIRED)
    target_link_libraries(CetusISCSI-Initiator PRIVATE Threads::Threads)

    if(WIN32)
        target_link_libraries(CetusISCSI-Initiator PRIVATE ws2_32 wsock32)
    endif()
endif()

set_target_properties(CetusISCSI-Initiator PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${BUILD_OUTPUT_ROOT}/unsigned"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${BUILD_OUTPUT_ROOT}/unsigned"
)

if(APPLE)
    set(DEPLOY_DIR "${BUILD_OUTPUT_ROOT}/dist")
    set(UNSIGNED_APP "${BUILD_OUTPUT_ROOT}/unsigned/Cetus iSCSI Initiator.app")
    set(UNSIGNED_BIN "${UNSIGNED_APP}/Contents/MacOS/Cetus iSCSI Initiator")
    set(MACDEPLOY_SCRIPT "${CMAKE_SOURCE_DIR}/src/scripts/macos/macdeploy.sh")
    set(STRIP_SIGNATURE_SCRIPT "${CMAKE_SOURCE_DIR}/src/scripts/macos/strip_signature.sh")

    # Sign + bundle initiator into build/dist (build/unsigned remains unsigned).
    add_custom_target(sign-initiator
        DEPENDS CetusISCSI-Initiator
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Signing Cetus iSCSI Initiator.app -> build/dist/"
    )

    add_custom_target(deploy-initiator DEPENDS sign-initiator)

    # Auto-deploy: copy unsigned app from build/unsigned to build/dist, then sign/package there.
    add_custom_command(TARGET CetusISCSI-Initiator POST_BUILD
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_APP}"
        COMMAND /bin/zsh "${STRIP_SIGNATURE_SCRIPT}" "${UNSIGNED_BIN}"
        COMMAND /bin/rm -rf "${UNSIGNED_APP}/Contents/_CodeSignature"
        COMMAND /bin/zsh "${MACDEPLOY_SCRIPT}"
            "${UNSIGNED_APP}" "${DEPLOY_DIR}" "${PROJECT_VERSION}" "${CODE_SIGN_IDENTITY}"
        COMMENT "Auto-deploy initiator: sign + DMG"
    )
endif()
