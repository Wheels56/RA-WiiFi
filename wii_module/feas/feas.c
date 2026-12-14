/*
 * feas.c: RA-WiiFi feasibility test module (replaces RAWIFI.app for one test).
 *
 * Question: could the Wii run RetroAchievements with no PC? This module does
 * no achievement work. Once a game is running it:
 *   1. checks whether MLOAD's 512 KB module area (0x13700000) is empty, i.e.
 *      spare memory a Wii-only version could use (read with MLOAD's privileged
 *      copy, never written; nothing moves data in or out of that area by DMA);
 *   2. brings up Wi-Fi with the console's saved settings, looks up
 *      retroachievements.org with the Wii's own DNS, and makes one HTTPS
 *      request with BearSSL (ra_tls.c): a game lookup by hash, no login;
 *   3. repeats the HTTPS request every 30 s while you play, counting
 *      successes and timing each handshake;
 *   4. answers "RAFEAS?" on UDP 47830 with a text report (feas/listen.py),
 *      and pushes the report to the listener after every step and every few
 *      seconds during HTTPS, so a freeze still leaves the last step on the PC.
 *
 * Test 1 black-screened during game loading. Removed since: a probe that
 * briefly took the biggest block of the shared IOS heap (could fail the
 * game's own requests) and a cached read of all IOS memory (could leave stale
 * cache lines over disc/USB DMA buffers). Everything now also waits 30 s
 * after the game is detected.
 *
 * LED: on = waiting for the game; then quick blips per step: 1 = game seen,
 * 2 = memory checked, 3 = Wi-Fi up, 4 = DNS done; then a long flash for each
 * HTTPS request that worked, two quick blips for one that failed.
 */

#define RA_LINK_NET 1
#include "../source/net_link.c"

#include "bearssl.h"
#include "ra_tls.h"

#ifndef FEAS_DAYS          /* build date, from build_feas.py (BearSSL day count) */
#define FEAS_DAYS 740326u
#endif
#ifndef FEAS_SECS
#define FEAS_SECS 0u
#endif

/* Test 3 ran at 0x30 and the game's audio stuttered during each handshake
 * (streamed from disc = USB reads on this same CPU). Lowest useful priority
 * now: every other thread preempts the crypto. */
#define FEAS_PRIORITY  0x01
#ifndef FEAS_GAP
#define FEAS_GAP 0
#endif
#ifndef FEAS_GAP_MAP
#define FEAS_GAP_MAP 0
#endif
#ifndef FEAS_GAP_SEGMENT
#define FEAS_GAP_SEGMENT 0
#endif
#define FEAS_STACK     0x3000
#define SO_CONNECT     4
#define SO_GETHOSTBYNAME 17

static const char RA_HOST[] = "retroachievements.org";
static const char RA_BODY[] = "r=gameid&m=239aff994ae430e60f42a37e1e941f13";

static u8  f_stack[FEAS_STACK] ALIGNED32;
static u8  f_bounce[2048] ALIGNED32;
static u8  f_host[0x460] ALIGNED32;
static u8  f_name[64] ALIGNED32;
static char f_reply[1024];
static char f_report[3200];
static u32 f_report_len;

/* results */
#define ML_BASE 0x13700000u            /* MLOAD exe_mem (d2x mload-module/link.ld) */
#define ML_SIZE 0x80000u
static u32 r_ml_done, r_ml_nonzero, r_ml_first = 0xFFFFFFFFu, r_ml_last;
static u32 r_io_in, r_io_out, r_tls_t0, r_t_hello, r_t_first_in, r_t_req_sent;
static u32 r_uptime_start;
static u32 r_ra_ip, r_dns_ms;
static s32 r_dns_err;
static u32 r_dns_how;
static u32 r_tls_ok, r_tls_fail, r_tls_ms_min = 0xFFFFFFFFu, r_tls_ms_max, r_tls_ms_last;
static s32 r_last_err, r_last_stage, r_last_ret;
static u32 r_stack_used;
static const char *r_step = "waiting for game";

void ra_sleep(s32 time_ms)
{
	n_sleep(time_ms);
}

/* ---- report --------------------------------------------------------------- */
static u32 put(u32 o, const char *s)
{
	while (*s && o + 1 < sizeof f_report)
		f_report[o++] = *s++;
	f_report[o] = 0;
	return o;
}

static u32 put_u(u32 o, u32 v)
{
	char t[12];
	int n = 0;
	do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n && o + 1 < sizeof f_report)
		f_report[o++] = t[--n];
	f_report[o] = 0;
	return o;
}

static u32 put_s(u32 o, s32 v)
{
	if (v < 0) { o = put(o, "-"); v = -v; }
	return put_u(o, (u32)v);
}

static u32 put_x(u32 o, u32 v)
{
	static const char hx[] = "0123456789ABCDEF";
	int i;
	o = put(o, "0x");
	for (i = 28; i >= 0; i -= 4)
		if (o + 1 < sizeof f_report)
			f_report[o++] = hx[(v >> i) & 15];
	f_report[o] = 0;
	return o;
}

