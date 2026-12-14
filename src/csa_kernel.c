// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * csa_kernel.c - stands in for libdvbcsa's dvbcsa_bs_algo.c.
 *
 * Upstream puts a struct dvbcsa_bs_pkt_buf - 12 KB - on the stack inside
 * dvbcsa_bs_decrypt(). In userspace that costs nothing. A kernel stack is
 * 16 KB in total, so there it is not an option.
 *
 * The rest of that file is three one-liners and a debug dump, so the whole
 * file is left out of the build and replaced here: the caller hands in the
 * buffer and keeps it, which also saves clearing 12 KB per batch. The two
 * load/store helpers are static upstream and are reproduced unchanged.
 *
 * The two batch ciphers have the same habit: 8 * (8 + 56) words of working
 * set for the block cipher and the whole register set of the stream cipher sit
 * on the stack, 8 KB and 7 KB with the NEON word. A 32-bit kernel has 8 KB of
 * thread stack in all. Their batch functions are four lines around the round
 * functions, so those four lines are reproduced here as well, with the working
 * set taken from the buffer. The round functions are static in
 * dvbcsa_bs_block.c, which is why that file is compiled in here rather than on
 * its own; dvbcsa_bs_stream.c is only its batch function and is left out.
 *
 * No libdvbcsa source is changed for any of this.
 */

#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include "dvbcsa/dvbcsa.h"
#include "dvbcsa_bs.h"
#include "dvbcsa_bs_stream_kernel.h"

/* upstream's batch functions stay behind as statics nobody calls */
#define dvbcsa_bs_block_decrypt_batch	static __maybe_unused stack_block_decrypt_batch
#define dvbcsa_bs_block_encrypt_batch	static __maybe_unused stack_block_encrypt_batch
#include "dvbcsa_bs_block.c"
#undef dvbcsa_bs_block_decrypt_batch
#undef dvbcsa_bs_block_encrypt_batch
#include "dvbcsa_bs_stream_kernel.inc"

#if defined(DVBCSA_USE_UINT32) && (defined(__mips__) || defined(__sh__))
/*
 * Block decrypt for the 32-bit word, for the old MIPS and SH4 boxes: there it takes
 * about half the time of upstream's dvbcsa_bs_block_decrypt_register(), with
 * the same results.
 *
 * Upstream runs the 56 rounds over r[] in memory and looks the sbox up a byte
 * at a time through a scratch buffer. But each of the 8 words (4 packets each)
 * goes through all rounds on its own, so here one word at a time keeps its 8
 * registers in CPU registers. With s0..s7 the registers before a round:
 *   x = key ^ s6, w = s7 ^ sbox(x), s1..s3 ^= w, s5 ^= perm(sbox(x))
 * and (w, s0, ..., s6) are s0..s7 afterwards, so the names rotate.
 *
 * One table per byte lane holds sbox and permuted sbox side by side, already
 * shifted into their lane: a shift and a mask give the byte offset, and one
 * address serves both look-ups. 8 KB, filled once.
 */
static u32 reg_t[4][256][2];
static DEFINE_MUTEX(reg_lock);
static bool reg_ready;

static u8 reg_perm8(u8 in)
{
	return ((in & 0x29) << 1) | ((in & 0x02) << 6) | ((in & 0x04) << 3) |
	       ((in & 0x10) >> 2) | ((in & 0x40) >> 6) | ((in & 0x80) >> 4);
}

static void reg_init(void)
{
	int x, k;

	mutex_lock(&reg_lock);
	if (!reg_ready) {
		for (x = 0; x < 256; x++)
			for (k = 0; k < 4; k++) {
				reg_t[k][x][0] = (u32)dvbcsa_block_sbox[x] << (8 * k);
				reg_t[k][x][1] = (u32)reg_perm8(dvbcsa_block_sbox[x]) << (8 * k);
			}
		reg_ready = true;
	}
	mutex_unlock(&reg_lock);
}

#define REG_AT(p, o)	(*(const u32 *)((p) + (o)))

