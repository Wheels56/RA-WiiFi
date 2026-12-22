/* SD card, USB drive and disc drive (see drives.h). USB drives are only written
 * to through libfat, and only for the code files; NTFS and WBFS are read-only. */
#include <gccore.h>
#include <sdcard/wiisd_io.h>
#include <ogc/usbstorage.h>
#include <ogc/lwp_watchdog.h>
#include <fat.h>
#include <dirent.h>
#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "drives.h"
#include "ntfs_ro.h"
#include "parts.h"

int g_have_sd, g_have_usb;
char g_usb_note[96];

/* ---- the USB drive as bytes ---- */
#ifdef TEST_DRIVE_ON_SD                      /* (test/: Dolphin has no USB drives) */
#define USB_IFACE __io_wiisd
static uint32_t usb_sector(void) { return 512; }
#else
#define USB_IFACE __io_usbstorage
extern u32 __io_usbstorage_sector_size;
static uint32_t usb_sector(void) { return __io_usbstorage_sector_size; }
#endif

#define WIN 0x10000u                         /* reads go through 64 KB windows */
#define NWIN 4                               /* (file table, folders and game data in turn) */
static struct { uint8_t *b; uint64_t at; uint32_t n, used; } g_win[NWIN];
static uint32_t g_win_clock;

static int usb_window(uint64_t at)
{
	uint32_t ss = usb_sector(), n;
	int i, k = 0;
	for (i = 0; i < NWIN; i++) {
		if (g_win[i].n && g_win[i].at == at) { g_win[i].used = ++g_win_clock; return i; }
		if (g_win[i].used < g_win[k].used) k = i;
	}
	if (!g_win[k].b && !(g_win[k].b = memalign(32, WIN))) return -1;
	if (at / ss > 0xFFFFFFFFull - WIN / ss) return -1;       /* (past 2 TB with small sectors) */
	g_win[k].n = 0;
	for (i = 0, n = WIN; i < 3; i++) {
		if (USB_IFACE.readSectors((sec_t)(at / ss), n / ss, g_win[k].b)) break;
		if (i == 1) n = ss;                          /* the end of the drive: just the first sector */
	}
	if (i == 3) return -1;
	g_win[k].at = at; g_win[k].n = n; g_win[k].used = ++g_win_clock;
	return k;
}

static int usb_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	(void)h;
	while (n) {
		uint32_t o = (uint32_t)(off % WIN), k;
		int w = usb_window(off - o);
		if (w < 0) return -1;
		if (o >= g_win[w].n) {                       /* a window cut short at the drive's end */
			uint32_t ss = usb_sector();
			uint8_t *one = memalign(32, ss);
			int ok = one && USB_IFACE.readSectors((sec_t)(off / ss), 1, one);
			o = (uint32_t)(off % ss);
			k = n < ss - o ? n : ss - o;
			if (ok) memcpy(b, one + o, k);
			free(one);
			if (!ok) return -1;
		} else {
			k = n < g_win[w].n - o ? n : g_win[w].n - o;
			memcpy(b, g_win[w].b + o, k);
		}
		b += k; off += k; n -= k;
	}
	return 0;
}

/* ---- volumes ---- */
#define MAX_VOLS 12
typedef struct { int kind; uint64_t start; char root[8]; ntfs_vol nt; } vol;
static vol g_vol[MAX_VOLS];
static int g_nv;

static int part_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	return usb_read(0, ((vol *)h)->start + off, buf, n);
}