static u32 put_ip(u32 o, u32 ip)
{
	o = put_u(o, ip >> 24); o = put(o, ".");
	o = put_u(o, (ip >> 16) & 255); o = put(o, ".");
	o = put_u(o, (ip >> 8) & 255); o = put(o, ".");
	return put_u(o, ip & 255);
}

extern u8 __exe_used__[], __ram_used__[];

static u32 rd32(const u8 *p);

#if FEAS_GAP
/* Gaps in the cIOS memory map that no module claims (IOS 56 v5661 + d2x v11 beta3
 * + RAWIFI, from the module headers). The last one is MLOAD's module area. */
#if FEAS_GAP_MAP
/* Test E: memory that neither IOS56's kernel map nor any module segment covers
 * (page-aligned), each block within one 1 MB section. 0-1 passed test D; the
 * top of IOS memory (7) goes last. 8 is unused; 9 is MLOAD's module area. */
/* Test F adds the small blocks (12-19), then 20 is MLOAD's area. */
static const u32 gap_lo[] = { 0x13620000u, 0x1366F000u, 0x1379D000u, 0x137DB000u, 0x138B7000u,
                              0x13AE0000u, 0x13B00000u, 0x13F74000u,
                              0x1383F000u, 0x138AC000u, 0x139E5000u, 0x13A03000u, 0x13A60000u,
                              0x13A95000u, 0x13AB7000u, 0x13D76000u, 0x13D88000u, 0x13DA1000u,
                              0x13EA5000u, 0x13ECA000u, 0x13700000u };
static const u32 gap_hi[] = { 0x13660000u, 0x136D0000u, 0x137B5000u, 0x13800000u, 0x138F0000u,
                              0x13B00000u, 0x13B40000u, 0x14000000u,
                              0x13843000u, 0x138B0000u, 0x139F0000u, 0x13A10000u, 0x13A70000u,
                              0x13AA0000u, 0x13AC0000u, 0x13D80000u, 0x13D90000u, 0x13DB0000u,
                              0x13EB0000u, 0x13ED0000u, 0x13780000u };
#define NBLK 20
#else
static const u32 gap_lo[] = { 0x13620000u, 0x1366F000u, 0x1379D000u, 0x137DB000u, 0x1384D000u,
                              0x138AC000u, 0x13AB7000u, 0x13C40000u, 0x13F74000u, 0x13700000u };
static const u32 gap_hi[] = { 0x13660000u, 0x136D0000u, 0x137B5000u, 0x13800000u, 0x138A0000u,
                              0x138F0000u, 0x13B40000u, 0x13CC0000u, 0x14000000u, 0x13780000u };
#endif
#define NGAP (sizeof gap_lo / sizeof gap_lo[0])
static u32 g_nonzero[NGAP], g_first_nz[NGAP], g_written[NGAP], g_bad[NGAP], g_first_bad[NGAP];
static u32 g_rounds, g_direct_read = 0xFFFFFFFFu, g_direct_ok, g_direct_bad, g_direct_state;
#if FEAS_GAP_MAP
typedef struct {
	u32 ttbr, dacr, ctrl, err, tmpl, tmpl_va, our_dom;
	u32 l1[NBLK], state[NBLK], mapped[NBLK], busy[NBLK];
} pt_info;
/* block states: 0 not tried, 1 mapped, 2 section has no page table, 3 section in
 * another access domain, 4 a page in it is already mapped (left alone), 5 page
 * table not where expected */
static pt_info g_pt ALIGNED32;
#endif
#endif

#if FEAS_GAP
static u32 g_gate_iter, g_gate_timeout, g_timer_ok;
static u8 g_gate_raw[6];
#endif