#define REG_ROUND(i, s0, s1, s2, s3, s4, s5, s6, s7) {				\
	u32 x = block[i] ^ s6;							\
	const char *p0 = t + ((x << 3) & 0x7f8);				\
	const char *p1 = t + ((x >> 5) & 0x7f8);				\
	const char *p2 = t + ((x >> 13) & 0x7f8);				\
	const char *p3 = t + ((x >> 21) & 0x7f8);				\
	u32 w = s7 ^ (REG_AT(p0, 0) | REG_AT(p1, 2048) |			\
		      REG_AT(p2, 4096) | REG_AT(p3, 6144));			\
	s5 ^= REG_AT(p0, 4) | REG_AT(p1, 2052) | REG_AT(p2, 4100) |		\
	      REG_AT(p3, 6148);							\
	s1 ^= w;								\
	s2 ^= w;								\
	s3 ^= w;								\
	s7 = w;									\
}

static void block_decrypt_register(const dvbcsa_bs_word_t *block, dvbcsa_bs_word_t *r)
{
	const char *t = (const char *)reg_t;
	int i, g;

	for (g = 0; g < 8; g++) {
		u32 a = r[8 * 56 + g], b = r[8 * 57 + g], c = r[8 * 58 + g],
		    d = r[8 * 59 + g], e = r[8 * 60 + g], f = r[8 * 61 + g],
		    h6 = r[8 * 62 + g], h7 = r[8 * 63 + g];

		for (i = 55; i >= 0; i -= 8) {
			REG_ROUND(i, a, b, c, d, e, f, h6, h7);
			REG_ROUND(i - 1, h7, a, b, c, d, e, f, h6);
			REG_ROUND(i - 2, h6, h7, a, b, c, d, e, f);
			REG_ROUND(i - 3, f, h6, h7, a, b, c, d, e);
			REG_ROUND(i - 4, e, f, h6, h7, a, b, c, d);
			REG_ROUND(i - 5, d, e, f, h6, h7, a, b, c);
			REG_ROUND(i - 6, c, d, e, f, h6, h7, a, b);
			REG_ROUND(i - 7, b, c, d, e, f, h6, h7, a);
		}
		r[8 * 0 + g] = a;
		r[8 * 1 + g] = b;
		r[8 * 2 + g] = c;
		r[8 * 3 + g] = d;
		r[8 * 4 + g] = e;
		r[8 * 5 + g] = f;
		r[8 * 6 + g] = h6;
		r[8 * 7 + g] = h7;
	}
}
#else
static void reg_init(void)
{
	/* nothing to prepare for upstream's rounds */
}

#define block_decrypt_register	dvbcsa_bs_block_decrypt_register
#endif

/* the packet buffer the callers hold, and behind it what the ciphers work in */
struct dmxcsa_buf {
	struct dvbcsa_bs_pkt_buf pkt;
	dvbcsa_bs_word_t block[8 * (8 + 56)];
	struct dvbcsa_bs_stream_regs_s stream;
};

#ifdef DVBCSA_USE_NEON
/*
 * The NEON bitslice works in the FP/SIMD registers, which a kernel does not
 * preserve across preemption. Every call that writes dvbcsa_bs_word_t - the
 * batch cipher below and the key schedule (dvbcsa_bs_key_set_ecm) - has to run
 * between these. All of them run in the dmxcsa kthread, process context, so
 * may_use_simd() holds. The region is pure computation and must not sleep.
 *
 * On arm64 kernel_neon_begin() may be called straight from this NEON object.
 * On arm (32-bit) it may not: the kernel guards against kernel_neon_begin()
 * being emitted in a translation unit that itself generates NEON. This file
 * must carry -mfpu=neon for the bitslice word type, so the begin/end calls
 * live in csa_neon.c, built soft-float, and are reached through these externs.
 */
