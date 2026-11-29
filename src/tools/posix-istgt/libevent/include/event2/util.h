/*
 * libevent compatibility header — util.h
 *
 * Part of posix-istgt's in-tree libevent replacement. Exposes only the
 * types/macros actually referenced by istgt.
 */

#ifndef POSIX_ISTGT_LIBEVENT_UTIL_H
#define POSIX_ISTGT_LIBEVENT_UTIL_H

/* libevent abstracts the socket handle because Windows uses SOCKET (not int).
 * posix-istgt is POSIX-only; a plain int is always correct. */
typedef int evutil_socket_t;

#endif /* POSIX_ISTGT_LIBEVENT_UTIL_H */
