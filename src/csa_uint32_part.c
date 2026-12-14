// SPDX-License-Identifier: GPL-2.0-or-later
/* the 32-bit word half of the dual build, see csa_dual.c; the word comes from the Makefile */
#define CSA_PART(name) dmxcsa_uint32_##name
#include "csa_part.h"
