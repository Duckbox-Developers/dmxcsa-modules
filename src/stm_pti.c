// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The PTI of the STMicroelectronics SH4 boxes.
 *
 * Its transport controller runs plain csa over every pid its driver has
 * linked to a descrambler, and the driver links a pid again whenever a feed
 * starts on it, whatever the ca device was told. A csa-alt pid would reach us
 * wrecked. So the pids of a csa-alt service are taken off their descrambler in
 * the controller's own slot table, and a check each tick takes them off again
 * once the driver has linked them back.
 *
 * Only the descrambler pointer of a slot is ever written: the other fields
 * are the controller's, and wrong bits there halt it. Its memory only takes
 * whole words, so the pointer goes in with the word it shares.
 *
 * Two families of controller code are known, told apart by the driver's
 * pti_slot_get_state(), which loads the address of tc_params and indexes the
 * slot table at tc_params[6]:
 *
 * - a18 (ufs910, stx7100): slots of 20 bytes. Taken off, a pid comes through
 *   as it was sent, scrambling bits and all.
 *
 * - secure lite 2 (spark, ufs912, ufs913, atevio7500, hs7810a, hs7110 and the
 *   other stx7105/7111): slots of 24 bytes. The controller clears the
 *   scrambling bits of every packet, taken off or not, so the parity is lost
 *   on the way. It still keeps the bits of the packet in hand in the slot's
 *   state, next to the slot's packet count, and it writes the state before it
 *   counts: the state turning while the count stands names the packet the
 *   period starts with. A broadcaster turns at a fixed beat, so a look every
 *   tick finds the beat and a close watch around the next turn catches it to
 *   the packet. The packet is then read out of the driver's dma ring, where it
 *   lands once counted, and its bytes are what the stream is searched for:
 *   from that packet on the pid is marked with the new parity.
 *
 * A driver without either code is left alone, and it descrambles csa-alt pids
 * as before.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/timer.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/seq_file.h>
#include <linux/string.h>
#include <linux/irqflags.h>
#include <linux/math64.h>
#include <linux/spinlock.h>
#include <linux/dma-mapping.h>
#include <linux/mm.h>
#include <asm/io.h>

#include "dmxcsa.h"

#define PTI_SYM		"pti_hal_descrambler_unlink"
#define MAX_PTI_SLOTS	256
#define NO_DESCRAMBLER	0xf000
#define DMA_ENTRY	32		/* a dma's config, secure lite 2 */
#define TURNS		16		/* turns kept for the stream to reach */
#define NOW_PIDS	16
#define CLOSE_MS	8		/* the close watch, each side of a turn */
#define RING_WALK	4096		/* packets looked back in the dma ring */
#define FP_LEN		20		/* bytes 1..20 of a packet */
#define RECENT		(4 * HZ)	/* how far the stream may run behind */
#define OVERDUE		(HZ / 2)	/* a turn not found by then is taken as passed */

/*
 * a18, after the first instruction, which loads tc_params into r2:
 * r1 = index * 20, r2 = tc_params[6] + r1, return the halfword there
 */
static const u8 a18_code[] = {
	0x43, 0x61, 0x08, 0x41, 0x4c, 0x31, 0x26, 0x52, 0x08, 0x41,
	0x1c, 0x32, 0x21, 0x60, 0x0b, 0x00, 0x0d, 0x60,
};

/*
 * secure lite 2: r1 = 24, macl = index * 24, then tc_params into r1, and
 * after it r1 = tc_params[6], return the halfword at r1 + macl
 */
static const u8 sl2_head[] = { 0x18, 0xe1, 0x17, 0x04 };
static const u8 sl2_tail[] = {
	0x1a, 0x00, 0x16, 0x51, 0x1d, 0x01, 0x0b, 0x00, 0x1d, 0x60,
};

enum { FAM_NONE, FAM_A18, FAM_SL2 };
static const char *const fam_name[] = { "", "a18", "secure lite 2" };

static void *pti_ref;		/* holds the driver loaded */
static int family;
static u32 *tcp;		/* tc_params */
static u8 *table;		/* the slot table, in the controller's memory */
static int entry;		/* bytes per slot */
static int nslots;
static struct timer_list tick;
static bool stopping;

