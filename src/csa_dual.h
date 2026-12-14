/* SPDX-License-Identifier: GPL-2.0-or-later */
/* what each half of the dual build hands to csa_dual.c */
#ifndef DMXCSA_CSA_DUAL_H
#define DMXCSA_CSA_DUAL_H

struct dvbcsa_bs_key_s;
struct dvbcsa_bs_batch_s;
struct dvbcsa_bs_pkt_buf;

struct csa_ops {
	struct dvbcsa_bs_key_s *(*key_alloc)(void);
	void (*key_free)(struct dvbcsa_bs_key_s *key);
	unsigned int (*batch_size)(void);
	const char *(*bitslice)(void);
	void (*key_set_ecm)(unsigned char ecm, const unsigned char *cw,
			    struct dvbcsa_bs_key_s *key);
	struct dvbcsa_bs_pkt_buf *(*buf_alloc)(void);
	void (*buf_free)(struct dvbcsa_bs_pkt_buf *pkt);
	void (*decrypt)(const struct dvbcsa_bs_key_s *key,
			const struct dvbcsa_bs_batch_s *pcks,
			unsigned int maxlen, struct dvbcsa_bs_pkt_buf *pbuf);
};

extern const struct csa_ops dmxcsa_neon_ops;
extern const struct csa_ops dmxcsa_uint32_ops;

#endif
