/* Sign in to RetroAchievements from the Wii: name and password typed on an
 * on-screen keyboard, sent once over HTTPS (BearSSL, the same code the cIOS
 * module uses). Only the token RA returns is saved, never the password:
 * /shared2/rawifi.usr = "user\ntoken\ndays\n" (days = today, for the
 * module's first certificate check). */
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <errno.h>
#include <unistd.h>
#include "ra_https.h"
#include "ca_list.h"
#include "login.h"

#define USER_PATH "/shared2/rawifi.usr"
#define CA_PATH   "/shared2/rawifi.ca"

u32 hasher_buttons(void);

/* ---- on-screen keyboard: D-pad moves, A types, B deletes, + done, HOME cancels ---- */
static const char *rows[] = {
	"1234567890-=!@#$",
	"qwertyuiop[]%^&*",
	"asdfghjkl;'()_+~",
	"zxcvbnm,./?<>{}|",
	"QWERTYUIOPASDFGH",
	"JKLZXCVBNM:\"`\\ ",
};
#define NROWS 6
#define NCOLS 16

static int osk(const char *prompt, char *out, int cap, int hide)
{
	int r = 0, c = 0, n = (int)strlen(out), i, j;
	for (;;) {
		u32 b;
		printf("\x1b[2J\x1b[2;0H  %s\n\n  > ", prompt);
		for (i = 0; i < n; i++) putchar(hide ? '*' : out[i]);
		printf("_\n\n");
		for (i = 0; i < NROWS; i++) {
			printf("    ");
			for (j = 0; j < NCOLS; j++) {
				char ch = rows[i][j];
				if (i == r && j == c) printf("[%c]", ch == ' ' ? '_' : ch);
				else printf(" %c ", ch == ' ' ? '_' : ch);
			}
			printf("\n");
		}
		printf("\n  D-pad: move   A: type   B: delete   +: done   HOME: cancel\n");
		printf("  ('_' at the end of the last row is a space)\n");
		while (!(b = hasher_buttons())) VIDEO_WaitVSync();
		if (b & WPAD_BUTTON_HOME) return -1;
		if (b & WPAD_BUTTON_PLUS) return n;
		if (b & WPAD_BUTTON_UP) r = (r + NROWS - 1) % NROWS;
		if (b & WPAD_BUTTON_DOWN) r = (r + 1) % NROWS;
		if (b & WPAD_BUTTON_LEFT) c = (c + NCOLS - 1) % NCOLS;
		if (b & WPAD_BUTTON_RIGHT) c = (c + 1) % NCOLS;
		if ((b & WPAD_BUTTON_A) && n < cap - 1) { out[n++] = rows[r][c]; out[n] = 0; }
		if ((b & WPAD_BUTTON_B) && n > 0) out[--n] = 0;
	}
}

/* ---- network ---- */
static int s_read(void *ctx, unsigned char *buf, size_t len)
{
	s32 n = net_recv(*(s32 *)ctx, buf, len, 0);
	return n > 0 ? n : -1;
}

static int s_write(void *ctx, const unsigned char *buf, size_t len)
{
	s32 n = net_send(*(s32 *)ctx, buf, len, 0);
	return n > 0 ? n : -1;
}

static char g_body[2048];
static unsigned g_blen;

static int sink(void *ctx, const char *data, size_t n)
{
	(void)ctx;
	if (g_blen + n >= sizeof g_body) return 1;
	memcpy(g_body + g_blen, data, n);
	g_blen += n;
	g_body[g_blen] = 0;
	return 0;
}

static void urlenc(char *o, const char *s)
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

/* value of "key":"..." in a flat JSON reply */
static int json_str(const char *js, const char *key, char *out, int cap)
{
	char k[40];
	const char *p;
	int n = 0;
	snprintf(k, sizeof k, "\"%s\":\"", key);
	if (!(p = strstr(js, k))) return 0;
	for (p += strlen(k); *p && *p != '"' && n < cap - 1; p++) out[n++] = *p;
	out[n] = 0;
	return n;
}

