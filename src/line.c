// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * The playback delay line.
 *
 * Chunks go into a ring with the time they arrived and come out once they are
 * older than the delay - by then even a control word that came late is there
 * to descramble them. A chunk is never split in the ring, so a short tail
 * before the wrap is dead space, marked by a header of length 0.
 *
 * Nothing in here locks: every line is only touched under the module lock.
 */
#include <linux/kernel.h>
#include <linux/vmalloc.h>
#include <linux/math64.h>
#include <linux/string.h>

#include "dmxcsa.h"

/* Ring size per second of delay, and the ceiling before chunks drop. */
#define LINE_BYTES_PER_SEC	(1536 * 1024)
#define LINE_BYTES_PER_SEC_MAX	(8 * 1024 * 1024)
#define LINE_HARD_MAX		(64 * 1024 * 1024)
/* One slot being written, one waiting, one for the wrap. */
#define LINE_MIN_SLOTS		3
/* Fallen this far behind the delay, the line skips ahead to it. */
#define LINE_RUNAWAY_MS		5000

struct chunk_hdr {
	u64 stamp_ns;
	u32 len;
	u32 pad;
};

#define HDR	sizeof(struct chunk_hdr)

static size_t size_for(const struct line *l, int delay_ms)
{
	size_t need = (size_t)delay_ms * (LINE_BYTES_PER_SEC / 1000);
	size_t slots = need / l->slot + 2;

	if (slots < LINE_MIN_SLOTS)
		slots = LINE_MIN_SLOTS;
	if (slots > LINE_HARD_MAX / l->slot)
		slots = LINE_HARD_MAX / l->slot;
	return slots * l->slot;
}

static size_t cap_for(const struct line *l, int delay_ms)
{
	size_t cap = (size_t)delay_ms * (LINE_BYTES_PER_SEC_MAX / 1000);

	cap = (cap / l->slot + 2) * l->slot;
	if (cap > LINE_HARD_MAX)
		cap = (LINE_HARD_MAX / l->slot) * l->slot;
	if (cap < l->size)
		cap = l->size;
	return cap;
}

int line_init(struct line *l, int delay_ms)
{
	memset(l, 0, sizeof(*l));
	l->slot = TS_LEN * 348 + HDR;	/* what one read of the tap brings */
	l->size = size_for(l, delay_ms);
	l->buf = vmalloc(l->size);
	if (!l->buf) {
		l->size = 0;
		return -ENOMEM;
	}
	l->max_size = cap_for(l, delay_ms);
	return 0;
}

void line_free(struct line *l)
{
	vfree(l->buf);
	memset(l, 0, sizeof(*l));
}

bool line_empty(const struct line *l)
{
	return l->rd == l->wr;
}

size_t line_used(const struct line *l)
{
	if (l->wr >= l->rd)
		return l->wr - l->rd;
	return l->size - l->rd + l->wr;
}

/* where the chunk at pos really starts, past a wrap marker */
static size_t chunk_at(const struct line *l, size_t pos, struct chunk_hdr *h)
{
	memcpy(h, l->buf + pos, HDR);
	if (!h->len) {
		pos = 0;
		memcpy(h, l->buf, HDR);
	}
	return pos;
}

static bool fits(const struct line *l, size_t need, bool *wrap)
{
	if (l->wr >= l->rd) {
		/* free: [wr, size) and [0, rd), minus room for a wrap marker */
		if (l->size - l->wr >= need + HDR) {
			*wrap = false;
			return true;
		}
		if (l->size - l->wr >= HDR && l->rd > need) {
			*wrap = true;
			return true;
		}
		return false;
	}
	/* free: [wr, rd) */
	if (l->rd - l->wr > need) {
		*wrap = false;
		return true;
	}
	return false;
}

/* a new ring of want bytes, the chunks copied over in order */
static bool reserve(struct line *l, size_t want)
{
	size_t np = 0, p = l->rd, guard = l->size / HDR + 1;
	bool grown;
	u8 *nb;

	if (want > l->max_size)
		want = l->max_size;
	grown = want > l->size;
	if (!grown)
		want = l->size;		/* the copy still relinearises */

	nb = vmalloc(want);
	if (!nb)
		return false;

	while (p != l->wr && guard--) {
		struct chunk_hdr h;

		p = chunk_at(l, p, &h);
		if (!h.len || np + HDR + h.len > want)
			break;
		memcpy(nb + np, &h, HDR);
		memcpy(nb + np + HDR, l->buf + p + HDR, h.len);
		np += HDR + h.len;
		p += HDR + h.len;
	}

	if (grown && debug)
		say("delay line %zu KB -> %zu KB (%zu KB in use)",
		    l->size >> 10, want >> 10, np >> 10);

	vfree(l->buf);
	l->buf = nb;
	l->size = want;
	l->rd = 0;
	l->wr = np;
	return true;
}

