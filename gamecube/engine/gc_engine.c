/*
 * gc_engine.c: RetroAchievements for GameCube games, on the Wii alone (no PC).
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The check thread owns rcheevos: it takes the frames Nintendont's kernel has recorded
 * (the watched bytes, or what changed since the frame before) and checks each one. The
 * network thread performs rcheevos' requests over HTTPS. Same split as the Wii-only
 * module, whose wo_core.c, ra_https.c and helpers this is built from.
 *
 * Which bytes are watched: every fixed address the achievements read, then each level of
 * a pointer chain as the level above it becomes known. When a pointer moves, the recorder
 * follows it by itself and adds what it leads to (ra_follow.h). A frame that still needs a
 * byte it doesn't have is not checked; its time is made up by checking the next one twice.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "bearssl.h"
#include "ra_https.h"
#include "wo_core.h"
#include "wo_heap.h"
#include "wo_inflate.h"
#include "gc_core.h"
#include "gc_mem.h"
#include "gc_update.h"
#include "ra_engine.h"
typedef uint32_t raf_u32; typedef uint16_t raf_u16; typedef uint8_t raf_u8;
#include "ra_follow.h"

#define TLS_SIZE     0x6000u
#define RESP_SIZE    0x14000u
#define TLS_BUF      ((unsigned char *)RA_ENG_WORK)
#define RESP_BUF     (TLS_BUF + TLS_SIZE)
#define GZ_BUF       (RESP_BUF + RESP_SIZE)
#define HEAP_BUF     (GZ_BUF + WO_INFLATE_WINDOW)
#define MAX_CATCH_UP 10u
#define REC_FULL     0
#define REC_DELTA    1
#define REC_SAME     2
#define REC_ADDED    0x80              /* with a length and the bytes pointers led to, before the rest */
#ifndef ENG_DAYS                       /* build date (BearSSL day count) */
#define ENG_DAYS 740326u
#endif


static ra_eng_host H;
static char h_user[64], h_token[64], h_hash[40];
static unsigned char anchors[RA_ANCHORS_SIZE] __attribute__((aligned(8)));

/* ---- clocks ---- */
uint32_t vi_read_hw_timer(void) { return H.ticks(); }

static uint32_t clock_ms(void)                 /* check thread */
{
	static uint32_t last, acc, ms;
	uint32_t t = H.ticks();
	if (!last) last = t;
	acc += t - last;
	last = t;
	ms += acc / 1898u;
	acc %= 1898u;
	return ms;
}

static volatile uint32_t unix_at, tick_at;     /* the wall clock: refreshed by every reply */
uint32_t wo_unix_time(void) { return unix_at + (H.ticks() - tick_at) / 1898000u; }
uint32_t wo_uptime_ms(void) { return clock_ms(); }

static uint32_t us_of(uint32_t t) { return (uint32_t)(((uint64_t)t * 34529u) >> 16); }

/* ---- the game's memory, as recorded ---- */
static gc_page no_page;
static gc_block no_block;
gc_block *gc_top[GC_MEM_SIZE >> 16];
gc_page *const gc_no_page = &no_page;
typedef struct { gc_page p; uint32_t want[8], want2[8]; } page_rec;     /* on the list; on the next one */

static void mem_none(void)
{
	uint32_t i;
	for (i = 0; i < 256; i++) no_block.page[i] = &no_page;
	for (i = 0; i < GC_MEM_SIZE >> 16; i++) gc_top[i] = &no_block;
}

static void mem_reset(void)
{
	uint32_t i, k;
	for (i = 0; i < GC_MEM_SIZE >> 16; i++) {
		gc_block *b = gc_top[i];
		if (b == &no_block) continue;
		for (k = 0; k < 256; k++)
			if (b->page[k] != &no_page) wo_free(b->page[k]);
		wo_free(b);
		gc_top[i] = &no_block;
	}
}

