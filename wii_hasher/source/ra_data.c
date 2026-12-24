/* ra_data.c: see ra_data.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "net.h"
#include "ra_data.h"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_THREAD_LOCALS
#define STBI_MAX_DIMENSIONS 1024
#include "../third_party/stb_image.h"

#define SITE  "retroachievements.org"
#define MEDIA "media.retroachievements.org"
#define WARNING_ID 101000000u                  /* RA's "Unknown Emulator" notices, not achievements */
#define WEEK 7u

game *g_games;
int g_ngames, g_score = -1, g_lib = LIB_LOADING;
char g_lib_why[128], g_user[64];
volatile unsigned g_data_v;
static char g_token[64], g_root[8];
static volatile int g_want_lib = 1;
static volatile uint32_t g_sel;

/* ---- JSON as it arrives: only the pieces wanted are kept (Mario Kart Wii's reply is 4.4 MB) ---- */
#define DEPTH 8
typedef struct json {
	void (*val)(struct json *j, const char *key, const char *v);   /* a string, number or word; key "" in arrays */
	void (*end)(struct json *j);                                  /* an object closed (depth: still inside it) */
	void *ctx;
	int depth, n, instr, esc, uni, isval;
	unsigned code, high;
	char arr[DEPTH + 1], key[DEPTH + 1][20], v[512];
} json;

static void put(json *j, unsigned c)
{
	char *o = j->v + j->n;
	if (j->n > (int)sizeof j->v - 5) return;
	if (c < 0x80) { o[0] = (char)c; j->n++; }
	else if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); j->n += 2; }
	else if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); j->n += 3; }
	else { o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63)); j->n += 4; }
}

static void flush(json *j)
{
	if (!j->isval) return;
	j->v[j->n] = 0;
	if (j->depth <= DEPTH) j->val(j, j->arr[j->depth] ? "" : j->key[j->depth], j->v);
	j->isval = j->n = 0;
}

