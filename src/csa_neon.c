// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * csa_neon.c - kernel_neon_begin()/end() for the 32-bit arm build.
 *
 * csa_kernel.c must be built with -mfpu=neon for the bitslice word type, but
 * the arm kernel refuses kernel_neon_begin() inside a NEON object. This file
 * is built soft-float (it is kept out of NEON_OBJS), so the guard is happy,
 * and csa_kernel.c reaches the calls through these wrappers. On arm64 the
 * begin/end sit inline in csa_kernel.c and this file is empty.
 *
 * The dual build (csa_dual.c) does not link against the two at all: a kernel
 * without kernel mode NEON has neither, and the module would not load. They
 * are looked up when the module loads instead.
 */
#if defined(DMXCSA_DUAL)
#include <linux/module.h>
#include <asm/hwcap.h>

static void (*neon_begin)(void);
static void (*neon_end)(void);

bool dmxcsa_neon_usable(void)
{
	if (!(elf_hwcap & HWCAP_NEON))
		return false;
	neon_begin = __symbol_get("kernel_neon_begin");
	neon_end = __symbol_get("kernel_neon_end");
	return neon_begin && neon_end;
}

void dmxcsa_neon_begin(void)
{
	neon_begin();
}

void dmxcsa_neon_end(void)
{
	neon_end();
}
#elif defined(DVBCSA_USE_NEON)
#if defined(__arm__)
#include <asm/neon.h>

void dmxcsa_neon_begin(void)
{
	kernel_neon_begin();
}

void dmxcsa_neon_end(void)
{
	kernel_neon_end();
}
#endif
#endif