static void build_report(void)
{
	u32 o = 0, i;
	const char *body;
	o = put(o, "RAFEAS1\nstep: "); o = put(o, r_step);
	o = put(o, "\ngame: "); o = put(o, (const char *)g_game_id);
	o = put(o, "\nwii_ip: "); o = put_ip(o, g_ip);
#if FEAS_GAP
	o = put(o, "\ngate: iterations "); o = put_u(o, g_gate_iter);
	o = put(o, g_gate_timeout ? " TIMED_OUT" : " passed");
	o = put(o, " timer_ok "); o = put_u(o, g_timer_ok);
	o = put(o, " raw_id");
	for (i = 0; i < 6; i++) { o = put(o, " "); o = put_x(o, g_gate_raw[i]); }
#endif
	o = put(o, "\nmodule_code_bytes: "); o = put_u(o, (u32)__exe_used__);
	o = put(o, "\nmodule_ram_bytes: "); o = put_u(o, (u32)__ram_used__);
	o = put(o, "\ntls_ram_bytes: "); o = put_u(o, ra_tls_ram_bytes());
	o = put(o, "\ntls_stack_used: "); o = put_u(o, r_stack_used);
	o = put(o, " of "); o = put_u(o, FEAS_STACK);
	o = put(o, "\nuptime_s: "); o = put_u(o, (n_clock_ms() - r_uptime_start) / 1000);
#if FEAS_GAP
	o = put(o, "\ngap_check_rounds: "); o = put_u(o, g_rounds);
	for (i = 0; i < NGAP; i++) {
		if (FEAS_GAP_MAP) break;           /* (one compact line per block below) */
		if (!FEAS_GAP_SEGMENT && i != 9) continue;
		o = put(o, "\n "); o = put_u(o, i); o = put(o, " gap "); o = put_x(o, gap_lo[i]);
		o = put(o, " "); o = put_u(o, (gap_hi[i] - gap_lo[i]) >> 10); o = put(o, "KB nonzero ");
		o = put_u(o, g_nonzero[i]);
		if (g_nonzero[i]) { o = put(o, " first "); o = put_x(o, g_first_nz[i]); }
		o = put(o, g_written[i] ? " filled bad_words " : " not_filled");
		if (g_written[i]) {
			o = put_u(o, g_bad[i]);
			if (g_bad[i]) { o = put(o, " first "); o = put_x(o, g_first_bad[i]); }
		}
	}
#if FEAS_GAP_MAP
	o = put(o, "\npagetable: ttbr "); o = put_x(o, g_pt.ttbr);
	o = put(o, " dacr "); o = put_x(o, g_pt.dacr);
	o = put(o, " err "); o = put_u(o, g_pt.err);
	o = put(o, " template "); o = put_x(o, g_pt.tmpl);
	o = put(o, " our_domain "); o = put_u(o, g_pt.our_dom);
	for (i = 0; i < NBLK; i++) {
		o = put(o, "\n b"); o = put_u(o, i); o = put(o, " "); o = put_x(o, gap_lo[i]);
		o = put(o, " "); o = put_u(o, (gap_hi[i] - gap_lo[i]) >> 10);
		o = put(o, "K st "); o = put_u(o, g_pt.state[i]);
		if (g_pt.busy[i]) { o = put(o, " busy "); o = put_u(o, g_pt.busy[i]); }
		if (g_pt.state[i] != 1 && g_pt.l1[i]) { o = put(o, " l1 "); o = put_x(o, g_pt.l1[i]); }
		o = put(o, " nz "); o = put_u(o, g_nonzero[i]);
		o = put(o, g_written[i] ? " bad " : " unfilled");
		if (g_written[i]) o = put_u(o, g_bad[i]);
	}
#endif
	o = put(o, "\ndirect_use: state "); o = put_u(o, g_direct_state);
	o = put(o, " first_word "); o = put_x(o, g_direct_read);
	o = put(o, " ok_words "); o = put_u(o, g_direct_ok);
	o = put(o, " bad_words "); o = put_u(o, g_direct_bad);
#endif
	o = put(o, "\nmload_area_checked: "); o = put_u(o, r_ml_done);
	o = put(o, " nonzero_bytes "); o = put_u(o, r_ml_nonzero);
	o = put(o, " first "); o = put_x(o, r_ml_first);
	o = put(o, " last "); o = put_x(o, r_ml_last);
	o = put(o, "\nhttps_io: in "); o = put_u(o, r_io_in);
	o = put(o, " out "); o = put_u(o, r_io_out);
	o = put(o, " ms_to_hello "); o = put_u(o, r_t_hello);
	o = put(o, " ms_to_first_reply "); o = put_u(o, r_t_first_in);
	o = put(o, " ms_to_request_sent "); o = put_u(o, r_t_req_sent);
	o = put(o, "\ndns: "); o = put_ip(o, r_ra_ip);
	o = put(o, " err "); o = put_s(o, r_dns_err);
	o = put(o, " ms "); o = put_u(o, r_dns_ms);
	o = put(o, " how "); o = put_u(o, r_dns_how);
	o = put(o, "\ndns_raw:");
	for (i = 0; i < 32; i += 4) { o = put(o, " "); o = put_x(o, rd32(f_host + i)); }
	o = put(o, "\nhttps_ok: "); o = put_u(o, r_tls_ok);
	o = put(o, " fail "); o = put_u(o, r_tls_fail);
	o = put(o, "\nhttps_ms: last "); o = put_u(o, r_tls_ms_last);
	o = put(o, " min "); o = put_u(o, r_tls_ms_min == 0xFFFFFFFFu ? 0 : r_tls_ms_min);
	o = put(o, " max "); o = put_u(o, r_tls_ms_max);
	o = put(o, "\nlast_result: ret "); o = put_s(o, r_last_ret);
	o = put(o, " stage "); o = put_s(o, r_last_stage);
	o = put(o, " bearssl_err "); o = put_s(o, r_last_err);
	body = f_reply;
	for (i = 0; f_reply[i]; i++)
		if (f_reply[i] == '\r' && f_reply[i + 1] == '\n' && f_reply[i + 2] == '\r' && f_reply[i + 3] == '\n') {
			body = f_reply + i + 4;
			break;
		}
	o = put(o, "\nfirst_line: ");
	for (i = 0; f_reply[i] && f_reply[i] != '\r' && i < 40; i++) {
		char c[2] = { f_reply[i], 0 };
		o = put(o, c);
	}
	o = put(o, "\nbody: ");
	for (i = 0; body[i] && i < 120; i++) {
		char c[2] = { body[i], 0 };
		o = put(o, c);
	}
	o = put(o, "\n");
	f_report_len = o;
}

