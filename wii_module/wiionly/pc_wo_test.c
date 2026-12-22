/* PC test of the Wii-only core: the same wo_core.c, ra_https.c, json_slim.c,
 * wo_heap.c and rcheevos build the module uses, with Windows sockets, zeroed
 * "game memory" and the Wii's memory budget. Unlock reports are answered
 * locally (never sent). The account comes from the environment (WO_USER,
 * WO_TOKEN, WO_HASH), set by build_pc_wo.py from the PC app's settings. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "wo_core.h"
#include "wo_heap.h"
#include "wo_layout.h"
#include "ra_https.h"

#ifndef RC_INCREMENTAL_UPD   /* (memref.c defines them then) */
volatile uint32_t g_rc_u1_cursor;
volatile int g_rc_u1_active;
#endif

static unsigned char g_area[WO_AREA_SIZE];
static uint32_t g_unlocks;

static uint32_t clock_ms(void) { return (uint32_t)GetTickCount(); }

static uint32_t RC_CCONV read_mem(uint32_t a, uint8_t *b, uint32_t n, rc_client_t *c)
{ (void)a; (void)c; memset(b, 0, n); return n; }

static void on_unlock(uint32_t id, uint32_t pts) { g_unlocks++; printf("UNLOCK %u (%u pts)\n", id, pts); }

static int s_read(void *ctx, unsigned char *b, size_t n)
{ int r = recv(*(SOCKET *)ctx, (char *)b, (int)n, 0); return r > 0 ? r : -1; }
static int s_write(void *ctx, const unsigned char *b, size_t n)
{ int r = send(*(SOCKET *)ctx, (const char *)b, (int)n, 0); return r > 0 ? r : -1; }

/* WO_DUMP=dir: keep each raw reply body (for the ARM emulator test) */
static FILE *g_dump;
static int dump_sink(void *ctx, const char *d, size_t n)
{
	if (g_dump) fwrite(d, 1, n, g_dump);
	return wo_net_sink(ctx, d, n);
}

static void perform(const wo_net_req *q, void *tls)
{
	char host[64], path[128];
	struct addrinfo h, *ai;
	SOCKET s;
	unsigned char seed[32];
	ra_io io;
	ra_https_result res;
	time_t now = time(NULL);
	int r;
	DWORD t0 = GetTickCount();

	if (getenv("WO_SHOW_POST") && !strstr(q->post, "r=login")) {
		char m[600]; const char *t = strstr(q->post, "&t="); size_t i, o = 0;
		for (i = 0; q->post[i] && o < sizeof m - 1; i++) {
			if (t && q->post + i > t + 2 && (o == 0 || m[o-1] != '&') && q->post[i] != '&' && i < (size_t)(t - q->post) + 3 + 64 && !strchr(t + 3, '&') ? 0 : 0) {}
			m[o++] = q->post[i];
		}
		m[o] = 0;
		if (t) { char *mt = strstr(m, "&t="); if (mt) { char *e = strchr(mt + 3, '&'); size_t k; for (k = 3; mt + k < (e ? e : m + o); k++) mt[k] = '*'; } }
		printf("  POST %s\n", m);
	}
	wo_net_begin_body();
	if (strstr(q->post, "r=awardachievement")) {
		const char *fake = "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":0,\"AchievementID\":0,\"AchievementsRemaining\":1}";
		printf("  (unlock report answered locally, not sent)\n");
		wo_net_sink(0, fake, strlen(fake));
		wo_net_finish(200);
		return;
	}
	if (!wo_split_url(q->url, host, sizeof host, path, sizeof path)) { wo_net_finish(-1); return; }
	memset(&h, 0, sizeof h);
	h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, "443", &h, &ai)) { wo_net_finish(-1); return; }
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(s, ai->ai_addr, (int)ai->ai_addrlen)) { closesocket(s); wo_net_finish(-1); return; }
	BCryptGenRandom(NULL, seed, sizeof seed, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	io.read = s_read; io.write = s_write; io.ctx = &s;
	{
		static int n_req;
		const char *dir = getenv("WO_DUMP");
		g_dump = NULL;
		if (dir) {
			char fn[260];
			const char *p = strstr(q->post, "r=");
			char api[24] = "";
			int i = 0;
			if (p) { p += 2; while (p[i] && p[i] != '&' && i < 23) { api[i] = p[i]; i++; } api[i] = 0; }
			snprintf(fn, sizeof fn, "%s/resp_%02d_%s.bin", dir, n_req++, api);
			g_dump = fopen(fn, "wb");
		}
	}
	r = ra_https_post(tls, &io, host, path, wo_core_user_agent(), q->content_type, q->post, seed, sizeof seed,
	                  (uint32_t)(now / 86400 + 719528), (uint32_t)(now % 86400), dump_sink, 0, &res);
	if (g_dump) { fclose(g_dump); g_dump = NULL; }
	closesocket(s);
	wo_net_finish(r == 0 ? res.status : -1);
	{
		char api[24] = "";
		const char *p = strstr(q->post, "r=");
		int i = 0;
		if (p) { p += 2; while (p[i] && p[i] != '&' && i < 23) { api[i] = p[i]; i++; } api[i] = 0; }
		printf("  %-18s -> ret %d http %d body %u kept %u br_err %d %lu ms%s%s\n", api, r, res.status, res.body_bytes,
		       wo_core_status()->last_body_kept, res.br_err, (unsigned long)(GetTickCount() - t0), q->slim ? " (filtered)" : "", res.resumed ? " [resumed]" : "");
	}
}

