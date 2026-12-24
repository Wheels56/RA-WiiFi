/* net.c: see net.h */
#include <gccore.h>
#include <network.h>
#include <poll.h>
#include <ogc/lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include "net.h"
#include "wo_inflate.h"
#include "ca_list.h"

#define AGENT "RA-WiiFi-Hasher/1.2.3"

/* wait until there's something to read (or, connecting, to write); no answer for 15 s = give up */
#define PATIENCE 15000
static int ready(s32 s, u32 what)
{
	struct pollsd p;
	p.socket = s; p.events = what; p.revents = 0;
	return net_poll(&p, 1, PATIENCE) > 0;
}

/* net_connect alone waits for minutes when nothing answers */
static s32 connect_to(s32 s, struct sockaddr_in *sa)
{
	u32 on = 1, off = 0;
	u64 t0 = gettime();
	s32 r;
	net_ioctl(s, FIONBIO, &on);
	while ((r = net_connect(s, (struct sockaddr *)sa, sizeof *sa)) == -EINPROGRESS || r == -EALREADY || r == -EAGAIN) {
		if (ticks_to_millisecs(gettime() - t0) > PATIENCE) return -ETIMEDOUT;
		usleep(20000);
	}
	if (r == -EISCONN) r = 0;
	net_ioctl(s, FIONBIO, &off);
	return r;
}

static int s_read(void *ctx, unsigned char *buf, size_t len)
{
	s32 n = ready(*(s32 *)ctx, POLLIN) ? net_recv(*(s32 *)ctx, buf, len, 0) : -1;
	return n > 0 ? n : -1;
}

static int s_write(void *ctx, const unsigned char *buf, size_t len)
{
	s32 n = net_send(*(s32 *)ctx, buf, len, 0);
	return n > 0 ? n : -1;
}

void net_urlenc(char *o, const char *s)
{
	static const char hx[] = "0123456789ABCDEF";
	for (; *s; s++) {
		unsigned char ch = (unsigned char)*s;
		if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_' || ch == '.')
			*o++ = (char)ch;
		else { *o++ = '%'; *o++ = hx[ch >> 4]; *o++ = hx[ch & 15]; }
	}
	*o = 0;
}


typedef struct { const char *host; struct in_addr ip; void *tls; } server;
static server g_srv[2];                         /* the site and its picture server: each keeps its TLS session */
static mutex_t g_lock;
static int g_up;
static u32 g_days;

void net_start(void) { LWP_MutexInit(&g_lock, false); }
unsigned net_days(void) { return g_days; }

static int request(const char *host, const char *path, const char *post, ra_sink sink, void *ctx, ra_https_result *res, char *why)
{
	static u64 anchors[RA_ANCHORS_SIZE / 8];
	static unsigned char window[WO_INFLATE_WINDOW];
	unsigned char seed[64];
	struct sockaddr_in sa;
	server *v = 0;
	ra_io io;
	s32 s, r = -1;
	int i;
#ifdef TEST_SERVER                          /* (test/: dorequest.php answered by a program on the PC, except names) */
	const int plain = post && !strstr(post, "r=gameinfolist"), port = plain ? 8099 : 443;
#else
	const int port = 443;
#endif
	time_t now = time(NULL);
	u32 secs = (u32)(now % 86400);
	if (!g_up) {
		for (i = 0; i < 10 && (r = net_init()) == -EAGAIN; i++) usleep(100000);
		if (r < 0) { snprintf(why, NET_WHY, "Wi-Fi failed (%d). Check the Wii's internet settings.", (int)r); return -1; }
		ra_https_set_anchors(ca_list, sizeof ca_list, anchors);
		ra_https_set_gzip_window(window);
		g_up = 1;
	}
	for (i = 0; i < 2 && !v; i++)
		if (!g_srv[i].host || !strcmp(g_srv[i].host, host)) v = &g_srv[i];
	if (!v) return -1;
	if (!v->host) {
		struct hostent *he = net_gethostbyname(host);
		if (!he || he->h_length != 4) { snprintf(why, NET_WHY, "Couldn't look up %.60s.", host); return -1; }
		memcpy(&v->ip, he->h_addr_list[0], 4);
		if (!(v->tls = calloc(1, ra_https_ctx_size()))) { snprintf(why, NET_WHY, "Out of memory."); return -1; }
		v->host = host;
	}
	g_days = (u32)(now / 86400) + 719528u;
	/* random seed: timebase jitter, the clock, and the network timing so far */
	for (i = 0; i < 64; i++) {
		u64 t = gettime();
		seed[i] = (unsigned char)(t ^ (t >> 8) ^ (t >> 17) ^ (u32)now ^ (u32)i * 131u);
		usleep((t & 7) + 1);
	}
	s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s < 0) { snprintf(why, NET_WHY, "Socket error %d.", (int)s); return -1; }
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	sa.sin_addr = v->ip;
#ifdef TEST_SERVER
	if (plain) sa.sin_addr.s_addr = htonl(0x7F000001);
#endif
	if ((r = connect_to(s, &sa)) < 0) {
		snprintf(why, NET_WHY, "Couldn't connect to RetroAchievements (%d).", (int)r);
		net_close(s);
		return -1;
	}
#ifdef TEST_SERVER
	if (plain) {
		static char b[4096];
		int n = snprintf(b, sizeof b, "POST / HTTP/1.0\r\nContent-Length: %d\r\n\r\n%s", (int)strlen(post), post);
		net_send(s, b, n, 0);
		memset(res, 0, sizeof *res);
		res->status = 200;
		while ((n = net_recv(s, b, sizeof b, 0)) > 0) sink(ctx, b, n);   /* (bare JSON) */
		net_close(s);
		return 0;
	}
#endif
	io.read = s_read; io.write = s_write; io.ctx = &s;
	r = ra_https_post(v->tls, &io, host, path, AGENT, "application/x-www-form-urlencoded", post,
	                  seed, sizeof seed, g_days, secs, sink, ctx, res);
	net_close(s);
	if (r < 0) {
		if (g_days < ra_days_from_civil(2026, 1, 1)) snprintf(why, NET_WHY, "The Wii's clock looks wrong. Set the date in Wii Settings.");
		else snprintf(why, NET_WHY, "HTTPS failed (%d, stage %u, BearSSL error %d).", (int)r, (unsigned)res->stage, (int)res->br_err);
		return -1;
	}
	return 0;
}

int net_request(const char *host, const char *path, const char *post, ra_sink sink, void *ctx, ra_https_result *res, char why[NET_WHY])
{
	int r;
	LWP_MutexLock(g_lock);
	why[0] = 0;
	r = request(host, path, post, sink, ctx, res, why);
	LWP_MutexUnlock(g_lock);
	return r;
}