static bool grow(struct line *l, size_t need, int delay_ms)
{
	size_t inuse = line_used(l);
	size_t want = size_for(l, delay_ms);
	size_t least = ((inuse + need) / l->slot + 2) * l->slot;

	if (want < least)
		want = least;
	else
		want += l->slot;

	/* repacking helps a fragmented ring that has the room */
	if (want <= l->size && l->size - inuse <= need + HDR)
		return false;
	return reserve(l, want);
}

bool line_push(struct line *l, const u8 *data, size_t len, u64 now_ns, int delay_ms)
{
	struct chunk_hdr h = { .stamp_ns = now_ns, .len = len };
	size_t need = HDR + len;
	bool wrap = false;

	if (!l->buf || !len)
		return !len;

	if (need > l->slot)
		l->slot = need;
	if (cap_for(l, delay_ms) > l->max_size)
		l->max_size = cap_for(l, delay_ms);

	if (!fits(l, need, &wrap) && (!grow(l, need, delay_ms) || !fits(l, need, &wrap))) {
		/* past the ceiling: dropping here is a real gap */
		l->dropped++;
		if ((l->dropped % 128) == 1)
			pr_warn("dmxcsa: delay line full at %zu KB, dropped %llu chunks\n",
				l->size >> 10, l->dropped);
		return false;
	}

	if (wrap) {
		struct chunk_hdr marker = { 0 };

		memcpy(l->buf + l->wr, &marker, HDR);
		l->wr = 0;
	}
	memcpy(l->buf + l->wr, &h, HDR);
	memcpy(l->buf + l->wr + HDR, data, len);
	l->wr += need;
	l->bytes_in += len;
	l->chunks++;
	return true;
}

bool line_ready(const struct line *l, u64 now_ns, int delay_ms, size_t min, int wait_ms)
{
	u64 delay_ns = (u64)delay_ms * NSEC_PER_MSEC;
	size_t pos = l->rd, due = 0;
	struct chunk_hdr h;

	if (!l->buf || l->rd == l->wr)
		return false;
	pos = chunk_at(l, pos, &h);
	if (now_ns > h.stamp_ns &&
	    now_ns - h.stamp_ns >= delay_ns + (u64)wait_ms * NSEC_PER_MSEC)
		return true;
	for (;;) {
		if (now_ns < h.stamp_ns + delay_ns)
			return false;
		due += h.len - (pos == l->rd ? l->head_off : 0);
		if (due >= min)
			return true;
		pos += HDR + h.len;
		if (pos == l->wr)
			return false;
		pos = chunk_at(l, pos, &h);
		if (pos == l->wr)
			return false;
	}
}

size_t line_take(struct line *l, u8 *out, size_t max, u64 now_ns, int delay_ms)
{
	u64 delay_ns = (u64)delay_ms * NSEC_PER_MSEC;
	size_t got = 0;

	max -= max % TS_LEN;
	while (got < max && l->rd != l->wr) {
		struct chunk_hdr h;
		size_t pos = chunk_at(l, l->rd, &h), n;
		u64 age = now_ns > h.stamp_ns ? now_ns - h.stamp_ns : 0;

		if (!h.len) {
			/* cannot happen; start over rather than loop */
			l->rd = l->wr = l->head_off = 0;
			break;
		}

		/* fallen behind for good: skip to the delay */
		if (age > delay_ns + (u64)LINE_RUNAWAY_MS * NSEC_PER_MSEC) {
			l->rd = pos + HDR + h.len;
			l->head_off = 0;
			l->dropped++;
			if (++l->skips <= 20 || !(l->skips % 500))
				pr_warn("dmxcsa: delay line head was %llu ms old for a %d ms delay, skipped\n",
					div_u64(age, NSEC_PER_MSEC), delay_ms);
			continue;
		}
		if (age < delay_ns)
			break;

		n = min_t(size_t, h.len - l->head_off, max - got);
		memcpy(out + got, l->buf + pos + HDR + l->head_off, n);
		got += n;
		l->head_off += n;
		if (l->head_off == h.len) {
			l->rd = pos + HDR + h.len;
			l->head_off = 0;
		}
	}
	return got;
}