/* where each slot pointed before it was taken off, 0 = untouched */
static u16 saved_ptr[MAX_PTI_SLOTS];
static u16 saved_pid[MAX_PTI_SLOTS];
static int nsaved;

static u64 st_off, st_back, st_ticks, st_ns;

/* ---------------------------------------------- following the parity (sl2) */

/* the slots of csa-alt pids, as the last scan saw them */
static bool watched[MAX_PTI_SLOTS];
static u16 watched_pid[MAX_PTI_SLOTS];
static s8 last_par[MAX_PTI_SLOTS];	/* -1: none seen yet */
static u16 last_cnt[MAX_PTI_SLOTS];
static unsigned long last_turn[MAX_PTI_SLOTS];
/* a turn caught to the packet whose first packet has not landed yet: it is
 * the one counted pend_cnt, with continuity counter pend_cc */
static bool pend[MAX_PTI_SLOTS];
static s8 pend_par[MAX_PTI_SLOTS];
static u16 pend_cnt[MAX_PTI_SLOTS];
static u8 pend_cc[MAX_PTI_SLOTS];
static unsigned long pend_at[MAX_PTI_SLOTS];

/* the beat, in jiffies: where the next turn is looked for, and the period */
static unsigned long anchor;
static bool anchored;
static unsigned long period, period_try;

struct turn {
	u32 seq;		/* 0 = none */
	u16 pid;
	u8 parity;		/* from the packet in fp on */
	unsigned long at;	/* jiffies */
	u8 fp[FP_LEN];		/* the scrambling bits clear */
};

static DEFINE_SPINLOCK(turnlock);
static struct turn turns[TURNS];
static u32 turn_seq = 1;
/* per pid, the parity in force at the controller */
static u16 now_pid[NOW_PIDS];
static s8 now_par[NOW_PIDS];
static int n_now;

static u64 st_exact, st_coarse, st_lost, st_found, st_skipped, st_overdue, st_close_ns, st_close;

/* tc_params from the driver's code; NULL when the driver is not one we know */
static u32 *find_tc_params(struct module *mod, int *fam)
{
	u8 *core = mod->module_core;
	u8 *text_end = core + mod->core_text_size;
	u8 *p;

	for (p = core; p + 32 <= text_end; p += 2) {
		u8 *ins, *lit;
		u32 *tc;
		int f;

		if (p[1] == 0xd2 && !memcmp(p + 2, a18_code, sizeof(a18_code))) {
			/* mov.l @(disp,pc),r2 */
			ins = p;
			f = FAM_A18;
		} else if (!memcmp(p, sl2_head, sizeof(sl2_head)) && p[5] == 0xd1 &&
			   !memcmp(p + 6, sl2_tail, sizeof(sl2_tail))) {
			/* mov.l @(disp,pc),r1 after mov #24,r1; mul.l r1,r4 */
			ins = p + 4;
			f = FAM_SL2;
		} else {
			continue;
		}
		lit = (u8 *)(((unsigned long)ins & ~3UL) + 4 + ins[0] * 4);
		if (lit + 4 > text_end)
			continue;
		tc = *(u32 **)lit;
		if ((u8 *)tc < core || (u8 *)(tc + 26) > core + mod->core_size)
			continue;
		*fam = f;
		return tc;
	}
	return NULL;
}

/* the slot count, when the table looks as it should */
static int table_slots(const u32 *tc, int ent)
{
	unsigned long base = tc[2], start = tc[6], next = tc[7];
	int n;

	if (start <= base || next <= start || start - base >= 0x10000 ||
	    (next - start) % ent)
		return 0;
	n = (next - start) / ent;
	/* the driver keeps as many index entries as slots */
	if (n > MAX_PTI_SLOTS || n != ((const u16 *)tc)[47])
		return 0;
	return n;
}

static bool listed(u16 pid, const u16 *pids, int n)
{
	int i;

	for (i = 0; i < n; i++)
		if (pids[i] == pid)
			return true;
	return false;
}