/* ---- memory probes -------------------------------------------------------- */
/* Count nonzero bytes in MLOAD's module area: 0 means nothing was loaded there. */
static void probe_mload(void)
{
	u32 off, j;
	for (off = 0; off < ML_SIZE; off += sizeof f_bounce) {
		Swi_Memcpy(f_bounce, (void *)(ML_BASE + off), sizeof f_bounce);
		for (j = 0; j < sizeof f_bounce; j++)
			if (f_bounce[j]) {
				r_ml_nonzero++;
				if (r_ml_first == 0xFFFFFFFFu) r_ml_first = ML_BASE + off + j;
				r_ml_last = ML_BASE + off + j;
			}
		if ((off & 0xFFFF) == 0)
			n_sleep(1);                   /* let everything else run */
	}
	r_ml_done = 1;
}

/* ---- entropy: Hollywood timer jitter around IOS calls (test only) --------- */
static void gather_seed(u8 *seed)
{
	br_sha256_context h;
	u32 i, t;
	br_sha256_init(&h);
	br_sha256_update(&h, g_game_id, 6);
	for (i = 0; i < 256; i++) {
		t = vi_read_hw_timer();
		br_sha256_update(&h, &t, 4);
		if (i & 1)
			(void)ioctl_on(n_top, SO_GETHOSTID, 0, 0, 0, 0);
		else
			n_sleep(1);
	}
	br_sha256_out(&h, seed);
}

/* ---- DNS and sockets ------------------------------------------------------ */
static u32 rd32(const u8 *p)
{
	return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3];
}

/* The reply is a hostent whose pointers use the network service's own base
 * for this buffer. Like libogc's net_gethostbyname, take that base from
 * h_name, which the service puts 16 bytes into the buffer. */
static u32 dns_try(u32 base)
{
	u32 list, p0;
	list = rd32(f_host + 12) - base;      /* h_addr_list */
	if (list + 4 > sizeof f_host) return 0;
	p0 = rd32(f_host + list) - base;      /* first address */
	if (p0 + 4 > sizeof f_host) return 0;
	return rd32(f_host + p0);
}

static u32 resolve(const char *name)
{
	u32 ip;
	u32 n = 0;
	s32 r;
	while (name[n] && n + 1 < sizeof f_name) { f_name[n] = (u8)name[n]; n++; }
	f_name[n] = 0;
	r = ioctl_on(n_top, SO_GETHOSTBYNAME, f_name, n + 1, f_host, sizeof f_host);
	if (r < 0) { r_dns_err = r; return 0; }
	ip = dns_try(rd32(f_host) - 0x10);
	r_dns_how = 1;
	if (!ip) { ip = dns_try((u32)os_virt_to_phys(f_host)); r_dns_how = 2; }
	if (!ip) { ip = dns_try((u32)f_host); r_dns_how = 3; }
	r_dns_err = ip ? 0 : -1000;
	return ip;
}

static s32 tcp_connect(u32 ip, u16 port)
{
	s32 s = so_socket(SOCK_STREAM), r;
	if (s < 0) return s;
	memset(n_params, 0, 36);
	n_params[0] = (u32)s;
	n_params[1] = 1;
	make_addr((u8 *)&n_params[2], ip, port);
	r = ioctl_on(n_top, SO_CONNECT, n_params, 36, 0, 0);
	if (r < 0) {
		so_close_on(n_top, n_params, s);
		return r;
	}
	return s;
}

static s32 f_udp = -1;
static u8  f_peer[8] ALIGNED32;
static u8  f_have_peer;
static u32 f_last_push;

/* Send the report to whoever asked last (from port 47830, so the PC's
 * firewall sees it as a reply). */
static void push(void)
{
	u32 off = 0;
	if (f_udp < 0 || !f_have_peer)
		return;
	build_report();
	while (off < f_report_len) {
		u32 n = f_report_len - off;
		if (n > 1024) n = 1024;
		memcpy(f_bounce, f_report + off, n);
		(void)so_send_on(n_top, n_params, f_udp, f_bounce, n, f_peer);
		off += n;
	}
	f_last_push = n_clock_ms();
}

static void push_maybe(void)
{
	if (n_clock_ms() - f_last_push >= 3000)
		push();
}

static int io_read(void *ctx, unsigned char *buf, size_t len)
{
	s32 s = *(s32 *)ctx, r;
	n_poll[0].socket = s;
	n_poll[0].events = POLL_IN;
	n_poll[0].revents = 0;
	r = so_poll_on(n_top, n_params, n_poll, 1, 15000);
	if (r <= 0) return -1;
	if (len > sizeof f_bounce) len = sizeof f_bounce;
	r = so_recv_on(n_top, n_params, s, f_bounce, len, NULL);
	if (r <= 0) return -1;
	if (!r_io_in) r_t_first_in = n_clock_ms() - r_tls_t0;
	r_io_in += (u32)r;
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
		if (r > 0) {
			if (!r_io_out) r_t_hello = n_clock_ms() - r_tls_t0;
			r_io_out += (u32)r;
			if (r_io_in) r_t_req_sent = n_clock_ms() - r_tls_t0;
			push_maybe();
			return r;
		}
		if (r == E_AGAIN && ++tries < 1000) { n_sleep(10); continue; }
		return -1;
	}
}

