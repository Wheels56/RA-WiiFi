/*
 * wo_module.c: RA-WiiFi, Wii-only prototype (replaces RAWIFI.app; no PC app).
 *
 * The Wii itself signs in to RetroAchievements, loads the game's achievements,
 * checks them every frame and reports unlocks, over its own Wi-Fi:
 *
 *   frame thread (0x40): waits for a game, then runs rcheevos (wo_core.c) once
 *     per frame: frames come from the frame counter WiiFlow's RA hook keeps at
 *     0x2FF8, or a 60 Hz timer without it. Game memory is read directly.
 *   network thread (0x01, below everything, so the crypto never delays the
 *     game): brings Wi-Fi up, performs rcheevos' requests over HTTPS
 *     (ra_https.c, BearSSL), and answers "RAWO?" on UDP 47830 with a report
 *     (wiionly/listen_wo.py).
 *
 * Memory: code and stacks in the module's own region; TLS state, the
 * response buffer and the rcheevos heap in MLOAD's 512 KB module area
 * (wo_layout.h), checked to be empty first. The account (user + token) and
 * the game ID -> hash table are compiled in from the PC app's settings by
 * build_wo.py (wo_secrets.h, never committed): don't share the built module.
 *
 * LED: on = waiting for a game; a long flash when the achievements are loaded;
 * fast blinking for 3 s on each unlock; two blips every 10 s = a problem
 * (see the report).
 */

#define RA_LINK_NET 1
#include "../source/net_link.c"

#include "bearssl.h"
#include "ra_https.h"
#include "wo_core.h"
#include "wo_peek.h"
#include "wo_heap.h"
#include "wo_layout.h"
#include "wo_map.h"
#include "wo_secrets.h"
#include "../source/cheat_scan.h"

#ifndef WO_DAYS            /* build date, from build_wo.py (BearSSL day count) */
#define WO_DAYS 740326u
#endif
/* Cache handling for game-memory reads. 1 = invalidate the lines first (fresh
 * values, but it would also throw away another IOS thread's not-yet-written
 * data in those lines: suspect for the first run's black screen). 3 = write
 * those lines back first, then invalidate: still fresh, and nobody's pending
 * data is lost. 0 = nothing (RAWIFI.app's way). */
/* 4 = never discard anything: before a batch of reads, read 64 KB of our own
 * buffer so the ARM's cache (16 KB) drops its old copies of game memory the
 * normal way, which always writes back pending data first. Runs 1, 2 and 4
 * froze the system during the first game-memory reads with 1 and 3. */
#ifndef WO_SYNC_READS
#define WO_SYNC_READS 4
#endif
#define WO_EVICT_BYTES 0x8000u   /* 2x the ARM926 data cache (16 KB) */
#ifndef WO_NO_GAME_READS
#define WO_NO_GAME_READS 0    /* A/B test: hand rcheevos zeros, never touch game memory */
#endif

/* Below everything in IOS but the network thread: the first Wii run (0x40)
 * black-screened once frames began; nothing in the game's IOS may wait on us. */
/* Both below everything else in IOS. The frame thread above the network one:
 * a fresh TLS handshake is about a second of ARM time, and with the order
 * reversed every ping and unlock report stalled frame checks for up to 1.5 s
 * (87-minute run). The frame thread sleeps at least 2 ms per loop and needs
 * about 5 ms per frame, so the network side still gets most of the CPU. */
#define FRAME_PRIORITY  0x02
#define NET_PRIORITY    0x01
#define FRAME_STACK     WO_FRAME_STACK
#define NET_STACK       WO_NET_STACK
#define SO_CONNECT      4
#define SO_GETHOSTBYNAME 17
#define VBI_COUNTER     0x00002FF8u
#define OS_MEM2_END     0x00003120u     /* OS global: end of the game's MEM2 (virtual) */

#ifndef RC_INCREMENTAL_UPD   /* (memref.c defines them then) */
volatile uint32_t g_rc_u1_cursor;       /* the fork's rc_client always touches these */
volatile int g_rc_u1_active;
#endif

/* thread stacks: the top of MLOAD's area (wo_layout.h); the module's own
 * 144 KB is all code and static buffers */
#define fr_stack ((u8 *)WO_STACKS_BASE)
#define nt_stack ((u8 *)(WO_STACKS_BASE + WO_FRAME_STACK))
#define f_bounce ((u8 *)(WO_AREA_BASE + WO_BOUNCE_OFF))   /* WO_BOUNCE_SIZE bytes, 32-byte aligned */
static u8  f_host[0x460] ALIGNED32;
static u8  f_name[64] ALIGNED32;
static char *const f_report = (char *)(WO_AREA_BASE + WO_REPORT_OFF);   /* WO_REPORT_SIZE bytes */
static u32 f_report_len;

/* shared state (one writer each) */
static volatile u32 g_game_ok;          /* frame: game detected */
static volatile u32 g_area_ok;          /* frame: MLOAD area checked empty */
static wo_map_result g_mapped;
static volatile u32 g_core_ready;       /* frame: heap + rcheevos set up */
static u32 g_thread_err;
static void push_maybe(void);
/* diagnostics for the black screen at game load: the last game-memory read,
 * a slowed-down start (so the 0.5 s reports catch each step), and a module mark */
#define WO_SLOW_READS 0           /* first N reads take 25 ms each (0 = off) */
static volatile u32 g_evict_sum, g_fake_awards, r_resumed;
static volatile u32 g_rd_addr, g_rd_n, g_rd_done;
volatile u32 g_rd_count;            /* (also counted by wo_rc_peek, wo_rc_prefix.h) */
static u32 g_ev_ticks, g_rd_bytes;   /* frame thread: time in cache refresh, bytes read */
/* per-check averages (of the last ~64 checks), microseconds unless named */
static u32 b_total, b_update, b_eval, b_post, b_evict, b_calls, b_lb, b_upd1, b_resolves;
extern volatile uint32_t g_rc_lb_us, g_rc_de_skipped, g_rc_de_evaled;
static u32 b_skip, b_evald;
static u32 m_total = ~0u, m_update = ~0u, m_eval = ~0u, m_lb = ~0u;   /* fastest check since the last report */
#define MIN_OF(m, v) do { u32 _v = (v); if (_v < (m)) (m) = _v; } while (0)
static u32 b_trig, b_group, b_cond, b_nlb, b_lbst, b_val;   /* evaluation counts per check (x64) */
/* how much of the ARM other IOS threads take: every 512 checks the frame thread
 * (priority 2, below them all) spins 8 ms reading the timer; a gap over 5 us means
 * something else ran (or an interrupt). Totals over all probes since start. */
static u32 pp_runs, pp_gap_tk, pp_gaps, pp_max_tk, pp_small, pp_mid, pp_big, pp_count;
/* ---- sampling profiler ----
 * The main thread (otherwise idle) wakes every 1 ms on an IOS timer. While a check
 * runs, the check thread has just been preempted, so IOS holds its registers in its
 * thread record: find that record once (kernel memory, via MLOAD's kernel call: a
 * word inside the frame stack, then 8 bytes on, a PC inside our code) and read the
 * saved PC each tick. The PC fetches the samples over UDP (RAWOP / RAWOR).
 * Left out of normal builds (WO_EXTRA_DEFS=-DWO_PROFILER puts it in). */
static volatile u32 g_in_check;
#ifdef WO_PROFILER
#define PROF_N   (WO_PROF_SIZE / 4u)
#define PROF_BUF ((volatile u32 *)(WO_AREA_BASE + WO_PROF_OFF))
/* areas searched (pages missing from the page table are skipped) */
static const u32 pf_lo[] = { 0x138F0000u, 0x13850000u, 0x13A70000u, 0x13C40000u, 0xFFFE0000u, 0x13600000u };
static const u32 pf_hi[] = { 0x139B0000u, 0x138A0000u, 0x13AE0000u, 0x13CC0000u, 0xFFFFF000u, 0x13620000u };
#define PF_AREAS 6u
#define PROF_IN_STACK(v) ((v) >= WO_STACKS_BASE && (v) < WO_STACKS_BASE + WO_FRAME_STACK)
#define PROF_IN_CODE(v)  ((v) >= 0x136DC000u && (v) < 0x13700000u)
static volatile u32 pf_n, pf_tcb, pf_cands, pf_miss, pf_area, pf_scan, pf_ticks, pf_pages, pf_prio, pf_ok, pf_vt, pf_vchg, pf_vlast;

