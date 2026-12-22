/* RA-WiiFi game hasher (Homebrew Channel app).
 *
 * Finds the games on the SD card (sd:/wbfs/ as USB Loader GX keeps them:
 * .wbfs, split .wbf1..., or .iso), works out each one's RetroAchievements hash
 * the way rcheevos does, and saves "ID version hash" lines where the RA-WiiFi
 * cIOS module reads them: /shared2/rawifi.txt on the Wii's NAND (plus a copy at
 * sd:/rawifi/games.txt). Games already in the table are skipped unless you ask
 * for a full rehash. Game files are only read.
 *
 * It also writes RA-WiiFi's Gecko code (wii_popup) for each game in the table to
 * sd:/codes/<ID>.gct (USB Loader GX: Ocarina on, hook type VBI): the frame counter
 * that lets the module check achievements once per game frame, and the on-screen
 * icons (loading, ready, unlocked). RA-WiiFi's own older files are replaced; a
 * .gct that holds other codes is left alone. */
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <fat.h>
#include <dirent.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "md5.h"
#include "login.h"
#include "../../wii_popup/popup_gct.h"   /* the code file, as words (big-endian like the Wii) */

#define NAND_PATH "/shared2/rawifi.txt"
#define SD_DIR    "sd:/rawifi"
#define SD_PATH   "sd:/rawifi/games.txt"
#define MAX_GAMES 512

static void *xfb;
static GXRModeObj *rmode;

typedef struct { char id[7]; unsigned ver; char hash[33]; long ra; } entry;   /* ra: RA game ID with RA's flags, 0 = not checked */
static entry g_tab[MAX_GAMES];
static int g_n;

/* ---- reading a disc image: WBFS (maybe split) or ISO ---- */
typedef struct {
	FILE *f[10];
	int nf;
	uint64_t split;          /* size of each split piece */
	int wbfs;
	uint32_t sec_s;          /* log2 of the WBFS block size */
	uint16_t *wlba;
	uint32_t nblk;
} disc;

static int raw_read(disc *d, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	while (n) {
		int i = d->split ? (int)(off / d->split) : 0;
		uint64_t o = d->split ? off % d->split : off;
		uint32_t k = n;
		if (d->split && o + k > d->split) k = (uint32_t)(d->split - o);
		if (i >= d->nf) return -1;
		if (fseeko(d->f[i], (off_t)o, SEEK_SET)) return -1;
		if (fread(b, 1, k, d->f[i]) != k) return -1;
		b += k; off += k; n -= k;
	}
	return 0;
}

static int disc_read(disc *d, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	if (!d->wbfs) return raw_read(d, off, buf, n);
	while (n) {
		uint64_t bs = 1ull << d->sec_s;
		uint32_t blk = (uint32_t)(off >> d->sec_s), o = (uint32_t)(off & (bs - 1));
		uint32_t k = n, w;
		if (o + k > bs) k = (uint32_t)(bs - o);
		w = blk < d->nblk ? d->wlba[blk] : 0;
		if (w) { if (raw_read(d, ((uint64_t)w << d->sec_s) + o, b, k)) return -1; }
		else memset(b, 0, k);
		b += k; off += k; n -= k;
	}
	return 0;
}

static void disc_close(disc *d)
{
	int i;
	for (i = 0; i < d->nf; i++) fclose(d->f[i]);
	free(d->wlba);
	memset(d, 0, sizeof *d);
}

static int disc_open(disc *d, const char *path)
{
	char p[300];
	size_t L = strlen(path);
	uint8_t h[12];
	memset(d, 0, sizeof *d);
	d->f[0] = fopen(path, "rb");
	if (!d->f[0]) return -1;
	d->nf = 1;
	if (L > 5 && !strcasecmp(path + L - 5, ".wbfs")) {
		struct stat st;
		int k;
		d->wbfs = 1;
		if (stat(path, &st)) return -1;
		d->split = (uint64_t)st.st_size;
		for (k = 1; k < 10; k++) {                /* .wbf1, .wbf2 ... */
			snprintf(p, sizeof p, "%.*s%d", (int)(L - 1), path, k);
			if (!(d->f[k] = fopen(p, "rb"))) break;
			d->nf++;
		}
		if (fread(h, 1, 12, d->f[0]) != 12 || memcmp(h, "WBFS", 4)) return -1;
		d->sec_s = h[9];
		if (d->sec_s < 15 || d->sec_s > 30) return -1;
		d->nblk = (143432u * 2u) >> (d->sec_s - 15);
		d->wlba = malloc(d->nblk * 2);
		if (!d->wlba) return -1;
		if (fseeko(d->f[0], (off_t)(1u << h[8]) + 0x100, SEEK_SET)) return -1;
		if (fread(d->wlba, 2, d->nblk, d->f[0]) != d->nblk) return -1;   /* big-endian = native */
	}
	return 0;
}

