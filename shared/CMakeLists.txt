cmake_minimum_required(VERSION 3.25)

# Shared iSCSI/SCSI protocol library — pure C++17, no Qt dependencies
add_library(iscsi_shared STATIC
    iscsi/iscsi_types.h
    iscsi/iscsi_pdu.h
    iscsi/iscsi_pdu.cpp
    iscsi/iscsi_auth.h
    iscsi/iscsi_auth.cpp
    iscsi/iscsi_logger.h
    iscsi/iscsi_logger.cpp
    scsi/scsi_command.h
    scsi/scsi_command.cpp
    net/tcp_server.h
    net/tcp_server.cpp
    net/tcp_connection.h
    net/tcp_connection.cpp
    net/platform.h

    # Platform-dependent path helpers
    platform/platform_paths.h
)

# Add platform-specific source files
if(APPLE)
    target_sources(iscsi_shared PRIVATE platform/macos/platform_paths.mm)
elseif(WIN32)
    target_sources(iscsi_shared PRIVATE platform/windows/platform_paths.cpp)
else()
    target_sources(iscsi_shared PRIVATE platform/linux/platform_paths.cpp)
endif()

target_include_directories(iscsi_shared PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(iscsi_shared PUBLIC cxx_std_17)

# CommonCrypto for MD5 (macOS/iOS)
if(APPLE)
    target_link_libraries(iscsi_shared PUBLIC "-framework Security" "-framework Foundation")

    # ARM CRC32 intrinsics for hardware-accelerated CRC32C (all Apple Silicon chips support this)
    if(CMAKE_OSX_ARCHITECTURES MATCHES "arm64" OR CMAKE_SYSTEM_PROCESSOR MATCHES "arm64")
        target_compile_options(iscsi_shared PRIVATE -mcrc)
    endif()
endif()