__attribute__((target("arm"), noinline)) static s32 prof_find_k(void *in, void *out)
{
	/* in: one 4 KB page; out: {candidates, pages read}. The page is read only if
	 * the page table maps it (a fault in kernel mode would stop the Wii) */
	u32 dacr, a, found = 0, n = 0, base, d, pg = (u32)in & ~0xFFFu;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(base));
	base &= 0xFFFFC000u;
	d = ((volatile u32 *)base)[pg >> 20];
	if ((d & 3u) == 1u)
		d = ((volatile u32 *)(d & 0xFFFFFC00u))[(pg >> 12) & 0xFFu];
	else if ((d & 3u) != 2u)
		d = 0;
	if (!(d & 3u))
		goto out;
	((volatile u32 *)out)[1]++;
	for (a = (u32)in; a < pg + 0x1000u - 8u; a += 4u) {   /* from in to the end of its page */
		u32 sp = *(volatile u32 *)a, pc = *(volatile u32 *)(a + 8u);
		if (PROF_IN_STACK(sp) && PROF_IN_CODE(pc)) {
			found = a;
			n++;
			break;
		}
	}
out:
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	((volatile u32 *)out)[0] += n;
	return (s32)found;
}

__attribute__((target("arm"), noinline)) static s32 prof_pc_k(void *in, void *out)
{
	u32 dacr, a = (u32)in, sp, pc;
	(void)out;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));
	sp = *(volatile u32 *)a;
	pc = *(volatile u32 *)(a + 8u);
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	return PROF_IN_STACK(sp) ? (s32)pc : 0;
}

static void prof_tick(void)
{
	static u32 res[2];
	u32 pc, k;
	pf_ticks++;
	if (!g_in_check || pf_n >= PROF_N)
		return;
	if (!pf_tcb) {
		if (pf_area >= PF_AREAS)
			pf_area = 0;                   /* nothing live found: search again (the record only
			                                * matches while the thread sits in our code) */
		for (k = 0; k < 4u && pf_area < PF_AREAS; k++) {   /* one pass, 4 pages a tick */
			if (!pf_scan) pf_scan = pf_lo[pf_area];
			pf_tcb = (u32)Swi_CallFunc(prof_find_k, (void *)pf_scan, (void *)res);
			pf_cands = res[0]; pf_pages = res[1];
			pf_scan = pf_tcb ? pf_tcb + 4u : (pf_scan & ~0xFFFu) + 0x1000u;   /* (resume after a candidate) */
			if (pf_scan >= pf_hi[pf_area]) { pf_area++; pf_scan = 0; }
			if (pf_tcb) { pf_ok = pf_vt = pf_vchg = 0; break; }
		}
		return;
	}
	pc = (u32)Swi_CallFunc(prof_pc_k, (void *)pf_tcb, 0);
	{
		/* the check thread never runs the profiler's kernel call: a record showing
		 * it is a scratch copy (it held our own registers at some point) */
		const u32 sw = (u32)Swi_CallFunc & ~1u;
		if (pc - sw + 0x400u < 0x800u) {   /* (MLOAD's and IOS's call stubs around it) */
			if (!pf_ok) pf_tcb = 0;        /* while checking a candidate: reject it */
			else pf_miss++;                /* (the check thread's own rare system calls) */
			return;
		}
	}
	if (!pf_ok) {
		/* a stale copy never changes: the live record moves on most ticks */
		if (pc != pf_vlast) pf_vchg++;
		pf_vlast = pc;
		if (++pf_vt >= 64u) {
			if (pf_vchg >= 32u) pf_ok = 1;
			else pf_tcb = 0;               /* keep searching */
		}
		return;
	}
	if (pc) PROF_BUF[pf_n++] = pc;
	else pf_miss++;
}
#endif

static void preempt_probe(void)
{
	u32 start = vi_read_hw_timer(), last = start, now;
	while ((now = vi_read_hw_timer()) - start < 8u * 1898u) {
		u32 d = now - last;
		if (d > 10u) {                 /* > ~5 us */
			pp_gaps++;
			pp_gap_tk += d;
			if (d > pp_max_tk) pp_max_tk = d;
			if (d < 95u) pp_small++;            /* < 50 us */
			else if (d < 950u) pp_mid++;        /* < 500 us */
			else pp_big++;
		}
		last = now;
	}
	pp_runs++;
}
extern volatile uint32_t g_rc_n_trig, g_rc_n_group, g_rc_n_cond, g_rc_n_lb, g_rc_n_lb_started, g_rc_n_value;
extern volatile uint32_t g_rc_upd1_us;
extern unsigned long g_rc_upd_resolves;
extern volatile uint32_t g_rc_update_us, g_rc_eval_us, g_rc_post_us;
static const char *volatile g_mod_mark = "-";
static const char *volatile g_net_mark = "-";
static volatile u32 g_area_nonzero;
static const char *volatile g_step = "waiting for a game";
static volatile u32 g_frame_src;        /* 1 = hook counter, 2 = timer */
static volatile u32 g_hook_frames, g_timer_frames;
static volatile u32 g_hook_skipped;      /* retraces that passed while a check ran */
static volatile u32 g_cheats;            /* cheat_scan.h result; CHEATS_FOUND sticks */
volatile u32 g_mem2_hi = 0x13400000u;   /* (also read by wo_rc_peek, wo_rc_prefix.h) */
static volatile u32 g_sync_calls;
static const char *g_hash;

/* net thread results */
static s32 r_rcvbuf_ret;
static u32 r_wait_tk, r_proc_tk, r_wait_ms, r_proc_ms, r_gzip;   /* last request: ms waiting for data, ms processing it */
static int timed_sink(void *ctx, const char *d, size_t n)
{
	u32 t = vi_read_hw_timer();
	int r = wo_net_sink(ctx, d, n);
	r_proc_tk += vi_read_hw_timer() - t;
	return r;
}
static u32 r_fails[3][5];
static u32 r_ra_ip, r_dns_ms, r_req_n, r_req_ms_last, r_req_ms_max, r_tls_fail, r_last_br, r_last_ret, r_last_stage;
static s32 r_dns_err;

/* ---- clocks: one per thread (net_link's n_clock_ms keeps unshared state) ---- */
static u32 fr_clock_ms(void)
{
	static u32 last, acc, ms;
	u32 t = vi_read_hw_timer();
	if (!last) last = t;
	acc += t - last;
	last = t;
	ms += acc / 1898u;
	acc %= 1898u;
	return ms;
}

static u32 fr_ticks(void) { return vi_read_hw_timer(); }

static volatile u32 g_fr_sleep_fail, g_fr_loops;
static void fr_sleep(s32 ms)
{
	static u32 q_buf[4] ALIGNED32;          /* frame thread only */
	s32 q = os_message_queue_create(q_buf, 4), t;
	u32 msg = 0;
	if (q < 0) { g_fr_sleep_fail++; return; }
	t = os_create_timer(ms * 1000, 0, q, 0x779);
	if (t >= 0) {
		while (msg != 0x779)
			os_message_queue_receive(q, &msg, 0);
		os_destroy_timer(t);
	} else {
		g_fr_sleep_fail++;
	}
	os_message_queue_destroy(q);
}

void ra_sleep(s32 time_ms) { n_sleep(time_ms); }   /* net_link.c, network thread */

/* ---- wall clock: unix seconds at a hardware-timer stamp (refreshed by every reply) ---- */
static volatile u32 g_unix_at, g_tick_at;
uint32_t wo_unix_time(void)
{
	u32 at = g_unix_at, tk = g_tick_at;
	return at + (vi_read_hw_timer() - tk) / 1898000u;
}
uint32_t wo_uptime_ms(void) { return fr_clock_ms(); }