int drives_usb(void)
{
	part p[MAX_VOLS];
	int i, n, fat = 0, other = 0, games = 0;
	if (g_have_usb) return 1;
	strcpy(g_usb_note, "none");
	if (!USB_IFACE.startup()) return 0;
	for (i = 0; i < 15 && !USB_IFACE.isInserted(); i++) usleep(200000);   /* up to 3 s to wake up */
	if (i == 15 || usb_sector() < 512 || usb_sector() > 4096) return 0;
	g_have_usb = 1;
	n = parts_find(usb_read, 0, usb_sector(), p, MAX_VOLS);
	for (i = 0; i < n; i++) {
		vol *v = &g_vol[g_nv];
		memset(v, 0, sizeof *v);
		v->kind = p[i].kind; v->start = p[i].start;
		if (v->kind == PART_FAT && fat < 9) {
			char name[8];
			snprintf(name, sizeof name, "usb%d", fat + 1);
			snprintf(v->root, sizeof v->root, "usb%d:", fat + 1);
			if (!fatMount(name, &USB_IFACE, (sec_t)(v->start / usb_sector()), 8, 64)) { other++; continue; }
			fat++;
		} else if (v->kind == PART_NTFS) {
			if (ntfs_mount(&v->nt, usb_read, 0, v->start)) { other++; continue; }
			games++;
		} else if (v->kind == PART_WBFS) {
			games++;
		} else { other++; continue; }
		g_nv++;
	}
	if (fat + games) snprintf(g_usb_note, sizeof g_usb_note, "%d partition%s", fat + games, fat + games == 1 ? "" : "s");
	else strcpy(g_usb_note, "no FAT32, NTFS or WBFS partition");
	if (fat + games && other) snprintf(g_usb_note + strlen(g_usb_note), 40, " (%d other skipped)", other);
	return 1;
}

void drives_start(void)
{
#ifdef TEST_DRIVE_ON_SD
	g_have_sd = 0;
#else
	g_have_sd = fatMountSimple("sd", &__io_wiisd);
#endif
	drives_usb();
}

void drives_stop(void)
{
	int i;
	for (i = 0; i < g_nv; i++) {
		char name[8];
		if (g_vol[i].kind == PART_NTFS) ntfs_unmount(&g_vol[i].nt);
		if (g_vol[i].kind != PART_FAT) continue;
		snprintf(name, sizeof name, "%.4s", g_vol[i].root);
		fatUnmount(name);
	}
	g_nv = 0;
	if (g_have_sd) fatUnmount("sd");
}

const char *drives_save_root(int i)
{
	int k;
	if (g_have_sd && i-- == 0) return "sd:";
	for (k = 0; k < g_nv; k++) {
		char p[40];
		struct stat st;
		if (g_vol[k].kind != PART_FAT) continue;
		snprintf(p, sizeof p, "%s/apps/usbloader_gx", g_vol[k].root);
		if (g_have_sd && stat(p, &st)) continue;
		if (i-- == 0) return g_vol[k].root;
	}
	return 0;
}

/* ---- finding games: /wbfs and one level of folders in it, like USB Loader GX ---- */
static game_file *g_out;
static int g_max, g_n;

static int is_image(const char *n)
{
	size_t L = strlen(n);
	if (n[0] == '.') return 0;
	return L > 5 && (!strcasecmp(n + L - 5, ".wbfs") || !strcasecmp(n + L - 4, ".iso"));
}

static void add_file(int v, int slot, const char *dir, const char *name)
{
	game_file *g = &g_out[g_n];
	if (g_n >= g_max || strlen(dir) + strlen(name) + 2 > sizeof g->path) return;
	g->vol = (short)v; g->slot = (short)slot;
	snprintf(g->path, sizeof g->path, "%s/%.200s", dir, name);
	g_n++;
}

