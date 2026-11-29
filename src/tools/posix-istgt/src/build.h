/*
 * build.h — static build-time path constants for posix-istgt.
 *
 * These used to be substituted at configure time by autoconf from the
 * --prefix and --sysconfdir switches. In the POSIX port we hard-code
 * relative defaults and resolve them against dirname(argv[0]) at runtime
 * via istgt_resolve_default_config() in istgt.c, so the binary is
 * relocatable: moving build/posix-istgt/ anywhere on disk still works.
 */

#ifndef BUILD_H
#define BUILD_H

/* Relative to dirname(argv[0]) — i.e. $ROOT/bin/istgt resolves these
 * against $ROOT/bin. So "../etc" becomes $ROOT/etc.                     */
#define BUILD_ETC_ISTGT   "../etc"
#define BUILD_VAR_ISTGT   "../var/media"

#endif /* BUILD_H */