/* Signed divide with remainder (BearSSL's x509 code needs it; ../source/libgcc_be.c
 * has the unsigned one). Big-endian: the quotient goes in the high word = r0. */
unsigned long long __aeabi_uidivmod(u32 n, u32 d);
unsigned long long __aeabi_idivmod(s32 n, s32 d)
{
	unsigned long long qr = __aeabi_uidivmod(n < 0 ? (u32)-n : (u32)n, d < 0 ? (u32)-d : (u32)d);
	s32 q = (s32)(u32)(qr >> 32), r = (s32)(u32)qr;
	if ((n < 0) != (d < 0)) q = -q;
	if (n < 0) r = -r;
	return ((unsigned long long)(u32)q << 32) | (u32)r;
}

/* memmove for BearSSL (this libc has none) */
void *memmove(void *d, const void *s, size_t n)
{
	u8 *dp = d;
	const u8 *sp = s;
	if (dp == sp || !n) return d;
	if (dp < sp || dp >= sp + n) {
		while (n--) *dp++ = *sp++;
	} else {
		dp += n; sp += n;
		while (n--) *--dp = *--sp;
	}
	return d;
}

static void blip(int n)
{
	while (n--) {
		Swi_LedOn(); n_sleep(n ? 120 : 200);
		Swi_LedOff(); n_sleep(150);
	}
}

static void flash_long(void)
{
	Swi_LedOn(); n_sleep(1000);
	Swi_LedOff(); n_sleep(200);
}

static void https_once(void)
{
	static u8 seed[32];
	ra_tls_stats st;
	ra_io io;
	s32 s;
	u32 t0, ms, k;
	int r;

	r_step = "https";
	gather_seed(seed);
	t0 = n_clock_ms();
	r_tls_t0 = t0;
	r_io_in = r_io_out = r_t_hello = r_t_first_in = r_t_req_sent = 0;
	push();
	s = tcp_connect(r_ra_ip, 443);
	if (s < 0) {
		r_last_ret = s; r_last_stage = 0; r_last_err = 0;
		r_tls_fail++;
		blip(2);
		return;
	}
	io.read = io_read; io.write = io_write; io.ctx = &s;
	r = ra_tls_post(&io, RA_HOST, "/dorequest.php", RA_BODY, seed, sizeof seed,
	                FEAS_DAYS + n_clock_ms() / 86400000u, FEAS_SECS, f_reply, sizeof f_reply, &st);
	so_close_on(n_top, n_params, s);
	ms = n_clock_ms() - t0;
	r_last_ret = r; r_last_stage = (s32)st.stage; r_last_err = st.br_err;
	r_tls_ms_last = ms;
	if (r > 0) {
		r_tls_ok++;
		if (ms < r_tls_ms_min) r_tls_ms_min = ms;
		if (ms > r_tls_ms_max) r_tls_ms_max = ms;
		flash_long();
	} else {
		r_tls_fail++;
		blip(2);
	}
	for (k = 0; k < FEAS_STACK && f_stack[k] == 0xA5; k++)
		;
	r_stack_used = FEAS_STACK - k;
	push();
}

/* Answer report requests for up to ms milliseconds. */
static void serve(u32 ms)
{
	static u8 from[8] ALIGNED32;
	u32 t0 = n_clock_ms();
	if (f_udp < 0) {
		n_sleep(ms);
		return;
	}
	while (n_clock_ms() - t0 < ms) {
		s32 r;
		n_poll[0].socket = f_udp;
		n_poll[0].events = POLL_IN;
		n_poll[0].revents = 0;
		r = so_poll_on(n_top, n_params, n_poll, 1, 1000);
		if (r <= 0 || !(n_poll[0].revents & POLL_IN))
			continue;
		r = so_recv_on(n_top, n_params, f_udp, n_io, 64, from);
		if (r >= 7 && !memcmp(n_io, "RAFEAS?", 7)) {
			memcpy(f_peer, from, 8);
			f_have_peer = 1;
			push();
		}
	}
}

#if FEAS_GAP
#define PAT(a) ((a) ^ 0x5AA5C33Cu)

#if FEAS_GAP_SEGMENT
/* Declared like MLOAD's exe_mem (start.s there): its own section, placed by
 * build_feas.py at 0x13C40000 as one more module segment (1 byte in the file,
 * the rest zero-filled by the loader), so the loader maps it to this module. */
extern u8 gap_mem[];
#endif

static void gap_look(u32 i)
{
	u32 a, j;
	for (a = gap_lo[i]; a < gap_hi[i]; a += sizeof f_bounce) {
		Swi_Memcpy(f_bounce, (void *)a, sizeof f_bounce);
		for (j = 0; j < sizeof f_bounce; j += 4)
			if (*(u32 *)(f_bounce + j)) {
				if (!g_nonzero[i]) g_first_nz[i] = a + j;
				g_nonzero[i]++;
			}
		if ((a & 0xFFFF) == 0) n_sleep(1);
	}
}