static void set_wall(u32 days, u32 secs)
{
	g_tick_at = vi_read_hw_timer();
	g_unix_at = (days - 719528u) * 86400u + secs;
}

/* ---- game memory (RetroAchievements Wii addresses = physical) ---- */
static void mem2_refresh(void)
{
	u32 v;
	os_sync_before_read((void *)OS_MEM2_END, 4);
	v = *(volatile u32 *)OS_MEM2_END;
	g_mem2_hi = (v >= 0x93400000u && v <= 0x93600000u) ? v - 0x80000000u : 0x13400000u;
}

static uint32_t RC_CCONV read_memory(uint32_t addr, uint8_t *buf, uint32_t n, rc_client_t *client)
{
	static u32 last_line = 0xFFFFFFFFu;
	u32 i, end = addr + n - 1;
	(void)client;
	g_rd_addr = addr;
	g_rd_n = n;
	g_rd_count++;
	if (g_rd_count <= WO_SLOW_READS) fr_sleep(25);
	if (WO_NO_GAME_READS || end < addr ||
	    !(end < 0x01800000u || (addr >= 0x10000000u && end < g_mem2_hi))) {
		/* outside the game's RAM: zeros (never dereference a wild address) */
		for (i = 0; i < n; i++) buf[i] = 0;
		return n;
	}
#if WO_SYNC_READS && WO_SYNC_READS != 4
	if ((addr & ~31u) != last_line || (end & ~31u) != last_line) {
#if WO_SYNC_READS == 1
		os_sync_before_read((void *)(addr & ~31u), ((end | 31u) + 1u) - (addr & ~31u));
#else
		os_sync_after_write((void *)(addr & ~31u), ((end | 31u) + 1u) - (addr & ~31u));
		os_sync_before_read((void *)(addr & ~31u), ((end | 31u) + 1u) - (addr & ~31u));
#endif
		last_line = end & ~31u;
		g_sync_calls++;
	}
#endif
	for (i = 0; i < n; i++)
		buf[i] = *(volatile u8 *)(addr + i);
	g_rd_done = g_rd_count;
	g_rd_bytes += n;
	return n;
}

/* rcheevos' memory peek, reading game memory directly (IOS maps it 1:1): one
 * load per value instead of the read_memory callback's byte copy. Same rules as
 * read_memory: outside MEM1 / MEM2 reads as 0 (never a wild dereference). */
static uint32_t fast_peek(uint32_t addr, uint32_t n, void *ud)
{
	u32 end = addr + n - 1;
	(void)ud;
	g_rd_count++;
	if (end < addr || !(end < 0x01800000u || (addr >= 0x10000000u && end < g_mem2_hi)))
		return 0;
	return wo_peek_be(addr, n);
}

/* one check, with the time split up for the report (ticks: 1898 per ms) */
#define TK_US(t) ((((t) >> 4) * 34529u) >> 12)   /* (no overflow below ~2 s) */
#define AVG(a, v) ((a) += (v) - ((a) >> 6))   /* kept x64, so small values still count */
static void timed_frame(void)
{
	u32 f0 = wo_core_status()->frames, t0 = vi_read_hw_timer();
	u32 sk = g_rc_de_skipped, el = g_rc_de_evaled, ev = g_ev_ticks, c = g_rd_count, rs = (u32)g_rc_upd_resolves;
	u32 n0 = (g_in_check = 1, g_rc_n_trig), n1 = g_rc_n_group, n2 = g_rc_n_cond, n3 = g_rc_n_lb, n4 = g_rc_n_lb_started, n5 = g_rc_n_value;
#if WO_SYNC_READS == 4
	{
		/* refresh the cache once per check (the game's CPU writes memory the ARM's
		 * cache may hold): read 32 KB of our own memory, one word per 32-byte line */
		const volatile u32 *e = (const volatile u32 *)(WO_AREA_BASE + WO_TLS_SIZE);
		u32 k, sum = 0;
		for (k = 0; k < WO_EVICT_BYTES / 4u; k += 8u)
			sum += e[k];
		g_evict_sum += sum;
		g_sync_calls++;
		g_ev_ticks += vi_read_hw_timer() - t0;
	}
#endif
	wo_core_frame();
	if (wo_core_status()->frames == f0) {
		g_in_check = 0;                        /* (or the profiler scans through the download) */
		return;                                /* rcheevos didn't run (loading...) */
	}
	{
		u32 tot = TK_US(vi_read_hw_timer() - t0);
		AVG(b_total, tot);
		MIN_OF(m_total, tot);
		MIN_OF(m_update, g_rc_update_us);
		MIN_OF(m_eval, g_rc_eval_us);
		MIN_OF(m_lb, g_rc_lb_us);
		g_in_check = 0;
	}
	AVG(b_update, g_rc_update_us);
	AVG(b_upd1, g_rc_upd1_us);
	AVG(b_resolves, (u32)g_rc_upd_resolves - rs);
	AVG(b_eval, g_rc_eval_us);
	AVG(b_post, g_rc_post_us);
	AVG(b_evict, TK_US(g_ev_ticks - ev));
	AVG(b_calls, g_rd_count - c);
	AVG(b_lb, g_rc_lb_us);
	AVG(b_skip, g_rc_de_skipped - sk);
	AVG(b_evald, g_rc_de_evaled - el);
	AVG(b_trig, g_rc_n_trig - n0);
	AVG(b_group, g_rc_n_group - n1);
	AVG(b_cond, g_rc_n_cond - n2);
	AVG(b_nlb, g_rc_n_lb - n3);
	AVG(b_lbst, g_rc_n_lb_started - n4);
	AVG(b_val, g_rc_n_value - n5);
	if ((++pp_count & 511u) == 0)
		preempt_probe();
}

/* ---- LED (frame thread, never blocks) ---- */
static u32 led_mode, led_until, led_next;   /* 1 = long flash, 2 = celebrate, 3 = problem */
static u32 led_on;

static void led_set(u32 on)
{
	if (on == led_on) return;
	led_on = on;
	if (on) Swi_LedOn(); else Swi_LedOff();
}

static void led_start(u32 mode, u32 ms)
{
	led_mode = mode;
	led_until = fr_clock_ms() + ms;
	led_next = 0;
}

static void led_step(void)
{
	u32 now = fr_clock_ms();
	if (!led_mode) return;
	if ((s32)(now - led_until) >= 0) {
		led_set(0);
		led_mode = 0;
		return;
	}
	if (led_mode == 1) led_set(1);
	else if (led_mode == 2 && (s32)(now - led_next) >= 0) { led_set(!led_on); led_next = now + 120; }
	else if (led_mode == 3) led_set(((led_until - now) / 200u) % 2u == 0 && (led_until - now) > 400u);
}

/* ---- on-screen icons (wii_popup): written into the game's code list ----
 * The hasher app's code file draws them; this only says which one. Without that
 * code loaded (Ocarina off, an older file) nothing is written. */
enum { ICON_NONE, ICON_LOADING, ICON_READY, ICON_TROPHY };
static u32 icon_want, icon_sent, icon_n, icon_writes;

static void icon_set(u32 icon)
{
	icon_want = ++icon_n << 8 | icon;
}

/* runs that code in games that don't hand over a new picture every frame */
#define RF_RD(a)       (*(volatile u32 *)(a))
#define RF_WR(a, v)    (*(volatile u32 *)(a) = (v))
#define RF_FRESH(a)    os_sync_before_read((void *)(a), 32)
#define RF_FLUSH(a)    os_sync_after_write((void *)(a), 32)
#include "wo_refresh.h"

/* also looks for cheat codes: once a second until the icon code is found, then
 * every 5 s (codes can be added mid-game) */
