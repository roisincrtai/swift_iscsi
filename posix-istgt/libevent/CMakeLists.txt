# posix-istgt/libevent/CMakeLists.txt
#
# In-tree replacement for libevent2.
#
# Exposes the minimal subset of the libevent2 public API that posix-istgt
# actually consumes (event_base_*, event_*, EV_READ/WRITE/PERSIST/TIMEOUT,
# evutil_socket_t). Backend is POSIX poll(2).
#
# Rationale: upstream libevent ships far more than we need (bufferevents,
# evbuffers, evhttp, evdns, signal events, priority queues, thread helpers),
# pulls in platform-specific backends (kqueue/epoll/devpoll), and is a
# non-trivial external dependency to carry. Since posix-istgt targets
# standard POSIX, a ~300-line poll(2) shim is sufficient and keeps the
# build self-contained.

cmake_minimum_required(VERSION 3.13)

add_library(posix-istgt-libevent STATIC
    src/event.c
)

target_include_directories(posix-istgt-libevent
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# POSIX threads aren't actually needed by the poll(2) backend itself (the
# event loop is single-threaded), but istgt links this library alongside
# its own pthread-using code. Nothing exported here requires it, so we
# don't link Threads::Threads at this layer — the parent target does.

set_target_properties(posix-istgt-libevent PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

# Keep warnings honest for our own code.
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    target_compile_options(posix-istgt-libevent PRIVATE
        -Wall -Wextra -Wno-unused-parameter
    )
endif()