#if defined(__arm__)
void dmxcsa_neon_begin(void);
void dmxcsa_neon_end(void);
#define DMXCSA_NEON_BEGIN()	dmxcsa_neon_begin()
#define DMXCSA_NEON_END()	dmxcsa_neon_end()
#elif defined(DMXCSA_NEON_STATE)
/* preemptible kernel mode NEON keeps the registers in the caller's buffer */
#include <asm/fpsimd.h>
#include <asm/neon.h>
#define DMXCSA_NEON_BEGIN()	struct user_fpsimd_state neon_state; kernel_neon_begin(&neon_state)
#define DMXCSA_NEON_END()	kernel_neon_end(&neon_state)
#else
#include <asm/neon.h>
#define DMXCSA_NEON_BEGIN()	kernel_neon_begin()
#define DMXCSA_NEON_END()	kernel_neon_end()
#endif
#else
#define DMXCSA_NEON_BEGIN()	do { } while (0)
#define DMXCSA_NEON_END()	do { } while (0)
#endif

struct dvbcsa_bs_key_s *dvbcsa_bs_key_alloc(void)
{
	return kmalloc(sizeof(struct dvbcsa_bs_key_s), GFP_KERNEL);
}

void dvbcsa_bs_key_free(struct dvbcsa_bs_key_s *key)
{
	kfree(key);
}

unsigned int dvbcsa_bs_batch_size(void)
{
	return BS_BATCH_SIZE;
}

/* the bitslice word this module was built with */
const char *dmxcsa_bitslice(void)
{
#if defined(DVBCSA_USE_NEON)
	return "neon";
#elif defined(DVBCSA_USE_UINT32)
	return "uint32";
#else
	return "uint64";
#endif
}

/*
 * The key schedule writes the bitslice word type as well (BS_VAL8 is a NEON
 * duplicate), so it needs the same guard as the batch decrypt. engine.c calls
 * this instead of dvbcsa_bs_key_set_ecm directly.
 */
void dmxcsa_key_set_ecm(unsigned char ecm, const unsigned char *cw,
			struct dvbcsa_bs_key_s *key)
{
	DMXCSA_NEON_BEGIN();
	dvbcsa_bs_key_set_ecm(ecm, cw, key);
	DMXCSA_NEON_END();
}

struct dvbcsa_bs_pkt_buf *dmxcsa_buf_alloc(void)
{
	struct dmxcsa_buf *b = kmalloc(sizeof(*b), GFP_KERNEL);

	reg_init();
	return b ? &b->pkt : NULL;
}

void dmxcsa_buf_free(struct dvbcsa_bs_pkt_buf *pkt)
{
	if (pkt)
		kfree(container_of(pkt, struct dmxcsa_buf, pkt));
}

/* dvbcsa_bs_stream_cipher_batch() from dvbcsa_bs_stream.c */
static void stream_cipher(const struct dvbcsa_bs_key_s *key, struct dmxcsa_buf *buf,
			  unsigned int maxlen)
{
	struct dvbcsa_bs_stream_regs_s *regs = &buf->stream;
	unsigned int h;
	int i, b;

	dvbcsa_bs_stream_transpose_in(&buf->pkt, regs->sb);

	for (b = 0; b < 4; b++) {
		for (i = 0; i < 8; i++) {
			regs->A[32 + i][b] = key->stream[b + i * 4];
			regs->B[32 + i][b] = key->stream[b + i * 4 + 32];
		}

		regs->A[32 + 8][b] = BS_VAL8(00);
		regs->A[32 + 9][b] = BS_VAL8(00);
		regs->B[32 + 8][b] = BS_VAL8(00);
		regs->B[32 + 9][b] = BS_VAL8(00);

		regs->X[b] = BS_VAL8(00);
		regs->Y[b] = BS_VAL8(00);
		regs->Z[b] = BS_VAL8(00);
		regs->D[b] = BS_VAL8(00);
		regs->E[b] = BS_VAL8(00);
		regs->F[b] = BS_VAL8(00);
	}

	regs->p = BS_VAL8(00);
	regs->q = BS_VAL8(00);
	regs->r = BS_VAL8(00);

	dvbcsa_bs_stream_cipher_kernel_init(regs);

	for (h = 8; h < maxlen; h += 8) {
		dvbcsa_bs_stream_cipher_kernel(regs);
		dvbcsa_bs_stream_transpose_out(&buf->pkt, h, regs->sb);
	}
}

