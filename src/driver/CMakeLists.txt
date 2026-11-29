cmake_minimum_required(VERSION 3.25)

# CetusISCSI DriverKit extension (standalone from initiator app)
if(NOT APPLE)
    message(STATUS "CetusISCSIDext is macOS-only; skipping driver target")
    return()
endif()

set(CETUSISCSI_DEXT_BUNDLE_ID "com.cetuslab.cetusiscsi.initiator.dext.vhba")
set(CETUSISCSI_DEXT_PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/macos/CetusISCSIDext.xcodeproj")
set(CETUSISCSI_DEXT_PBXPROJ "${CETUSISCSI_DEXT_PROJECT}/project.pbxproj")

if(NOT EXISTS "${CETUSISCSI_DEXT_PBXPROJ}")
    message(FATAL_ERROR
        "Missing DriverKit project: ${CETUSISCSI_DEXT_PBXPROJ}\n"
        "Expected CetusISCSIDext.xcodeproj under src/driver/macos/."
    )
endif()

find_program(XCODEBUILD_EXECUTABLE xcodebuild REQUIRED)

set(CETUSISCSI_DEXT_SOURCES
    macos/CetusISCSIDext/CetusISCSIDextVHBA.iig
    macos/CetusISCSIDext/CetusISCSIDextVHBA.cpp
    macos/CetusISCSIDext/CetusISCSIDextUserClient.iig
    macos/CetusISCSIDext/CetusISCSIDextUserClient.cpp
    macos/CetusISCSIDext/CetusISCSIDextSharedTypes.h
    macos/CetusISCSIDext/CetusISCSIDextInternal.h
    macos/CetusISCSIDext/CetusISCSIDextInternal.cpp
    macos/CetusISCSIDext/CetusISCSIDext.entitlements
    macos/CetusISCSIDext/Info.plist
)

# xcodebuild configuration name to use for the standalone DriverKit build
if(CMAKE_CONFIGURATION_TYPES)
    set(CETUSISCSI_DEXT_XCODE_CONFIG "$<CONFIG>")
else()
    if(CMAKE_BUILD_TYPE)
        set(CETUSISCSI_DEXT_XCODE_CONFIG "${CMAKE_BUILD_TYPE}")
    else()
        set(CETUSISCSI_DEXT_XCODE_CONFIG "Release")
    endif()
endif()

# Driver architecture: Apple silicon only.  macOS starts a DriverKit driver
# only from an arm64e slice there (an arm64 one fails with "Exec format
# error", Developer ID signed or not), so the driver is arm64e.
set(CETUSISCSI_DEXT_ARCHS "arm64e" CACHE STRING "Architectures for the DriverKit extension")

set(CETUSISCSI_DEXT_SYMROOT "${BUILD_OUTPUT_ROOT}/dext")
set(CETUSISCSI_DEXT_OBJROOT "${CETUSISCSI_DEXT_SYMROOT}/obj")
set(CETUSISCSI_DEXT_BIN_DIR "${BUILD_OUTPUT_ROOT}/unsigned")
set(CETUSISCSI_DEXT_OUTPUT_DIR "${CETUSISCSI_DEXT_SYMROOT}/${CETUSISCSI_DEXT_XCODE_CONFIG}-driverkit")
set(CETUSISCSI_DEXT_OUTPUT_BUNDLE "${CETUSISCSI_DEXT_OUTPUT_DIR}/${CETUSISCSI_DEXT_BUNDLE_ID}.dext")
set(CETUSISCSI_DEXT_STAGED_BUNDLE "${CETUSISCSI_DEXT_BIN_DIR}/${CETUSISCSI_DEXT_BUNDLE_ID}.dext")
set(CETUSISCSI_DEXT_STAGED_MARKER "${CETUSISCSI_DEXT_STAGED_BUNDLE}/Info.plist")

add_custom_command(
    OUTPUT "${CETUSISCSI_DEXT_STAGED_MARKER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CETUSISCSI_DEXT_SYMROOT}" "${CETUSISCSI_DEXT_BIN_DIR}"
    COMMAND /usr/bin/env
        -u SDKROOT
        -u PLATFORM_NAME
        -u EFFECTIVE_PLATFORM_NAME
        -u MACOSX_DEPLOYMENT_TARGET
        -u ARCHS
        "${XCODEBUILD_EXECUTABLE}"
        -project "${CETUSISCSI_DEXT_PROJECT}"
        -target CetusISCSIDext
        -sdk driverkit
        -configuration "${CETUSISCSI_DEXT_XCODE_CONFIG}"
        SYMROOT=${CETUSISCSI_DEXT_SYMROOT}
        OBJROOT=${CETUSISCSI_DEXT_OBJROOT}
        ONLY_ACTIVE_ARCH=NO
        "ARCHS=${CETUSISCSI_DEXT_ARCHS}"
        CODE_SIGN_IDENTITY=
        CODE_SIGN_STYLE=Manual
        CODE_SIGNING_REQUIRED=NO
        CODE_SIGNING_ALLOWED=NO
        DEVELOPMENT_TEAM=
        PROVISIONING_PROFILE_SPECIFIER=
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${CETUSISCSI_DEXT_STAGED_BUNDLE}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${CETUSISCSI_DEXT_OUTPUT_BUNDLE}" "${CETUSISCSI_DEXT_STAGED_BUNDLE}"
    DEPENDS
        "${CETUSISCSI_DEXT_PBXPROJ}"
        ${CETUSISCSI_DEXT_SOURCES}
    BYPRODUCTS "${CETUSISCSI_DEXT_STAGED_BUNDLE}"
    COMMENT "Building CetusISCSIDext and staging to ${CETUSISCSI_DEXT_STAGED_BUNDLE}"
    VERBATIM
)

add_custom_target(CetusISCSIDext ALL
    DEPENDS "${CETUSISCSI_DEXT_STAGED_MARKER}"
)