/* takes the listed pids off their descrambler and gives back the others */
static void scan(const u16 *pids, int n)
{
	unsigned long flags;
	int i;

	for (i = 0; i < nslots; i++) {
		volatile u32 *e = (volatile u32 *)(table + i * entry);
		bool want;
		u32 w1;
		u16 pid;

		/* the driver runs on this cpu as well: nothing in between */
		local_irq_save(flags);
		w1 = e[1];
		pid = e[3] >> 16;
		if (saved_ptr[i] && (!(w1 & 0xffff) || saved_pid[i] != pid)) {
			/* freed or given to another pid since */
			saved_ptr[i] = 0;
			nsaved--;
		}
		want = (w1 & 0xffff) && listed(pid, pids, n);
		if (want) {
			if ((w1 >> 16) != NO_DESCRAMBLER) {
				if (!saved_ptr[i])
					nsaved++;
				saved_ptr[i] = w1 >> 16;
				saved_pid[i] = pid;
				e[1] = (w1 & 0xffff) | (u32)NO_DESCRAMBLER << 16;
				st_off++;
			}
		} else if (saved_ptr[i]) {
			if ((w1 >> 16) == NO_DESCRAMBLER) {
				e[1] = (w1 & 0xffff) | (u32)saved_ptr[i] << 16;
				st_back++;
			}
			saved_ptr[i] = 0;
			nsaved--;
		}
		local_irq_restore(flags);

		if (want && (!watched[i] || watched_pid[i] != pid)) {
			watched_pid[i] = pid;
			last_par[i] = -1;
			last_turn[i] = jiffies - HZ;
			pend[i] = false;
		}
		watched[i] = want;
	}
}

/*
 * The newest packets of a slot's pid in its dma ring, walking back: the one
 * back packets behind the newest, or with want_cc >= 0 the newest with that
 * continuity counter. Its bytes 1.. go to fp, its counter to *cc.
 */
static bool ring_packet(int i, int back, int want_cc, u8 *fp, int *cc)
{
	volatile u32 *e = (volatile u32 *)(table + i * entry);
	u16 pid = e[3] >> 16;
	volatile u32 *d;
	u32 base, top, wr, size, off;
	u8 *ring;
	int walked, seen = 0;

	d = (volatile u32 *)((u8 *)tcp[7] + (e[2] & 0xff) * DMA_ENTRY);
	base = d[0];
	top = d[1];
	wr = d[2];
	if (top <= base || wr < base || wr > top + 16)
		return false;
	size = top - base + 16;
	if (size % TS_LEN || !pfn_valid(base >> PAGE_SHIFT) ||
	    !pfn_valid((top + 15) >> PAGE_SHIFT))
		return false;
	ring = phys_to_virt(base);
	off = wr - base;
	for (walked = 0; walked < RING_WALK; walked++) {
		u8 *p;

		off = off >= TS_LEN ? off - TS_LEN : off + size - TS_LEN;
		p = ring + off;
		/* the controller wrote it, not this cpu */
		dma_cache_sync(NULL, p, TS_LEN, DMA_FROM_DEVICE);
		if (p[0] != 0x47 || (((p[1] & 0x1f) << 8) | p[2]) != pid)
			continue;
		if (want_cc >= 0 ? (p[3] & 0xf) != want_cc : back-- > 0) {
			/* a counter is only unique among the last sixteen */
			if (want_cc >= 0 && ++seen >= 16)
				return false;
			continue;
		}
		if (fp) {
			memcpy(fp, p + 1, FP_LEN);
			fp[2] &= 0x3f;
		}
		*cc = p[3] & 0xf;
		return true;
	}
	return false;
}

static void set_now(u16 pid, int parity)
{
	unsigned long flags;
	int k;

	spin_lock_irqsave(&turnlock, flags);
	for (k = 0; k < n_now && now_pid[k] != pid; k++)
		;
	if (k == n_now) {
		if (n_now == NOW_PIDS)
			k = n_now = 0;	/* stale pids of earlier services */
		now_pid[k] = pid;
		n_now++;
	}
	now_par[k] = parity;
	spin_unlock_irqrestore(&turnlock, flags);
}