static s32 save_user(const char *user, const char *token, u32 days)
{
	static char t[256] __attribute__((aligned(32)));
	int len = snprintf(t, sizeof t, "%s\n%s\n%u\n", user, token, (unsigned)days);
	s32 fd, r;
	ISFS_Delete(USER_PATH);
	r = ISFS_CreateFile(USER_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
	if (r < 0) return r;
	if ((fd = ISFS_Open(USER_PATH, ISFS_OPEN_WRITE)) < 0) return fd;
	r = ISFS_Write(fd, t, len);
	ISFS_Close(fd);
	return r == len ? 0 : -1;
}

int hasher_signed_in(char *user, int cap)
{
	static char t[256] __attribute__((aligned(32)));
	s32 fd = ISFS_Open(USER_PATH, ISFS_OPEN_READ), n;
	char *nl;
	if (fd < 0) return 0;
	n = ISFS_Read(fd, t, sizeof t - 1);
	ISFS_Close(fd);
	if (n <= 0) return 0;
	t[n] = 0;
	if (!(nl = strchr(t, '\n'))) return 0;
	*nl = 0;
	snprintf(user, cap, "%s", t);
	return 1;
}

/* The certificate authorities the module trusts (ca_list.h). Written only when it changed. */
int hasher_save_authorities(void)
{
	static u8 t[4096] __attribute__((aligned(32)));
	s32 fd, r;
	if ((fd = ISFS_Open(CA_PATH, ISFS_OPEN_READ)) >= 0) {
		r = ISFS_Read(fd, t, sizeof t);
		ISFS_Close(fd);
		if (r == (s32)sizeof ca_list && !memcmp(t, ca_list, sizeof ca_list)) return 0;
	}
	memcpy(t, ca_list, sizeof ca_list);
	ISFS_Delete(CA_PATH);
	r = ISFS_CreateFile(CA_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
	if (r < 0) return r;
	if ((fd = ISFS_Open(CA_PATH, ISFS_OPEN_WRITE)) < 0) return fd;
	r = ISFS_Write(fd, t, sizeof ca_list);
	ISFS_Close(fd);
	return r == (s32)sizeof ca_list ? 0 : -1;
}

static void *g_tls;
static int g_net_up;
static struct in_addr g_ra_ip;
static u32 g_days;
static ra_https_result g_res;

/* one POST to retroachievements.org/dorequest.php; the reply lands in g_body */
static int ra_request(const char *post)
{
	unsigned char seed[64];
	struct sockaddr_in sa;
	ra_io io;
	s32 s, r = -1;
	int i, tries;
	time_t now = time(NULL);
	u32 secs = (u32)(now % 86400);
	if (!g_net_up) {
		struct hostent *he;
		printf("  Starting Wi-Fi...\n");
		for (tries = 0; tries < 10 && (r = net_init()) == -EAGAIN; tries++) usleep(100000);
		if (r < 0) { printf("  Wi-Fi failed (%d). Check the Wii's internet settings.\n", (int)r); return -1; }
		if (!(he = net_gethostbyname("retroachievements.org")) || he->h_length != 4) {
			printf("  Couldn't look up retroachievements.org.\n");
			return -1;
		}
		memcpy(&g_ra_ip, he->h_addr_list[0], 4);
		g_net_up = 1;
	}
	g_days = (u32)(now / 86400) + 719528u;
	if (g_days < ra_days_from_civil(2026, 1, 1)) printf("  (the Wii's clock looks wrong: the certificate check may fail)\n");
	/* random seed: timebase jitter, the clock, and the network timing so far */
	for (i = 0; i < 64; i++) {
		u64 t = gettime();
		seed[i] = (unsigned char)(t ^ (t >> 8) ^ (t >> 17) ^ (u32)now ^ (u32)i * 131u);
		usleep((t & 7) + 1);
	}
	s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s < 0) { printf("  Socket error %d.\n", (int)s); return -1; }
	memset(&sa, 0, sizeof sa);
	sa.sin_family = AF_INET;
	sa.sin_port = htons(443);
	sa.sin_addr = g_ra_ip;
	if ((r = net_connect(s, (struct sockaddr *)&sa, sizeof sa)) < 0) {
		printf("  Couldn't connect (%d).\n", (int)r);
		net_close(s);
		return -1;
	}
	if (!g_tls) {
		static u64 anchors[RA_ANCHORS_SIZE / 8];
		if (!(g_tls = calloc(1, ra_https_ctx_size()))) { net_close(s); return -1; }
		ra_https_set_anchors(ca_list, sizeof ca_list, anchors);
	}
	io.read = s_read; io.write = s_write; io.ctx = &s;
	g_blen = 0; g_body[0] = 0;
	r = ra_https_post(g_tls, &io, "retroachievements.org", "/dorequest.php", "RA-WiiFi-Hasher/1.2.0",
	                  "application/x-www-form-urlencoded", post, seed, sizeof seed, g_days, secs, sink, 0, &g_res);
	net_close(s);
	if (r < 0) {
		printf("  HTTPS failed (%d, stage %u, BearSSL error %d).\n", (int)r, (unsigned)g_res.stage, (int)g_res.br_err);
		return -1;
	}
	return 0;
}

/* RA game ID for a hash: >0 game, or with RA's flags (+1e9 not listed, +1.1e9 unsupported); 0 unknown, -1 error */
long hasher_gameid(const char *hash)
{
	char post[64], v[16];
	const char *p;
	snprintf(post, sizeof post, "r=gameid&m=%s", hash);
	if (ra_request(post)) return -1;
	if (!(p = strstr(g_body, "\"GameID\":"))) return -1;
	snprintf(v, sizeof v, "%.10s", p + 9);
	return strtol(v, 0, 10);
}

void hasher_login(void)
{
	static char user[64], pass[128], post[640], eu[200], ep[400], token[64];
	ra_https_result res;
	s32 r = -1;
	u32 days;

	if (osk("RetroAchievements user name", user, sizeof user, 0) <= 0) return;
	pass[0] = 0;
	if (osk("RetroAchievements password (sent once, never saved)", pass, sizeof pass, 1) <= 0) return;
	printf("\x1b[2J\x1b[2;0H  Signing in as %s...\n\n", user);
	urlenc(eu, user);
	urlenc(ep, pass);
	snprintf(post, sizeof post, "r=login2&u=%s&p=%s", eu, ep);
	r = ra_request(post);
	memset(post, 0, sizeof post);
	memset(ep, 0, sizeof ep);
	if (r < 0) goto done;
	res = g_res;
	days = g_days;
	if (!strstr(g_body, "\"Success\":true") || !json_str(g_body, "Token", token, sizeof token)) {
		char err[160];
		if (!json_str(g_body, "Error", err, sizeof err)) snprintf(err, sizeof err, "HTTP %d", (int)res.status);
		printf("  Sign-in refused: %s\n", err);
		goto done;
	}
	json_str(g_body, "User", user, sizeof user);          /* RA's spelling of the name */
	r = save_user(user, token, days);
	hasher_save_authorities();                            /* (without it, the module has the built-in one) */
	memset(token, 0, sizeof token);
	if (r) printf("  Signed in, but couldn't save to NAND (%d).\n", (int)r);
	else printf("  Signed in as %s. Saved to NAND (%s).\n", user, USER_PATH);
done:
	memset(pass, 0, sizeof pass);
	memset(g_body, 0, sizeof g_body);
	printf("\n  Press any button.\n");
	while (!hasher_buttons()) VIDEO_WaitVSync();
}
