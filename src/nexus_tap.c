// SPDX-License-Identifier: GPL-2.0
/*
 * The tap from a recpump of our own, on the Broadcom Nexus boxes.
 *
 * Their driver records the tap through a Nexus recpump that hands over only
 * once 188 or 376 KB piled up: a block every half second or more, made for a
 * disk, not for a decoder. The Nexus api is exported - by the Vu+ driver
 * itself, on Gigablue by a module of its own - and a recpump of our own on the
 * parser band of the service's demux, read every few ms, brings the same
 * packets evenly, in pieces of a few KB. Nothing of the driver is changed:
 * its own filters, recordings and timeshift run as before.
 *
 * Only the api's own calls are used. Their settings structs are filled by the
 * api's defaults and only the fields below are set:
 *  - NEXUS_RecpumpOpenSettings: data.dataReadyThreshold, the fifth word;
 *  - NEXUS_RecpumpSettings: data.dataReady, the callback desc from the second
 *    word on - a recpump does not start without one. It is never called for
 *    a client in the kernel, the tap is read by polling, as the api allows.
 * Both as the drivers themselves set them, see bcm7335_recpump_start_pidchannel
 * (Vu+) and dev_dmx_feed_start (Gigablue).
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include "dmxcsa.h"

#define NEXUS_ANY_ID	0xFEFEFEFE
#define NX_SETTINGS	1024		/* room for any of the settings structs */
#define NX_THRESHOLD	(TS_LEN * 64)
#define NX_PIDS		16		/* as many as a tap carries */

/*
 * The parser band of a tuner, on the Vu+ driver, is what its chip module says:
 * each counts it its own way - an offset of 0, 4 or 6, a table, the CI and
 * legacy tuners apart - in bcm7335_get_parserband(feed), which every one of
 * them has. It reads nothing of the feed but the source, counted from 1, two
 * pointers deep (feed->[1]->[2]). Not exported: it is looked up and asked
 * with a stand-in that holds just that.
 *
 * The mips chip modules (bcm7356, bcm7424) take the demux's own state as a
 * second argument, as bcm7335_demux_alloc_priv() calls it, and read its input
 * mode from it at 0x10fc: 0 the tuner straight, 1 and 2 through a CI. A zeroed
 * stand-in asks for the straight way; the arm ones take no second argument.
 */
#define VUBAND_CTX	16384		/* past the input mode, with room to spare */
static int (*p_vuband)(void *, void *);
static u32 vuband_ctx[VUBAND_CTX / sizeof(u32)];
static struct module *vuband_mod;

/*
 * The Vu+ driver gives a recording, a timeshift or a stream recpump i for its
 * slot i, the first free one counted from 0, and that one fails if the number
 * is taken (bcm7335_recpump_start_pidchannel: "NEXUS_Recpump_Open NULL").
 * NEXUS_ANY_ID hands out the lowest free number, its slot 0, so ours are
 * opened right after its slots instead. How many it has, 23 or 16, is read
 * from that function: the bound of the loop that walks its slots of 436 bytes
 * each. The few numbers it opens fixed, for the video pes and the encoder (44
 * and 47, 21 on mips), lie above ours.
 */
#define VU_SLOT_SIZE	436
#define VU_SCAN		256		/* instructions; the loop comes early */
#define NX_OWN		4		/* a tap per parser band in use, quad pip */
static unsigned int vu_slots;
static unsigned long nx_own;		/* the numbers of ours that are open */

/* whose api it is, which decides the parser band, see nx_band() */
enum { NX_NONE, NX_VUPLUS, NX_GIGABLUE, NX_HIDDEN };

struct nxtap {
	void *rp;
	int id;				/* its number of ours, -1 = any */
	int band;
	bool started;
	int n;
	u16 pid[NX_PIDS];
	void *pch[NX_PIDS];
};

static void (*p_getdefopen)(void *);
static void *(*p_open)(unsigned int, const void *);
static void (*p_getsettings)(void *, void *);
static int (*p_setsettings)(void *, const void *);
static void (*p_pcgetdef)(void *);
static void *(*p_pcopen)(unsigned int, u16, const void *);
static void (*p_pcclose)(void *);
static int (*p_addpc)(void *, void *, const void *);
static int (*p_rmpc)(void *, void *);
static int (*p_start)(void *);
static void (*p_stop)(void *);
static void (*p_removeall)(void *);
static void (*p_close)(void *);
static int (*p_getbuf)(void *, const void **, size_t *);
static int (*p_readcomplete)(void *, size_t);

static const char *got[16];
static int ngot;
static int driver;
static struct module *hidden_mod;

static void *nx_get(const char *name)
{
	void *p = __symbol_get(name);

	if (p)
		got[ngot++] = name;
	return p;
}