static void gap_fill(u32 i)
{
	u32 a, j;
	for (a = gap_lo[i]; a < gap_hi[i]; a += sizeof f_bounce) {
		for (j = 0; j < sizeof f_bounce; j += 4)
			*(u32 *)(f_bounce + j) = PAT(a + j);
		Swi_Memcpy((void *)a, f_bounce, sizeof f_bounce);
		if ((a & 0xFFFF) == 0) n_sleep(1);
	}
	g_written[i] = 1;
}

static void gap_verify(u32 i)
{
	u32 a, j, bad = 0;
	for (a = gap_lo[i]; a < gap_hi[i]; a += sizeof f_bounce) {
		Swi_Memcpy(f_bounce, (void *)a, sizeof f_bounce);
		for (j = 0; j < sizeof f_bounce; j += 4)
			if (*(u32 *)(f_bounce + j) != PAT(a + j)) {
				if (!bad && !g_bad[i]) g_first_bad[i] = a + j;
				bad++;
			}
		if ((a & 0xFFFF) == 0) n_sleep(1);
	}
	if (bad > g_bad[i]) g_bad[i] = bad;
}

#if FEAS_GAP_MAP
/* Gap test D. Tests A/B showed the gaps no module claims aren't in the page
 * table at all (even a kernel-mode read faults), and IOS56's kernel memory
 * map (its static table) doesn't cover them either. The two beside this
 * module, 0x13620000-0x13660000 and 0x1366F000-0x136D0000, sit in the same
 * 1 MB page-table section as the module (0x136xxxxx), so mapping them means
 * filling in their 4 KB page entries with the same settings as one of this
 * module's own data pages. Done in kernel mode through MLOAD's call SWI. */

/* memory the kernel's own map (and MEM1/MEM2 below IOS) covers 1:1, where a
 * page table can be read in kernel mode */
#define PT_OK(a) (((a) >= 0x10000000u && (a) < 0x13600000u) || ((a) >= 0x13600000u && (a) < 0x13620000u) || \
                  ((a) >= 0x13850000u && (a) < 0x138A0000u) || ((a) >= 0x138F0000u && (a) < 0x139B0000u) || \
                  ((a) >= 0x13C40000u && (a) < 0x13CC0000u) || ((a) < 0x04000000u))

/* in = 0: read the page table base and our own page entry; in = 1 + block: map
 * that block if its section has a page table in our access domain and none of
 * its pages is mapped yet. */
__attribute__((target("arm"), noinline)) static s32 pt_kernel(void *in, void *out)
{
	pt_info *p = (pt_info *)out;
	u32 req = (u32)in, dacr, base, l1, l2, a, b, n, i, sec;
	volatile u32 *t;
	__asm__ volatile("mrc p15, 0, %0, c3, c0, 0" : "=r"(dacr));
	p->dacr = dacr;
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(0xFFFFFFFFu));   /* as MLOAD's own copy does */
	__asm__ volatile("mrc p15, 0, %0, c2, c0, 0" : "=r"(p->ttbr));
	__asm__ volatile("mrc p15, 0, %0, c1, c0, 0" : "=r"(p->ctrl));
	base = p->ttbr & 0xFFFFC000u;
	if (!PT_OK(base)) { p->err = 1; goto out; }
	if (req == 0) {
		l1 = ((volatile u32 *)base)[0x136];
		if ((l1 & 3u) != 1u || !PT_OK(l1 & 0xFFFFFC00u)) { p->err = 2; goto out; }
		p->our_dom = (l1 >> 5) & 15u;
		p->tmpl_va = (u32)&g_pt & 0xFFFFF000u;
		p->tmpl = ((volatile u32 *)(l1 & 0xFFFFFC00u))[(p->tmpl_va >> 12) & 0xFFu];
		if ((p->tmpl_va >> 20) != 0x136u || (p->tmpl & 3u) != 2u) p->err = 4;   /* need a small page */
		for (i = 0; i < NBLK; i++) p->l1[i] = ((volatile u32 *)base)[gap_lo[i] >> 20];
		goto out;
	}
	i = req - 1;
	if (i >= NBLK || p->err || !p->tmpl) goto out;
	a = gap_lo[i]; b = gap_hi[i];
	if (a == b) goto out;
	sec = a >> 20;
	l1 = ((volatile u32 *)base)[sec];
	p->l1[i] = l1;
	if ((l1 & 3u) != 1u) { p->state[i] = 2; goto out; }
	if (((l1 >> 5) & 15u) != p->our_dom) { p->state[i] = 3; goto out; }
	l2 = l1 & 0xFFFFFC00u;
	if (!PT_OK(l2)) { p->state[i] = 5; goto out; }
	t = (volatile u32 *)l2;
	for (n = 0, a = gap_lo[i]; a < b; a += 0x1000u)
		if (t[(a >> 12) & 0xFFu] & 3u) n++;
	if (n) { p->busy[i] = n; p->state[i] = 4; goto out; }
	for (n = 0, a = gap_lo[i]; a < b; a += 0x1000u, n++)
		t[(a >> 12) & 0xFFu] = a | (p->tmpl & 0xFFFu);
	for (a = 0; a < 1024; a += 32)                     /* the walker reads memory, not the cache */
		__asm__ volatile("mcr p15, 0, %0, c7, c10, 1" : : "r"(l2 + a));
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 4" : : "r"(0));        /* drain the write buffer */
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(0));         /* forget old translations */
	p->mapped[i] = n;
	p->state[i] = 1;
