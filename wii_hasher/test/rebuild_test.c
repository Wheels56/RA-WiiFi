/* Checks rebuild.c with real games on a PC (rebuild_test.py runs it):
 *   rebuild_test LIST.json CARD_FOLDER COPY LENDER...   (all .wbfs)
 * Prints what the copy misses, then the hash with each lender's part, lent straight from
 * the game and from a part saved on the "card". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/net.h"
#include "../source/rebuild.h"
static const char *g_list, *g_card;
const char *drives_save_root(int i) { return i ? 0 : g_card; }
static int rd(void *h, uint64_t o, void *b, uint32_t n) { return fseeko(h, (off_t)o, SEEK_SET) || fread(b, 1, n, h) != n ? -1 : 0; }
static void cl(void *h) { fclose(h); }
int drives_open(const game_file *g, image *d)
{
	memset(d, 0, sizeof *d);
	if (!(d->h[0] = fopen(g->path, "rb"))) return -1;
	d->nf = 1; d->read = rd; d->close = cl;
	return image_open_wbfs(d, 0);
}
int net_request(const char *host, const char *path, const char *post, ra_sink sink, void *ctx, ra_https_result *res, char why[NET_WHY])
{
	char b[1000];
	size_t n, k = 1;
	FILE *f = fopen(g_list, "rb");
	(void)host; (void)path; (void)post;
	if (!f) { snprintf(why, NET_WHY, "no list"); return -1; }
	while ((n = fread(b, 1, k, f)) > 0) { sink(ctx, b, n); k = k * 7 % 997 + 1; }   /* pieces of all sizes */
	fclose(f);
	res->status = 200;
	return 0;
}
static void quiet(int p) { (void)p; }
int main(int c, char **v)
{
	game_file g, l;
	image d, s;
	update u, w;
	char h[33], why[NET_WHY];
	int i, k;
	g_list = v[1]; g_card = v[2];
	memset(&g, 0, sizeof g); strcpy(g.path, v[3]);
	if (known_load(why)) { printf("list: %s\n", why); return 1; }
	if (drives_open(&g, &d) || update_look(&d, &u) || image_ra_hash(&d, h, quiet)) return 2;
	printf("copy missing=%d known=%d name=%s hash=%s listed=%ld\n", u.missing, u.known, u.name, h, known_game(h));
	for (i = 4; i < c; i++) {
		memset(&l, 0, sizeof l); strcpy(l.path, v[i]);
		if (drives_open(&l, &s) || update_look(&s, &w)) return 3;
		lend_none(); lend_game(&l, &w);
		printf("lender missing=%d known=%d name=%s count=%d", w.missing, w.known, w.name, lend_count());
		if (lend_count()) {
			printf(" fits=%d r=%d", lend_fits(0, &u), lend_hash(0, &d, h, quiet));
			printf(" hash=%s listed=%ld", h, known_game(h));
			printf(" save=%d", lend_save(&s, &w));
			lend_none(); lend_saved();              /* (the card keeps the parts of the games before this one) */
			for (k = 0; k < lend_count() && lend_fits(k, &w) != 2; k++) ;
			h[0] = 0;
			printf(" saved=%d r2=%d", lend_count(), k < lend_count() ? lend_hash(k, &d, h, quiet) : -9);
			printf(" hash2=%s has=%d", h, lend_has(&w));
		}
		printf("\n");
		lend_none(); image_close(&s);
	}
	image_close(&d);
	return 0;
}