static void nx_put_all(void)
{
	while (ngot)
		__symbol_put(got[--ngot]);
}

static void nx_data_ready(void *ctx, int param)
{
	/* never called for a client in the kernel, see above */
}

/* the module the api comes from: the drivers the parser band is known for */
static int nx_driver(void *sym)
{
	struct module *mod;
	int d = NX_NONE;

	preempt_disable();
	mod = dmxcsa_module_at((unsigned long)sym);
	if (mod && !strcmp(mod->name, "dvb_base"))
		d = NX_VUPLUS;
	else if (mod && !strcmp(mod->name, "nexus"))
		d = NX_GIGABLUE;
	preempt_enable();
	return d;
}

/* bcm7335_get_parserband of the Vu+ chip module, its module held */
static bool vuband_get(void)
{
	unsigned long a = dmxcsa_ksym("bcm7335_get_parserband");
	struct module *mod;

	if (!a)
		return false;
	preempt_disable();
	mod = dmxcsa_module_at(a);
	if (mod && !try_module_get(mod))
		mod = NULL;
	preempt_enable();
	if (!mod)
		return false;
	vuband_mod = mod;
	p_vuband = (int (*)(void *, void *))a;
	return true;
}

static void vuband_put(void)
{
	if (vuband_mod)
		module_put(vuband_mod);
	vuband_mod = NULL;
	p_vuband = NULL;
}

/* the parser band the Vu+ driver feeds tuner src (from 0) into */
static int vuband(int src)
{
	u32 source[4] = { 0, 0, src + 1, 0 };
	void *feed[2] = { NULL, source };

	return p_vuband(feed, vuband_ctx);
}

/*
 * Each find is checked against a second one of the same loop, and the count
 * has to be one a driver would have; anything else is not known, see
 * vu_slots_get().
 */
#define VU_SLOTS_MIN	8
#define VU_SLOTS_MAX	32

#if defined(CONFIG_ARM)
/* a data processing immediate: 8 bits rotated right by twice 4 */
static u32 arm_imm(u32 w)
{
	u32 r = 2 * ((w >> 8) & 0xf);

	return r ? ror32(w & 0xff, r) : w & 0xff;
}

/* cmp rn, #imm */
static bool arm_cmp(u32 w)
{
	return (w & 0x0ff0f000) == 0x03500000;
}

/*
 * The loop bound: the first cmp with an immediate after the slot size is set
 * (mov or movw). Before it the slots in use were checked against the last
 * one, a cmp with one less.
 */
static unsigned int vu_slots_scan(const u32 *c)
{
	bool size = false;
	int i, j;

	for (i = 0; i < VU_SCAN; i++) {
		u32 w = c[i], n;

		if (((w & 0x0fef0000) == 0x03a00000 && arm_imm(w) == VU_SLOT_SIZE) ||
		    ((w & 0x0ff00000) == 0x03000000 &&
		     (((w >> 4) & 0xf000) | (w & 0xfff)) == VU_SLOT_SIZE)) {
			size = true;
			continue;
		}
		if (!size || !arm_cmp(w) || arm_imm(w) < 2)
			continue;
		n = arm_imm(w);
		for (j = 0; j < i; j++)
			if (arm_cmp(c[j]) && arm_imm(c[j]) == n - 1)
				return n;
		return 0;
	}
	return 0;
}
#elif defined(CONFIG_MIPS)
/* slti rt, rs, imm: its immediate, else 0 */
static u32 mips_slti(u32 w)
{
	return w >> 26 == 0x0a ? w & 0xffff : 0;
}

/*
 * The loop bound: the last slti with a count before the slot size is loaded
 * (li: addiu or ori from zero), the loop itself; after it the same bound once
 * more, the slots in use checked against it.
 */
static unsigned int vu_slots_scan(const u32 *c)
{
	unsigned int n = 0;
	int i, j;

	for (i = 0; i < VU_SCAN; i++) {
		u32 w = c[i], op = w >> 26;

		if ((op == 0x09 || op == 0x0d) && !((w >> 21) & 31) &&
		    (w & 0xffff) == VU_SLOT_SIZE) {
			for (j = i + 1; n && j < VU_SCAN; j++)
				if (mips_slti(c[j]) == n)
					return n;
			return 0;
		}
		if (mips_slti(w) >= 2)
			n = mips_slti(w);
	}
	return 0;
}
#else
static unsigned int vu_slots_scan(const u32 *c)
{
	return 0;
}
#endif