/* dvbcsa_bs_block_decrypt_batch() and _encrypt_batch() from dvbcsa_bs_block.c */
static void block_decrypt(const struct dvbcsa_bs_key_s *key, struct dmxcsa_buf *buf,
			  unsigned int maxlen)
{
	dvbcsa_bs_word_t *r = buf->block;
	unsigned int i;

	for (i = 0; i < maxlen; i += 8) {
		dvbcsa_bs_block_transpose_in(r + 8 * 56, &buf->pkt, i);
		block_decrypt_register(key->block, r);
		dvbcsa_bs_block_transpose_out_and_xor(r, &buf->pkt, i, 0);
	}
}

static void block_encrypt(const struct dvbcsa_bs_key_s *key, struct dmxcsa_buf *buf,
			  unsigned int maxlen)
{
	dvbcsa_bs_word_t *r = buf->block;
	int i;

	for (i = maxlen - 8; i >= 0; i -= 8) {
		dvbcsa_bs_block_transpose_in(r, &buf->pkt, i);
		dvbcsa_bs_block_encrypt_register(key->block, r);
		dvbcsa_bs_block_transpose_out_and_xor(r + 8 * 56, &buf->pkt, i, 1);
	}
}

/* verbatim from dvbcsa_bs_algo.c, where it is static */
static void pkt_buf_load(struct dvbcsa_bs_pkt_buf *pkt_buf,
			 const struct dvbcsa_bs_batch_s *pcks,
			 unsigned int maxlen)
{
	dvbcsa_bs_block8_t *block = pkt_buf->data;
	int i;

	for (i = 0; pcks[i].data; i++, block += BS_PKT_BLOCKS8) {
		unsigned int len = pcks[i].len < maxlen ? pcks[i].len : maxlen;

		pkt_buf->len8[i] = len & (unsigned)~0x7;
		memcpy(block, pcks[i].data, len);
	}
	pkt_buf->n_packets = i;
	pkt_buf->maxlen = maxlen;
}

static void pkt_buf_store(const struct dvbcsa_bs_pkt_buf *pkt_buf,
			  const struct dvbcsa_bs_batch_s *pcks)
{
	const dvbcsa_bs_block8_t *block = pkt_buf->data;
	int i;

	for (i = 0; i < pkt_buf->n_packets; i++, block += BS_PKT_BLOCKS8) {
		unsigned int len = pcks[i].len < pkt_buf->maxlen
				 ? pcks[i].len : pkt_buf->maxlen;

		memcpy(pcks[i].data, block, len);
	}
}

void dmxcsa_decrypt(const struct dvbcsa_bs_key_s *key,
		    const struct dvbcsa_bs_batch_s *pcks,
		    unsigned int maxlen, struct dvbcsa_bs_pkt_buf *pbuf)
{
	struct dmxcsa_buf *buf = container_of(pbuf, struct dmxcsa_buf, pkt);

	pkt_buf_load(pbuf, pcks, maxlen);
	DMXCSA_NEON_BEGIN();
	stream_cipher(key, buf, maxlen);
	block_decrypt(key, buf, maxlen);
	BS_EMPTY();
	DMXCSA_NEON_END();
	pkt_buf_store(pbuf, pcks);
}

/* only the self test needs this; the module never encrypts in anger */
void dmxcsa_encrypt(const struct dvbcsa_bs_key_s *key,
		    const struct dvbcsa_bs_batch_s *pcks,
		    unsigned int maxlen, struct dvbcsa_bs_pkt_buf *pbuf)
{
	struct dmxcsa_buf *buf = container_of(pbuf, struct dmxcsa_buf, pkt);

	pkt_buf_load(pbuf, pcks, maxlen);
	DMXCSA_NEON_BEGIN();
	block_encrypt(key, buf, maxlen);
	stream_cipher(key, buf, maxlen);
	BS_EMPTY();
	DMXCSA_NEON_END();
	pkt_buf_store(pbuf, pcks);
}