out:
	__asm__ volatile("mcr p15, 0, %0, c3, c0, 0" : : "r"(dacr));
	return 0;
}

static void gap_direct(u32 i)
{
	/* from this thread (user mode), like the module will use it: up to 64 KB at
	 * the start of the block, written inverted, read back, then the pattern again */
	u8 *d = (u8 *)gap_lo[i];
	u32 k, n = gap_hi[i] - gap_lo[i];
	if (n > 0x10000) n = 0x10000;
	for (k = 0; k < n; k += 4) *(volatile u32 *)(d + k) = PAT((u32)d + k) ^ 0xFFFFFFFFu;
	for (k = 0; k < n; k += 4) {
		if (*(volatile u32 *)(d + k) == (PAT((u32)d + k) ^ 0xFFFFFFFFu)) g_direct_ok++;
		else g_direct_bad++;
	}
	for (k = 0; k < n; k += 4) *(volatile u32 *)(d + k) = PAT((u32)d + k);
	os_sync_after_write(d, n);
}

static void gap_map_test(void)
{
	static char step[] = "gapF: block NN: mapping";
	u32 i, k;
	r_step = "gapF: reading the page table";
	push(); serve(2000);
	Swi_CallFunc(pt_kernel, (void *)0, &g_pt);
	r_step = g_pt.err ? "gapF: stopped, page table not as expected (see err)" : "gapF: page table read";
	push(); serve(3000);
	if (g_pt.err) for (;;) { push(); serve(20000); }
	/* one block at a time, reporting before each step, so a crash names it */
	for (i = 0; i < NBLK; i++) {
		step[12] = (char)('0' + i / 10);
		step[13] = (char)('0' + i % 10);
		memcpy(step + 16, "mapping", 8);
		r_step = step; push(); serve(1500);
		Swi_CallFunc(pt_kernel, (void *)(1 + i), &g_pt);
		if (g_pt.state[i] != 1) continue;
		memcpy(step + 16, "reading", 8);
		r_step = step; push(); serve(1500);
		gap_look(i);
		memcpy(step + 16, "filling", 8);
		r_step = step; push(); serve(1500);
		gap_fill(i);
		gap_verify(i);
		memcpy(step + 16, "direct ", 8);
		r_step = step; push(); serve(1500);
		gap_direct(i);
	}
	g_direct_state = 4;
	g_rounds = 1;
	for (k = 0;; k++) {
		r_step = "gapF: watching all mapped blocks (play normally)";
		push();
		serve(20000);
		for (i = 0; i < NBLK; i++)
			if (g_pt.state[i] == 1) gap_verify(i);
		g_rounds++;
	}
}
#endif

static void gap_test(void)
{
	u32 i, k;
	/* Test A showed that just reading a region no module claims crashes the Wii
	 * (most likely it isn't mapped at all). So: first the two regions a module
	 * does claim (our own extra segment, index 7, and MLOAD's area, index 9),
	 * use ours directly, watch a while, and only then probe the unclaimed ones,
	 * one at a time, reporting before each so a crash names the region. */
#if FEAS_GAP_SEGMENT
	static const u32 order[] = { 7, 9 };
	const u32 n_order = 2;
	u8 *direct = gap_mem;
#else
	/* Test B: an extra segment broke the module (no game ID, no Wi-Fi), so
	 * test C uses only MLOAD's 512 KB module area, which d2x maps. */
	static const u32 order[] = { 9 };
	const u32 n_order = 1;
	u8 *direct = (u8 *)0x13700000u;
#endif
	for (k = 0; k < n_order; k++) {
		i = order[k];
		r_step = order[k] == 9 ? "gap: looking at MLOAD area" : "gap: looking at own segment";
		push(); serve(1500);
		gap_look(i);
		if (!g_nonzero[i]) gap_fill(i);
		gap_verify(i);
	}
	g_rounds = 1;
	r_step = FEAS_GAP_SEGMENT ? "gap: direct use of own segment 0x13C40000" : "gap: direct use of MLOAD area 0x13700000";
	g_direct_state = 1;
	push(); serve(1500);
	os_sync_before_read(direct, 32);
	g_direct_read = *(volatile u32 *)direct;       /* the fill above put the pattern there */
	g_direct_state = 2;
	push(); serve(1500);
	for (k = 0; k < 0x10000; k += 4)                 /* 64 KB written and read back directly */
		*(volatile u32 *)(direct + k) = PAT((u32)direct + k) ^ 0xFFFFFFFFu;
	g_direct_state = 3;
	for (k = 0; k < 0x10000; k += 4) {
		if (*(volatile u32 *)(direct + k) == (PAT((u32)direct + k) ^ 0xFFFFFFFFu)) g_direct_ok++;
		else g_direct_bad++;
	}
	for (k = 0; k < 0x10000; k += 4)                 /* back to the pattern for the checks */
		*(volatile u32 *)(direct + k) = PAT((u32)direct + k);
	os_sync_after_write(direct, 0x10000);
	g_direct_state = 4;
	for (k = 0; k < 6; k++) {                        /* two minutes of watching first */
		r_step = "gap: watching own segment + MLOAD area";
		push();
		serve(20000);
		if (FEAS_GAP_SEGMENT) gap_verify(7);
		gap_verify(9);
		g_rounds++;
	}
#if FEAS_GAP_SEGMENT
	/* the risky part: read-only probes of the unclaimed regions */
	for (i = 0; i < NGAP; i++) {
		static char step[] = "gap: probing unclaimed region N (read only)";
		if (i == 7 || i == 9) continue;
		step[30] = (char)('0' + i);
		r_step = step;
		push(); serve(2000);
		gap_look(i);
	}
#endif
	for (;;) {
		r_step = FEAS_GAP_SEGMENT ? "gap: all probes survived; watching" : "gap: done; watching MLOAD area";
		push();
		serve(20000);
		if (FEAS_GAP_SEGMENT) gap_verify(7);
		gap_verify(9);
		g_rounds++;
	}
}
#endif