/* the slots of the Vu+ driver, 0 = not known; its chip module is held */
static unsigned int vu_slots_get(void)
{
	unsigned long a = dmxcsa_ksym("bcm7335_recpump_start_pidchannel");
	struct module *mod;
	unsigned int n;

	if (!a || (a & 3))
		return 0;
	/* all it reads lies in that module */
	preempt_disable();
	mod = dmxcsa_module_at(a);
	if (dmxcsa_module_at(a + VU_SCAN * 4 - 4) != mod)
		mod = NULL;
	preempt_enable();
	if (!mod || mod != vuband_mod)
		return 0;
	n = vu_slots_scan((const u32 *)a);
	return n >= VU_SLOTS_MIN && n <= VU_SLOTS_MAX ? n : 0;
}

int nx_init(void)
{
	if (sizeof(void *) != 4)
		return 0;
	p_getdefopen = nx_get("NEXUS_Recpump_GetDefaultOpenSettings");
	p_open = nx_get("NEXUS_Recpump_Open");
	p_getsettings = nx_get("NEXUS_Recpump_GetSettings");
	p_setsettings = nx_get("NEXUS_Recpump_SetSettings");
	p_pcgetdef = nx_get("NEXUS_PidChannel_GetDefaultSettings");
	p_pcopen = nx_get("NEXUS_PidChannel_Open");
	p_pcclose = nx_get("NEXUS_PidChannel_Close");
	p_addpc = nx_get("NEXUS_Recpump_AddPidChannel");
	p_rmpc = nx_get("NEXUS_Recpump_RemovePidChannel");
	p_start = nx_get("NEXUS_Recpump_Start");
	p_stop = nx_get("NEXUS_Recpump_Stop");
	p_removeall = nx_get("NEXUS_Recpump_RemoveAllPidChannels");
	p_close = nx_get("NEXUS_Recpump_Close");
	p_getbuf = nx_get("NEXUS_Recpump_GetDataBuffer");
	p_readcomplete = nx_get("NEXUS_Recpump_DataReadComplete");
	if (ngot == 15)
		driver = nx_driver(p_open);
	if (!ngot) {
		/* a driver that hides its names: found by their shape, its
		 * module held for as long as they are used */
		unsigned long fn[NXF_N];

		hidden_mod = nx_find(fn, true);
		if (hidden_mod) {
			p_getdefopen = (void *)fn[NXF_GETDEFOPEN];
			p_open = (void *)fn[NXF_OPEN];
			p_getsettings = (void *)fn[NXF_GETSETTINGS];
			p_setsettings = (void *)fn[NXF_SETSETTINGS];
			p_pcgetdef = (void *)fn[NXF_PCGETDEF];
			p_pcopen = (void *)fn[NXF_PCOPEN];
			p_pcclose = (void *)fn[NXF_PCCLOSE];
			p_addpc = (void *)fn[NXF_ADDPC];
			p_rmpc = (void *)fn[NXF_RMPC];
			p_start = (void *)fn[NXF_START];
			p_stop = (void *)fn[NXF_STOP];
			p_removeall = (void *)fn[NXF_REMOVEALL];
			p_close = (void *)fn[NXF_CLOSE];
			p_getbuf = (void *)fn[NXF_GETBUF];
			p_readcomplete = (void *)fn[NXF_READCOMPLETE];
			driver = NX_HIDDEN;
		}
	}
	if (driver == NX_VUPLUS && !vuband_get()) {
		pr_info("dmxcsa: the Vu+ driver tells no parser band, the tap stays its own\n");
		driver = NX_NONE;
	}
	if (driver == NX_VUPLUS) {
		vu_slots = vu_slots_get();
		if (!vu_slots) {
			pr_info("dmxcsa: the slots of the Vu+ driver's recordings are not known, the tap stays its own\n");
			vuband_put();
			driver = NX_NONE;
		}
	}
	if (driver == NX_NONE) {
		nx_put_all();
		return 0;
	}
	if (driver == NX_HIDDEN)
		pr_info("dmxcsa: the tap comes from a recpump of our own, its api found in %s by its shape\n",
			hidden_mod->name);
	else if (driver == NX_VUPLUS)
		pr_info("dmxcsa: the tap comes from a recpump of our own, number %u on, after the driver's slots\n",
			vu_slots);
	else
		pr_info("dmxcsa: the tap comes from a recpump of our own\n");
	return 0;
}

void nx_exit(void)
{
	driver = NX_NONE;
	nx_put_all();
	vuband_put();
	if (hidden_mod)
		module_put(hidden_mod);
	hidden_mod = NULL;
}

/*
 * The parser band a node's tuner feeds, -1 = none: the Vu+ driver has one per
 * tuner, as its chip module counts it (see vuband), Gigablue's one per demux
 * node, of the same number, that it points at the tuner the node is set to
 * (dev_dmx_feed_start, dev_dmx_set_source). The driver that hides its names
 * (gfutures) does the same: DMX_SET_SOURCE on demux N switches parser band N,
 * and only that one, to the tuner.
 */