static void add_turn(int i, int parity, const u8 *fp)
{
	unsigned long flags;
	struct turn *t;

	spin_lock_irqsave(&turnlock, flags);
	t = &turns[turn_seq % TURNS];
	t->seq = turn_seq++;
	t->pid = watched_pid[i];
	t->parity = parity;
	t->at = jiffies;
	memcpy(t->fp, fp, FP_LEN);
	spin_unlock_irqrestore(&turnlock, flags);
	set_now(watched_pid[i], parity);
}

/* the beat from the turns as they come; the first of a turn's pids counts */
static void note_beat(unsigned long at)
{
	static unsigned long prev;
	static bool have_prev;
	unsigned long d = at - prev;

	if (have_prev && d < HZ / 2)
		return;			/* another pid of the same turn */
	if (have_prev && d <= 30 * HZ) {
		if (period_try && d + 2 >= period_try && d <= period_try + 2)
			period = d;
		period_try = d;
	}
	prev = at;
	have_prev = true;
	/* a turn seen at a tick is at most one late: anchored there the next
	 * window still holds it, while a beat carried on from the last exact
	 * one drifts out of its window by a tick every turn the period is off */
	anchor = at;
	anchored = true;
}

/* the slot's state now: the parity of the packet in hand, -1 for clear */
static int look(int i, u16 *cnt)
{
	u32 w0 = ((volatile u32 *)(table + i * entry))[0];

	*cnt = w0 >> 16;
	return (w0 & 4) ? (w0 & 1) : -1;
}

/* a turn somewhere in the packets counted since the last look: its first
 * packet is taken as the period's start */
static void coarse_turn(int i, int parity, u16 cnt)
{
	u8 fp[FP_LEN];
	int cc;

	if (ring_packet(i, (u16)(cnt - last_cnt[i]) - 1, -1, fp, &cc)) {
		add_turn(i, parity, fp);
		st_coarse++;
	} else {
		set_now(watched_pid[i], parity);
		st_lost++;
	}
	note_beat(jiffies);
}

static void tick_turns(void)
{
	int i, par;
	u16 cnt;

	for (i = 0; i < nslots; i++) {
		if (!watched[i])
			continue;
		par = look(i, &cnt);
		if (par >= 0 && par != last_par[i]) {
			if (last_par[i] < 0) {
				set_now(watched_pid[i], par);
			} else {
				coarse_turn(i, par, cnt);
				last_turn[i] = jiffies;
			}
			last_par[i] = par;
		}
		last_cnt[i] = cnt;
	}
}

/*
 * The state turned while the count stood at cnt: packet cnt is the newest
 * in the ring and the next one counted opens the period. Its counter is the
 * newest's plus one; the packet itself is taken once it has landed, see
 * pend_turns(), so a pid of few packets costs no waiting here.
 */
static bool exact_turn(int i, int parity, u16 cnt)
{
	int cc0;

	if (!ring_packet(i, 0, -1, NULL, &cc0))
		return false;
	pend[i] = true;
	pend_par[i] = parity;
	pend_cnt[i] = cnt + 1;
	pend_cc[i] = (cc0 + 1) & 0xf;
	pend_at[i] = jiffies;
	return true;
}

/* the first packets of the turns caught to the packet, once they are in */
static void pend_turns(void)
{
	u8 fp[FP_LEN];
	int i, cc;
	u16 cnt, back;

	for (i = 0; i < nslots; i++) {
		if (!pend[i])
			continue;
		look(i, &cnt);
		back = cnt - pend_cnt[i];
		if (back >= 0x8000) {
			/* not counted yet */
			if (time_after(jiffies, pend_at[i] + HZ / 2)) {
				pend[i] = false;
				set_now(watched_pid[i], pend_par[i]);
				st_lost++;
			}
			continue;
		}
		pend[i] = false;
		/* counted before it is written: the counter says which it is */
		if ((ring_packet(i, back, -1, fp, &cc) && cc == pend_cc[i]) ||
		    (back < 16 && ring_packet(i, 0, pend_cc[i], fp, &cc))) {
			add_turn(i, pend_par[i], fp);
			st_exact++;
		} else {
			set_now(watched_pid[i], pend_par[i]);
			st_lost++;
		}
	}
}