static u32 feas_thread(void *arg)
{
	u8 id[6], last[6];
	u32 stable = 0, k;
	int ok;

	(void)arg;
	r_uptime_start = n_clock_ms();
	memset(last, 0, sizeof last);
#if FEAS_GAP
	/* Gate with a heartbeat: the light toggles every 250 ms (busy-waiting on the
	 * hardware clock, not the IOS timer), and gives up after 90 s, so a stuck
	 * gate still ends in a report. Then one IOS-timer sleep, marked by the light
	 * staying on 3 s: if it never goes off, the IOS timer is what hangs. */
	for (;;) {
		static u32 led;
		u32 t0 = n_clock_ms();
		while (n_clock_ms() - t0 < 250) ;
		g_gate_iter++;
		if ((led ^= 1)) Swi_LedOn(); else Swi_LedOff();
		ra_net_read_game_id(id);
		memcpy(g_gate_raw, id, 6);
		if (n_clock_ms() - r_uptime_start > 90000) { g_gate_timeout = 1; break; }
#else
	Swi_LedOn();
	for (;;) {                             /* same game gate as RAWIFI.app */
		n_sleep(250);
		ra_net_read_game_id(id);
#endif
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
#if FEAS_GAP
	for (k = 0; k < 6; k++)
		if (g_game_id[k] < 0x20 || g_game_id[k] > 0x7E) g_game_id[k] = '?';
	Swi_LedOn();
	{ u32 t0 = n_clock_ms(); while (n_clock_ms() - t0 < 3000) ; }
	n_sleep(100);                          /* the IOS timer */
	g_timer_ok = 1;
#endif
	Swi_LedOff();
	blip(1);
	r_step = "waiting 30 s for the game to load";
	n_sleep(30000);

	r_step = "memory";
	probe_mload();
	blip(2);

	r_step = "wifi";
	while (!net_startup())
		n_sleep(3000);
	g_net_up = 1;
	f_udp = so_socket(SOCK_DGRAM);
	if (f_udp >= 0 && so_bind(f_udp, RA_NET_UDP_PORT) < 0) {
		so_close_on(n_top, n_params, f_udp);
		f_udp = -1;
	}

	blip(3);
#if FEAS_GAP
	r_step = "gap: waiting for the listener";
	serve(5000);
#if FEAS_GAP_MAP
	gap_map_test();
#else
	gap_test();
#endif
#endif
	r_step = "dns";
	serve(3000);                           /* let the listener find us first */
	for (;;) {
		u32 t0 = n_clock_ms();
		r_ra_ip = resolve(RA_HOST);
		r_dns_ms = n_clock_ms() - t0;
		if (r_ra_ip) break;
		serve(5000);
	}
	blip(4);
	serve(2000);

	for (;;) {
		https_once();
		r_step = "idle (next https in 30 s)";
		serve(30000);
	}
	return 0;
}

int main(void)
{
	static u32 qbuf[8] ALIGNED32;
	s32 q, id;

	memset(f_stack, 0xA5, sizeof f_stack);
	q = os_message_queue_create(qbuf, 8);
	if (q >= 0)
		os_device_register("/dev/rafeas", q);
	id = os_thread_create(feas_thread, NULL, f_stack + sizeof f_stack, sizeof f_stack, FEAS_PRIORITY, 0);
	if (id >= 0)
		os_thread_continue(id);
	os_thread_set_priority(os_get_thread_id(), 0x48);
	if (q < 0)
		for (;;)
			n_sleep(60000);
	for (;;) {
		ipcmessage *m = NULL;
		if (os_message_queue_receive(q, (void *)&m, 0))
			continue;
		os_message_queue_ack(m, m->command == IOS_CLOSE ? 0 : IPC_ENOENT);
	}
	return 0;
}