static void codes_step(void)
{
	static u32 last_scan;
	u32 now = fr_clock_ms();
	if (!last_scan || now - last_scan >= (cheat_scan_icons ? 5000u : 1000u)) {
		u32 c = cheat_scan();
		last_scan = now ? now : 1u;
		if (g_cheats != CHEATS_FOUND) {
			g_cheats = c;
			if (c == CHEATS_FOUND)
				wo_core_cheats_found();
		}
	}
	if (cheat_scan_icons && icon_sent != icon_want) {
		volatile u32 *m = (volatile u32 *)cheat_scan_icons;
		os_sync_before_read((void *)m, 32);
		if (m[0] == 0x52415769u && m[1] == 0x69506F70u) {   /* "RAWiiPop", still there */
			m[2] = icon_want;                /* (alone in its cache line: popup.c) */
			os_sync_after_write((void *)m, 32);
			icon_sent = icon_want;
			icon_writes++;
		}
	}
}

static void on_unlock(uint32_t id, uint32_t points)
{
	(void)id; (void)points;
	icon_set(ICON_TROPHY);
	led_start(2, 3000);
}

/* MLOAD's module area must be untouched (all zero) before we use it. */
static void check_area(void)
{
	u32 a, n = 0;
	os_sync_before_read((void *)WO_AREA_BASE, WO_STACKS_BASE - WO_AREA_BASE);
	for (a = WO_AREA_BASE; a < WO_STACKS_BASE; a += 4)          /* all but our own stacks */
		if (*(volatile u32 *)a) n++;
	g_area_nonzero = n;
	g_area_ok = (n == 0 && ra_https_ctx_size() <= WO_TLS_SIZE);
}

/* ---- the game table the hasher app saves on NAND ----
 * /shared2/rawifi.txt: lines "ID VV hash" (VV = disc version, hex). Read in
 * small pieces so the module needs no big buffer. */
static const char nand_path[] ALIGNED32 = "/shared2/rawifi.txt";
static char  g_nand_hash[33];
static s32   g_nand_state;      /* 1 found, 0 not in the file, <0 open/read error */
static u32   g_nand_lines, g_disc_ver;
static const char *g_hash_from = "none";

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* one line: "RLGE64 01 239aff994ae430e60f42a37e1e941f13" */
static int nand_line(const char *l, u32 n, const u8 *id, u32 ver)
{
	u32 i, v;
	if (n < 6 + 1 + 2 + 1 + 32) return 0;
	g_nand_lines++;
	if (memcmp(l, id, 6) || l[6] != ' ' || l[9] != ' ') return 0;
	if (hexv(l[7]) < 0 || hexv(l[8]) < 0) return 0;
	v = (u32)(hexv(l[7]) * 16 + hexv(l[8]));
	if (v != ver) return 0;
	for (i = 0; i < 32; i++) {
		if (hexv(l[10 + i]) < 0) return 0;
		g_nand_hash[i] = l[10 + i] >= 'A' && l[10 + i] <= 'F' ? l[10 + i] + 32 : l[10 + i];
	}
	g_nand_hash[32] = 0;
	return 1;
}

/* Open one of the hasher's files on the Wii's own NAND. With "full" NAND
 * emulation (USB games can have it) d2x sends "/..." to the USB drive, where these
 * files aren't; "#..." is its name for the real NAND, for threads with that right.
 * Another cIOS has no such name: then the plain path. */
static s32 open_nand(const char *path)
{
	static char real[32] ALIGNED32;
	s32 fd;
	u32 i;
	Swi_MLoad(36, (u32)os_get_thread_id(), 1, 0);      /* TID_RIGHTS_FORCE_REAL_NAND */
	for (i = 0; path[i] && i < sizeof real - 1; i++) real[i] = path[i];
	real[i] = 0;
	real[0] = '#';
	fd = os_open(real, 1);
	return fd >= 0 ? fd : os_open(path, 1);
}

static char g_nand_buf[512] ALIGNED32;      /* for reading NAND files (frame thread only) */

static s32 nand_lookup(const u8 *id, u32 ver)
{
	char *const buf = g_nand_buf;
	static char line[64];
	u32 ll = 0, i;
	s32 fd, n, found = 0;
	fd = open_nand(nand_path);
	if (fd < 0) return fd;
	while (!found && (n = os_read(fd, buf, sizeof g_nand_buf)) > 0) {
		for (i = 0; i < (u32)n && !found; i++) {
			if (buf[i] == '\n') { found = nand_line(line, ll, id, ver); ll = 0; }
			else if (ll < sizeof line - 1) line[ll++] = buf[i];
		}
	}
	if (!found && ll) found = nand_line(line, ll, id, ver);
	os_close(fd);
	return found;
}

/* the sign-in the hasher app saves: "user\ntoken\ndays\n" */
static const char user_path[] ALIGNED32 = "/shared2/rawifi.usr";
static char g_acct_user[64], g_acct_token[64];
static u32  g_acct_days;
static s32  g_acct_state;       /* 1 read, 0 bad file, <0 open error */
static const char *g_acct_from = "none";

static s32 read_account(void)
{
	static char buf[256] ALIGNED32;
	char *p = buf, *f[3];
	s32 fd, n, k = 0;
	fd = open_nand(user_path);
	if (fd < 0) return fd;
	n = os_read(fd, buf, sizeof buf - 1);
	os_close(fd);
	if (n <= 0) return 0;
	buf[n] = 0;
	while (k < 3) {
		char *nl = p;
		while (*nl && *nl != '\n') nl++;
		if (!*nl) break;
		*nl = 0; f[k++] = p; p = nl + 1;
	}
	if (k < 2 || !f[0][0] || !f[1][0] || strlen(f[0]) >= sizeof g_acct_user || strlen(f[1]) >= sizeof g_acct_token) return 0;
	strcpy(g_acct_user, f[0]);
	strcpy(g_acct_token, f[1]);
	if (k == 3) { const char *d = f[2]; while (*d >= '0' && *d <= '9') g_acct_days = g_acct_days * 10 + (u32)(*d++ - '0'); }
	memset(buf, 0, sizeof buf);
	return 1;
}

/* The certificate authorities the hasher app saves (ca_list.h), so a change on
 * RetroAchievements' side needs a new hasher app, not a new cIOS. Without a good
 * file only the built-in one is trusted. */
static const char ca_path[] ALIGNED32 = "/shared2/rawifi.ca";
#define CA_FILE_MAX 4096u
static s32 g_ca_state;          /* authorities trusted, 0 bad file, <0 open error */

static s32 read_authorities(void)
{
	u8 *list = wo_malloc(RA_ANCHORS_SIZE + CA_FILE_MAX);
	u32 len = 0;
	s32 fd, n;
	if (!list) return 0;
	if ((fd = open_nand(ca_path)) < 0) { wo_free(list); return fd; }
	while ((n = os_read(fd, g_nand_buf, sizeof g_nand_buf)) > 0 && len + (u32)n <= CA_FILE_MAX) {
		memcpy(list + RA_ANCHORS_SIZE + len, g_nand_buf, (u32)n);
		len += (u32)n;
	}
	os_close(fd);
	n = n ? 0 : (s32)ra_https_set_anchors(list + RA_ANCHORS_SIZE, len, list);
	if (!n) wo_free(list);
	return n;
}

static u32 read_disc_version(void)
{
	const volatile u8 *p;
	__asm__ volatile("mov %0, #0" : "=r"(p));   /* (address 0: the game's 0x80000000) */
	os_sync_before_read((void *)0, 32);
	return p[7];
}

/* ---- frame thread ---- */
static const char *find_hash(const u8 *id)
{
	u32 i;
	for (i = 0; i < sizeof wo_games / sizeof wo_games[0]; i++)
		if (!memcmp(wo_games[i].id, id, 6))
			return wo_games[i].hash;
	return 0;
}

