/* Sign in to RetroAchievements from the Wii: name and password typed on an
 * on-screen keyboard, sent once over HTTPS (BearSSL, the same code the cIOS
 * module uses). Only the token RA returns is saved, never the password:
 * /shared2/rawifi.usr = "user\ntoken\ndays\n" (days = today, for the
 * module's first certificate check). */
#include <gccore.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ra_https.h"
#include "ca_list.h"
#include "login.h"
#include "net.h"
#include "ui.h"
#define printf ui_printf

#define USER_PATH "/shared2/rawifi.usr"
#define CA_PATH   "/shared2/rawifi.ca"

static char g_body[2048];
static unsigned g_blen;

static ra_https_result g_res;

static int sink(void *ctx, const char *data, size_t n)
{
	(void)ctx;
	if (g_blen + n >= sizeof g_body) return 1;
	memcpy(g_body + g_blen, data, n);
	g_blen += n;
	g_body[g_blen] = 0;
	return 0;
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

int hasher_account(char *user, int cap, char *token, int tcap)
{
	static char t[256] __attribute__((aligned(32)));
	s32 fd = ISFS_Open(USER_PATH, ISFS_OPEN_READ), n;
	char *nl, *t2;
	if (fd < 0) return 0;
	n = ISFS_Read(fd, t, sizeof t - 1);
	ISFS_Close(fd);
	if (n <= 0) return 0;
	t[n] = 0;
	if (!(nl = strchr(t, '\n'))) return 0;
	*nl = 0;
	snprintf(user, cap, "%s", t);
	t2 = nl + 1;
	if ((nl = strchr(t2, '\n'))) *nl = 0;
	if (token) snprintf(token, tcap, "%s", t2);
	memset(t, 0, sizeof t);
	return 1;
}

int hasher_signed_in(char *user, int cap) { return hasher_account(user, cap, 0, 0); }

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

/* one POST to retroachievements.org/dorequest.php; the reply lands in g_body */
static int ra_request(const char *post)
{
	char why[NET_WHY];
	g_blen = 0; g_body[0] = 0;
	if (!net_request("retroachievements.org", "/dorequest.php", post, sink, 0, &g_res, why)) return 0;
	printf("  %s\n", why);
	return -1;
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

	if (ui_keyboard("RetroAchievements user name", user, sizeof user, 0) <= 0) return;
	pass[0] = 0;
	if (ui_keyboard("RetroAchievements password (sent once, never saved)", pass, sizeof pass, 1) <= 0) return;
	printf("Signing in as %s...\n\n", user);
	net_urlenc(eu, user);
	net_urlenc(ep, pass);
	snprintf(post, sizeof post, "r=login2&u=%s&p=%s", eu, ep);
	r = ra_request(post);
	memset(post, 0, sizeof post);
	memset(ep, 0, sizeof ep);
	if (r < 0) goto done;
	res = g_res;
	days = net_days();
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
	ui_wait();
}
