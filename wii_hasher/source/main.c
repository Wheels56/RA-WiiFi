/* RA-WiiFi game hasher (Homebrew Channel app).
 *
 * Finds the games USB Loader GX can start: /wbfs on the SD card and on a USB
 * drive (FAT32 or NTFS; .wbfs, split .wbf1..., or .iso), WBFS partitions, and the
 * disc in the drive. It works out each one's RetroAchievements hash the way
 * rcheevos does, and saves "ID version hash" lines where the RA-WiiFi cIOS module
 * reads them: /shared2/rawifi.txt on the Wii's NAND (plus a copy at
 * /rawifi/games.txt on the SD card). Games already in the table are skipped unless
 * you ask for a full rehash. Game files and discs are only read.
 *
 * It also writes RA-WiiFi's Gecko code (wii_popup) for each game in the table to
 * /codes/<ID>.gct (USB Loader GX: Ocarina on, hook type VBI): the frame counter
 * that lets the module check achievements once per game frame, and the on-screen
 * icons (loading, ready, unlocked). It goes on the SD card, and on the USB drive
 * when USB Loader GX is installed there. RA-WiiFi's own older files are replaced;
 * a .gct that holds other codes is left alone. */
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "drives.h"
#include "login.h"
#include "setup.h"
#include "../../wii_popup/popup_gct.h"   /* the code file, as words (big-endian like the Wii) */

#define NAND_PATH "/shared2/rawifi.txt"
#define MAX_GAMES 512

static void *xfb;
static GXRModeObj *rmode;

typedef struct { char id[7]; unsigned ver; char hash[33]; long ra; } entry;   /* ra: RA game ID with RA's flags, 0 = not checked */
static entry g_tab[MAX_GAMES];
static int g_n;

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

/* ---- code files (/codes/<ID>.gct): frame counter + icons ---- */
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
static int write_code_file(const char *root, const char *id)
{
	static u32 old[0xD58 / 4 + 1];         /* (the loader's space for codes, and a bit) */
	char dir[16], path[32];
	FILE *f;
	size_t n;
	snprintf(dir, sizeof dir, "%.5s/codes", root);
	snprintf(path, sizeof path, "%s/%.6s.gct", dir, id);
	if ((f = fopen(path, "rb"))) {
		n = fread(old, 1, sizeof old, f);
		fclose(f);
		if (n == sizeof popup_gct && !memcmp(old, popup_gct, n)) return 1;
		if (n > 0 && !is_our_gct(old, n)) return 2;   /* someone's own codes: not ours to replace */
	}
	mkdir(dir, 0777);
	if (!(f = fopen(path, "wb"))) return -1;
	n = fwrite(popup_gct, 1, sizeof popup_gct, f);
	if (fclose(f)) return -1;
	return n == sizeof popup_gct ? 0 : -1;
}

static void write_code_files(void)
{
	const char *root;
	int k, i;
	for (k = 0; (root = drives_save_root(k)); k++) {
		int made = 0, had = 0, kept = 0, bad = 0;
		for (i = 0; i < g_n; i++) {
			int r = write_code_file(root, g_tab[i].id);
			if (r == 0) made++;
			else if (r == 1) had++;
			else if (r == 2) { kept++; printf("  %s.gct has other codes: left as it is (no icons; hardcore stays off).\n", g_tab[i].id); }
			else bad++;
		}
		printf("  Codes in %s/codes: %d written, %d already there", root, made, had);
		if (kept) printf(", %d left alone", kept);
		if (bad) printf(", %d couldn't be written", bad);
		printf(".\n");
	}
	if (k) printf("  (USB Loader GX: turn Ocarina on, hook type VBI.)\n");
	else printf("  No SD card or FAT32 drive to put the code files on.\n");
}