static u32 frame_thread(void *arg)
{
	u32 prev, cur, last_change, next_tick, last_problem = 0, loading = 1;
	(void)arg;

	g_disc_ver = read_disc_version();
	g_nand_state = nand_lookup(g_game_id, g_disc_ver);
	if (g_nand_state == 1) {
		g_hash = g_nand_hash;
		g_hash_from = "NAND table";
	} else if ((g_hash = find_hash(g_game_id)) != 0) {
		g_hash_from = "built-in table";
	}
	if (!g_hash) {
		g_step = "no RetroAchievements hash for this game (run the RA-WiiFi Hasher app)";
		for (;;) fr_sleep(60000);
	}

	g_step = "waiting 30 s for the game to load";
	fr_sleep(30000);
	check_area();                              /* the loader may use MLOAD at game start: check now */
	if (!g_area_ok) {
		g_step = "MLOAD area not empty: stopped (nothing used)";
		for (;;) fr_sleep(60000);
	}
	mem2_refresh();
	wo_heap_init((void *)(WO_AREA_BASE + WO_HEAP_OFF), WO_HEAP_SIZE);
	ra_https_set_gzip_window((unsigned char *)(WO_AREA_BASE + WO_GZWIN_OFF));   /* compressed replies */
	g_step = "mapping spare IOS memory";
	wo_map_add_to_heap(&g_mapped);             /* (tests D/E: the gaps no module claims) */
	wo_core_init(read_memory, (char *)(WO_AREA_BASE + WO_TLS_SIZE), WO_RESP_SIZE, fr_clock_ms);
	wo_core_set_unlock_hook(on_unlock);
	if (!WO_NO_GAME_READS)
		wo_core_set_peek(fast_peek);
	g_core_ready = 1;
	g_step = "waiting for Wi-Fi";
	icon_set(ICON_LOADING);                    /* until the achievements are loaded */
	while (!g_net_up) {
		codes_step();
		fr_sleep(200);
	}
	g_step = "running rcheevos";
	g_acct_state = read_account();
	g_ca_state = read_authorities();
	if (g_acct_state == 1) g_acct_from = "NAND (hasher app)";
	else if (WO_USER[0]) g_acct_from = "built-in";
	if (g_acct_state == 1) wo_core_start(g_acct_user, g_acct_token, g_hash);
	else if (WO_USER[0]) wo_core_start(WO_USER, WO_TOKEN, g_hash);
	else {
		g_step = "not signed in: run the RA-WiiFi Hasher app and press 1";
		icon_set(ICON_NONE);
		codes_step();
		for (;;) fr_sleep(60000);
	}

	os_sync_before_read((void *)VBI_COUNTER, 4);
	prev = *(volatile u32 *)VBI_COUNTER;
	last_change = fr_clock_ms();
	next_tick = last_change;
	for (;;) {
		u32 now = fr_clock_ms();
		const wo_status *st;
		os_sync_before_read((void *)VBI_COUNTER, 4);
		cur = *(volatile u32 *)VBI_COUNTER;
		if (cur != prev) {                     /* a game frame (the frame-counter Gecko code) */
			if (g_frame_src == 1 && cur - prev > 1u && cur - prev < 600u)
				g_hook_skipped += cur - prev - 1u;
			prev = cur;
			last_change = now;
			g_frame_src = 1;
			g_hook_frames++;
			timed_frame();
		} else if (now - last_change > 1000u && (s32)(now - next_tick) >= 0) {
			/* no hook counter: 60 Hz from the timer */
			g_frame_src = 2;
			g_timer_frames++;
			/* keep to the schedule (16, 17, 17 ms = 60 Hz on average) rather
			 * than waiting after each check, which ran at about 57 Hz; after a
			 * long stall, start the schedule again rather than catch up */
			next_tick += 16u + (g_timer_frames % 3u ? 1u : 0u);
			if ((s32)(now - next_tick) > 100)
				next_tick = now;
			timed_frame();
		}
		st = wo_core_status();
		if (st->game_id && g_mod_mark[0] == '-')
			g_mod_mark = "game loaded";
		if (!led_mode && st->frames == 1 && st->game_id)
			led_start(1, 2000);                /* loaded: long flash */
		if (!led_mode && (st->last_error[0] || st->req_fail) && now - last_problem > 10000u &&
		    st->game_id == 0 && st->login_tries + st->load_tries > 1) {
			led_start(3, 900);                 /* trouble signing in or loading */
			last_problem = now;
		}
		if (loading && (st->ra_guess || (st->game_id && st->frames))) {
			loading = 0;                       /* ready, or RA has nothing for this disc version */
			icon_set(st->ra_guess ? ICON_NONE : ICON_READY);
		}
		codes_step();
		rf_step(now, now - last_change, cur, g_hook_frames, g_cheats == CHEATS_FRAME_CODE_ONLY && cheat_scan_icons);
		led_step();
		g_fr_loops++;
		fr_sleep(2);
	}
	return 0;
}

/* ---- network: DNS, sockets, report ---- */
static u32 rd32(const u8 *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]; }

static u32 dns_try(u32 base)
{
	u32 list, p0;
	list = rd32(f_host + 12) - base;
	if (list + 4 > sizeof f_host) return 0;
	p0 = rd32(f_host + list) - base;
	if (p0 + 4 > sizeof f_host) return 0;
	return rd32(f_host + p0);
}

static u32 resolve(const char *name)
{
	u32 ip, n = 0, t0 = n_clock_ms();
	s32 r;
	while (name[n] && n + 1 < sizeof f_name) { f_name[n] = (u8)name[n]; n++; }
	f_name[n] = 0;
	r = ioctl_on(n_top, SO_GETHOSTBYNAME, f_name, n + 1, f_host, sizeof f_host);
	r_dns_ms = n_clock_ms() - t0;
	if (r < 0) { r_dns_err = r; return 0; }
	ip = dns_try(rd32(f_host) - 0x10);
	r_dns_err = ip ? 0 : -1000;
	return ip;
}

static s32 tcp_connect(u32 ip, u16 port)
{
	s32 s = so_socket(SOCK_STREAM), r;
	if (s < 0) return s;
	/* a big receive buffer lets the network keep delivering while the ARM is busy
	 * processing what already arrived (set before connecting, for the TCP window) */
	r_rcvbuf_ret = so_setsockopt(s, SOL_SOCKET, 0x1002 /* SO_RCVBUF */, 65536);
	memset(n_params, 0, 36);
	n_params[0] = (u32)s;
	n_params[1] = 1;
	make_addr((u8 *)&n_params[2], ip, port);
	r = ioctl_on(n_top, SO_CONNECT, n_params, 36, 0, 0);
	if (r < 0) { so_close_on(n_top, n_params, s); return r; }
	return s;
}

static int io_read(void *ctx, unsigned char *buf, size_t len)
{
	s32 s = *(s32 *)ctx, r;
	n_poll[0].socket = s;
	n_poll[0].events = POLL_IN;
	n_poll[0].revents = 0;
	{
		u32 t = vi_read_hw_timer();
		r = so_poll_on(n_top, n_params, n_poll, 1, 30000);   /* (Wi-Fi stalls can last many seconds) */
		r_wait_tk += vi_read_hw_timer() - t;
	}
	if (r <= 0) return -1;
	if (len > WO_BOUNCE_SIZE) len = WO_BOUNCE_SIZE;
	r = so_recv_on(n_top, n_params, s, f_bounce, len, NULL);
	if (r <= 0) return -1;
	memcpy(buf, f_bounce, (u32)r);
	push_maybe();
	return r;
}

static int io_write(void *ctx, const unsigned char *buf, size_t len)
{
	s32 s = *(s32 *)ctx, r;
	u32 tries = 0;
	if (len > 1400) len = 1400;
	memcpy(f_bounce, buf, len);
	for (;;) {
		r = so_send_on(n_top, n_params, s, f_bounce, len, NULL);
		if (r > 0) return r;
		if (r == E_AGAIN && ++tries < 1000) { n_sleep(10); continue; }
		return -1;
	}
}

