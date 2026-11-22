/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * kcompat.h - shim so libdvbcsa builds inside a kernel module unchanged.
 *
 * Pulled in before every translation unit via -include, so the libdvbcsa
 * sources stay byte-identical to upstream and can be refreshed without
 * carrying a patch along.
 *
 * Three kinds of friction, all answered here:
 *  - the autoconf header it expects. The kernel builds with -Wundef, so
 *    every HAVE_* it tests must exist, not merely be absent.
 *  - allocation. HAVE_POSIX_MEMALIGN is claimed on purpose: that branch is
 *    the one without a #warning, which -Werror would otherwise reject.
 *  - printf and assert, both only in paths we do not call.
 */

#ifndef DMXCSA_KCOMPAT_H
#define DMXCSA_KCOMPAT_H

#include <linux/types.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/string.h>

/*
 * The NEON bitslice pulls in <arm_neon.h>, which includes <stdint.h>. The
 * kernel builds with -nostdinc, and 4.9 has no asm/neon-intrinsics.h to
 * bridge it. linux/types.h above already provides every fixed-width integer
 * type the header needs, so stop gcc's stdint.h wrapper doing its include_next.
 */
#ifdef DVBCSA_USE_NEON
#define _GCC_WRAP_STDINT_H
#endif

#define STDC_HEADERS		0
#define HAVE_STDLIB_H		0
#define HAVE_STRING_H		0
#define HAVE_STRINGS_H		0
#define HAVE_INTTYPES_H		0
#define HAVE_STDINT_H		0
#define HAVE_MEMORY_H		0
#define HAVE_ASSERT_H		0
#define HAVE_MM_MALLOC		0
#define HAVE_POSIX_MEMALIGN	1
#define SIZEOF_LONG		__SIZEOF_LONG__

/*
 * libdvbcsa type-puns between uint64 and byte arrays. Without this it uses
 * plain types, and the compiler is then free to reorder those accesses - the
 * result stays self-consistent (encrypt/decrypt match) but no longer matches
 * real CSA. Taken from the autoconf-generated config.h of the library.
 */
#define HAVE_ATTRIBUTE_MAY_ALIAS	1

#define posix_memalign(pp, align, sz) \
	((*(pp) = kmalloc((sz), GFP_KERNEL)) ? 0 : -ENOMEM)
#define malloc(n)		kmalloc((n), GFP_KERNEL)
#define free(p)			kfree(p)

#define printf(...)		do { } while (0)
#define assert(x)		do { } while (0)

#endif