static void scan(const char *dir, int depth)
{
	DIR *dp = opendir(dir);
	struct dirent *de;
	if (!dp) return;
	while ((de = readdir(dp))) {
		char p[300];
		struct stat st;
		if (de->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%.30s/%.255s", dir, de->d_name);
		if (depth && !is_image(de->d_name)) continue;
		if (stat(p, &st)) continue;
		if (!S_ISDIR(st.st_mode)) { if (is_image(de->d_name)) add_file(-1, 0, dir, de->d_name); }
		else if (!depth) {
			DIR *q = opendir(p);
			struct dirent *e;
			if (!q) continue;
			while ((e = readdir(q))) if (is_image(e->d_name)) add_file(-1, 0, p, e->d_name);
			closedir(q);
		}
	}
	closedir(dp);
}

typedef struct { int v; const char *dir; char (*sub)[256]; int nsub, max; } nt_scan;
static void nt_each(void *ctx, const char *name, int is_dir)
{
	nt_scan *s = ctx;
	if (!is_dir) { if (is_image(name)) add_file(s->v, 0, s->dir, name); }
	else if (s->sub && s->nsub < s->max && name[0] != '.' && strlen(name) < 240) strcpy(s->sub[s->nsub++], name);
}

static void scan_ntfs(int v)
{
	nt_scan s = { v, "/wbfs", 0, 0, MAX_FILES };
	int i;
	if (!(s.sub = malloc(MAX_FILES * 256))) return;
	ntfs_list(&g_vol[v].nt, "/wbfs", nt_each, &s);
	for (i = 0; i < s.nsub; i++) {
		char p[262];
		nt_scan t = { v, p, 0, 0, 0 };
		snprintf(p, sizeof p, "/wbfs/%s", s.sub[i]);
		ntfs_list(&g_vol[v].nt, p, nt_each, &t);
	}
	free(s.sub);
}

int drives_games(game_file *out, int max)
{
	int v;
	g_out = out; g_max = max; g_n = 0;
	if (g_have_sd) scan("sd:/wbfs", 0);
	for (v = 0; v < g_nv; v++) {
		if (g_vol[v].kind == PART_FAT) {
			char p[16];
			snprintf(p, sizeof p, "%s/wbfs", g_vol[v].root);
			scan(p, 0);
		} else if (g_vol[v].kind == PART_NTFS) {
			scan_ntfs(v);
		} else {
			static uint8_t used[4096];
			int i, n = parts_wbfs_slots(part_read, &g_vol[v], used, sizeof used);
			for (i = 0; i < n; i++) if (used[i]) add_file(v, i, "WBFS partition", "game");
		}
	}
	return g_n;
}

/* ---- opening one ---- */
static int file_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	return fseeko(h, (off_t)off, SEEK_SET) || fread(buf, 1, n, h) != n ? -1 : 0;
}
static void file_close(void *h) { fclose(h); }
static int nt_read(void *h, uint64_t off, void *buf, uint32_t n) { return ntfs_read(h, off, buf, n); }
static void nt_close(void *h) { ntfs_close(h); free(h); }

static void *open_piece(const game_file *g, const char *path, uint64_t *size)
{
	if (g->vol < 0) {
		struct stat st;
		FILE *f;
		if (stat(path, &st) || !(f = fopen(path, "rb"))) return 0;
		*size = (uint64_t)st.st_size;
		return f;
	} else {
		ntfs_file *f = malloc(sizeof *f);
		if (!f) return 0;
		if (ntfs_open(&g_vol[g->vol].nt, path, f)) { free(f); return 0; }
		*size = ntfs_size(f);
		return f;
	}
}

int drives_open(const game_file *g, image *d)
{
	char p[260];
	size_t L = strlen(g->path);
	uint64_t size;
	int k;
	memset(d, 0, sizeof *d);
	if (g->vol >= 0 && g_vol[g->vol].kind == PART_WBFS) {
		d->h[0] = &g_vol[g->vol]; d->nf = 1; d->read = part_read;
		return image_open_wbfs(d, (uint32_t)g->slot);
	}
	d->read = g->vol < 0 ? file_read : nt_read;
	d->close = g->vol < 0 ? file_close : nt_close;
	if (!(d->h[0] = open_piece(g, g->path, &size))) return -1;
	d->nf = 1;
	if (strcasecmp(g->path + L - 5, ".wbfs")) return 0;
	for (k = 1; k < IMAGE_PIECES; k++) {                 /* .wbf1, .wbf2 ... */
		uint64_t other;
		snprintf(p, sizeof p, "%.*s%d", (int)(L - 1), g->path, k);
		if (!(d->h[k] = open_piece(g, p, &other))) break;
		d->split = size;
		d->nf++;
	}
	return image_open_wbfs(d, 0);
}

/* ---- the disc drive ----
 * Talks to the drive's own registers, which the Homebrew Channel allows
 * (ahb_access in meta.xml): IOS itself only gives apps a few parts of a disc
 * unencrypted, and the hash needs more. Only reads, and the reset and stop
 * commands. */
#define DI ((volatile u32 *)0xCD806000)
#define HW32(a) (*(volatile u32 *)(0xC0000000u | (a)))
#define DWIN 0x10000u
static uint8_t *g_dbuf;
static uint32_t g_dat, g_dn;
char g_disc_note[96];                        /* where the last disc_open stopped, for reports */

