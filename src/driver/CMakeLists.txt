cmake_minimum_required(VERSION 3.25)

# SwiftISCSI DriverKit extension (standalone from initiator app)
if(NOT APPLE)
    message(STATUS "SwiftISCSIDext is macOS-only; skipping driver target")
    return()
endif()

set(SWIFTISCSI_DEXT_BUNDLE_ID "com.swiftiscsi.initiator.dext.vhba")
set(SWIFTISCSI_DEXT_PROJECT "${CMAKE_CURRENT_SOURCE_DIR}/macos/SwiftISCSIDext.xcodeproj")
set(SWIFTISCSI_DEXT_PBXPROJ "${SWIFTISCSI_DEXT_PROJECT}/project.pbxproj")

if(NOT EXISTS "${SWIFTISCSI_DEXT_PBXPROJ}")
    message(FATAL_ERROR
        "Missing DriverKit project: ${SWIFTISCSI_DEXT_PBXPROJ}\n"
        "Expected SwiftISCSIDext.xcodeproj under src/driver/macos/."
    )
endif()

find_program(XCODEBUILD_EXECUTABLE xcodebuild REQUIRED)

set(SWIFTISCSI_DEXT_SOURCES
    macos/SwiftISCSIDext/SwiftISCSIDextVHBA.iig
    macos/SwiftISCSIDext/SwiftISCSIDextVHBA.cpp
    macos/SwiftISCSIDext/SwiftISCSIDextUserClient.iig
    macos/SwiftISCSIDext/SwiftISCSIDextUserClient.cpp
    macos/SwiftISCSIDext/SwiftISCSIDextSharedTypes.h
    macos/SwiftISCSIDext/SwiftISCSIDextInternal.h
    macos/SwiftISCSIDext/SwiftISCSIDextInternal.cpp
    macos/SwiftISCSIDext/SwiftISCSIDext.entitlements
    macos/SwiftISCSIDext/Info.plist
)

# xcodebuild configuration name to use for the standalone DriverKit build
if(CMAKE_CONFIGURATION_TYPES)
    set(SWIFTISCSI_DEXT_XCODE_CONFIG "$<CONFIG>")
else()
    if(CMAKE_BUILD_TYPE)
        set(SWIFTISCSI_DEXT_XCODE_CONFIG "${CMAKE_BUILD_TYPE}")
    else()
        set(SWIFTISCSI_DEXT_XCODE_CONFIG "Release")
    endif()
endif()

# Driver architectures.  On Apple silicon a DriverKit driver must be arm64e;
# Xcode's DriverKit default (arm64, x86_64) builds a driver macOS will not
# launch there.
set(SWIFTISCSI_DEXT_ARCHS "arm64e x86_64" CACHE STRING "Architectures for the DriverKit extension")

set(SWIFTISCSI_DEXT_SYMROOT "${BUILD_OUTPUT_ROOT}/dext")
set(SWIFTISCSI_DEXT_OBJROOT "${SWIFTISCSI_DEXT_SYMROOT}/obj")
set(SWIFTISCSI_DEXT_BIN_DIR "${BUILD_OUTPUT_ROOT}/unsigned")
set(SWIFTISCSI_DEXT_OUTPUT_DIR "${SWIFTISCSI_DEXT_SYMROOT}/${SWIFTISCSI_DEXT_XCODE_CONFIG}-driverkit")
set(SWIFTISCSI_DEXT_OUTPUT_BUNDLE "${SWIFTISCSI_DEXT_OUTPUT_DIR}/${SWIFTISCSI_DEXT_BUNDLE_ID}.dext")
set(SWIFTISCSI_DEXT_STAGED_BUNDLE "${SWIFTISCSI_DEXT_BIN_DIR}/${SWIFTISCSI_DEXT_BUNDLE_ID}.dext")
set(SWIFTISCSI_DEXT_STAGED_MARKER "${SWIFTISCSI_DEXT_STAGED_BUNDLE}/Info.plist")

add_custom_command(
    OUTPUT "${SWIFTISCSI_DEXT_STAGED_MARKER}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${SWIFTISCSI_DEXT_SYMROOT}" "${SWIFTISCSI_DEXT_BIN_DIR}"
    COMMAND /usr/bin/env
        -u SDKROOT
        -u PLATFORM_NAME
        -u EFFECTIVE_PLATFORM_NAME
        -u MACOSX_DEPLOYMENT_TARGET
        -u ARCHS
        "${XCODEBUILD_EXECUTABLE}"
        -project "${SWIFTISCSI_DEXT_PROJECT}"
        -target SwiftISCSIDext
        -sdk driverkit
        -configuration "${SWIFTISCSI_DEXT_XCODE_CONFIG}"
        SYMROOT=${SWIFTISCSI_DEXT_SYMROOT}
        OBJROOT=${SWIFTISCSI_DEXT_OBJROOT}
        ONLY_ACTIVE_ARCH=NO
        "ARCHS=${SWIFTISCSI_DEXT_ARCHS}"
        CODE_SIGN_IDENTITY=
        CODE_SIGN_STYLE=Manual
        CODE_SIGNING_REQUIRED=NO
        CODE_SIGNING_ALLOWED=NO
        DEVELOPMENT_TEAM=
        PROVISIONING_PROFILE_SPECIFIER=
    COMMAND ${CMAKE_COMMAND} -E rm -rf "${SWIFTISCSI_DEXT_STAGED_BUNDLE}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${SWIFTISCSI_DEXT_OUTPUT_BUNDLE}" "${SWIFTISCSI_DEXT_STAGED_BUNDLE}"
    DEPENDS
        "${SWIFTISCSI_DEXT_PBXPROJ}"
        ${SWIFTISCSI_DEXT_SOURCES}
    BYPRODUCTS "${SWIFTISCSI_DEXT_STAGED_BUNDLE}"
    COMMENT "Building SwiftISCSIDext and staging to ${SWIFTISCSI_DEXT_STAGED_BUNDLE}"
    VERBATIM
)

add_custom_target(SwiftISCSIDext ALL
    DEPENDS "${SWIFTISCSI_DEXT_STAGED_MARKER}"
)