static int json_feed(void *ctx, const char *d, size_t len)
{
	json *j = (json *)ctx;
	for (; len; d++, len--) {
		char c = *d;
		if (j->instr) {
			if (j->uni) {
				j->code = j->code << 4 | (unsigned)(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
				if (--j->uni) continue;
				if (j->code >= 0xD800 && j->code < 0xDC00) { j->high = j->code; continue; }
				if (j->code >= 0xDC00 && j->code < 0xE000) j->code = 0x10000 + ((j->high - 0xD800) << 10) + (j->code - 0xDC00);
				put(j, j->code);
			} else if (j->esc) {
				j->esc = 0;
				if (c == 'u') { j->uni = 4; j->code = 0; }
				else put(j, c == 'n' || c == 't' || c == 'r' ? ' ' : (unsigned char)c);
			} else if (c == '\\') j->esc = 1;
			else if (c == '"') { j->instr = 0; j->isval = 1; }
			else if (j->n < (int)sizeof j->v - 5) j->v[j->n++] = c;
			continue;
		}
		switch (c) {
		case '"': j->instr = 1; j->n = 0; break;
		case ':':
			j->v[j->n] = 0;
			if (j->depth <= DEPTH) snprintf(j->key[j->depth], sizeof j->key[0], "%.19s", j->v);
			j->isval = j->n = 0;
			break;
		case '{': case '[':
			if (++j->depth <= DEPTH) { j->arr[j->depth] = c == '['; j->key[j->depth][0] = 0; }
			j->n = 0;
			break;
		case '}': case ']':
			flush(j);
			if (c == '}' && j->depth <= DEPTH) j->end(j);
			if (j->depth) j->depth--;
			break;
		case ',': flush(j); break;
		case ' ': case '\n': case '\r': case '\t': break;
		default: if (j->n < 30) j->v[j->n++] = c; j->isval = 1;
		}
	}
	return 0;
}

static void no_end(json *j) { (void)j; }

/* a request to dorequest.php, read by val/end; 0 = done, else why says what went wrong */
static int ask(const char *post, json *j, char why[NET_WHY])
{
	static ra_https_result res;
	if (net_request(SITE, "/dorequest.php", post, json_feed, j, &res, why)) return -1;
	if (res.status == 200 && !j->depth) return 0;
	if (res.status == 401 || res.status == 403) snprintf(why, NET_WHY, "RetroAchievements didn't accept the sign-in. Sign in again (Tools).");
	else snprintf(why, NET_WHY, "RetroAchievements answered with an error (HTTP %d).", (int)res.status);
	return -1;
}

static int post_as_user(char *o, int cap, const char *req, uint32_t id)
{
	char u[200], t[200];
	net_urlenc(u, g_user);
	net_urlenc(t, g_token);
	return snprintf(o, (size_t)cap, "r=%s&u=%s&t=%s", req, u, t) + (id ? snprintf(o + strlen(o), 24, "&g=%u", (unsigned)id) : 0);
}

/* ---- the saved copies: lines of tab-separated text ---- */
static FILE *cache(const char *name, const char *mode)   /* (the folder is made when something is first saved) */
{
	char p[80];
	if (!g_root[0]) return 0;
	if (*mode == 'w') {
		snprintf(p, sizeof p, "%s/rawifi", g_root); mkdir(p, 0777);
		snprintf(p, sizeof p, "%s/rawifi/cache", g_root); mkdir(p, 0777);
	}
	snprintf(p, sizeof p, "%s/rawifi/cache/%s", g_root, name);
	return fopen(p, mode);
}

/* cut the next field off a line */
static char *field(char **p)
{
	char *s = *p, *e = s + strcspn(s, "\t\r\n");
	*p = *e ? e + 1 : e;
	*e = 0;
	return s;
}

static void save_library(void)
{
	FILE *f;
	int i;
	files_lock();
	if ((f = cache("library.txt", "wb"))) {
		fprintf(f, "RAWIFI1\t%s\t%d\n", g_user, g_score);
		for (i = 0; i < g_ngames; i++)
			fprintf(f, "%u\t%d\t%d\t%d\t%s\t%s\t%d\n", (unsigned)g_games[i].id, g_games[i].n, g_games[i].got, g_games[i].hard, g_games[i].icon, g_games[i].title, g_games[i].sys);
		fclose(f);
	}
	files_unlock();
}

static int by_unlocks(const void *a, const void *b)
{
	const game *x = (const game *)a, *y = (const game *)b;
	if (x->sys != y->sys) return y->sys - x->sys;
	return x->got != y->got ? y->got - x->got : strcmp(x->title, y->title);
}

/* new list in: keep what's already loaded for games that were there */
static void take_library(game *n, int count)
{
	int i, k;
	if (count > 1) qsort(n, (size_t)count, sizeof *n, by_unlocks);
	data_lock();
	for (i = 0; i < g_ngames; i++) {
		for (k = 0; k < count && n[k].id != g_games[i].id; k++) ;
		if (k < count && g_games[i].a) {
			n[k].a = g_games[i].a; n[k].text = g_games[i].text; n[k].na = g_games[i].na; n[k].pts = g_games[i].pts;
			n[k].gotpts = g_games[i].gotpts; n[k].when = g_games[i].when; n[k].state = 1;
		} else { free(g_games[i].a); free(g_games[i].text); }
	}
	free(g_games);
	g_games = n; g_ngames = count;
	g_data_v++;
	data_unlock();
}

static void load_library(void)
{
	static char l[256];
	FILE *f;
	game *n = 0;
	int c = 0;
	char *p;
	files_lock();
	if ((f = cache("library.txt", "rb"))) {
		if (fgets(l, sizeof l, f) && (p = l, !strcmp(field(&p), "RAWIFI1")) && !strcmp(field(&p), g_user)) {
			if (*p >= '0' && *p <= '9') g_score = atoi(p);
			while (fgets(l, sizeof l, f)) {
				game *m = (game *)realloc(n, (size_t)(c + 1) * sizeof *n), *g;
				if (!m) break;
				n = m; g = &n[c]; p = l;
				memset(g, 0, sizeof *g);
				g->id = (uint32_t)strtoul(field(&p), 0, 10); g->n = atoi(field(&p)); g->got = atoi(field(&p)); g->hard = atoi(field(&p));
				snprintf(g->icon, sizeof g->icon, "%.23s", field(&p));
				snprintf(g->title, sizeof g->title, "%.95s", field(&p));
				g->sys = atoi(field(&p)) == GAMECUBE ? GAMECUBE : WII;   /* (saved by 1.3.0: only Wii games) */
				if (g->id && g->title[0]) c++;
			}
		}
		fclose(f);
	}
	files_unlock();
	if (c) { take_library(n, c); g_lib = LIB_OK; }
	else free(n);
}

/* a list being built: records plus their text */
typedef struct { ach *a; int na, ca; char *t; int nt, ct, bad; ach now; int flags, tt, td; } build;

static int keep(build *b, const char *s)
{
	int n = (int)strlen(s) + 1, at = b->nt;
	if (b->nt + n > b->ct) {
		int c = b->ct ? b->ct * 2 : 16384;
		char *t = (char *)realloc(b->t, (size_t)c);
		if (!t) { b->bad = 1; return 0; }
		b->t = t; b->ct = c;
	}
	memcpy(b->t + at, s, (size_t)n);
	for (; b->t[b->nt]; b->nt++) if ((unsigned char)b->t[b->nt] < 32) b->t[b->nt] = ' ';
	b->nt++;
	return at;
}

static void add(build *b)
{
	if (b->na == b->ca) {
		int c = b->ca ? b->ca * 2 : 128;
		ach *a = (ach *)realloc(b->a, (size_t)c * sizeof *a);
		if (!a) { b->bad = 1; return; }
		b->a = a; b->ca = c;
	}
	b->now.title = (const char *)0 + b->tt;         /* (places in the text until it stops moving) */
	b->now.desc = (const char *)0 + b->td;
	b->a[b->na++] = b->now;
}

/* the finished list goes to the game */
static void give(uint32_t id, build *b, uint32_t when)
{
	int i, pts = 0, got = 0;
	for (i = 0; i < b->na; i++) {
		b->a[i].title = b->t + (b->a[i].title - (const char *)0);
		b->a[i].desc = b->t + (b->a[i].desc - (const char *)0);
		pts += b->a[i].pts;
		if (b->a[i].got) got += b->a[i].pts;
	}
	data_lock();
	for (i = 0; i < g_ngames && g_games[i].id != id; i++) ;
	if (i < g_ngames && !b->bad) {
		game *g = &g_games[i];
		free(g->a); free(g->text);
		g->a = b->a; g->text = b->t; g->na = b->na; g->pts = pts; g->gotpts = got; g->when = when; g->state = 1;
	} else { free(b->a); free(b->t); }
	g_data_v++;
	data_unlock();
}

static void save_game(const game *g)              /* (only this thread changes the lists) */
{
	char name[32];
	FILE *f;
	int i;
	snprintf(name, sizeof name, "game_%u.txt", (unsigned)g->id);
	files_lock();
	if ((f = cache(name, "wb"))) {
		fprintf(f, "RAWIFI1\t%s\t%u\n", g_user, (unsigned)g->when);
		for (i = 0; i < g->na; i++) {
			const ach *a = &g->a[i];
			fprintf(f, "%u\t%s\t%u\t%u\t%u\t%u\t%u\t%s\t%s\n", (unsigned)a->id, a->badge, a->pts, a->rarity, a->type, a->got, a->hard, a->title, a->desc);
		}
		fclose(f);
	}
	files_unlock();
}

static void load_game(uint32_t id)
{
	static char l[1200];
	static build b;
	char name[32], *p;
	uint32_t when = 0;
	int same = 0;
	FILE *f;
	memset(&b, 0, sizeof b);
	snprintf(name, sizeof name, "game_%u.txt", (unsigned)id);
	files_lock();
	if ((f = cache(name, "rb"))) {
		if (fgets(l, sizeof l, f) && (p = l, !strcmp(field(&p), "RAWIFI1"))) {
			same = !strcmp(field(&p), g_user);
			when = (uint32_t)strtoul(field(&p), 0, 10);
			while (fgets(l, sizeof l, f)) {
				p = l;
				memset(&b.now, 0, sizeof b.now);
				b.now.id = (uint32_t)strtoul(field(&p), 0, 10);
				snprintf(b.now.badge, sizeof b.now.badge, "%.11s", field(&p));
				b.now.pts = (uint16_t)atoi(field(&p)); b.now.rarity = (uint8_t)atoi(field(&p)); b.now.type = (uint8_t)atoi(field(&p));
				b.now.got = (uint8_t)atoi(field(&p)); b.now.hard = (uint8_t)atoi(field(&p));
				if (!same) b.now.got = b.now.hard = 0;       /* (someone else's unlocks) */
				b.tt = keep(&b, field(&p)); b.td = keep(&b, field(&p));
				if (b.now.id) add(&b);
			}
		}
		fclose(f);
	}
	files_unlock();
	if (b.na) give(id, &b, when);
	else { free(b.a); free(b.t); }
}

/* ---- what RA says ---- */
typedef struct { game *g; int n, sys; uint32_t now; } lib;

static void lib_val(json *j, const char *key, const char *v)
{
	lib *l = (lib *)j->ctx;
	uint32_t id = j->depth == 3 ? (uint32_t)strtoul(j->key[2], 0, 10) : 0;
	game *m;
	int hard = !strcmp(key, "UnlockedHardcore");
	if (!id) return;
	if (!strcmp(key, "Achievements")) { l->now = (uint32_t)atoi(v); return; }
	if ((!hard && strcmp(key, "Unlocked")) || atoi(v) <= 0) return;
	if (!l->n || l->g[l->n - 1].id != id) {
		if (!(m = (game *)realloc(l->g, (size_t)(l->n + 1) * sizeof *m))) return;
		l->g = m;
		memset(&m[l->n], 0, sizeof *m);
		m[l->n].id = id; m[l->n].sys = l->sys; m[l->n].n = (int)l->now;
		l->n++;
	}
	m = &l->g[l->n - 1];
	if (hard) m->hard = atoi(v);
	if (atoi(v) > m->got) m->got = atoi(v);
}

typedef struct { lib *l; uint32_t id; char title[96], icon[24]; } names;
static void name_val(json *j, const char *key, const char *v)
{
	names *n = (names *)j->ctx;
	if (!strcmp(key, "ID")) n->id = (uint32_t)strtoul(v, 0, 10);
	else if (!strcmp(key, "Title")) snprintf(n->title, sizeof n->title, "%.95s", v);
	else if (!strcmp(key, "ImageIcon")) snprintf(n->icon, sizeof n->icon, "%.23s", v);
}
static void name_end(json *j)
{
	names *n = (names *)j->ctx;
	int i;
	for (i = 0; i < n->l->n; i++)
		if (n->id && n->l->g[i].id == n->id) { strcpy(n->l->g[i].title, n->title); strcpy(n->l->g[i].icon, n->icon); }
	n->id = 0; n->title[0] = n->icon[0] = 0;
}

typedef struct { int hard, casual; } score;
static void score_val(json *j, const char *key, const char *v)
{
	score *s = (score *)j->ctx;
	if (j->depth != 1) return;
	if (!strcmp(key, "Score")) s->hard = atoi(v);
	else if (!strcmp(key, "SoftcoreScore")) s->casual = atoi(v);
}

static void fetch_library(void)
{
	static json j;
	static char post[1400];
	char why[NET_WHY];
	lib l;
	names nm;
	score s = { -1, 0 };
	int i, k, bad = 0;
	memset(&l, 0, sizeof l);
	for (i = 0; !bad && i < 1 + GAMECUBE_TAB; i++) {
		memset(&j, 0, sizeof j);
		j.val = lib_val; j.end = no_end; j.ctx = &l;
		l.sys = i ? GAMECUBE : WII;
		post_as_user(post, sizeof post, i ? "allprogress&c=16" : "allprogress&c=19", 0);
		bad = ask(post, &j, why);
	}
	memset(post, 0, sizeof post);
	for (i = 0; !bad && i < l.n; i = k) {                    /* names, 100 games at a time */
		int o = snprintf(post, sizeof post, "r=gameinfolist&g=");
		for (k = i; k < l.n && k < i + 100; k++) o += snprintf(post + o, sizeof post - (size_t)o, "%s%u", k > i ? "," : "", (unsigned)l.g[k].id);
		memset(&j, 0, sizeof j); memset(&nm, 0, sizeof nm);
		nm.l = &l;
		j.val = name_val; j.end = name_end; j.ctx = &nm;
		bad = ask(post, &j, why);
	}
	if (bad) {
		free(l.g);
		data_lock();
		snprintf(g_lib_why, sizeof g_lib_why, "%s", why);
		g_lib = LIB_ERROR;
		g_data_v++;
		data_unlock();
		return;
	}
	for (i = 0; i < l.n; i++) if (!l.g[i].title[0]) snprintf(l.g[i].title, sizeof l.g[i].title, "Game %u", (unsigned)l.g[i].id);
	take_library(l.g, l.n);
	g_lib = LIB_OK;
	g_data_v++;
	memset(&j, 0, sizeof j);                                 /* the profile's total; the games don't need it */
	j.val = score_val; j.end = no_end; j.ctx = &s;
	post_as_user(post, sizeof post, "login2", 0);
	if (!ask(post, &j, why) && s.hard >= 0) { g_score = s.hard + s.casual; g_data_v++; }
	memset(post, 0, sizeof post);
	save_library();
}

static void ach_val(json *j, const char *key, const char *v)
{
	build *b = (build *)j->ctx;
	ach *a = &b->now;
	if (j->depth != 4 || strcmp(j->key[2], "Achievements")) return;
	if (!strcmp(key, "ID")) a->id = (uint32_t)strtoul(v, 0, 10);
	else if (!strcmp(key, "Title")) b->tt = keep(b, v);
	else if (!strcmp(key, "Description")) b->td = keep(b, v);
	else if (!strcmp(key, "Points")) a->pts = (uint16_t)atoi(v);
	else if (!strcmp(key, "BadgeName")) snprintf(a->badge, sizeof a->badge, "%.11s", v);
	else if (!strcmp(key, "Flags")) b->flags = atoi(v);
	else if (!strcmp(key, "Type")) a->type = (uint8_t)(!strcmp(v, "progression") ? 'p' : !strcmp(v, "win_condition") ? 'w' : !strcmp(v, "missable") ? 'm' : 0);
	else if (!strcmp(key, "Rarity")) a->rarity = (uint8_t)(atof(v) + 0.5);
}
static void ach_end(json *j)
{
	build *b = (build *)j->ctx;
	if (j->depth != 4 || strcmp(j->key[2], "Achievements")) return;
	if (b->flags == 3 && b->now.id && b->now.id < WARNING_ID) add(b);
	memset(&b->now, 0, sizeof b->now);
	b->flags = 0;
}

static int fetch_game(uint32_t id, char *why)
{
	static json j;
	static build b;
	static char post[480];
	int r;
	memset(&b, 0, sizeof b); memset(&j, 0, sizeof j);
	b.nt = 0; keep(&b, "");
	j.val = ach_val; j.end = ach_end; j.ctx = &b;
	post_as_user(post, sizeof post, "patch", id);
	r = ask(post, &j, why);
	memset(post, 0, sizeof post);
	if (r || b.bad || !b.na) { free(b.a); free(b.t); return -1; }
	give(id, &b, data_today());
	return 0;
}

typedef struct { uint32_t *id; int n; } ids;
static void id_val(json *j, const char *key, const char *v)
{
	ids *u = (ids *)j->ctx;
	uint32_t *m;
	(void)key;
	if (j->depth != 2 || strcmp(j->key[1], "UserUnlocks")) return;
	if (!(u->n & 63)) { if (!(m = (uint32_t *)realloc(u->id, (size_t)(u->n + 64) * 4))) return; u->id = m; }
	u->id[u->n++] = (uint32_t)strtoul(v, 0, 10);
}

/* which achievements are unlocked (hardcore ones only when RA counts any) */
static int fetch_unlocks(game *g, char *why)
{
	static json j;
	static char post[480];
	ids u[2];
	int h, i, k, r = 0;
	memset(u, 0, sizeof u);
	for (h = 0; !r && h <= (g->hard > 0); h++) {
		memset(&j, 0, sizeof j);
		j.val = id_val; j.end = no_end; j.ctx = &u[h];
		post_as_user(post, sizeof post, h ? "unlocks&h=1" : "unlocks&h=0", g->id);
		r = ask(post, &j, why);
		memset(post, 0, sizeof post);
	}
	if (!r) {
		data_lock();
		g->gotpts = 0;
		for (i = 0; i < g->na; i++) {
			ach *a = &g->a[i];
			a->got = a->hard = 0;
			for (k = 0; k < u[1].n; k++) if (u[1].id[k] == a->id) a->got = a->hard = 1;
			for (k = 0; k < u[0].n; k++) if (u[0].id[k] == a->id) a->got = 1;
			if (a->got) g->gotpts += a->pts;
		}
		g_data_v++;
		data_unlock();
		save_game(g);
	}
	free(u[0].id); free(u[1].id);
	return r;
}

/* ---- pictures ----
 * Saved 64x64 in one file: a card can use 64 KB for every small file, however small.
 * pictures.dat holds up to SAVED of them (16 MB), pictures.txt their names, one 24-byte
 * line each; once it's full, new ones replace the oldest. */
#ifndef SAVED
#define SAVED 2000
#endif
#define LINE  24
#define PIXELS (IMG * IMG * 2)
static char g_saved[SAVED + 1][LINE];           /* [0]: "RAWIFI1 next" */
static int g_nsaved = -1, g_next;               /* -1 = not read yet */

static void saved_names(void)
{
	FILE *f;
	g_nsaved = g_next = 0;
	if (!(f = cache("pictures.txt", "rb"))) return;
	g_nsaved = (int)fread(g_saved, LINE, SAVED + 1, f) - 1;
	fclose(f);
	if (g_nsaved < 0 || memcmp(g_saved[0], "RAWIFI1 ", 8)) g_nsaved = 0;
	else g_next = atoi(g_saved[0] + 8);
	if (g_next < 0 || g_next > g_nsaved || g_next >= SAVED) g_next = 0;
}

static uint16_t *load_picture(const char *path)
{
	uint16_t *px = 0;
	FILE *f;
	int i;
	files_lock();
	if (g_nsaved < 0) saved_names();
	for (i = 1; i <= g_nsaved && (strncmp(g_saved[i], path, strlen(path)) || g_saved[i][strlen(path)] != ' '); i++) ;
	if (i <= g_nsaved && (f = cache("pictures.dat", "rb"))) {
		if ((px = (uint16_t *)malloc(PIXELS)) && (fseek(f, (long)(i - 1) * PIXELS, SEEK_SET) || fread(px, 1, PIXELS, f) != PIXELS)) { free(px); px = 0; }
		fclose(f);
	}
	files_unlock();
	return px;
}

static void save_picture(const char *path, const uint16_t *px)
{
	FILE *f;
	int ok = 0, at, fresh;
	files_lock();
	if (g_nsaved < 0) saved_names();
	at = g_nsaved < SAVED ? g_nsaved : g_next;
	fresh = !g_nsaved;
	if ((f = cache("pictures.dat", fresh ? "wb" : "r+b"))) {
		ok = !fseek(f, (long)at * PIXELS, SEEK_SET) && fwrite(px, 1, PIXELS, f) == PIXELS;
		if (fclose(f)) ok = 0;
	}
	if (ok && (f = cache("pictures.txt", fresh ? "wb" : "r+b"))) {
		char t[LINE + 1];
		if (g_nsaved < SAVED) g_nsaved++; else g_next = (g_next + 1) % SAVED;
		snprintf(t, sizeof t, "%-23.23s\n", path); memcpy(g_saved[at + 1], t, LINE);
		snprintf(t, sizeof t, "RAWIFI1 %-15d\n", g_next); memcpy(g_saved[0], t, LINE);
		fwrite(g_saved[0], 1, LINE, f);
		fseek(f, (long)(at + 1) * LINE, SEEK_SET);
		fwrite(g_saved[at + 1], 1, LINE, f);
		fclose(f);
	}
	files_unlock();
}

#define PICS 400
enum { PIC_FREE, PIC_WANTED, PIC_NOT_SAVED, PIC_LOADING, PIC_READY, PIC_FAILED };
static struct { char path[24]; volatile int state; unsigned used, order; uint16_t *px; } pic[PICS];
static unsigned g_frame, g_order;

void data_frame(void) { g_frame++; g_order = 0; }

const uint16_t *data_picture(const char *path)
{
	int i, k = -1;
	if (!path[0]) return 0;
	for (i = 0; i < PICS; i++) {
		if (pic[i].state != PIC_FREE && !strcmp(pic[i].path, path)) {
			pic[i].used = g_frame; pic[i].order = g_order++;
			return pic[i].state == PIC_READY ? pic[i].px : 0;
		}
		if (pic[i].state != PIC_LOADING && (k < 0 || (pic[k].state != PIC_FREE && (pic[i].state == PIC_FREE || pic[i].used < pic[k].used)))) k = i;
	}
	if (pic[k].state != PIC_FREE && pic[k].used == g_frame) return 0;
	snprintf(pic[k].path, sizeof pic[k].path, "%.23s", path);
	pic[k].used = g_frame; pic[k].order = g_order++;
	pic[k].state = PIC_WANTED;
	return 0;
}

typedef struct { unsigned char *d; size_t n; } blob;
static int blob_sink(void *ctx, const char *d, size_t n)
{
	blob *b = (blob *)ctx;
	if (b->n + n > 262144) return 1;
	memcpy(b->d + b->n, d, n);
	b->n += n;
	return 0;
}

static uint16_t *decode(const blob *b)
{
	int w, h, c, x, y, i, j;
	unsigned char *p = stbi_load_from_memory(b->d, (int)b->n, &w, &h, &c, 3);
	uint16_t *o = p ? (uint16_t *)malloc(IMG * IMG * 2) : 0;
	for (y = 0; o && y < IMG; y++)
		for (x = 0; x < IMG; x++) {
			unsigned s[3] = { 0, 0, 0 }, n = 0;
			int x0 = x * w / IMG, x1 = (x + 1) * w / IMG, y0 = y * h / IMG, y1 = (y + 1) * h / IMG;
			for (j = y0; j < (y1 > y0 ? y1 : y0 + 1); j++)
				for (i = x0; i < (x1 > x0 ? x1 : x0 + 1); i++, n++)
					for (c = 0; c < 3; c++) s[c] += p[(j * w + i) * 3 + c];
			o[y * IMG + x] = (uint16_t)((s[0] / n) >> 3 << 11 | (s[1] / n) >> 2 << 5 | (s[2] / n) >> 3);
		}
	stbi_image_free(p);
	return o;
}

/* the picture in this state that the screen needs most; it's being loaded from now on */
static int next_picture(int state, char path[24])
{
	int i, k = -1;
	data_lock();
	for (i = 0; i < PICS; i++)
		if (pic[i].state == state && (k < 0 || pic[i].used > pic[k].used || (pic[i].used == pic[k].used && pic[i].order < pic[k].order))) k = i;
	if (k >= 0) { pic[k].state = PIC_LOADING; strcpy(path, pic[k].path); }
	data_unlock();
	return k;
}

static void loaded(int k, uint16_t *px, int otherwise)
{
	data_lock();
	free(pic[k].px);
	pic[k].px = px;
	pic[k].state = px ? PIC_READY : otherwise;
	g_data_v++;
	data_unlock();
}

int data_disk_step(void)
{
	char path[24];
	int k = next_picture(PIC_WANTED, path);
	if (k >= 0) loaded(k, load_picture(path), PIC_NOT_SAVED);
	return k >= 0;
}

static int fetch_picture(void)
{
	static unsigned char buf[262144];
	ra_https_result res;
	char why[NET_WHY], path[24];
	uint16_t *px = 0;
	blob b = { buf, 0 };
	int k = next_picture(PIC_NOT_SAVED, path);
	if (k < 0) return 0;
	if (!net_request(MEDIA, path, 0, blob_sink, &b, &res, why) && res.status == 200 && (px = decode(&b))) save_picture(path, px);
	loaded(k, px, PIC_FAILED);
	return 1;
}

/* ---- the background work ---- */
void data_select(uint32_t id) { g_sel = id; }
void data_refresh(void) { g_want_lib = 1; }

void data_start(const char *root)
{
	snprintf(g_root, sizeof g_root, "%.7s", root ? root : "");
}

static game *to_do(void)
{
	int i;
	game *g = 0;
	for (i = 0; i < g_ngames; i++)
		if ((g_games[i].state == 0 || (g_games[i].state == 1 && !g_games[i].checked)) && (!g || g_games[i].id == g_sel)) g = &g_games[i];
	return g;
}

int data_step(void)
{
	char why[NET_WHY], old[64];
	game *g;
	int i, got, hard;
	if (g_want_lib) {
		g_want_lib = 0;
		strcpy(old, g_user);
		if (!data_account(g_user, sizeof g_user, g_token, sizeof g_token)) {
			take_library(0, 0);
			g_user[0] = 0; g_score = -1; g_lib = LIB_SIGNED_OUT; g_data_v++;
			return 1;
		}
		if (strcmp(old, g_user)) { take_library(0, 0); g_score = -1; g_lib = LIB_LOADING; load_library(); }
		data_lock();
		for (i = 0; i < PICS; i++) if (pic[i].state == PIC_FAILED) pic[i].state = PIC_FREE;
		if (g_lib == LIB_ERROR) g_lib = g_ngames ? LIB_OK : LIB_LOADING;
		g_data_v++;
		data_unlock();
		for (i = 0; i < g_ngames; i++) if (!g_games[i].a) load_game(g_games[i].id);
		fetch_library();
		return 1;
	}
	if (g_lib == LIB_OK && (g = to_do()) && (g->id == g_sel || !fetch_picture())) {
		if (!g->a) load_game(g->id);
		if (!g->a || g->na != g->n || data_today() - g->when > WEEK) {
			if (fetch_game(g->id, why)) { if (!g->a) g->state = -1; g->checked = 1; g_data_v++; return 1; }
			fetch_unlocks(g, why);
		} else {
			for (i = got = hard = 0; i < g->na; i++) { got += g->a[i].got; hard += g->a[i].hard; }
			if (got != g->got || hard != g->hard) fetch_unlocks(g, why);
		}
		g->checked = 1;
		g_data_v++;
		return 1;
	}
	return fetch_picture();
}