static int di_cmd(u32 cmd, u32 a, u32 b, void *dma, u32 n, u32 timeout_ms)
{
	u64 t0 = gettime();
	while (DI[7] & 1) {                                  /* still on the last command: don't touch it */
		if (ticks_to_millisecs(gettime() - t0) > timeout_ms) return -1;
		usleep(100);
	}
	t0 = gettime();
	if (dma) DCInvalidateRange(dma, n);
	DI[0] = 0x54;                                        /* clear what's finished; no interrupts */
	DI[1] = 0;
	DI[2] = cmd; DI[3] = a; DI[4] = b;
	DI[5] = dma ? (u32)dma & 0x1FFFFFFF : 0;
	DI[6] = dma ? n : 0;
	DI[8] = 0;
	DI[7] = dma ? 3 : 1;
	while (DI[7] & 1) {
		if (ticks_to_millisecs(gettime() - t0) > timeout_ms) return -1;
		usleep(100);
	}
	if (dma) DCInvalidateRange(dma, n);
	return DI[0] & 4 ? 1 : 0;                            /* 1 = the drive reports an error */
}

static u32 di_error_in(u32 timeout_ms)
{
	return di_cmd(0xE0000000, 0, 0, 0, 0, timeout_ms) < 0 ? 0xFFFFFFFFu : DI[8];
}
static u32 di_error(void) { return di_error_in(5000); }

static void di_reset(void)
{
	HW32(0x0D8000E0) &= ~0x10u;                          /* spin up after the reset */
	HW32(0x0D800194) &= ~0x400u;
	usleep(1000);
	HW32(0x0D800194) |= 0x400u;
	usleep(100000);
}

static int disc_fail(int r, int step, u32 e, u64 t0)
{
	snprintf(g_disc_note, sizeof g_disc_note, "step %d, %u ms, error %08x, drive %08x %08x %08x", step,
		(unsigned)ticks_to_millisecs(gettime() - t0), (unsigned)e, (unsigned)DI[0], (unsigned)DI[1], (unsigned)DI[7]);
	return r;
}

static int dvd_read(void *h, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	(void)h;
	while (n) {
		uint32_t o = (uint32_t)(off % DWIN), k = DWIN - o, w = (uint32_t)((off - o) >> 2), i;
		if (off >> 34) return -1;
		if (!g_dn || g_dat != w) {
			g_dn = 0;
			for (i = 0; i < 4; i++) {                    /* a scratch can need another try */
				int r = di_cmd(0xA8000000, w, DWIN, g_dbuf, DWIN, 20000);
				if (r < 0) return -1;
				if (!r) break;
				if (di_error() >> 24) return -1;        /* lid opened, disc gone */
			}
			if (i == 4) return -1;
			g_dat = w; g_dn = DWIN;
		}
		if (k > n) k = n;
		memcpy(b, g_dbuf + o, k);
		b += k; off += k; n -= k;
	}
	return 0;
}

int disc_open(image *d)
{
	static u8 id[32] ATTRIBUTE_ALIGN(32);
	u64 t0 = gettime();
	u32 e = 0;
	int r, k;
	memset(d, 0, sizeof *d);
	g_disc_note[0] = 0;
	if (HW32(0x0D800064) != 0xFFFFFFFFu) return -3;
	if (!g_dbuf && !(g_dbuf = memalign(32, DWIN))) return -1;
	g_dn = 0;
	for (k = 0; k < 2; k++) {                            /* a drive that hangs gets one more reset */
		di_reset();
		e = di_error_in(20000);                          /* no answer until the disc has spun up */
		if (e != 0xFFFFFFFFu) break;
	}
	if (k == 2) return disc_fail(-1, 1, e, t0);
	if ((e >> 24) == 1) return disc_fail(-2, 1, e, t0);
	r = di_cmd(0xA8000040, 0, 0x20, id, 0x20, 30000);    /* read the disc's ID: this starts it */
	if (r < 0) return disc_fail(-1, 2, 0, t0);
	if (r) {
		e = di_error();
		k = (e >> 24) == 1 || (e >> 24) == 3 || (e & 0xFFFFFF) == 0x023A00 ? -2 : -4;
		return disc_fail(k, 2, e, t0);
	}
	if (id[0x18] != 0x5D || id[0x19] != 0x1C || id[0x1A] != 0x9E || id[0x1B] != 0xA3) return disc_fail(-5, 3, 0, t0);
	d->nf = 1;
	d->read = dvd_read;
	return 0;
}

void disc_stop(void) { di_cmd(0xE3000000, 0, 0, 0, 0, 5000); }