/* the copy of the table people can read */
static void save_copy(void)
{
	static char t[MAX_GAMES * 64 + 32];
	const char *root = drives_save_root(0);
	char p[32];
	FILE *f;
	if (!root) return;
	snprintf(p, sizeof p, "%.5s/rawifi", root);
	mkdir(p, 0777);
	snprintf(p, sizeof p, "%.5s/rawifi/games.txt", root);
	if (!(f = fopen(p, "wb"))) return;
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
	if (g & PAD_TRIGGER_L) w |= WPAD_BUTTON_MINUS;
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
#ifdef TEST_DRIVE_ON_SD
	static const u32 press[] = { WPAD_BUTTON_MINUS, 1, WPAD_BUTTON_MINUS, 1, WPAD_BUTTON_A, 1, WPAD_BUTTON_B, 1, WPAD_BUTTON_PLUS, 1 };   /* (test/: no one at the buttons) */
	static u32 k;
	char p[32];
	FILE *f;
	snprintf(p, sizeof p, "usb1:/shot%u.bin", (unsigned)k & 15);
	if ((f = fopen(p, "wb"))) { fwrite(xfb, 1, 640 * 480 * 2, f); fclose(f); }
	if (k < sizeof press / sizeof press[0]) return press[k++];
#endif
	while (!(b = hasher_buttons())) VIDEO_WaitVSync();
	return b;
}

static void hash_disc(void);
static void hash_games(int rehash);

/* get the d2x cIOS Installer ready for the RA-WiiFi cIOS (it does the installing) */
static void setup_cios(void)
{
	const char *root = 0;
	char p[64];
	struct stat st;
	int k, r;
	printf("\x1b[2J\x1b[2;0H  Setting up the d2x cIOS Installer...\n\n");
	if (*(vu16 *)0xCD8005A0 == 0xCAFE) {
		printf("  This is a Wii U. RA-WiiFi hasn't been tested on one, so this stops here.\n\n  Press any button.\n");
		wait_button();
		return;
	}
	for (k = 0; (root = drives_save_root(k)); k++) {
		snprintf(p, sizeof p, "%.8s/apps/d2x-cios-installer/boot.dol", root);
		if (!stat(p, &st)) break;
	}
	if (!root) {
		printf("  The d2x cIOS Installer isn't on the SD card.\n\n");
		printf("  On a PC, unzip d2x-v11-beta3.zip onto the card, then try again:\n");
		printf("  github.com/wiidev/d2x-cios/releases\n\n  Press any button.\n");
		wait_button();
		return;
	}
	r = setup_installer(root);
	if (r >= 0) {
		r = hasher_save_authorities();
		printf("  %s\n\n", r ? "Ready, but the certificate list couldn't be saved to NAND." : "Ready. Nothing is installed yet.");
		printf("  Next, back in the Homebrew Channel:\n");
		printf("  1. If you have no NAND backup, make one with BootMii first.\n");
		printf("  2. Open the d2x cIOS Installer and choose:\n");
		printf("       cIOS      d2x-v11-beta3-ra\n");
		printf("       base      56\n");
		printf("       slot      an EMPTY one, such as 246 (not 248 to 251)\n");
		printf("       revision  65535\n");
		printf("  3. In USB Loader GX, set each game's Game IOS to Custom, and\n");
		printf("     Custom Game IOS to that slot.\n");
	}
	printf("\n  Press any button.\n");
	wait_button();
}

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
	save_copy();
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
	printf("  Looking for the SD card and USB drives...\n");
	drives_start();
	ISFS_Initialize();
	load_nand();
	for (;;) {
		char who[64];
		u32 b;
		printf("\x1b[2J\x1b[2;0H  RA-WiiFi game hasher\n\n");
		if (hasher_signed_in(who, sizeof who)) printf("  Signed in as %s.\n", who);
		else printf("  Not signed in yet (press 1).\n");
		printf("  %d games in the table.\n\n", g_n);
		printf("  SD card: %s    USB drive: %s\n\n", g_have_sd ? "yes" : "none", g_usb_note);
		printf("  A: hash new games (SD and USB)       +/Z: rehash them all\n");
		printf("  B: hash the disc in the drive\n");
		printf("  -/L: set up the cIOS (first time, or after an update)\n");
		printf("  1/Y: sign in to RetroAchievements    2/X: check games with RA\n");
		printf("  HOME/START: exit\n\n");
		b = wait_button();
		if (b & WPAD_BUTTON_HOME) break;
		if (b & WPAD_BUTTON_MINUS) { setup_cios(); continue; }
		if (b & WPAD_BUTTON_1) { hasher_login(); continue; }
		if (b & WPAD_BUTTON_2) { check_games(); continue; }
		if (b & WPAD_BUTTON_B) { hash_disc(); continue; }
		if (b & (WPAD_BUTTON_A | WPAD_BUTTON_PLUS)) hash_games(!!(b & WPAD_BUTTON_PLUS));
	}
	ISFS_Deinitialize();
	drives_stop();
	return 0;
}