static page_rec *mem_make(uint32_t a)
{
	gc_block *b = gc_top[a >> 16];
	uint32_t i = (a >> 8) & 255u;
	if (b == &no_block) {
		b = wo_malloc(sizeof *b);
		if (!b) return 0;
		memcpy(b, &no_block, sizeof *b);
		gc_top[a >> 16] = b;
	}
	if (b->page[i] == &no_page) {
		page_rec *p = wo_calloc(1, sizeof *p);
		if (!p) return 0;
		b->page[i] = &p->p;
	}
	return (page_rec *)b->page[i];
}

static void mem_put(uint32_t a, uint8_t v)     /* only bytes on the list: their pages exist */
{
	gc_page *p = gc_page_of(a);
	uint32_t o = a & 255u, b = 1u << (o & 31u);
	if (p == &no_page) return;                     /* (unless there was no memory left) */
	if ((p->have[o >> 5] & b) && p->val[o] == v) return;
	p->val[o] = v;
	p->have[o >> 5] |= b;
	gu_byte(p, a);
}

static uint32_t RC_CCONV peek_cb(uint32_t a, uint32_t n, void *ud) { (void)ud; return gc_peek(a, n); }

static uint32_t RC_CCONV read_memory(uint32_t a, uint8_t *buf, uint32_t n, rc_client_t *c)
{
	uint32_t i;
	(void)c;
	for (i = 0; i < n; i++) buf[i] = (uint8_t)gc_peek(a + i, 1);
	return n;                                      /* outside the RAM: zeros, never "invalid" */
}

/* ---- the lists of watched bytes ----
 * A list only grows. Before it is full a new one is made of what is read by then; the frames
 * recorded with the old one still come first, so for a while there are two. */
#define NEW_AT   (RA_ENG_WATCH - 1536u)
#define NEW_LAST (RA_ENG_WATCH - 256u)
static uint32_t wl[2][RA_ENG_WATCH];
static volatile uint32_t wl_n[2], newest;     /* (the recorder may look at any moment) */
static uint32_t wl_seq[2], cur;                /* cur: the list of the frames being checked */
static uint32_t new_at = NEW_AT, anew_ms, anew_n;
static uint32_t s_full, s_trims;
static uint32_t wl_over;       /* a needed byte isn't on the list */
static uint32_t no_chains;     /* no memory to work out pointers: nothing is checked */

static void on_list(uint32_t l, uint32_t *bits, uint32_t a)
{
	uint32_t o = a & 255u, n = wl_n[l];
	if (bits[o >> 5] >> (o & 31u) & 1u) return;
	if (n >= RA_ENG_WATCH) { if (l == cur) wl_over = 1; return; }
	bits[o >> 5] |= 1u << (o & 31u);
	wl[l][n] = a;
	__asm__ volatile ("" ::: "memory");
	wl_n[l] = n + 1u;
}

void gu_need(uint32_t a, uint32_t n)
{
	for (; n; n--, a++) {
		page_rec *p;
		if (a >= GC_MEM_SIZE) continue;
		p = mem_make(a);
		if (!p) { s_full++; wl_over = 1; continue; }
		on_list(cur, p->want, a);
		if (newest != cur) on_list(newest, p->want2, a);
	}
}

static void need_new(uint32_t a, uint32_t n)
{
	page_rec *p;
	for (; n; n--, a++)
		if (a < GC_MEM_SIZE && (p = mem_make(a)) != 0) on_list(!cur, p->want2, a);
}

/* a new list: only what is read now */
static void list_anew(void)
{
	uint32_t l = !cur;
	wl_n[l] = 0;
	wl_seq[l] = (wl_seq[cur] + 1u) & 0xFFFFu;
	gu_current(need_new);
	__asm__ volatile ("" ::: "memory");
	newest = l;
	anew_ms = clock_ms();
	s_trims++;
	anew_n = wl_n[l];
	new_at = anew_n + 768u;
	if (new_at < NEW_AT) new_at = NEW_AT;
	if (new_at > NEW_LAST) new_at = NEW_LAST;
}

/* (if the last one was nearly full from the start, another won't help much) */
static int worth_it(uint32_t ms) { return anew_n < NEW_LAST || clock_ms() - anew_ms >= ms; }

