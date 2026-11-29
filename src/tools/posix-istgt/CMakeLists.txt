# posix-istgt/CMakeLists.txt
#
# Reference iSCSI target (istgt) used to verify our Cetus iSCSI target and
# initiator. Ported from FreeBSD/autoconf/libevent to standard POSIX so it
# compiles on macOS and Linux with nothing but a C compiler and pthread.
#
# No autoconf-style feature probes. Every HAVE_* is decided statically in
# src/config.h — POSIX headers and functions are assumed present.
#
# No third-party libraries. libevent is replaced by a minimal in-tree
# implementation under libevent/ that uses poll(2) as its backend.
#
# Output layout (fixed — matches the user's runtime contract):
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/bin/istgt
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/etc/istgt.conf
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/etc/auth.conf
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/etc/istgtcontrol.conf
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/var/{run,media}
#   ${CMAKE_SOURCE_DIR}/build/posix-istgt/var/ramdisk0.img (created at first run)
#
# Runtime contract:
#   ${ROOT}/build/posix-istgt/bin/istgt
#       is equivalent to
#   ${ROOT}/build/posix-istgt/bin/istgt -c ${ROOT}/build/posix-istgt/etc/
#
# Implemented by istgt_resolve_default_config() in src/istgt.c: when no -c
# is given, "../etc/istgt.conf" is resolved relative to dirname(argv[0]).

# ---- Output directories ------------------------------------------------
set(POSIX_ISTGT_ROOT "${CMAKE_SOURCE_DIR}/build/posix-istgt")
set(POSIX_ISTGT_BIN  "${POSIX_ISTGT_ROOT}/bin")
set(POSIX_ISTGT_ETC  "${POSIX_ISTGT_ROOT}/etc")
set(POSIX_ISTGT_VAR  "${POSIX_ISTGT_ROOT}/var")

file(MAKE_DIRECTORY
    "${POSIX_ISTGT_BIN}"
    "${POSIX_ISTGT_ETC}"
    "${POSIX_ISTGT_VAR}"
    "${POSIX_ISTGT_VAR}/run"
    "${POSIX_ISTGT_VAR}/media"
)

# ---- Internal libevent (poll backend) ----------------------------------
# Minimal libevent-compatible shim: event_base, event, EV_READ/WRITE/PERSIST,
# event_base_dispatch via poll(2). Static archive, no external linkage.
add_subdirectory(libevent)

# ---- istgt sources -----------------------------------------------------
# Pass-through (istgt_lu_pass.c), Elasto (istgt_lu_disk_elasto.c), and
# VirtualBox (istgt_lu_disk_vbox.c) backends are dropped — they required
# libcam / libelasto / VBoxDDU, none of which are POSIX.
set(ISTGT_SOURCES
    src/istgt.c
    src/istgt_iscsi.c
    src/istgt_iscsi_param.c
    src/istgt_conf.c
    src/istgt_lu.c
    src/istgt_lu_ctl.c
    src/istgt_lu_disk.c
    src/istgt_lu_dvd.c
    src/istgt_lu_tape.c
    src/istgt_sock.c
    src/istgt_log.c
    src/istgt_misc.c
    src/istgt_queue.c
    src/istgt_crc32c.c
    src/istgt_md5.c
    src/md5.c
)

add_executable(istgt ${ISTGT_SOURCES})

target_include_directories(istgt PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(istgt PRIVATE HAVE_CONFIG_H)
target_compile_options(istgt PRIVATE
    # No -Wno-... suppressors: the build surfaces every warning category;
    # the underlying warnings get addressed at the source.
    -Wall
    -Wextra
    -fno-strict-aliasing
)

find_package(Threads REQUIRED)
target_link_libraries(istgt PRIVATE
    posix-istgt-libevent
    Threads::Threads
)

set_target_properties(istgt PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY                "${POSIX_ISTGT_BIN}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG          "${POSIX_ISTGT_BIN}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE        "${POSIX_ISTGT_BIN}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${POSIX_ISTGT_BIN}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL     "${POSIX_ISTGT_BIN}"
)

# ---- etc/ generation ---------------------------------------------------
# istgt.conf uses absolute paths for AuthFile / MediaDirectory / PidFile /
# ramdisk backing file, so it works independent of cwd. These are
# substituted via configure_file @ONLY.
set(ISTGT_CONFIGDIR_ABS "${POSIX_ISTGT_ETC}")
set(ISTGT_MEDIADIR_ABS  "${POSIX_ISTGT_VAR}/media")
set(ISTGT_RUNDIR_ABS    "${POSIX_ISTGT_VAR}/run")
set(ISTGT_RAMDISK_FILE  "${POSIX_ISTGT_VAR}/ramdisk0.img")

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/etc/istgt.conf"
    "${POSIX_ISTGT_ETC}/istgt.conf"
    @ONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/etc/auth.conf"
    "${POSIX_ISTGT_ETC}/auth.conf"
    COPYONLY)
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/etc/istgtcontrol.conf"
    "${POSIX_ISTGT_ETC}/istgtcontrol.conf"
    COPYONLY)

add_custom_command(TARGET istgt POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "${POSIX_ISTGT_VAR}/run"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${POSIX_ISTGT_VAR}/media"
)

message(STATUS "posix-istgt: binary -> ${POSIX_ISTGT_BIN}/istgt")
message(STATUS "posix-istgt: etc    -> ${POSIX_ISTGT_ETC}/")
message(STATUS "posix-istgt: var    -> ${POSIX_ISTGT_VAR}/")
