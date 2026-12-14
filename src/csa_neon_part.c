// SPDX-License-Identifier: GPL-2.0-or-later
/* the NEON half of the dual build, see csa_dual.c; the word comes from the Makefile */
#define CSA_PART(name) dmxcsa_neon_##name
#include "csa_part.h"