/* the first frame recorded with it is here. Keeps no values. */
static void list_switch(void)
{
	uint32_t i;
	gu_unlink_all();
	mem_reset();
	cur = newest;
	wl_over = 0;
	for (i = 0; i < wl_n[cur]; i++) {
		page_rec *p = mem_make(wl[cur][i]);
		if (p) p->want[(wl[cur][i] & 255u) >> 5] |= 1u << (wl[cur][i] & 31u);
		else { s_full++; wl_over = 1; }
	}
	gu_link_all();
}

#ifdef GC_CHECK
uint32_t gc_in_check, gc_unknown, gc_unknown_at, gc_state;
#endif

/* ---- checking ---- */
static uint8_t  vals[RA_ENG_WATCH];
static uint32_t val_n, have_vals, s_cut;
static uint32_t last_frame, any_frame;
static uint32_t s_frames, s_waiting, s_missed, s_us_max, s_us_sum, s_pend_max, s_pend_sum, s_added, s_passes;
static uint64_t s_us_all;
static uint32_t s_unlocks, s_last_id, s_last_frame, s_over8, s_over16;

/* Bytes that came with one frame and found no room on the list: known for that frame only. */
static uint32_t guest[2048], guests;
static int on_the_list(uint32_t a) { return ((page_rec *)gc_page_of(a))->want[(a & 255u) >> 5] >> (a & 31u) & 1u; }

static void guests_leave(void)
{
	uint32_t i;
	for (i = 0; i < guests; i++) {
		uint32_t a = guest[i];
		gc_page *p = gc_page_of(a);
		if (p == &no_page || on_the_list(a)) continue;
		p->have[(a & 255u) >> 5] &= ~(1u << (a & 31u));
		gu_byte(p, a);
	}
	guests = 0;
}

/* The bytes this frame brought along because a pointer led to them (ra_follow.h). */
static void take_added(const uint8_t *e, uint32_t len)
{
	const uint8_t *end = e + len;
	while (e + 5 <= end) {
		uint32_t h = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
		uint32_t n = (h >> 25) + 1u, a = h & 0x1FFFFFFu;
		if (a + n > GC_MEM_SIZE || n > (uint32_t)(end - e) - 4u) return;
		for (e += 4; n; n--, a++, e++) {
			gu_need(a, 1);
			if (gc_page_of(a) == &no_page) continue;
			if (!on_the_list(a)) {
				if (guests >= sizeof guest / sizeof guest[0]) continue;
				guest[guests++] = a;
			}
			mem_put(a, *e);
		}
	}
}