/* Put a game in the table, or give it its new hash. 1 = something changed, 0 = nothing new, -1 = full */
static int put_game(const char *id, unsigned ver, const char *h)
{
	entry *e = find(id, ver);
	if (e && !strcmp(e->hash, h)) return 0;
	if (!e) {
		if (g_n >= MAX_GAMES) return -1;
		e = &g_tab[g_n++];
		strcpy(e->id, id);
		e->ver = ver;
	}
	strcpy(e->hash, h);
	e->ra = 0;
	return 1;
}

static void save_all(int changed)
{
	s32 r;
	save_copy();
	write_code_files();
	hasher_save_authorities();
	if (changed) {
		r = save_nand();
		if (r) printf("  Couldn't save to NAND (%d).\n", (int)r);
		else printf("  Saved to NAND (%s).\n", NAND_PATH);
	} else {
		printf("  Nothing new: NAND table left as it was.\n");
	}
	printf("\n  Press any button.\n");
	wait_button();
}

/* A rehash only updates: games on a disc or a drive that isn't here stay in the table. */
static void hash_games(int rehash)
{
	static game_file files[MAX_FILES];
	static char done[MAX_GAMES];                   /* hashed in this run (the same game can be on SD and USB) */
	int i, n, changed = 0, failed = 0, full = 0;
	s32 r;
	memset(done, 0, sizeof done);
	printf("\x1b[2J\x1b[2;0H  Looking for games...\n");
	drives_usb();
	n = drives_games(files, MAX_FILES);
	printf("  %d games found on the SD card and USB drive.\n\n", n);
	for (i = 0; i < n; i++) {
		image d;
		entry *e;
		uint8_t hd[8];
		char id[7], h[33];
		const char *name = strrchr(files[i].path, '/');
		name = name ? name + 1 : files[i].path;
		if (drives_open(&files[i], &d) || image_read(&d, 0, hd, 8)) {
			printf("  %-40.40s can't read\n", name);
			image_close(&d);
			failed++;
			continue;
		}
		memcpy(id, hd, 6); id[6] = 0;
		e = find(id, hd[7]);
		if (e && (!rehash || done[e - g_tab])) { image_close(&d); continue; }
		printf("  %s v%u  %-30.30s\n", id, hd[7], name);
		r = image_ra_hash(&d, h, progress);
		image_close(&d);
		if (r) { printf("\r      failed (%d)\n", (int)r); failed++; continue; }
		printf("\r      %s\n", h);
		r = put_game(id, hd[7], h);
		if (r > 0) changed++;
		if (r < 0) full = 1;
		else done[find(id, hd[7]) - g_tab] = 1;
	}
	if (full) printf("  The table is full (%d games).\n", MAX_GAMES);
	printf("\n  %d added or changed, %d failed, %d in the table.\n", changed, failed, g_n);
	save_all(changed);
}

static void hash_disc(void)
{
	static const char *const why[] = { "", "the drive doesn't answer", "there's no disc in the drive",
		"start this app from the Homebrew Channel to use the disc drive", "the drive can't read this disc", "this isn't a Wii game disc" };
	image d;
	uint8_t hd[0x60];
	char id[7], h[33];
	int r;
	printf("\x1b[2J\x1b[2;0H  Starting the disc (this can take a while)...\n");
	r = disc_open(&d);
	if (!r && image_read(&d, 0, hd, sizeof hd)) r = -4;
	if (r) {
		if (r != -3) disc_stop();
		printf("\n  Can't hash it: %s.\n", why[-r]);
		if (g_disc_note[0]) printf("  (%s)\n", g_disc_note);
		printf("\n  Press any button.\n");
		wait_button();
		return;
	}
	memcpy(id, hd, 6); id[6] = 0;
	hd[0x5F] = 0;
	printf("\n  %s v%u  %.60s\n", id, hd[7], hd + 0x20);
	r = image_ra_hash(&d, h, progress);
	image_close(&d);
	disc_stop();
	if (r) {
		printf("\r      failed (%d): is the disc clean?\n\n  Press any button.\n", r);
		wait_button();
		return;
	}
	printf("\r      %s\n\n", h);
	r = put_game(id, hd[7], h);
	if (r < 0) printf("  The table is full (%d games).\n", MAX_GAMES);
	save_all(r > 0);
}
