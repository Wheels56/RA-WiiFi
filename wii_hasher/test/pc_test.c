/* PC check of the hasher's drive code. pc_test DRIVE.img: lists every game on every
 * partition with its hash. pc_test -r FILE.iso: rcheevos' own hash, to compare with. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "../source/image.h"
#include "../source/ntfs_ro.h"
#include "../source/parts.h"
#include "rc_hash.h"
static uint64_t base;
static int rd(void *h, uint64_t o, void *b, uint32_t n) { return fseeko(h, (off_t)o, SEEK_SET) || fread(b, 1, n, h) != n ? -1 : 0; }
static int rdp(void *h, uint64_t o, void *b, uint32_t n) { return rd(h, base + o, b, n); }
static int rdn(void *h, uint64_t o, void *b, uint32_t n) { return ntfs_read(h, o, b, n); }
static void prog(int p) { (void)p; }
static void show(const char *what, image *d)
{
	char h[33]; uint8_t id[8];
	int r = image_read(d, 0, id, 8) ? -9 : image_ra_hash(d, h, prog);
	if (r) printf("%-40s FAILED %d\n", what, r); else printf("%-40s %.6s %s\n", what, id, h);
}
typedef struct { ntfs_vol *v; const char *dir; } L;
static void each(void *c, const char *n, int dir)
{
	L *l = c; char p[1024]; size_t k; int i;
	snprintf(p, sizeof p, "%s/%s", l->dir, n);
	if (dir) { L m = { l->v, p }; if (strlen(p) < 200) ntfs_list(l->v, p, each, &m); return; }
	k = strlen(p);
	if (k < 5 || (strcasecmp(p + k - 5, ".wbfs") && strcasecmp(p + k - 4, ".iso"))) return;
	{
		image d; static ntfs_file f[10];
		memset(&d, 0, sizeof d);
		if (ntfs_open(l->v, p, &f[0])) { printf("%-40s can't open\n", p); return; }
		d.h[0] = &f[0]; d.nf = 1; d.read = rdn;
		if (!strcasecmp(p + k - 5, ".wbfs")) {
			for (i = 1; i < 10; i++) { char q[1024]; snprintf(q, sizeof q, "%.*s%d", (int)k - 1, p, i); if (ntfs_open(l->v, q, &f[i])) break; d.h[i] = &f[i]; d.nf++; d.split = ntfs_size(&f[0]); }
			if (image_open_wbfs(&d, 0)) { printf("%s bad wbfs\n", p); return; }
		}
		printf("(%u runs, %d pieces) ", f[0].d.n, d.nf);
		show(p, &d); i = d.nf; image_close(&d); while (i--) ntfs_close(&f[i]);
	}
}
int main(int c, char **a)
{
	static part p[16]; int n, i, k; FILE *f; uint32_t ss = c > 2 ? (uint32_t)atoi(a[2]) : 512;
	if (c > 2 && !strcmp(a[1], "-r")) { char h[33]; rc_hash_iterator_t it; rc_hash_initialize_iterator(&it, a[2], 0, 0); puts(rc_hash_generate(h, 19, &it) ? h : "rcheevos: no hash"); return 0; }
	if (!(f = fopen(a[1], "rb"))) return 1;
	n = parts_find(rd, f, ss, p, 16);
	for (i = 0; i < n; i++) {
		static const char *const nm[] = { "?", "FAT", "NTFS", "WBFS", "exFAT", "ext" };
		printf("partition %d: %s at %llu\n", i + 1, nm[p[i].kind], (unsigned long long)p[i].start);
		if (p[i].kind == PART_NTFS) { ntfs_vol v; L l = { &v, "/wbfs" }; if (ntfs_mount(&v, rd, f, p[i].start)) puts("mount failed"); else { if (ntfs_list(&v, "/WBFS", each, &l)) puts("list failed"); ntfs_unmount(&v); } }
		if (p[i].kind == PART_WBFS) { static uint8_t u[4096]; base = p[i].start; k = parts_wbfs_slots(rdp, f, u, 4096); while (k-- > 0) if (u[k]) { image d; memset(&d, 0, sizeof d); d.h[0] = f; d.nf = 1; d.read = rdp; if (image_open_wbfs(&d, k)) puts("bad"); else { char s[20]; sprintf(s, "slot %d", k); show(s, &d); } image_close(&d); } }
	}
	return 0;
}