/* the close watch: every slot until it turns or the window ends; true when
 * a turn was seen at all, to the packet or not */
static bool close_watch(unsigned long until)
{
	ktime_t t0 = ktime_get();
	bool open[MAX_PTI_SLOTS], seen = false;
	int i, left = 0, par;
	u16 cnt;

	for (i = 0; i < nslots; i++) {
		open[i] = watched[i] && last_par[i] >= 0 &&
			  time_after(jiffies, last_turn[i] + HZ / 2);
		left += open[i];
	}
	while (left && time_before_eq(jiffies, until)) {
		for (i = 0; i < nslots; i++) {
			if (!open[i])
				continue;
			par = look(i, &cnt);
			if (par >= 0 && par != last_par[i]) {
				if (cnt == last_cnt[i] && exact_turn(i, par, cnt)) {
					note_beat(jiffies);
				} else {
					coarse_turn(i, par, cnt);
				}
				seen = true;
				last_turn[i] = jiffies;
				last_par[i] = par;
				open[i] = false;
				left--;
			}
			last_cnt[i] = cnt;
		}
		cpu_relax();
	}
	st_close++;
	st_close_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));
	return seen;
}

static void follow(void)
{
	unsigned long now = jiffies, due, margin = msecs_to_jiffies(CLOSE_MS);

	if (anchored && period) {
		due = anchor + period;
		while (time_after(now, due + margin))
			due += period;
		if (time_after_eq(now + margin, due)) {
			/* a window missed keeps the beat where it was due */
			if (!close_watch(due + margin))
				anchor = due;
			return;
		}
	}
	tick_turns();
}

static void pti_tick(unsigned long data)
{
	ktime_t t0 = ktime_get();
	u16 pids[MAX_SLOTS * MAX_PIDS];
	unsigned long flags;
	int i, j, n = 0;

	spin_lock_irqsave(&slotlock, flags);
	for (i = 0; i < MAX_SLOTS; i++)
		if (slots[i].used && slots[i].hw_off)
			for (j = 0; j < slots[i].npid; j++)
				pids[n++] = slots[i].pid[j];
	spin_unlock_irqrestore(&slotlock, flags);

	if (n || nsaved) {
		scan(pids, n);
		if (family == FAM_SL2 && n) {
			pend_turns();
			follow();
		}
		st_ticks++;
		st_ns += ktime_to_ns(ktime_sub(ktime_get(), t0));
	}
	if (!stopping)
		mod_timer(&tick, jiffies + 1);
}

/* ------------------------------------------------- marking the stream */

static bool fp_match(const u8 *pkt, const u8 *fp)
{
	return pkt[1] == fp[0] && pkt[2] == fp[1] && (pkt[3] & 0x3f) == fp[2] &&
	       !memcmp(pkt + 4, fp + 3, FP_LEN - 3);
}

