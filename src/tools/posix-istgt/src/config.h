/*
 * config.h — static POSIX configuration for posix-istgt.
 *
 * This file replaces the autoconf-generated config.h. posix-istgt targets
 * standard POSIX, so every HAVE_* below is either:
 *   - always defined, because POSIX guarantees the header/function; or
 *   - never defined, because the feature is a BSD/Linux extension that we
 *     do not use.
 *
 * There are NO __APPLE__ / __linux__ / __FreeBSD__ branches here. OS-
 * dependent code paths (DKIOCGETBLOCKCOUNT, BLKGETSIZE64, DIOCGMEDIASIZE,
 * arc4random, strlcpy, pthread_setname_np, etc.) were either dropped at
 * the source level (disk pass-through) or replaced with POSIX fallbacks
 * already present in istgt_misc.c.
 */

#ifndef CONFIG_H
#define CONFIG_H

/* --- Headers: POSIX-mandated — always present --------------------------- */
#define HAVE_ARPA_INET_H     1
#define HAVE_FCNTL_H         1
#define HAVE_INTTYPES_H      1
#define HAVE_NETDB_H         1
#define HAVE_NETINET_IN_H    1
#define HAVE_NETINET_TCP_H   1
#define HAVE_POLL_H          1
#define HAVE_PTHREAD_H       1
#define HAVE_STDINT_H        1
#define HAVE_STDLIB_H        1
#define HAVE_STRING_H        1
#define HAVE_STRINGS_H       1
#define HAVE_SYS_IOCTL_H     1
#define HAVE_SYS_PARAM_H     1
#define HAVE_SYS_SOCKET_H    1
#define HAVE_SYS_STAT_H      1
#define HAVE_SYS_TIME_H      1
#define HAVE_SYS_TYPES_H     1
#define HAVE_SYSLOG_H        1
#define HAVE_UNISTD_H        1
#define HAVE_AIO_H           1   /* POSIX AIO, <aio.h> */

/* memory.h is legacy System-V but POSIX; declare so inherited #ifdefs
 * pick a branch. The code that tests it always uses <string.h> too. */
#define HAVE_MEMORY_H        1

/* --- Functions: POSIX-mandated — always present ------------------------- */
#define HAVE_FTRUNCATE       1
#define HAVE_GETADDRINFO     1
#define HAVE_GETNAMEINFO     1
#define HAVE_GETOPT_LONG     1   /* POSIX-compatible on glibc/musl/macOS */
#define HAVE_MEMSET          1
#define HAVE_POLL            1
#define HAVE_PSELECT         1
#define HAVE_SELECT          1
#define HAVE_SOCKET          1
#define HAVE_STRCHR          1
#define HAVE_STRDUP          1
#define HAVE_STRERROR        1
#define HAVE_STRSEP          1

/* --- Atomics ------------------------------------------------------------ */
/* gcc/clang __sync_* builtins — universal on Apple clang, GCC >= 4.1, and
 * mainline clang. These are not POSIX, but they are ABI-portable across
 * every C toolchain we support.
 *
 * IMPORTANT: istgt.h / istgt_iscsi.h branch on USE_ATOMIC *first*, and only
 * fall through to USE_GCC_ATOMIC with `#elif`. USE_ATOMIC's sub-branches
 * require FreeBSD atomic(9) intrinsics (atomic_load_acq_int,
 * atomic_or_uint_nv, atomic_store_rel_int, …); if none of those
 * HAVE_ATOMIC_* macros are also defined, a `#error "no atomic operation"`
 * fires. We do NOT have the FreeBSD intrinsics on macOS / Linux, so:
 *
 *   - Leave USE_ATOMIC undefined.
 *   - Define USE_GCC_ATOMIC so the `__sync_*` branch is selected.
 */
#define USE_GCC_ATOMIC                          1
#define HAVE_GCC_ATOMIC_FETCH_AND_ADD_UINT      1
#define HAVE_GCC_ATOMIC_VAL_COMPARE_AND_SWAP_UINT 1
#define HAVE_GCC_ATOMIC_SYNCHRONIZE             1

/* sched_yield(3posix) — POSIX; use it instead of BSD pthread_yield. */
#define HAVE_SCHED_YIELD     1

/* libpthread is always linked (Threads::Threads in CMake). */
#define HAVE_LIBPTHREAD      1

/* strlcpy(3) — shipped by macOS / BSD (forever) and glibc >= 2.38 / musl.
 * On macOS, <string.h> exposes strlcpy as a fortification MACRO, which
 * would collide with istgt_misc.h's fallback prototype
 *     #ifndef HAVE_STRLCPY
 *     size_t strlcpy(char *, const char *, size_t);
 *     #endif
 * and expand the declarator into nonsense. Define HAVE_STRLCPY so the
 * prototype (and the fallback definition in istgt_misc.c) is suppressed
 * and libc's strlcpy is used directly. */
#define HAVE_STRLCPY         1

/* --- Build-time switches ------------------------------------------------ */
/* Poll-wait wrapper around non-blocking I/O in istgt_sock.c. POSIX poll. */
#define USE_POLLWAIT         1

/* --- Deliberately NOT defined ------------------------------------------- */
/* All of the following would gate either BSD-only extensions, Linux-only
 * extensions, or removed features. Left undefined so istgt falls back to
 * its POSIX code paths.
 *
 *   HAVE_PTHREAD_NP_H                  — BSD / glibc non-portable
 *   HAVE_PTHREAD_SET_NAME_NP           — BSD signature, incompatible with
 *                                        Linux/macOS pthread_setname_np
 *   HAVE_PTHREAD_MUTEX_ADAPTIVE_NP     — glibc extension
 *   HAVE_PTHREAD_YIELD                 — Linux extension; use sched_yield
 *   HAVE_SYS_DISK_H / SYS_DISKLABEL_H  — disk-pass-through ioctl paths,
 *                                        removed (file-backed storage only)
 *   HAVE_UUID_H                        — libuuid not required
 *   HAVE_ARC4RANDOM / HAVE_SRANDOMDEV  — BSD-originated, fallback exists
 *                                        in istgt_misc.c via /dev/urandom
 *   HAVE_STRLCAT                       — not referenced by istgt sources
 *   HAVE_STRTONUM                      — BSD-only; only used by istgtcontrol
 *                                        which is not built
 *   HAVE_SETPROCTITLE                  — BSD-only; same as above
 *   HAVE_ATOMIC_LOAD_ACQ_INT, etc.     — FreeBSD atomic(9) intrinsics
 *   HAVE_MACHINE_ATOMIC_H              — FreeBSD
 *   HAVE_SYS_ATOMIC_H                  — NetBSD
 *
 * Removed feature gates:
 *   HAVE_ELASTO                        — cloud backend dropped
 *   HAVE_LIBCAM                        — SCSI pass-through dropped
 *   USE_ISTGT_VBOX                     — VirtualBox disk dropped
 */

/* --- Logging defaults --------------------------------------------------- */
#define DEFAULT_LOG_FACILITY "local7"
#define DEFAULT_LOG_PRIORITY "info"

/* --- Package info ------------------------------------------------------- */
#define PACKAGE         "istgt"
#define PACKAGE_NAME    "posix-istgt"
#define PACKAGE_VERSION "20150713-posix"
#define PACKAGE_STRING  "posix-istgt 20150713-posix"

#define HAVE_CONFIG_H 1

#endif /* CONFIG_H */