static void gather_seed(u8 *seed)
{
	static u8 pool[32];
	static u32 count;
	br_sha256_context h;
	u32 i, t;
	br_sha256_init(&h);
	br_sha256_update(&h, pool, sizeof pool);
	br_sha256_update(&h, &count, 4);
	count++;
	br_sha256_update(&h, g_game_id, 6);
	for (i = 0; i < 64; i++) {
		t = vi_read_hw_timer();
		br_sha256_update(&h, &t, 4);
		if (i & 1) (void)ioctl_on(n_top, SO_GETHOSTID, 0, 0, 0, 0);
		else n_sleep(1);
	}
	br_sha256_out(&h, pool);
	memcpy(seed, pool, 32);
}

static void perform(const wo_net_req *q)
{
	static u8 seed[32];
	char host[64], path[96];
	ra_https_result res;
	ra_io io;
	s32 s;
	u32 t0 = n_clock_ms(), days, secs, ms;
	int r;

	wo_net_begin_body();
#if WO_NO_GAME_READS
	if (strstr(q->post, "r=awardachievement")) {
		/* test build: zeros could satisfy an achievement; never report it */
		static const char fake[] = "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":0,\"AchievementID\":0,\"AchievementsRemaining\":1}";
		g_fake_awards++;
		wo_net_sink(0, fake, sizeof fake - 1);
		wo_net_finish(200);
		return;
	}
#endif
	if (!wo_split_url(q->url, host, sizeof host, path, sizeof path)) { wo_net_finish(-1); return; }
	g_net_mark = "dns";
	if (!r_ra_ip) r_ra_ip = resolve(host);
	if (!r_ra_ip) { wo_net_finish(-1); return; }
	g_net_mark = "connecting";
	s = tcp_connect(r_ra_ip, 443);
	if (s < 0) {
		r_ra_ip = 0;                          /* look it up again next time */
		r_last_ret = (u32)s; r_last_stage = 0;
		r_tls_fail++;
		wo_net_finish(-1);
		return;
	}
	gather_seed(seed);
	if (g_unix_at) {
		u32 now = wo_unix_time();
		days = now / 86400u + 719528u;
		secs = now % 86400u;
	} else {
		days = g_acct_days > WO_DAYS ? g_acct_days : WO_DAYS;   /* (the app's date, if newer) */
		secs = 0;
	}
	io.read = io_read; io.write = io_write; io.ctx = &s;
	g_net_mark = "https request";
	r_wait_tk = r_proc_tk = 0;
	r = ra_https_post((void *)WO_AREA_BASE, &io, host, path, wo_core_user_agent(), q->content_type, q->post,
	                  seed, sizeof seed, days, secs, timed_sink, 0, &res);
	r_gzip = res.gzip;
	r_wait_ms = r_wait_tk / 1898u;
	r_proc_ms = r_proc_tk / 1898u;
	g_net_mark = "closing";
	so_close_on(n_top, n_params, s);
	g_net_mark = "request done";
	if (res.date_days)
		set_wall(res.date_days, res.date_secs);
	ms = n_clock_ms() - t0;
	r_req_n++;
	if (r == 0 && res.resumed) r_resumed++;
	r_req_ms_last = ms;
	if (ms > r_req_ms_max) r_req_ms_max = ms;
	r_last_ret = (u32)r; r_last_br = (u32)res.br_err; r_last_stage = res.stage;
	if (r) {
		/* the last 3 failures: ret, stage, bearssl error, body bytes, ms */
		u32 *f = r_fails[r_tls_fail % 3u];
		f[0] = (u32)r; f[1] = res.stage; f[2] = (u32)res.br_err; f[3] = res.body_bytes; f[4] = ms;
		r_tls_fail++;
	}
	wo_net_finish(r == 0 ? res.status : -1);
}

/* ---- report ---- */
static u32 put(u32 o, const char *s)
{
	while (s && *s && o + 1 < WO_REPORT_SIZE) f_report[o++] = *s++;
	f_report[o] = 0;
	return o;
}

static u32 put_u(u32 o, u32 v)
{
	char t[12];
	int n = 0;
	do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n && o + 1 < WO_REPORT_SIZE) f_report[o++] = t[--n];
	f_report[o] = 0;
	return o;
}

static u32 put_x(u32 o, u32 v)
{
	int k;
	for (k = 28; k >= 0; k -= 4) {
		char c[2] = { "0123456789ABCDEF"[(v >> k) & 15], 0 };
		o = put(o, c);
	}
	return o;
}

static u32 put_s(u32 o, s32 v)
{
	if (v < 0) { o = put(o, "-"); v = -v; }
	return put_u(o, (u32)v);
}

static u32 put_ip(u32 o, u32 ip)
{
	o = put_u(o, ip >> 24); o = put(o, ".");
	o = put_u(o, (ip >> 16) & 255); o = put(o, ".");
	o = put_u(o, (ip >> 8) & 255); o = put(o, ".");
	return put_u(o, ip & 255);
}

static u32 stack_used(const u8 *st, u32 size)
{
	u32 k;
	for (k = 0; k < size && st[k] == 0xA5; k++) ;
	return size - k;
}

extern u8 __exe_used__[], __ram_used__[];