static int eng_record(const unsigned char *r, unsigned int len)
{
	uint32_t frame, i, k, n = 1, t0, t1, us, listed, added = 0, type;
	const uint8_t *body, *end = r + len, *ex = 0;
	uint32_t before_n, before_l;
	if (len < 5) return RA_ENG_OK;
	t0 = H.ticks();
	before_l = newest; before_n = wl_n[before_l];
#define CHANGED() (newest != before_l ? RA_ENG_NEW_LIST : wl_n[newest] != before_n ? RA_ENG_GREW : RA_ENG_OK)
	type = r[0];
	frame = (uint32_t)r[1] << 24 | (uint32_t)r[2] << 16 | (uint32_t)r[3] << 8 | r[4];
	body = r + 5;
	if (type & REC_ADDED) {
		if (len < 7) return RA_ENG_OK;
		added = (uint32_t)r[5] << 8 | r[6];
		if (added & RAF_CUT) { s_cut++; added &= RAF_CUT - 1u; }
		ex = r + 7;
		if (added > len - 7u) return RA_ENG_OK;
		body = ex + added;
		type &= ~REC_ADDED;
	}
	if (guests) guests_leave();
	if (type == REC_FULL) {
		uint32_t seq;
		have_vals = 0;
		if (end - body < 4) return RA_ENG_OK;
		seq = (uint32_t)body[0] << 8 | body[1];
		val_n = (uint32_t)body[2] << 8 | body[3];
		if (val_n > RA_ENG_WATCH || (uint32_t)(end - body) < 4u + val_n) return RA_ENG_OK;
		if (seq != wl_seq[cur] && newest != cur && seq == wl_seq[newest]) list_switch();
		if (seq != wl_seq[cur] || val_n > wl_n[cur]) { s_waiting++; return RA_ENG_OK; }
		memcpy(vals, body + 4, val_n);
		have_vals = 1;
		for (i = 0; i < val_n; i++) mem_put(wl[cur][i], vals[i]);
	} else if (!have_vals) {
		s_waiting++;
		return RA_ENG_OK;
	}
	if (type == REC_DELTA) {
		const uint8_t *bm = body, *v = bm + (val_n + 7u) / 8u;
		for (i = 0; i < val_n; i += 8u) {
			uint32_t b = bm[i >> 3], k;
			for (k = i; b; b >>= 1, k++)
				if (b & 1u) {
					if (k >= val_n || v >= end) { have_vals = 0; return RA_ENG_OK; }
					vals[k] = *v++;
					mem_put(wl[cur][k], vals[k]);
				}
		}
	}
	/* Recorded before the list grew: what came after is known only if the frame brought it
	 * along. (Someone still reading such a byte finds it unknown.) */
	for (i = val_n; i < wl_n[cur]; i++) {
		uint32_t a = wl[cur][i];
		gc_page_of(a)->have[(a & 255u) >> 5] &= ~(1u << (a & 31u));
	}
	listed = wl_n[cur];
	if (added) take_added(ex, added);
	for (i = val_n; i < listed; i++) {
		uint32_t a = wl[cur][i];
		const gc_page *p = gc_page_of(a);
		if (!(p->have[(a & 255u) >> 5] >> (a & 31u) & 1u)) gu_byte(p, a);
	}
	if (no_chains) { s_waiting++; return RA_ENG_OK; }
	if (any_frame && frame - last_frame - 1u < 0x7FFFFFFFu)
		n = frame - last_frame;                /* timers must count the frames in between too */
	for (k = 0; k < n && k < MAX_CATCH_UP; k++) {
		t1 = H.ticks();
		i = (uint32_t)gu_prepare();
		t1 = us_of(H.ticks() - t1);
		s_pend_sum += t1;
		s_passes++;
		if (t1 > s_pend_max) s_pend_max = t1;
		if (!i) {
			/* A pointer leads to bytes this frame doesn't have (one that can't be followed,
			 * or there were too many): checked when they are there. An unknown byte reads as
			 * 0, which could unlock something wrongly, so no check at all until then. */
			if (!k) s_waiting++;
			s_added += wl_n[cur] - listed;
			if (wl_over && newest == cur && worth_it(1000u)) list_anew();
			return CHANGED();
		}
		if (!k) {
			s_missed += n - 1u;
			any_frame = 1;
			last_frame = frame;
		}
#ifdef GC_CHECK
		gu_verify();
		gc_in_check = 1;
#endif
		wo_core_frame();
#ifdef GC_CHECK
		gc_in_check = 0;
		gu_verify_marks();
		{ extern uint32_t gu_state_hash(rc_client_t *); extern uint32_t gc_state; gc_state = gu_state_hash(gc_core_client()); }
#endif
	}
	s_frames++;
	s_added += wl_n[cur] - listed;
	if (wl_n[cur] >= new_at && newest == cur && worth_it(5000u)) list_anew();
	us = us_of(H.ticks() - t0);
	s_us_sum += us;
	s_us_all += us;
	if (us > s_us_max) s_us_max = us;
	if (us > 8000u) s_over8++;
	if (us > 16000u) s_over16++;
	return CHANGED();
}

static const unsigned int *eng_list(unsigned int *count, unsigned int *seq)
{
	uint32_t l = newest;
	*count = wl_n[l];
	*seq = wl_seq[l];
	return (const unsigned int *)wl[l];
}

static int eng_start(void)
{
	no_chains = !gu_make(gc_core_client());
	if (no_chains) s_full++;
	list_anew();
	list_switch();
	s_trims = 0;
	have_vals = any_frame = 0;
	return RA_ENG_NEW_LIST;
}

