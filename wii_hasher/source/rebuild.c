/* rebuild.c: see rebuild.h */
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "md5.h"
#include "net.h"
#include "rebuild.h"

#define PART   (UPD_HI - UPD_LO)
#define FOLDER "rawifi/update"
#define TMD    (UPD_LO + 0x2C0u)                 /* the update partition's title data */
#define TMD_N  0x208u

static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

/* title data -> which version; 0 = it isn't an update partition's */
static int version(const uint8_t *t, update *u)
{
	static const uint8_t kind[6] = { 0, 1, 0, 0, 0, 0 };
	md5_state_t m;
	const char *where;
	if (be32(t) != 0x10001 || memcmp(t + 0x18C, kind, 4) || t[0x191] != 'U' || t[0x192] != 'P') return 0;
	md5_init(&m); md5_append(&m, t, TMD_N); md5_finish(&m, u->key);
	where = t[0x193] == 'E' ? "US" : t[0x193] == 'P' ? "Europe" : t[0x193] == 'J' ? "Japan" : t[0x193] == 'K' ? "Korea" : "other";
	snprintf(u->name, sizeof u->name, "%s %u", where, (unsigned)(t[0x1DC] << 8 | t[0x1DD]));
	return 1;
}

int update_look(image *d, update *u)
{
	uint8_t t[TMD_N], b[32], h[8];
	uint32_t at, i;
	memset(u, 0, sizeof *u);
	if (image_read(d, UPD_LO + 0x2B8, h, 8) || image_read(d, TMD, t, sizeof t)) return -1;
	/* (all of the part has to be inside it: what comes after differs from game to game) */
	u->known = version(t, u) && ((uint64_t)be32(h) << 2) + ((uint64_t)be32(h + 4) << 2) >= PART;
	if (d->wbfs)
		for (i = 0; i <= (UPD_HI - 1) >> d->sec_s; i++) if (i >= d->nblk || !d->wlba[i]) u->missing = 1;
	/* encrypted data is never 32 zeros in a row */
	for (at = 0x200400; !u->missing && at < UPD_HI; at += 0x288000) {
		if (image_read(d, at, b, sizeof b)) return -1;
		for (i = 0; i < sizeof b && !b[i]; i++) ;
		if (i == sizeof b) u->missing = 1;
	}
	return 0;
}

/* ---- where a missing part can come from ---- */
#define LENDERS 48
typedef struct { update u; int saved, bad; game_file g; } lender;
static lender g_l[LENDERS];
static int g_nl, g_now = -1;                     /* g_now: the one that's open or in memory */
static uint8_t *g_mem;
static image g_from;

static int mem_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	if (off < UPD_LO || off + n > UPD_HI) return -1;
	memcpy(buf, (uint8_t *)h + (uint32_t)(off - UPD_LO), n);
	return 0;
}
static int part_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	return off < UPD_LO || off + n > UPD_HI || fseek(h, (long)(off - UPD_LO), SEEK_SET) || fread(buf, 1, n, h) != n ? -1 : 0;
}
static void part_close(void *h) { fclose(h); }

static void put_back(void)
{
	if (g_now >= 0) image_close(&g_from);
	g_now = -1;
}

void lend_none(void)
{
	put_back();
	free(g_mem); g_mem = 0;
	g_nl = 0;
}

int lend_count(void) { return g_nl; }

static int same(const update *a, const update *b) { return a->known && b->known && !memcmp(a->key, b->key, 16); }

static lender *add(const update *u)
{
	int i;
	if (!u->known) return 0;
	for (i = 0; i < g_nl; i++) if (same(&g_l[i].u, u)) return 0;
	if (g_nl == LENDERS) return 0;
	memset(&g_l[g_nl], 0, sizeof g_l[0]);
	g_l[g_nl].u = *u;
	return &g_l[g_nl++];
}

void lend_game(const game_file *g, const update *u)
{
	lender *l = u->missing ? 0 : add(u);
	if (l) l->g = *g;
}