static void build_report(void)
{
	const wo_status *st = g_core_ready ? wo_core_status() : 0;
	wo_heap_stats hs;
	u32 o = 0, i;
	o = put(o, "RAWO1\nstep: "); o = put(o, g_step);
	o = put(o, "\ngame: "); o = put(o, (const char *)g_game_id);
	o = put(o, " v"); o = put_u(o, g_disc_ver);
	o = put(o, " | hash from "); o = put(o, g_hash_from);
	o = put(o, " (NAND table: "); if (g_nand_state < 0) { o = put(o, "error -"); o = put_u(o, (u32)-g_nand_state); }
	else { o = put_u(o, g_nand_lines); o = put(o, g_nand_state == 1 ? " lines, found" : " lines, not found"); }
	o = put(o, ")");
	o = put(o, " hash "); o = put(o, g_hash ? g_hash : "-");
	o = put(o, "\naccount: "); o = put(o, g_acct_from);
	if (g_acct_state == 1) { o = put(o, " days "); o = put_u(o, g_acct_days); }
	else if (g_acct_state < 0) { o = put(o, " (NAND error -"); o = put_u(o, (u32)-g_acct_state); o = put(o, ")"); }
	if (g_ca_state > 0) { o = put(o, " authorities "); o = put_u(o, (u32)g_ca_state); }
	o = put(o, "\nwii_ip: "); o = put_ip(o, g_ip);
	o = put(o, "  ra_ip: "); o = put_ip(o, r_ra_ip);
	o = put(o, " dns_ms "); o = put_u(o, r_dns_ms); o = put(o, " dns_err "); o = put_s(o, r_dns_err);
	o = put(o, "\nuptime_s: "); o = put_u(o, n_clock_ms() / 1000);
	o = put(o, "  unix_time: "); o = put_u(o, g_unix_at ? wo_unix_time() : 0);
	o = put(o, "\nmload_area: "); o = put(o, g_area_ok ? "was empty, now used by RA-WiiFi" : g_core_ready ? "?" : "not checked yet / NOT empty");
	o = put(o, " nonzero_words "); o = put_u(o, g_area_nonzero);
	o = put(o, "\nmodule: code "); o = put_u(o, (u32)__exe_used__);
	o = put(o, " ram "); o = put_u(o, (u32)__ram_used__);
	o = put(o, " stacks frame "); o = put_u(o, stack_used(fr_stack, FRAME_STACK));
	o = put(o, "/"); o = put_u(o, FRAME_STACK);
	o = put(o, " net "); o = put_u(o, stack_used(nt_stack, NET_STACK));
	o = put(o, "/"); o = put_u(o, NET_STACK);
	if (st) {
		o = put(o, "\nrcheevos: "); o = put(o, st->step);
		o = put(o, "\ndoing: "); o = put(o, st->mark ? st->mark : "-");
		o = put(o, " | module: "); o = put(o, g_mod_mark);
		o = put(o, " | net: "); o = put(o, g_net_mark);
		o = put(o, "\ntitle: "); o = put(o, st->title);
		o = put(o, " (RA game "); o = put_u(o, st->game_id); o = put(o, ")");
		if (st->ra_guess) { o = put(o, " | unsupported version of RA game "); o = put_u(o, st->ra_guess); }
		o = put(o, "\nachievements: "); o = put_u(o, st->ach_unlocked); o = put(o, "/"); o = put_u(o, st->ach_total);
		o = put(o, " points "); o = put_u(o, st->points_unlocked); o = put(o, "/"); o = put_u(o, st->points_total);
		o = put(o, "\nunlocked_this_session: "); o = put_u(o, st->session_unlocks);
		o = put(o, " last_id "); o = put_u(o, st->last_unlock_id);
		o = put(o, "\nframes: "); o = put_u(o, st->frames);
		o = put(o, " source "); o = put(o, g_frame_src == 1 ? "hook" : g_frame_src == 2 ? "timer" : "-");
		o = put(o, " (hook "); o = put_u(o, g_hook_frames); o = put(o, " timer "); o = put_u(o, g_timer_frames);
		o = put(o, " skipped "); o = put_u(o, g_hook_skipped);
		o = put(o, g_cheats == CHEATS_FOUND ? " CHEATS (hardcore off)" : g_cheats == CHEATS_FRAME_CODE_ONLY ? " codes: ours only" : " codes: none");
		o = put(o, " icons "); o = put_x(o, cheat_scan_icons); o = put(o, " sent "); o = put_u(o, icon_writes);
		o = put(o, " refresh "); o = put_u(o, rf.state); o = put(o, "/"); o = put_u(o, rf.puts);
		o = put(o, " "); o = put_x(o, rf.orig);
		o = put(o, ") cost_us avg "); o = put_u(o, st->frame_us_avg); o = put(o, " max "); o = put_u(o, st->frame_us_max);
		o = put(o, WO_NO_GAME_READS ? " NO-GAME-READS unlocks_kept_local " : "");
		if (WO_NO_GAME_READS) o = put_u(o, g_fake_awards);
		o = put(o, "\ncheck_us_fastest: total "); o = put_u(o, m_total); o = put(o, " update "); o = put_u(o, m_update);
		o = put(o, " logic "); o = put_u(o, m_eval); o = put(o, " leaderboards "); o = put_u(o, m_lb);
		m_total = m_update = m_eval = m_lb = ~0u;
		o = put(o, "\ncheck_us: total "); o = put_u(o, b_total >> 6);
		o = put(o, " = cache refresh "); o = put_u(o, b_evict >> 6);
		o = put(o, " + update "); o = put_u(o, b_update >> 6);
		o = put(o, " (values "); o = put_u(o, b_upd1 >> 6);
		o = put(o, ", chains "); o = put_u(o, (b_update - b_upd1) >> 6);
		o = put(o, " for "); o = put_u(o, b_resolves >> 6);
		o = put(o, " resolved; "); o = put_u(o, b_calls >> 6);
		o = put(o, " reads) + logic "); o = put_u(o, b_eval >> 6);
		o = put(o, " (leaderboards "); o = put_u(o, b_lb >> 6); o = put(o, "; achievements evaluated ");
		o = put_u(o, b_evald >> 6); o = put(o, " skipped "); o = put_u(o, b_skip >> 6); o = put(o, ")"); o = put(o, " + after "); o = put_u(o, b_post >> 6);
#ifndef WO_PEEK                 /* (room for the test build's extras) */
		if (pp_runs) {
			o = put(o, "\nother_threads: per 8 ms took "); o = put_u(o, pp_gap_tk / pp_runs * 1000u / 1898u);
			o = put(o, " us in "); o = put_u(o, pp_gaps / pp_runs); o = put(o, " gaps (under 50 us "); o = put_u(o, pp_small);
			o = put(o, ", 50-500 us "); o = put_u(o, pp_mid); o = put(o, ", longer "); o = put_u(o, pp_big);
			o = put(o, "; longest "); o = put_u(o, pp_max_tk * 1000u / 1898u); o = put(o, " us; probes "); o = put_u(o, pp_runs); o = put(o, ")");
		}
#endif
#ifdef WO_PROFILER
		o = put(o, "\nprofiler: record "); o = put_x(o, pf_tcb); o = put(o, " candidates "); o = put_u(o, pf_cands);
		o = put(o, " samples "); o = put_u(o, pf_n); o = put(o, " misses "); o = put_u(o, pf_miss);
		o = put(o, " ticks "); o = put_u(o, pf_ticks); o = put(o, " area "); o = put_u(o, pf_area);
		o = put(o, " at "); o = put_x(o, pf_scan); o = put(o, " pages "); o = put_u(o, pf_pages);
		o = put(o, " main_prio "); o = put_u(o, pf_prio);
#endif
		o = put(o, "\nrequests: ok "); o = put_u(o, st->req_ok); o = put(o, " failed "); o = put_u(o, st->req_fail);
		o = put(o, " last "); o = put(o, st->last_api); o = put(o, " http "); o = put_s(o, st->last_status);
		o = put(o, " body "); o = put_u(o, st->last_body_in); o = put(o, " kept "); o = put_u(o, st->last_body_kept);
		o = put(o, " | logic streamed "); o = put_u(o, st->logic_streamed); o = put(o, " text "); o = put_u(o, st->logic_kept);
		o = put(o, " skipped "); o = put_u(o, st->logic_skipped);
		o = put(o, "\nhttps: n "); o = put_u(o, r_req_n); o = put(o, " fail "); o = put_u(o, r_tls_fail);
		o = put(o, " last_ms "); o = put_u(o, r_req_ms_last); o = put(o, " max_ms "); o = put_u(o, r_req_ms_max);
		o = put(o, " resumed "); o = put_u(o, r_resumed);
		o = put(o, " (last: gzip "); o = put_u(o, r_gzip); o = put(o, ", waiting for data "); o = put_u(o, r_wait_ms); o = put(o, " ms, processing ");
		o = put_u(o, r_proc_ms); o = put(o, " ms; rcvbuf "); o = put_s(o, r_rcvbuf_ret); o = put(o, ")");
		o = put(o, " ret "); o = put_s(o, (s32)r_last_ret); o = put(o, " stage "); o = put_u(o, r_last_stage);
		o = put(o, " bearssl_err "); o = put_s(o, (s32)r_last_br);
		{
			u32 k;
			for (k = 0; k < 3u && k < r_tls_fail; k++) {
				const u32 *f = r_fails[(r_tls_fail - 1u - k) % 3u];
				o = put(o, k ? " | " : "\nrecent_fails: ret "); if (k) o = put(o, "ret ");
				o = put_s(o, (s32)f[0]); o = put(o, " stage "); o = put_u(o, f[1]); o = put(o, " err "); o = put_u(o, f[2]);
				o = put(o, " body "); o = put_u(o, f[3]); o = put(o, " ms "); o = put_u(o, f[4]);
			}
		}
		o = put(o, "\nsign_in_tries "); o = put_u(o, st->login_tries); o = put(o, " load_tries "); o = put_u(o, st->load_tries);
		if (st->last_error[0]) { o = put(o, "\nlast_error: "); o = put(o, st->last_error); }
		for (i = st->log_count > 4 ? st->log_count - 4 : 0; i < st->log_count; i++) {
			o = put(o, "\nlog: "); o = put(o, st->log[i % 4]);
		}
		wo_heap_get_stats(&hs);
		o = put(o, "\nheap: used "); o = put_u(o, hs.used); o = put(o, " peak "); o = put_u(o, hs.peak);
		o = put(o, " of "); o = put_u(o, hs.size); o = put(o, " largest_free "); o = put_u(o, hs.largest_free);
		o = put(o, " failures "); o = put_u(o, hs.failures);
		o = put(o, " regions "); o = put_u(o, hs.regions);
		o = put(o, "\nmapped: "); o = put_u(o, g_mapped.kb); o = put(o, " KB in "); o = put_u(o, g_mapped.added);
		o = put(o, " of "); o = put_u(o, g_mapped.blocks); o = put(o, " blocks");
		if (g_mapped.err) { o = put(o, " err "); o = put_u(o, g_mapped.err); }
	}
	o = put(o, "\n");
	f_report_len = o;
}