static int eng_idle(void)
{
	const wo_status *st = wo_core_status();
	wo_core_idle();
	switch (gc_core_phase()) {
	case 4: return RA_ENG_LOADED;
	case 6: return RA_ENG_NOTHING;
	default: return st->last_error[0] || st->req_fail > st->req_ok ? RA_ENG_TROUBLE : RA_ENG_LOADING;
	}
}

static void on_unlock(uint32_t id, uint32_t points)
{
	if (id == 101000001u)                          /* a notice from the site posing as an achievement */
		return;
	s_unlocks++;
	s_last_id = id;
	s_last_frame = last_frame;
	H.unlocked(id, points);
}

/* ---- network thread ---- */
static uint32_t ra_ip, r_n, r_fail, r_ms, r_ms_max, r_br, r_stage, r_reused, r_again, r_ms_max2, wait_ms = 30000;
static int32_t  r_ret;

static int io_read(void *ctx, unsigned char *buf, size_t len)
{
	int r = H.recv(*(int *)ctx, buf, (unsigned int)len, wait_ms);
	return r > 0 ? r : -1;
}

static int io_write(void *ctx, const unsigned char *buf, size_t len)
{
	int r = H.send(*(int *)ctx, buf, (unsigned int)len);
	return r > 0 ? r : -1;
}

/* no source of true randomness here: when the console's timer ticks against IOS's scheduling
 * and the network's, stirred into a pool that is never reset */
static void gather_seed(unsigned char *seed)
{
	static unsigned char pool[32];
	static uint32_t count;
	br_sha256_context h;
	uint32_t i, t;
	br_sha256_init(&h);
	br_sha256_update(&h, pool, sizeof pool);
	br_sha256_update(&h, &count, 4);
	count++;
	br_sha256_update(&h, h_token, sizeof h_token);
	for (i = 0; i < 64; i++) {
		t = H.ticks();
		br_sha256_update(&h, &t, 4);
		H.sleep_ms(1);
	}
	br_sha256_out(&h, pool);
	br_sha256_init(&h);                            /* (the pool itself is never handed out) */
	br_sha256_update(&h, pool, sizeof pool);
	br_sha256_update(&h, "seed", 4);
	br_sha256_out(&h, seed);
}

/* The connection stays open between requests: a new one takes 10 s and more next to a
 * running game. The site closes it after some minutes without any (rcheevos pings every two). */
static int sock = -1;

static void hang_up(void)
{
	if (sock >= 0) H.close(sock);
	sock = -1;
	ra_https_forget(TLS_BUF);
}

static int connected(const char *host)              /* 0 = no; else over the open one or a new one */
{
	unsigned char b;
	if (sock >= 0 && ra_https_is_open(TLS_BUF) && H.recv(sock, &b, 1, 0) == -2)
		return 1;                              /* (nothing to read: the site hasn't closed it) */
	hang_up();
	if (!ra_ip && H.resolve(host, (unsigned int *)&ra_ip) < 0) ra_ip = 0;
	if (!ra_ip) { r_ret = -100; return 0; }
	sock = H.connect(ra_ip, 443);
	if (sock >= 0) return 1;
	r_ret = sock;
	ra_ip = 0;                                     /* looked up again next time */
	return 0;
}