void lend_saved(void)
{
	const char *root;
	int k;
	for (k = 0; (root = drives_save_root(k)); k++) {
		char dir[64];
		struct dirent *e;
		DIR *q;
		snprintf(dir, sizeof dir, "%.30s/" FOLDER, root);
		if (!(q = opendir(dir))) continue;
		while ((e = readdir(q))) {
			char p[252];
			uint8_t t[TMD_N];
			struct stat st;
			update u;
			lender *l;
			FILE *f;
			size_t n = strlen(e->d_name);
			if (n < 5 || n > 100 || strcmp(e->d_name + n - 4, ".bin")) continue;
			snprintf(p, sizeof p, "%s/%.100s", dir, e->d_name);
			if (stat(p, &st) || st.st_size != PART + 16 || !(f = fopen(p, "rb"))) continue;
			memset(&u, 0, sizeof u);
			if (!fseek(f, TMD - UPD_LO, SEEK_SET) && fread(t, 1, sizeof t, f) == sizeof t && (u.known = version(t, &u)) && (l = add(&u))) {
				l->saved = 1;
				strcpy(l->g.path, p);
			}
			fclose(f);
		}
		closedir(q);
	}
}

int lend_fits(int i, const update *u)
{
	if (i < 0 || i >= g_nl || g_l[i].bad) return 0;
	return !u->known ? 1 : same(&g_l[i].u, u) ? 2 : 0;
}

int lend_has(const update *u)
{
	int i;
	for (i = 0; i < g_nl; i++) if (lend_fits(i, u) == 2) return 1;
	return 0;
}

/* a saved part's checksum is its last 16 bytes */
static int part_sum(FILE *f, uint8_t sum[16])
{
	static uint8_t b[0x8000];
	uint32_t at;
	md5_state_t m;
	md5_init(&m);
	if (fseek(f, 0, SEEK_SET)) return -1;
	for (at = 0; at < PART; at += sizeof b) {
		if (fread(b, 1, sizeof b, f) != sizeof b) return -1;
		if (g_mem) memcpy(g_mem + at, b, sizeof b);
		md5_append(&m, b, sizeof b);
	}
	md5_finish(&m, sum);
	return 0;
}

/* open number i, and read its part into memory if there's room: many games can need it */
static int borrow(int i)
{
	lender *l = &g_l[i];
	uint8_t sum[16], was[16];
	uint32_t at;
	FILE *f;
	if (g_now == i) return 0;
	put_back();
	if (!g_mem) g_mem = malloc(PART);
	memset(&g_from, 0, sizeof g_from);
	if (l->saved) {
		if (!(f = fopen(l->g.path, "rb"))) return -1;
		if (part_sum(f, sum) || fread(was, 1, 16, f) != 16 || memcmp(sum, was, 16)) { fclose(f); return -1; }
		g_from.h[0] = f; g_from.nf = 1; g_from.read = part_read; g_from.close = part_close;
	} else {
		if (drives_open(&l->g, &g_from)) { image_close(&g_from); return -1; }
		for (at = 0; g_mem && at < PART; at += 0x8000)
			if (image_read(&g_from, UPD_LO + at, g_mem + at, 0x8000)) { image_close(&g_from); return -1; }
	}
	if (g_mem) {
		image_close(&g_from);
		g_from.h[0] = g_mem; g_from.nf = 1; g_from.read = mem_read;
	}
	g_now = i;
	return 0;
}

int lend_hash(int i, image *d, char out[33], void (*progress)(int))
{
	int r;
	if (borrow(i)) { g_l[i].bad = 1; return -2; }
	d->lend = &g_from;
	r = image_ra_hash(d, out, progress);
	d->lend = 0;
	return r ? -1 : 0;
}

