/* SPDX-License-Identifier: GPL-2.0-or-later */
/*
 * csa_part.h - one half of the dual build: csa_kernel.c and libdvbcsa's
 * bitslice sources compiled for one word, every global under a name of its
 * own (CSA_PART). csa_neon_part.c and csa_uint32_part.c include this.
 *
 * libdvbcsa's dvbcsa_last_ecm_used is written by dvbcsa_key.o too, which both
 * halves share, so csa_dual.c keeps the real one; the copies here go unused.
 */
#include "csa_dual.h"

#define dvbcsa_bs_key_alloc			CSA_PART(key_alloc)
#define dvbcsa_bs_key_free			CSA_PART(key_free)
#define dvbcsa_bs_batch_size			CSA_PART(batch_size)
#define dmxcsa_bitslice				CSA_PART(bitslice)
#define dmxcsa_key_set_ecm			CSA_PART(key_set_ecm)
#define dmxcsa_buf_alloc			CSA_PART(buf_alloc)
#define dmxcsa_buf_free				CSA_PART(buf_free)
#define dmxcsa_decrypt				CSA_PART(decrypt)
#define dmxcsa_encrypt				CSA_PART(encrypt)
#define dvbcsa_bs_key_set			CSA_PART(bs_key_set)
#define dvbcsa_bs_key_set_ecm			CSA_PART(bs_key_set_ecm)
#define dvbcsa_get_ecm_table			CSA_PART(get_ecm_table)
#define dvbcsa_last_ecm_used			CSA_PART(last_ecm_used)
#define dvbcsa_bs_block_transpose_in		CSA_PART(block_transpose_in)
#define dvbcsa_bs_block_transpose_out_and_xor	CSA_PART(block_transpose_out_and_xor)
#define dvbcsa_bs_stream_transpose_in		CSA_PART(stream_transpose_in)
#define dvbcsa_bs_stream_transpose_out		CSA_PART(stream_transpose_out)

#include "dvbcsa_bs_key.c"
#include "dvbcsa_bs_transpose_block.c"
#if defined(DVBCSA_USE_UINT32)
#include "dvbcsa_bs_transpose_stream32.c"
#else
#include "dvbcsa_bs_transpose_stream.c"
#endif
#include "csa_kernel.c"

const struct csa_ops CSA_PART(ops) = {
	.key_alloc = dvbcsa_bs_key_alloc,
	.key_free = dvbcsa_bs_key_free,
	.batch_size = dvbcsa_bs_batch_size,
	.bitslice = dmxcsa_bitslice,
	.key_set_ecm = dmxcsa_key_set_ecm,
	.buf_alloc = dmxcsa_buf_alloc,
	.buf_free = dmxcsa_buf_free,
	.decrypt = dmxcsa_decrypt,
};
