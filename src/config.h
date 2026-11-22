/* SPDX-License-Identifier: GPL-2.0-or-later */
/* stand-in for the autoconf header: picks the implementation */
#ifndef DMXCSA_CONFIG_H
#define DMXCSA_CONFIG_H

/*
 * The build driver selects the bitslice backend per arch, the same way the
 * libdvbcsa build configuration does (neon/simd/aarch64 -> NEON,
 * mips64 -> UINT64, else UINT32). NEON additionally needs -mgeneral-regs-only
 * removed from these objects and the batch/key-schedule wrapped in
 * kernel_neon_begin()/end() - both handled in the Makefile and csa_kernel.c.
 * Only when nothing was passed do we fall back to the generic 64-bit word.
 */
#if !defined(DVBCSA_USE_NEON)   && !defined(DVBCSA_USE_UINT64) && \
    !defined(DVBCSA_USE_UINT32) && !defined(DVBCSA_USE_MMX)    && \
    !defined(DVBCSA_USE_SSE)    && !defined(DVBCSA_USE_SSSE3)  && \
    !defined(DVBCSA_USE_AVX2)   && !defined(DVBCSA_USE_AVX512) && \
    !defined(DVBCSA_USE_ALTIVEC)
# define DVBCSA_USE_UINT64 1
#endif

/*
 * What AC_C_BIGENDIAN would have set. Not optional: without it the bitslice
 * transposition takes the big-endian branch and scatters the bytes, while
 * the key schedule still comes out right.
 */
#include <asm/byteorder.h>
#if defined(__LITTLE_ENDIAN)
# define DVBCSA_ENDIAN_LITTLE 1
#elif defined(__BIG_ENDIAN)
# define DVBCSA_ENDIAN_BIG 1
#else
# error byte order unknown
#endif

#endif