void stm_pti_mark(struct stm_mark *m, u8 *data, size_t len)
{
	struct turn t[TURNS];
	u16 npid[NOW_PIDS];
	s8 npar[NOW_PIDS];
	unsigned long flags, lag = msecs_to_jiffies(m->lag_ms);
	int nt = 0, nn, k, x;
	u32 seq_now;
	size_t i;

	if (family != FAM_SL2)
		return;
	spin_lock_irqsave(&turnlock, flags);
	nn = n_now;
	seq_now = turn_seq;
	memcpy(npid, now_pid, sizeof(npid));
	memcpy(npar, now_par, sizeof(npar));
	for (k = 0; k < TURNS; k++)
		if (turns[k].seq)
			t[nt++] = turns[k];
	spin_unlock_irqrestore(&turnlock, flags);

	for (i = 0; nn && i + TS_LEN <= len; i += TS_LEN) {
		u8 *pkt = data + i;
		u32 best = 0;
		int found = -1;
		u16 pid;

		if (pkt[0] != 0x47 || (pkt[3] & 0xc0) || !(pkt[3] & 0x10))
			continue;
		pid = ((pkt[1] & 0x1f) << 8) | pkt[2];
		for (x = 0; x < m->n && m->pid[x] != pid; x++)
			;
		if (x == m->n) {
			for (k = 0; k < nn && npid[k] != pid; k++)
				;
			if (k == nn)
				continue;	/* not a pid the controller strips */
			if (x == STM_MARK_PIDS)
				m->n = x = 0;	/* a new service, most likely */
			m->n++;
			m->pid[x] = pid;
			m->par[x] = npar[k];
			/* the stream runs behind the controller: a turn of the
			 * last seconds may still be ahead in it */
			m->next[x] = seq_now;
			for (k = 0; k < nt; k++)
				if (t[k].pid == pid && time_before(jiffies, t[k].at + RECENT) &&
				    t[k].seq < m->next[x])
					m->next[x] = t[k].seq;
		}

		/* a later turn found first means the ones before were missed */
		for (k = 0; k < nt; k++)
			if (t[k].pid == pid && t[k].seq >= m->next[x] &&
			    (!best || t[k].seq < best) && fp_match(pkt, t[k].fp)) {
				best = t[k].seq;
				found = k;
			}
		if (found >= 0) {
			for (k = 0; k < nt; k++)
				if (t[k].pid == pid && t[k].seq >= m->next[x] && t[k].seq < best)
					st_skipped++;
			st_found++;
		} else {
			/* its first packet never came by, lost in a gap: rather
			 * the new parity from about then than the old one for a
			 * whole period */
			for (k = 0; k < nt; k++)
				if (t[k].pid == pid && t[k].seq >= m->next[x] &&
				    (found < 0 || t[k].seq < t[found].seq) &&
				    time_after(jiffies, t[k].at + lag + OVERDUE))
					found = k;
			if (found >= 0)
				st_overdue++;
		}
		if (found >= 0) {
			m->par[x] = t[found].parity;
			m->next[x] = t[found].seq + 1;
		}
		pkt[3] |= (2 + m->par[x]) << 6;
	}
}

/* ------------------------------------------------- set up */

int stm_pti_init(void)
{
	struct module *mod;
	u32 *tc = NULL;

	pti_ref = __symbol_get(PTI_SYM);
	if (!pti_ref)
		return -ENOENT;		/* no pti driver of that family */
	preempt_disable();
	mod = __module_text_address((unsigned long)pti_ref);
	if (mod)
		tc = find_tc_params(mod, &family);
	preempt_enable();
	if (tc) {
		entry = family == FAM_SL2 ? 24 : 20;
		nslots = table_slots(tc, entry);
	}
	if (!nslots) {
		pr_warn("dmxcsa: pti driver not known, it descrambles csa-alt pids as well\n");
		__symbol_put(PTI_SYM);
		pti_ref = NULL;
		family = FAM_NONE;
		return -ENODEV;
	}
	tcp = tc;
	table = (u8 *)tc[6];
	setup_timer(&tick, pti_tick, 0);
	mod_timer(&tick, jiffies + 1);
	pr_info("dmxcsa: pti slot table found (%s), %d slots\n", fam_name[family], nslots);
	return 0;
}

void stm_pti_exit(void)
{
	if (!pti_ref)
		return;
	stopping = true;
	del_timer_sync(&tick);
	scan(NULL, 0);			/* every slot back as the driver set it */
	__symbol_put(PTI_SYM);
	pti_ref = NULL;
}

bool stm_pti_active(void)
{
	return pti_ref;
}

void stm_pti_show(struct seq_file *m)
{
	seq_printf(m, "%s, %d slots, %llu taken off a descrambler, %llu given back,\n"
		   "              %d off now, %llu ns a check\n",
		   fam_name[family], nslots, st_off, st_back, nsaved,
		   st_ticks ? div64_u64(st_ns, st_ticks) : 0);
	if (family != FAM_SL2)
		return;
	seq_printf(m, "              parity turns: %llu to the packet, %llu to a tick, %llu not in the ring,\n"
		   "              %llu found in the stream, %llu passed unseen, %llu taken by time,\n"
		   "              beat %u ms, close watch %llu us a turn\n",
		   st_exact, st_coarse, st_lost, st_found, st_skipped, st_overdue,
		   jiffies_to_msecs(period),
		   st_close ? div64_u64(st_close_ns, st_close * 1000) : 0);
}
