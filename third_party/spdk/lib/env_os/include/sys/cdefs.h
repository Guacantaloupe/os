/*   SPDX-License-Identifier: BSD-3-Clause
 *   Minimal cdefs compatibility for SPDK headers on the mlibc port.
 */

#ifndef SPDK_OS_SYS_CDEFS_H
#define SPDK_OS_SYS_CDEFS_H

#ifdef __cplusplus
#define __BEGIN_DECLS extern "C" {
#define __END_DECLS }
#else
#define __BEGIN_DECLS
#define __END_DECLS
#endif

#define __THROW
#define __THROWNL
#define __wur
#define __nonnull(args)
#define __attribute_malloc__ __attribute__((malloc))
#define __attribute_alloc_size(args) __attribute__((alloc_size args))
#define __GNUC_PREREQ(major, minor) \
	((__GNUC__ > (major)) || (__GNUC__ == (major) && __GNUC_MINOR__ >= (minor)))

#endif
