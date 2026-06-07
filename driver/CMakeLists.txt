cmake_minimum_required(VERSION 3.25)

# HPiSCSI DriverKit extension (standalone from initiator app)
if(NOT APPLE)
    message(STATUS "HPiSCSIDext is macOS-only; skipping driver target")
    return()
endif()

set(HPISCSI_DEXT_BUNDLE_ID "com.swiftiscsi.initiator.dext.vhba")
set(HPISCSI_DEXT_PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/macos/HPiSCSIDext.xcodeproj")
set(HPISCSI_DEXT_PBXPROJ "${HPISCSI_DEXT_PROJECT}/project.pbxproj")

if(NOT EXISTS "${HPISCSI_DEXT_PBXPROJ}")
    message(FATAL_ERROR
        "Missing DriverKit project: ${HPISCSI_DEXT_PBXPROJ}\n"
        "Expected HPiSCSIDext.xcodeproj under driver/macos/."
    )
endif()

find_program(XCODEBUILD_EXECUTABLE xcodebuild REQUIRED)

set(HPISCSI_DEXT_SOURCES
    macos/HPiSCSIDext/HPiSCSIDextVHBA.iig
    macos/HPiSCSIDext/HPiSCSIDextVHBA.cpp
    macos/HPiSCSIDext/HPiSCSIDextUserClient.iig
    macos/HPiSCSIDext/HPiSCSIDextUserClient.cpp
    macos/HPiSCSIDext/HPiSCSIDextSharedTypes.h
    macos/HPiSCSIDext/HPiSCSIDextInternal.h
    macos/HPiSCSIDext/HPiSCSIDextInternal.cpp
    macos/HPiSCSIDext/HPiSCSIDext.entitlements
    macos/HPiSCSIDext/Info.plist
)

# xcodebuild configuration name to use for the standalone DriverKit build
if(CMAKE_CONFIGURATION_TYPES)
    set(HPISCSI_DEXT_XCODE_CONFIG "$<CONFIG>")
else()
    if(CMAKE_BUILD_TYPE)
        set(HPISCSI_DEXT_XCODE_CONFIG "${CMAKE_BUILD_TYPE}")
    else()
        set(HPISCSI_DEXT_XCODE_CONFIG "Release")
    endif()
endif()

set(HPISCSI_DEXT_SYMROOT "${BUILD_OUTPUT_ROOT}/dext")
set(HPISCSI_DEXT_OBJROOT "${HPISCSI_DEXT_SYMROOT}/obj")
set(HPISCSI_DEXT_BIN_DIR "${BUILD_OUTPUT_ROOT}/unsigned")
set(HPISCSI_DEXT_OUTPUT_DIR "${HPISCSI_DEXT_SYMROOT}/${HPISCSI_DEXT_XCODE_CONFIG}-driverkit")
set(HPISCSI_DEXT_OUTPUT_BUNDLE "${HPISCSI_DEXT_OUTPUT_DIR}/${HPISCSI_DEXT_BUNDLE_ID}.dext")
set(HPISCSI_DEXT_STAGED_BUNDLE "${HPISCSI_DEXT_BIN_DIR}/${HPISCSI_DEXT_BUNDLE_ID}.dext")
set(HPISCSI_DEXT_STAGED_MARKER "${HPISCSI_DEXT_STAGED_BUNDLE}/Info.plist")

add_custom_command(
    OUTPUT "${HPISCSI_DEXT_STAGED_MARKER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${HPISCSI_DEXT_SYMROOT}" "${HPISCSI_DEXT_BIN_DIR}"
    COMMAND /usr/bin/env
        -u SDKROOT
        -u PLATFORM_NAME
        -u EFFECTIVE_PLATFORM_NAME
        -u MACOSX_DEPLOYMENT_TARGET
        -u ARCHS
        "${XCODEBUILD_EXECUTABLE}"
        -project "${HPISCSI_DEXT_PROJECT}"
        -target HPiSCSIDext
        -sdk driverkit
        -configuration "${HPISCSI_DEXT_XCODE_CONFIG}"
        SYMROOT=${HPISCSI_DEXT_SYMROOT}
        OBJROOT=${HPISCSI_DEXT_OBJROOT}
        ONLY_ACTIVE_ARCH=NO
        CODE_SIGN_IDENTITY=
        CODE_SIGN_STYLE=Manual
        CODE_SIGNING_REQUIRED=NO
        CODE_SIGNING_ALLOWED=NO
        DEVELOPMENT_TEAM=
        PROVISIONING_PROFILE_SPECIFIER=
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${HPISCSI_DEXT_STAGED_BUNDLE}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${HPISCSI_DEXT_OUTPUT_BUNDLE}" "${HPISCSI_DEXT_STAGED_BUNDLE}"
    DEPENDS
        "${HPISCSI_DEXT_PBXPROJ}"
        ${HPISCSI_DEXT_SOURCES}
    BYPRODUCTS "${HPISCSI_DEXT_STAGED_BUNDLE}"
    COMMENT "Building HPiSCSIDext and staging to ${HPISCSI_DEXT_STAGED_BUNDLE}"
    VERBATIM
)

add_custom_target(HPiSCSIDext ALL
    DEPENDS "${HPISCSI_DEXT_STAGED_MARKER}"
)