static void show(const char *when)
{
	const wo_status *st = wo_core_status();
	wo_heap_stats hs;
	uint32_t i;
	wo_heap_get_stats(&hs);
	printf("[%s] step: %s | game %u '%s' | %u/%u achievements, %u/%u pts | frames %u avg %u us max %u us\n"
	       "        requests ok %u fail %u last %s (%d) | heap used %u peak %u of %u, largest free %u, fails %u\n",
	       when, st->step, st->game_id, st->title, st->ach_unlocked, st->ach_total, st->points_unlocked, st->points_total,
	       st->frames, st->frame_us_avg, st->frame_us_max, st->req_ok, st->req_fail, st->last_api, st->last_status,
	       hs.used, hs.peak, hs.size, hs.largest_free, hs.failures);
	printf("        logic streamed %u, left as text %u, skipped (unlocked) %u\n", st->logic_streamed, st->logic_kept, st->logic_skipped);
	if (st->last_error[0]) printf("        last error: %s\n", st->last_error);
	for (i = st->log_count > 4 ? st->log_count - 4 : 0; i < st->log_count; i++)
		printf("        log: %s\n", st->log[i % 4]);
}

int main(int argc, char **argv)
{
	WSADATA w;
	const char *user = getenv("WO_USER"), *token = getenv("WO_TOKEN"), *hash = getenv("WO_HASH");
	unsigned secs = argc > 1 ? (unsigned)atoi(argv[1]) : 130;
	void *tls = g_area;
	DWORD t_end, next_show;
	wo_net_req q;
	setvbuf(stdout, NULL, _IONBF, 0);
	if (!user || !token || !hash) { puts("set WO_USER, WO_TOKEN, WO_HASH"); return 2; }
	if (ra_https_ctx_size() > WO_TLS_SIZE) { printf("TLS state %u > %u\n", ra_https_ctx_size(), WO_TLS_SIZE); return 2; }
	printf("TLS state %u bytes, response buffer %u, heap %u\n", ra_https_ctx_size(), WO_RESP_SIZE, WO_HEAP_SIZE);
	WSAStartup(MAKEWORD(2, 2), &w);
	timeBeginPeriod(1);
	wo_heap_init(g_area + WO_HEAP_OFF, WO_HEAP_SIZE);
	if (!getenv("WO_NOGZ")) ra_https_set_gzip_window(g_area + WO_GZWIN_OFF);
	wo_core_init(read_mem, (char *)g_area + WO_TLS_SIZE, WO_RESP_SIZE, clock_ms);
	wo_core_set_unlock_hook(on_unlock);
	printf("User-Agent: %s\n", wo_core_user_agent());
	wo_core_start(user, token, hash);
	t_end = GetTickCount() + secs * 1000u;
	next_show = GetTickCount() + 10000;
	while ((int)(GetTickCount() - t_end) < 0) {
		wo_core_frame();
		if (wo_net_take(&q)) perform(&q, tls);
		if ((int)(GetTickCount() - next_show) >= 0) { show("status"); next_show += 15000; }
		Sleep(16);
	}
	show("end");
	return 0;
}
