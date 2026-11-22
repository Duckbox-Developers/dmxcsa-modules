// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * csa_neon.c - kernel_neon_begin()/end() for the 32-bit arm build.
 *
 * csa_kernel.c must be built with -mfpu=neon for the bitslice word type, but
 * the arm kernel refuses kernel_neon_begin() inside a NEON object. This file
 * is built soft-float (it is kept out of NEON_OBJS), so the guard is happy,
 * and csa_kernel.c reaches the calls through these wrappers. On arm64 the
 * begin/end sit inline in csa_kernel.c and this file is empty.
 */
#ifdef DVBCSA_USE_NEON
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
