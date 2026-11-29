cmake_minimum_required(VERSION 3.25)

# scsi-conformance: SCSI command conformance tests run through the
# initiator's own iSCSI core (no app, no driver).  Built into build/bin/.
set(INITIATOR_DIR ${CMAKE_SOURCE_DIR}/src/initiator)

set(SCSI_CONFORMANCE_SOURCES
    scsi_conformance.cpp
    ${INITIATOR_DIR}/src/iscsi/iscsi_connection.cpp
    ${INITIATOR_DIR}/src/iscsi/iscsi_session.cpp
    ${INITIATOR_DIR}/src/iscsi/iscsi_session_context.cpp
    ${INITIATOR_DIR}/src/iscsi/iscsi_discovery.cpp
    ${INITIATOR_DIR}/src/iscsi/iscsi_initiator.cpp
    ${INITIATOR_DIR}/src/iscsi/scsi_cdb_decoder.cpp
)
if(APPLE)
    list(APPEND SCSI_CONFORMANCE_SOURCES ${INITIATOR_DIR}/src/driver_loader/macos/dext_bridge.cpp)
endif()

add_executable(scsi-conformance ${SCSI_CONFORMANCE_SOURCES})
target_compile_features(scsi-conformance PRIVATE cxx_std_17)
target_include_directories(scsi-conformance PRIVATE
    ${INITIATOR_DIR}/src
    ${INITIATOR_DIR}/src/iscsi
    ${INITIATOR_DIR}/src/driver_loader/macos
    ${CMAKE_SOURCE_DIR}/src/driver/macos/CetusISCSIDext
    ${CMAKE_SOURCE_DIR}/src/common
    ${CMAKE_SOURCE_DIR}/src/common/iscsi
    ${CMAKE_SOURCE_DIR}/src/common/net
)
target_link_libraries(scsi-conformance PRIVATE iscsi_shared)
if(APPLE)
    target_link_libraries(scsi-conformance PRIVATE "-framework IOKit" "-framework CoreFoundation")
else()
    find_package(Threads REQUIRED)
    target_link_libraries(scsi-conformance PRIVATE Threads::Threads)
endif()
set_target_properties(scsi-conformance PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY ${BUILD_OUTPUT_ROOT}/bin
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${BUILD_OUTPUT_ROOT}/bin
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${BUILD_OUTPUT_ROOT}/bin
    XCODE_ATTRIBUTE_CODE_SIGNING_ALLOWED NO)