static int eng_net_step(void)
{
	static unsigned char seed[32];
	static char host[64], path[96];
	static ra_io io = { io_read, io_write, &sock };
	wo_net_req q;
	ra_https_result res;
	uint32_t t0 = H.ticks(), days, secs = 0, ms;
	int r;

	if (!wo_net_take(&q))
		return 0;
	wo_net_begin_body();
	r_n++;
	if (!wo_split_url(q.url, host, sizeof host, path, sizeof path)) { wo_net_finish(-1); return 1; }
	for (;;) {
		if (!connected(host)) { r_fail++; r_stage = 0; wo_net_finish(-1); return 1; }
		if (!ra_https_is_open(TLS_BUF)) gather_seed(seed);
		if (unix_at) {
			uint32_t now = wo_unix_time();
			days = now / 86400u + 719528u;
			secs = now % 86400u;
		} else {
			days = H.days > ENG_DAYS ? H.days : ENG_DAYS;
			secs = 86399u;                 /* only the day is known: a certificate from today counts */
		}
		memset(&res, 0, sizeof res);
		wait_ms = ra_https_is_open(TLS_BUF) ? 5000u : 30000u;
		r = ra_https_post(TLS_BUF, &io, host, path, wo_core_user_agent(), q.content_type, q.post,
		                  seed, sizeof seed, days, secs, wo_net_sink, 0, &res);
		if (r != 0 || !res.open) hang_up();
		/* The open connection was dead after all, and not one byte came back: once more over a
		 * new one. (Had the site received it nonetheless: an unlock sent twice counts once.) */
		if (r == 0 || !res.reused || res.status) break;
		r_again++;
	}
	if (res.date_days) {
		tick_at = H.ticks();
		unix_at = (res.date_days - 719528u) * 86400u + res.date_secs;
	}
	ms = us_of(H.ticks() - t0) / 1000u;
	r_ms = ms;
	if (r == 0 && res.reused) {
		r_reused++;
		if (ms > r_ms_max2) r_ms_max2 = ms;
	} else if (ms > r_ms_max) {
		r_ms_max = ms;
	}
	r_ret = r; r_br = (uint32_t)res.br_err; r_stage = res.stage;
	if (r) r_fail++;
	wo_net_finish(r == 0 ? res.status : -1);
	return 1;
}

/* ---- report ---- */
static uint32_t add(char *b, uint32_t cap, uint32_t o, const char *fmt, ...)
{
	va_list ap;
	int n;
	if (o + 1 >= cap) return o;
	va_start(ap, fmt);
	n = vsnprintf(b + o, cap - o, fmt, ap);
	va_end(ap);
	o += n > 0 ? (uint32_t)n : 0;
	return o < cap ? o : cap - 1;
}

static unsigned int eng_report(char *b, unsigned int cap)
{
	const wo_status *st = wo_core_status();
	wo_heap_stats hs;
	uint32_t o = 0, i, f = s_frames ? s_frames : 1;
	wo_heap_get_stats(&hs);
	o = add(b, cap, o, "game %s hash %s\r\nstep: %s\r\n", H.game_id, h_hash, st->step);
	o = add(b, cap, o, "title: %s (RA game %u), %u of %u achievements\r\n", st->title, (unsigned)st->game_id,
	        (unsigned)st->ach_unlocked, (unsigned)st->ach_total);
	o = add(b, cap, o, "unlocked now: %u, last %u in frame %u\r\n", (unsigned)s_unlocks, (unsigned)s_last_id, (unsigned)s_last_frame);
	o = add(b, cap, o, "frames checked %u, waiting for memory %u, missed %u, last %u\r\n", (unsigned)s_frames,
	        (unsigned)s_waiting, (unsigned)s_missed, (unsigned)last_frame);
	o = add(b, cap, o, "a check: average %u us, longest %u us, over 8 ms %u, over 16 ms %u (values: %u times, %u us, longest %u)\r\n",
	        (unsigned)(s_us_all >> 32 ? 0 : (uint32_t)s_us_all / f), (unsigned)s_us_max, (unsigned)s_over8, (unsigned)s_over16,
	        (unsigned)s_passes, (unsigned)(s_pend_sum / (s_passes ? s_passes : 1)), (unsigned)s_pend_max);
	o = add(b, cap, o, "watching %u bytes (added in play %u, new lists %u, no room %u); pointers followed %u, not %u, cut short %u\r\n",
	        (unsigned)wl_n[newest], (unsigned)s_added, (unsigned)s_trims, (unsigned)s_full, (unsigned)gu_followed, (unsigned)gu_not_followed, (unsigned)s_cut);
	o = add(b, cap, o, "requests ok %u failed %u, last %s: %d; https %u failed %u, last %u ms, "
	        "longest %u ms (new connection) %u ms (open one, %u times, sent again %u), ret %d stage %u err %u\r\n", (unsigned)st->req_ok, (unsigned)st->req_fail, st->last_api, st->last_status,
	        (unsigned)r_n, (unsigned)r_fail, (unsigned)r_ms, (unsigned)r_ms_max, (unsigned)r_ms_max2, (unsigned)r_reused, (unsigned)r_again, (int)r_ret,
	        (unsigned)r_stage, (unsigned)r_br);
	o = add(b, cap, o, "sign-in tries %u, load tries %u%s%s\r\n", (unsigned)st->login_tries, (unsigned)st->load_tries,
	        st->last_error[0] ? ", error: " : "", st->last_error);
	for (i = st->log_count > 4 ? st->log_count - 4 : 0; i < st->log_count; i++)
		o = add(b, cap, o, "log: %s\r\n", st->log[i % 4]);
	o = add(b, cap, o, "heap: %u used, %u at most, of %u, failures %u\r\n", (unsigned)hs.used, (unsigned)hs.peak,
	        (unsigned)hs.size, (unsigned)hs.failures);
#ifdef GC_CHECK
	o = add(b, cap, o, "UNKNOWN READS %u, last %08x; WRONG VALUES %u of %u, MARKS %u\r\n", (unsigned)gc_unknown, (unsigned)gc_unknown_at, (unsigned)gu_wrong, (unsigned)gu_compared, (unsigned)gu_mark_wrong);
#endif
	return o;
}