static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

/* rcheevos rc_hash_wii_disc, encrypted discs. As there, each partition's data
 * clusters are read at its data offset from the start of the disc (not from
 * the partition): RA's hashes depend on that. */
static int ra_hash(disc *d, char out[33], void (*progress)(int))
{
	static uint8_t buf[0x7C00] __attribute__((aligned(32)));
	uint8_t q[32], dg[16];
	uint32_t parts[64][2], np = 0, j, i, n;
	md5_state_t m;
	if (disc_read(d, 0x61, q, 1)) return -1;
	if (q[0] != 0) return -2;                      /* decrypted image: not handled */
	md5_init(&m);
	if (disc_read(d, 0, buf, 0x80)) return -1;
	md5_append(&m, buf, 0x80);
	if (disc_read(d, 0x4E000, q, 4)) return -1;
	md5_append(&m, q, 4);
	if (disc_read(d, 0x40000, q, 32)) return -1;
	for (j = 0; j < 8; j += 2) {
		uint32_t cnt = be32(q + j * 4);
		uint64_t tab = (uint64_t)be32(q + j * 4 + 4) << 2;
		for (i = 0; i < cnt && np < 64; i++, np++) {
			uint8_t e[8];
			if (disc_read(d, tab + i * 8, e, 8)) return -1;
			parts[np][0] = be32(e); parts[np][1] = be32(e + 4);
		}
	}
	if (!np) return -3;
	for (j = 0; j < np; j++) {
		uint64_t po = (uint64_t)parts[j][0] << 2, doff, dsize;
		uint32_t tsz;
		uint8_t e[8];
		if (parts[j][1] == 1) continue;           /* update partition */
		if (disc_read(d, po + 0x2A4, e, 8)) return -1;
		tsz = be32(e);
		if (tsz > 0x7C00) tsz = 0x7C00;
		if (disc_read(d, po + ((uint64_t)be32(e + 4) << 2), buf, tsz)) return -1;
		md5_append(&m, buf, tsz);
		if (disc_read(d, po + 0x2B8, e, 8)) return -1;
		doff = (uint64_t)be32(e) << 2;
		dsize = (uint64_t)be32(e + 4) << 2;
		n = dsize / 0x8000 > 1024 ? 1024 : (uint32_t)(dsize / 0x8000);
		for (i = 0; i < n; i++) {
			if (disc_read(d, doff + (uint64_t)i * 0x8000 + 0x400, buf, 0x7C00)) return -1;
			md5_append(&m, buf, 0x7C00);
			if ((i & 63) == 0) progress(i * 100 / n);
		}
	}
	md5_finish(&m, dg);
	for (i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", dg[i]);
	return 0;
}

/* ---- the table ---- */
static entry *find(const char *id, unsigned ver)
{
	int i;
	for (i = 0; i < g_n; i++)
		if (!strcmp(g_tab[i].id, id) && g_tab[i].ver == ver) return &g_tab[i];
	return 0;
}

static void parse_table(const char *t)
{
	while (*t && g_n < MAX_GAMES) {
		entry e;
		e.ra = 0;
		if (sscanf(t, "%6s %x %32s %ld", e.id, &e.ver, e.hash, &e.ra) >= 3 && strlen(e.id) == 6 && strlen(e.hash) == 32)
			if (!find(e.id, e.ver)) g_tab[g_n++] = e;
		t = strchr(t, '\n');
		if (!t) break;
		t++;
	}
}

static int table_text(char *out, int cap)
{
	int i, o = 0;
	for (i = 0; i < g_n && o + 64 < cap; i++)
		o += g_tab[i].ra ? sprintf(out + o, "%s %02x %s %ld\n", g_tab[i].id, g_tab[i].ver, g_tab[i].hash, g_tab[i].ra)
		                 : sprintf(out + o, "%s %02x %s\n", g_tab[i].id, g_tab[i].ver, g_tab[i].hash);
	return o;
}

static void load_nand(void)
{
	static char t[MAX_GAMES * 64 + 32] __attribute__((aligned(32)));
	s32 fd = ISFS_Open(NAND_PATH, ISFS_OPEN_READ), n;
	if (fd < 0) return;
	n = ISFS_Read(fd, t, sizeof t - 1);
	ISFS_Close(fd);
	if (n > 0) { t[n] = 0; parse_table(t); }
}

static s32 save_nand(void)
{
	static char t[MAX_GAMES * 64 + 32] __attribute__((aligned(32)));
	int len = table_text(t, sizeof t);
	s32 fd, r;
	ISFS_Delete(NAND_PATH);
	r = ISFS_CreateFile(NAND_PATH, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, ISFS_OPEN_READ);
	if (r < 0) return r;
	fd = ISFS_Open(NAND_PATH, ISFS_OPEN_WRITE);
	if (fd < 0) return fd;
	r = ISFS_Write(fd, t, len);
	ISFS_Close(fd);
	return r == len ? 0 : (r < 0 ? r : -1);
}

/* ---- code files (sd:/codes/<ID>.gct): frame counter + icons ---- */
#define CODES_DIR "sd:/codes"
/* the first version's file: the frame counter alone */
static const u32 g_old_gct[] = {
	0x00D0C0DE, 0x00D0C0DE, 0xC0000000, 0x00000003, 0x3D60C000, 0x818B2FF8,
	0x398C0001, 0x918B2FF8, 0x4E800020, 0x60000000, 0xF0000000, 0x00000000,
};

/* Is this file only RA-WiiFi's code (any version)? One C0 code that fills the
 * list, and it's the old counter or has the icons' marker. */
static int is_our_gct(const u32 *w, u32 bytes)
{
	u32 n = bytes / 4, i;
	if (bytes == sizeof g_old_gct && !memcmp(w, g_old_gct, bytes)) return 1;
	if (bytes % 8 || n < 8 || w[0] != 0x00D0C0DE || w[1] != 0x00D0C0DE || w[2] != 0xC0000000) return 0;
	if (w[3] != (n - 6) / 2 || w[n - 2] != 0xF0000000 || w[n - 1] != 0) return 0;
	for (i = 4; i + 1 < n - 2; i++)
		if (w[i] == 0x52415769 && w[i + 1] == 0x69506F70) return 1;   /* "RAWiiPop" */
	return 0;
}

/* 0 written, 1 already there, 2 kept (other codes in it), -1 error */
static int write_code_file(const char *id)
{
	static u32 old[0xD58 / 4 + 1];         /* (the loader's space for codes, and a bit) */
	char path[32];
	FILE *f;
	size_t n;
	snprintf(path, sizeof path, CODES_DIR "/%s.gct", id);
	if ((f = fopen(path, "rb"))) {
		n = fread(old, 1, sizeof old, f);
		fclose(f);
		if (n == sizeof popup_gct && !memcmp(old, popup_gct, n)) return 1;
		if (n > 0 && !is_our_gct(old, n)) return 2;   /* someone's own codes: not ours to replace */
	}
	mkdir(CODES_DIR, 0777);
	if (!(f = fopen(path, "wb"))) return -1;
	n = fwrite(popup_gct, 1, sizeof popup_gct, f);
	if (fclose(f)) return -1;
	return n == sizeof popup_gct ? 0 : -1;
}

static void write_code_files(void)
{
	int i, made = 0, had = 0, kept = 0, bad = 0;
	for (i = 0; i < g_n; i++) {
		int r = write_code_file(g_tab[i].id);
		if (r == 0) made++;
		else if (r == 1) had++;
		else if (r == 2) { kept++; printf("  %s.gct has other codes: left as it is (no icons; hardcore stays off).\n", g_tab[i].id); }
		else bad++;
	}
	printf("  Frame-lock and icon codes in %s: %d written, %d already there", CODES_DIR, made, had);
	if (kept) printf(", %d left alone", kept);
	if (bad) printf(", %d couldn't be written", bad);
	printf(".\n  (USB Loader GX: turn Ocarina on, hook type VBI.)\n");
}

static void save_sd(void)
{
	static char t[MAX_GAMES * 64 + 32];
	FILE *f;
	mkdir(SD_DIR, 0777);
	if (!(f = fopen(SD_PATH, "wb"))) return;
	fwrite(t, 1, table_text(t, sizeof t), f);
	fclose(f);
}

/* ---- screen and buttons ---- */
static void progress(int pct) { printf("\r      %3d%%", pct); fflush(stdout); }

u32 hasher_buttons(void)
{
	u32 w, g;
	WPAD_ScanPads();
	PAD_ScanPads();
	w = WPAD_ButtonsDown(0);
	g = PAD_ButtonsDown(0);
	if (g & PAD_BUTTON_A) w |= WPAD_BUTTON_A;
	if (g & PAD_BUTTON_START) w |= WPAD_BUTTON_HOME;
	if (g & PAD_TRIGGER_Z) w |= WPAD_BUTTON_PLUS;
	if (g & PAD_BUTTON_B) w |= WPAD_BUTTON_B;
	if (g & PAD_BUTTON_Y) w |= WPAD_BUTTON_1;
	if (g & PAD_BUTTON_X) w |= WPAD_BUTTON_2;
	if (g & PAD_BUTTON_UP) w |= WPAD_BUTTON_UP;
	if (g & PAD_BUTTON_DOWN) w |= WPAD_BUTTON_DOWN;
	if (g & PAD_BUTTON_LEFT) w |= WPAD_BUTTON_LEFT;
	if (g & PAD_BUTTON_RIGHT) w |= WPAD_BUTTON_RIGHT;
	return w;
}

static u32 wait_button(void)
{
	u32 b;
	while (!(b = hasher_buttons())) VIDEO_WaitVSync();
	return b;
}

/* list of game image paths under sd:/wbfs (one level of folders, as USB Loader GX makes) */
static char g_paths[MAX_GAMES][256];
static int g_np;

static int is_image(const char *n)
{
	size_t L = strlen(n);
	return L > 5 && (!strcasecmp(n + L - 5, ".wbfs") || !strcasecmp(n + L - 4, ".iso"));
}

static void scan(const char *dir, int depth)
{
	DIR *dp = opendir(dir);
	struct dirent *de;
	if (!dp) return;
	while ((de = readdir(dp)) && g_np < MAX_GAMES) {
		char p[256];
		struct stat st;
		if (de->d_name[0] == '.') continue;
		snprintf(p, sizeof p, "%s/%s", dir, de->d_name);
		if (stat(p, &st)) continue;
		if (S_ISDIR(st.st_mode)) { if (depth == 0) scan(p, 1); }
		else if (is_image(de->d_name)) strcpy(g_paths[g_np++], p);
	}
	closedir(dp);
}

static void hash_games(int rehash);

static const char *ra_status(long ra, long *game)
{
	*game = ra >= 1100000000L ? ra - 1100000000L : ra >= 1000000000L ? ra - 1000000000L : ra;
	if (ra < 0) return "couldn't check";
	if (ra == 0) return "not on RA";
	if (ra >= 1100000000L) return "NO achievements for this version, RA game";
	if (ra >= 1000000000L) return "hash NOT listed on RA, probably game";
	return "supported, RA game";
}

static void check_games(void)
{
	int i, ok = 0;
	printf("\x1b[2J\x1b[2;0H  Checking %d games with RetroAchievements...\n\n", g_n);
	for (i = 0; i < g_n; i++) {
		long game;
		const char *st;
		g_tab[i].ra = hasher_gameid(g_tab[i].hash);
		st = ra_status(g_tab[i].ra, &game);
		if (g_tab[i].ra > 0 && g_tab[i].ra < 1000000000L) ok++;
		printf("  %s v%u  %s", g_tab[i].id, g_tab[i].ver, st);
		if (game > 0) printf(" %ld", game);
		printf("\n");
		if (g_tab[i].ra < 0) break;            /* network trouble: stop here */
	}
	printf("\n  %d of %d have achievements on RA.\n", ok, g_n);
	save_sd();
	if (save_nand()) printf("  (couldn't update the NAND table)\n");
	printf("\n  Press any button.\n");
	wait_button();
}

int main(int argc, char **argv)
{
	(void)argc; (void)argv;
	VIDEO_Init();
	WPAD_Init();
	PAD_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	xfb = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
	console_init(xfb, 20, 20, rmode->fbWidth, rmode->xfbHeight, rmode->fbWidth * VI_DISPLAY_PIX_SZ);
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb);
	VIDEO_SetBlack(FALSE);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();

	printf("\x1b[2;0H");
	printf("  RA-WiiFi game hasher\n\n");
	if (!fatInitDefault()) {
		printf("  Can't open the SD card. Press any button to exit.\n");
		wait_button();
		return 0;
	}
	ISFS_Initialize();
	load_nand();
	for (;;) {
		char who[64];
		u32 b;
		printf("\x1b[2J\x1b[2;0H  RA-WiiFi game hasher\n\n");
		if (hasher_signed_in(who, sizeof who)) printf("  Signed in as %s.\n", who);
		else printf("  Not signed in yet (press 1).\n");
		printf("  %d games in the table.\n\n", g_n);
		printf("  A: hash new games       +/Z: rehash everything\n");
		printf("  1/Y: sign in to RetroAchievements    2/X: check games with RA\n");
		printf("  HOME/START: exit\n\n");
		b = wait_button();
		if (b & WPAD_BUTTON_HOME) break;
		if (b & WPAD_BUTTON_1) { hasher_login(); continue; }
		if (b & WPAD_BUTTON_2) { check_games(); continue; }
		if (b & (WPAD_BUTTON_A | WPAD_BUTTON_PLUS)) hash_games(!!(b & WPAD_BUTTON_PLUS));
	}
	ISFS_Deinitialize();
	return 0;
}