static s32 f_udp = -1;
static u8  f_peer[8] ALIGNED32;
static u32 f_have_peer, f_last_push;

static void send_report(const u8 *to)
{
	u32 off = 0;
	build_report();
	while (off < f_report_len) {
		u32 n = f_report_len - off;
		if (n > 1024) n = 1024;
		memcpy(f_bounce, f_report + off, n);
		(void)so_send_on(n_top, n_params, f_udp, f_bounce, n, (u8 *)to);
		off += n;
	}
	f_last_push = n_clock_ms();
}

/* every 2 s to whoever asked last, so a crash still leaves a recent report on the PC */
static void push_maybe(void)
{
	if (f_udp >= 0 && f_have_peer && n_clock_ms() - f_last_push >= 2000)
		send_report(f_peer);
}

static void serve(u32 ms)
{
	static u8 from[8] ALIGNED32;
	u32 t0 = n_clock_ms();
	if (f_udp < 0) { n_sleep(ms); return; }
	while (n_clock_ms() - t0 < ms) {
		s32 r;
		n_poll[0].socket = f_udp;
		n_poll[0].events = POLL_IN;
		n_poll[0].revents = 0;
		push_maybe();
		r = so_poll_on(n_top, n_params, n_poll, 1, ms > 100 ? 100 : (s32)ms);
		if (r <= 0 || !(n_poll[0].revents & POLL_IN))
			continue;
		r = so_recv_on(n_top, n_params, f_udp, n_io, 64, from);
		if (r >= 5 && !memcmp(n_io, "RAWO?", 5)) {
			memcpy(f_peer, from, 8);
			f_have_peer = 1;
			send_report(from);
#ifdef WO_PEEK
		/* test builds only (build_wo.py --peek): "RAWOM" address length = game memory
		 * (MEM1 only, so never the account), "RAWOT" = show the trophy */
		} else if (r >= 11 && !memcmp(n_io, "RAWOM", 5)) {
			u32 a = n_io[5] | (n_io[6] << 8) | (n_io[7] << 16) | ((u32)n_io[8] << 24), n = n_io[9] | (n_io[10] << 8);
			if (n <= 1024u && a < 0x01800000u - n) {
				os_sync_before_read((void *)(a & ~31u), (n + 63u) & ~31u);
				memcpy(f_bounce, "RAPK", 4);
				memcpy(f_bounce + 4, &a, 4);
				memcpy(f_bounce + 8, (const void *)a, n);
				(void)so_send_on(n_top, n_params, f_udp, f_bounce, 8u + n, from);
			}
		} else if (r >= 5 && !memcmp(n_io, "RAWOT", 5)) {
			icon_set(ICON_TROPHY);
#endif
#ifdef WO_PROFILER
		} else if (r >= 9 && !memcmp(n_io, "RAWOP", 5)) {
			/* profiler samples from index i: "RAPF", count, i, record address, up to 256 PCs */
			u32 i = n_io[5] | (n_io[6] << 8) | (n_io[7] << 16) | ((u32)n_io[8] << 24), k;
			u32 *o = (u32 *)f_bounce;
			memcpy(f_bounce, "RAPF", 4);
			o[1] = pf_n; o[2] = i; o[3] = pf_tcb;
			for (k = 0; k < 256u && i + k < pf_n; k++) o[4 + k] = PROF_BUF[i + k];
			(void)so_send_on(n_top, n_params, f_udp, f_bounce, 16u + 4u * k, from);
		} else if (r >= 5 && !memcmp(n_io, "RAWOR", 5)) {
			pf_n = 0;                          /* start a new sample run */
#endif
		}
	}
}

static u32 net_thread_wo(void *arg)
{
	wo_net_req q;
	(void)arg;
	while (!g_game_ok)
		n_sleep(500);
	n_sleep(30000);                            /* let the game load first */
	while (!net_startup())
		n_sleep(3000);
	f_udp = so_socket(SOCK_DGRAM);
	if (f_udp >= 0 && so_bind(f_udp, RA_NET_UDP_PORT) < 0) {
		so_close_on(n_top, n_params, f_udp);
		f_udp = -1;
	}
	g_net_up = 1;
	for (;;) {
		if (g_core_ready && wo_net_take(&q)) {
			perform(&q);
			serve(1);                         /* always answer between requests too */
		} else {
			g_net_mark = "idle";
			serve(50);
		}
	}
	return 0;
}

/* main's own sleep (n_sleep and fr_sleep each keep a queue buffer of their own) */
static void main_sleep(s32 ms)
{
	static u32 q_buf[4] ALIGNED32;
	s32 q = os_message_queue_create(q_buf, 4), t;
	u32 msg = 0;
	if (q < 0) return;
	t = os_create_timer(ms * 1000, 0, q, 0x77A);
	if (t >= 0) {
		while (msg != 0x77A)
			os_message_queue_receive(q, &msg, 0);
		os_destroy_timer(t);
	}
	os_message_queue_destroy(q);
}

/* IOS starts this module while it may still be loading others, MLOAD among
 * them, and loading MLOAD zero-fills its whole area. So nothing touches that
 * area (where the thread stacks live) until a game is running: main waits on
 * its own stack, in this module's memory. */
int main(void)
{
	static u32 forever_buf[1] ALIGNED32;
	u8 id[6], last[6];
	u32 stable = 0, k;
	s32 id_thr, q;
	int ok;

	set_wall(WO_DAYS, 0);
	Swi_LedOn();
	led_on = 1;
	memset(last, 0, sizeof last);
	for (;;) {                                 /* same game gate as RAWIFI.app */
		main_sleep(250);
		ra_net_read_game_id(id);
		ok = 1;
		for (k = 0; k < 6; k++)
			if (!((id[k] >= 'A' && id[k] <= 'Z') || (id[k] >= '0' && id[k] <= '9')))
				ok = 0;
		if (ok && !memcmp(id, last, 6)) {
			if (++stable >= 12) break;
		} else {
			stable = 0;
		}
		memcpy(last, id, 6);
	}
	memcpy(g_game_id, id, 6);
	g_game_id[6] = 0;
	Swi_LedOff();
	led_on = 0;
	g_game_ok = 1;

	memset(fr_stack, 0xA5, FRAME_STACK);
	memset(nt_stack, 0xA5, NET_STACK);
	os_sync_after_write(fr_stack, WO_STACKS_SIZE);
	id_thr = os_thread_create(frame_thread, NULL, fr_stack + FRAME_STACK, FRAME_STACK, FRAME_PRIORITY, 0);
	if (id_thr >= 0) os_thread_continue(id_thr);
	else g_thread_err = 1;
	id_thr = os_thread_create(net_thread_wo, NULL, nt_stack + NET_STACK, NET_STACK, NET_PRIORITY, 0);
	if (id_thr >= 0) os_thread_continue(id_thr);
	else g_thread_err |= 2;
	if (g_thread_err) {
		/* IOS refused a stack in MLOAD's area: say so on the LED (5 fast blips, forever) */
		for (;;) {
			for (k = 0; k < 5; k++) { Swi_LedOn(); main_sleep(100); Swi_LedOff(); main_sleep(150); }
			main_sleep(2000);
		}
	}
#ifdef WO_PROFILER
	/* nothing more for main but the profiler's 1 ms tick */
	pf_prio = (u32)os_thread_get_priority(0);
	q = os_message_queue_create(forever_buf, 1);
	if (q >= 0)
		os_create_timer(1000, 1000, q, 0x50F);
	for (;;) {
		u32 msg;
		if (q < 0 || os_message_queue_receive(q, &msg, 0) < 0)
			main_sleep(60000);
		else
			prof_tick();
	}
#else
	for (;;)                                   /* nothing more for main to do */
		main_sleep(60000);
#endif
	return 0;
}