int lend_save(image *disc, const update *u)
{
	static uint8_t b[0x8000];
	const char *root = drives_save_root(0);
	char p[96];
	uint8_t sum[16], now[16];
	uint32_t at;
	md5_state_t m;
	FILE *f;
	int bad = 0;
	if (!root || !u->known || u->missing) return -1;
	snprintf(p, sizeof p, "%.30s/rawifi", root); mkdir(p, 0777);
	snprintf(p, sizeof p, "%.30s/" FOLDER, root); mkdir(p, 0777);
	snprintf(p, sizeof p, "%.30s/" FOLDER "/%s %02x%02x%02x%02x.bin", root, u->name, u->key[0], u->key[1], u->key[2], u->key[3]);
	if (!(f = fopen(p, "wb"))) return -1;
	md5_init(&m);
	for (at = 0; !bad && at < PART; at += sizeof b) {
		bad = image_read(disc, UPD_LO + at, b, sizeof b) || fwrite(b, 1, sizeof b, f) != sizeof b;
		if (!bad) md5_append(&m, b, sizeof b);
	}
	md5_finish(&m, sum);
	if (!bad) bad = fwrite(sum, 1, 16, f) != 16;
	if (fclose(f)) bad = 1;
	if (!bad) {                                      /* is it on the card as it should be? */
		bad = !(f = fopen(p, "rb"));
		if (f) { bad = part_sum(f, now) || memcmp(sum, now, 16); fclose(f); }
	}
	if (bad) remove(p);
	return bad ? -1 : 0;
}

/* ---- RA's list: {"Success":true,"MD5List":{"<hash>":<game>,...}} ---- */
#define KNOWN_MAX 8192
typedef struct { uint8_t h[16]; uint32_t game; } known;
static known *g_k;
static int g_nk;
static struct { uint8_t h[16]; int n; uint32_t game; int num; } g_p;   /* where the parser is */

static int hexv(char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

static int feed(void *ctx, const char *d, size_t len)
{
	(void)ctx;
	for (; len; d++, len--) {
		int v = hexv(*d);
		if (g_p.num) {                           /* after "<32 digits>": the number */
			if (*d >= '0' && *d <= '9') { g_p.game = g_p.game * 10 + (uint32_t)(*d - '0'); continue; }
			if (*d == ':' || *d == ' ' || (*d == '"' && !g_p.game)) continue;
			if (g_p.game && g_nk < KNOWN_MAX) { memcpy(g_k[g_nk].h, g_p.h, 16); g_k[g_nk++].game = g_p.game; }
			memset(&g_p, 0, sizeof g_p);
			continue;
		}
		if (*d == '"') { if (g_p.n == 32) { g_p.num = 1; g_p.game = 0; } else g_p.n = 0; }
		else if (v < 0 || g_p.n >= 32) g_p.n = 99;
		else { g_p.h[g_p.n / 2] = (uint8_t)(g_p.h[g_p.n / 2] << 4 | v); g_p.n++; }
	}
	return 0;
}

int known_load(char *why)
{
	ra_https_result res;
	if (g_nk) return 0;
	if (!g_k && !(g_k = malloc(KNOWN_MAX * sizeof *g_k))) { snprintf(why, NET_WHY, "Out of memory."); return -1; }
	memset(&g_p, 0, sizeof g_p);
	if (net_request("retroachievements.org", "/dorequest.php", "r=hashlibrary&c=19", feed, 0, &res, why)) { g_nk = 0; return -1; }
	if (res.status != 200 || g_nk < 100) {           /* (there are about 2,000) */
		snprintf(why, NET_WHY, "RetroAchievements answered with an error (HTTP %d).", (int)res.status);
		g_nk = 0;
		return -1;
	}
	return 0;
}

long known_game(const char *hash)
{
	uint8_t h[16];
	int i;
	for (i = 0; i < 16; i++) {
		int a = hexv(hash[i * 2]), b = a < 0 ? -1 : hexv(hash[i * 2 + 1]);
		if (b < 0) return 0;
		h[i] = (uint8_t)(a << 4 | b);
	}
	for (i = 0; i < g_nk; i++) if (!memcmp(g_k[i].h, h, 16)) return (long)g_k[i].game;
	return 0;
}