static void hash_games(int rehash)
{
	int i, added = 0, failed = 0;
	s32 r;
	if (rehash) g_n = 0;
	g_np = 0;
	printf("\x1b[2J\x1b[2;0H");
	scan("sd:/wbfs", 0);
	printf("  %d game files on the SD card.\n\n", g_np);
	for (i = 0; i < g_np; i++) {
		disc d;
		uint8_t hd[8];
		char id[7], h[33];
		const char *name = strrchr(g_paths[i], '/');
		name = name ? name + 1 : g_paths[i];
		if (disc_open(&d, g_paths[i]) || disc_read(&d, 0, hd, 8)) {
			printf("  %-40.40s can't read\n", name);
			disc_close(&d);
			failed++;
			continue;
		}
		memcpy(id, hd, 6); id[6] = 0;
		if (find(id, hd[7])) { disc_close(&d); continue; }
		printf("  %s v%u  %-30.30s\n", id, hd[7], name);
		r = ra_hash(&d, h, progress);
		disc_close(&d);
		if (r) { printf("\r      failed (%d)\n", (int)r); failed++; continue; }
		printf("\r      %s\n", h);
		if (g_n < MAX_GAMES) {
			strcpy(g_tab[g_n].id, id);
			g_tab[g_n].ver = hd[7];
			strcpy(g_tab[g_n].hash, h);
			g_tab[g_n].ra = 0;
			g_n++;
			added++;
		}
	}
	printf("\n  %d added, %d failed, %d in the table%s.\n", added, failed, g_n, rehash ? " (rehashed)" : "");
	save_sd();
	write_code_files();
	if (added || rehash) {
		r = save_nand();
		if (r) printf("  Couldn't save to NAND (%d). The SD copy is at %s.\n", (int)r, SD_PATH);
		else printf("  Saved to NAND (%s) and %s.\n", NAND_PATH, SD_PATH);
	} else {
		printf("  Nothing new: NAND table left as it was.\n");
	}
	printf("\n  Press any button.\n");
	wait_button();
}