int nx_band(int node, int src, int dvr_base)
{
	if (src < 0 || src >= dvr_base)
		return -1;
	if (driver == NX_VUPLUS)
		return vuband(src);
	if (driver == NX_GIGABLUE || driver == NX_HIDDEN)
		return node;
	return -1;
}

struct nxtap *nx_open(int band)
{
	struct nxtap *t;
	u32 *s;

	if (driver == NX_NONE || band < 0)
		return NULL;
	t = kzalloc(sizeof(*t), GFP_KERNEL);
	s = kzalloc(NX_SETTINGS, GFP_KERNEL);
	if (!t || !s)
		goto fail;
	t->band = band;
	t->id = -1;
	p_getdefopen(s);
	s[4] = NX_THRESHOLD;			/* data.dataReadyThreshold */
	if (driver == NX_VUPLUS) {
		int i;

		/* the lowest number of ours not open; one the api refuses,
		 * taken by someone else, is skipped */
		for (i = 0; i < NX_OWN && !t->rp; i++) {
			if (test_and_set_bit(i, &nx_own))
				continue;
			t->rp = p_open(vu_slots + i, s);
			if (t->rp)
				t->id = i;
			else
				clear_bit(i, &nx_own);
		}
	} else {
		t->rp = p_open(NEXUS_ANY_ID, s);
	}
	if (!t->rp)
		goto fail;
	memset(s, 0, NX_SETTINGS);
	p_getsettings(t->rp, s);
	s[1] = (u32)(unsigned long)nx_data_ready;	/* data.dataReady */
	s[2] = 0;
	s[3] = 0;
	if (p_setsettings(t->rp, s)) {
		p_close(t->rp);
		if (t->id >= 0)
			clear_bit(t->id, &nx_own);
		goto fail;
	}
	kfree(s);
	return t;
fail:
	kfree(s);
	kfree(t);
	return NULL;
}

void nx_close(struct nxtap *t)
{
	int i;

	if (!t)
		return;
	if (t->started)
		p_stop(t->rp);
	p_removeall(t->rp);
	p_close(t->rp);
	if (t->id >= 0)
		clear_bit(t->id, &nx_own);
	for (i = 0; i < t->n; i++)
		p_pcclose(t->pch[i]);
	kfree(t);
}

/* the recpump carries exactly these pids; 0 = all came on */
int nx_pids(struct nxtap *t, const u16 *want, int n)
{
	u32 *s;
	int i, j, ret = 0;

	/* the ones no longer wanted go */
	for (i = 0; i < t->n; ) {
		for (j = 0; j < n && want[j] != t->pid[i]; j++)
			;
		if (j < n) {
			i++;
			continue;
		}
		p_rmpc(t->rp, t->pch[i]);
		p_pcclose(t->pch[i]);
		t->n--;
		t->pid[i] = t->pid[t->n];
		t->pch[i] = t->pch[t->n];
	}
	s = kzalloc(NX_SETTINGS, GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	/* the new ones come */
	for (j = 0; j < n && t->n < NX_PIDS; j++) {
		void *pc;

		for (i = 0; i < t->n && t->pid[i] != want[j]; i++)
			;
		if (i < t->n)
			continue;
		memset(s, 0, NX_SETTINGS);
		p_pcgetdef(s);
		pc = p_pcopen(t->band, want[j], s);
		if (!pc) {
			ret = -EBUSY;
			continue;
		}
		if (p_addpc(t->rp, pc, NULL)) {
			p_pcclose(pc);
			ret = -EBUSY;
			continue;
		}
		t->pid[t->n] = want[j];
		t->pch[t->n++] = pc;
	}
	kfree(s);
	if (!t->started && t->n) {
		if (p_start(t->rp))
			return -EIO;
		t->started = true;
	}
	return ret;
}

/* what the recpump holds, up to len; -EAGAIN when nothing */
ssize_t nx_read(struct nxtap *t, char *buf, size_t len)
{
	size_t got = 0;
	int k;

	for (k = 0; k < 2 && got < len; k++) {
		const void *p;
		size_t n = 0, m;

		if (p_getbuf(t->rp, &p, &n) || !n)
			break;
		m = min(n, len - got);
		memcpy(buf + got, p, m);
		p_readcomplete(t->rp, m);
		got += m;
		/* the rest up to the wrap is all there was */
		if (m < n)
			break;
	}
	return got ? (ssize_t)got : -EAGAIN;
}

/* 0 leaves the tap to the driver, as on a box whose api is not exported; on
 * the next path set up, so a zap */
static int recpump = 1;
module_param(recpump, int, 0644);
MODULE_PARM_DESC(recpump, "0/1");

bool nx_usable(void)
{
	return driver != NX_NONE && READ_ONCE(recpump);
}