/* ---- start ---- */
static void copy(char *d, const char *s, uint32_t cap)
{
	uint32_t i = 0;
	while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
	d[i] = 0;
}

static int eng_init(const ra_eng_host *host)
{
	H = *host;
	copy(h_user, host->user, sizeof h_user);
	copy(h_token, host->token, sizeof h_token);
	copy(h_hash, host->hash, sizeof h_hash);
	H.user = h_user; H.token = h_token; H.hash = h_hash;
	if (ra_https_ctx_size() > TLS_SIZE) return -1;
	memset(TLS_BUF, 0, TLS_SIZE);
	mem_none();
	wo_heap_init(HEAP_BUF, RA_ENG_END - (uint32_t)HEAP_BUF);
	ra_https_set_gzip_window(GZ_BUF);
	if (host->ca_len) {
		unsigned char *l = wo_malloc(host->ca_len);
		if (l) {
			memcpy(l, host->ca, host->ca_len);
			if (!ra_https_set_anchors(l, host->ca_len, anchors)) wo_free(l);
		}
	}
	wo_core_init(read_memory, (char *)RESP_BUF, RESP_SIZE, clock_ms);
	wo_core_set_unlock_hook(on_unlock);
	wo_core_set_peek(peek_cb);
	wo_core_start(h_user, h_token, h_hash);
	return 0;
}

/* rcheevos' own clock, replaced by wo_core_init before anything uses it */
int clock_gettime(clockid_t id, struct timespec *t)
{
	uint32_t ms = clock_ms();
	(void)id;
	t->tv_sec = ms / 1000u;
	t->tv_nsec = (long)(ms % 1000u) * 1000000;
	return 0;
}

/* ---- printf's %f, fmod (wo_libc.c) ---- */
double wo_trunc(double v)
{
	union { double d; uint64_t u; } x;
	int e;
	x.d = v;
	e = (int)(x.u >> 52 & 0x7FF) - 1023;
	if (e < 0) return 0.0;
	if (e < 52) x.u &= ~((1ull << (52 - e)) - 1u);
	return x.d;
}

unsigned long long wo_d2ull_round(double v, int prec, unsigned long long *scale)
{
	uint64_t sc = 1, n;
	double x;
	while (prec-- > 0) sc *= 10u;
	*scale = sc;
	x = v * (double)sc;
	if (!(x < 18446744073709547520.0)) return 0xFFFFFFFFFFFFF000ull;
	n = (uint64_t)x;
	x -= (double)n;
	if (x > 0.5 || (x == 0.5 && (n & 1u))) n++;    /* to even, as printf does */
	return n;
}

/* the first thing in the file */
extern char __bss_start[], __bss_end[];
const ra_eng ra_engine_table __attribute__((section(".head"), used)) = {
	RA_ENG_MAGIC, RA_ENG_ABI, 0, 0, (unsigned int)__bss_start, (unsigned int)__bss_end,
	eng_init, eng_idle, eng_start, gu_follow, eng_record, eng_list, gc_core_busy, eng_net_step, eng_report
};
