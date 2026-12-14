// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * csa_dual.c - the 32-bit arm build carries the bitslice twice, for the NEON
 * word and for the 32-bit word, and picks one when the module loads.
 *
 * Kernel mode NEON is an option of the 32-bit arm kernel, and images run
 * kernels of the same version with and without it. A module that calls
 * kernel_neon_begin() does not load on a kernel without it. So the NEON half
 * is used only where the running kernel has the two calls and the CPU has
 * NEON (csa_neon.c), the 32-bit word everywhere else. arm64 always has kernel
 * mode NEON and is built for it alone.
 *
 * csa_neon_part.c and csa_uint32_part.c each compile csa_kernel.c and the
 * bitslice sources of libdvbcsa under names of their own (csa_part.h); the
 * calls below go to the half chosen.
 */
#include <linux/kernel.h>
#include "dmxcsa.h"
#include "csa_dual.h"

/* written by the key schedule of dvbcsa_key.o, which both halves share */
unsigned char dvbcsa_last_ecm_used;

bool dmxcsa_neon_usable(void);

static const struct csa_ops *csa = &dmxcsa_uint32_ops;

void dmxcsa_csa_init(void)
{
	if (dmxcsa_neon_usable())
		csa = &dmxcsa_neon_ops;
	else
		pr_info("dmxcsa: no kernel mode NEON, the bitslice runs on the 32-bit word\n");
}

struct dvbcsa_bs_key_s *dvbcsa_bs_key_alloc(void)
{
	return csa->key_alloc();
}

void dvbcsa_bs_key_free(struct dvbcsa_bs_key_s *key)
{
	csa->key_free(key);
}

unsigned int dvbcsa_bs_batch_size(void)
{
	return csa->batch_size();
}

const char *dmxcsa_bitslice(void)
{
	return csa->bitslice();
}

void dmxcsa_key_set_ecm(unsigned char ecm, const unsigned char *cw,
			struct dvbcsa_bs_key_s *key)
{
	csa->key_set_ecm(ecm, cw, key);
}

struct dvbcsa_bs_pkt_buf *dmxcsa_buf_alloc(void)
{
	return csa->buf_alloc();
}

void dmxcsa_buf_free(struct dvbcsa_bs_pkt_buf *pkt)
{
	csa->buf_free(pkt);
}

void dmxcsa_decrypt(const struct dvbcsa_bs_key_s *key,
		    const struct dvbcsa_bs_batch_s *pcks,
		    unsigned int maxlen, struct dvbcsa_bs_pkt_buf *pbuf)
{
	csa->decrypt(key, pcks, maxlen, pbuf);
}
