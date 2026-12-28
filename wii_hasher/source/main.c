/* The RA-WiiFi app (Homebrew Channel).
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
 * a .gct that holds other codes is left alone.
 *
 * The Wii and GameCube tabs show the games you've played and your achievements in them
 * (ra_data.c fetches them, ui.c draws them); the rest is under Tools. */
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
#include <ogc/lwp_watchdog.h>
#include "drives.h"
#include "login.h"
#include "setup.h"
#include "gfx.h"
#include "net.h"
#include "ra_data.h"
#include "rebuild.h"
#include "ui.h"
#include "../../wii_popup/popup_gct.h"   /* the code file, as words (big-endian like the Wii) */

#define NAND_PATH "/shared2/rawifi.txt"
#define MAX_GAMES 512
#define printf ui_printf                   /* text goes to the panel in Tools */

static void *xfb[2];
static int g_shown;                        /* a new picture was given to the TV since the last refresh */
static int g_back;                         /* the picture not on the TV now */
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
static void progress(int pct)
{
	static int last = -1;
	if (pct != last) printf("\r%3d%%", last = pct);
}

static u32 buttons(u32 w, u32 g)
{
	u32 b = 0;
	if (w & WPAD_BUTTON_A || g & PAD_BUTTON_A) b |= UI_A;
	if (w & WPAD_BUTTON_B || g & PAD_BUTTON_B) b |= UI_B;
	if (w & WPAD_BUTTON_1 || g & PAD_BUTTON_Y) b |= UI_1;
	if (w & WPAD_BUTTON_2 || g & PAD_BUTTON_X) b |= UI_2;
	if (w & WPAD_BUTTON_PLUS || g & PAD_TRIGGER_Z) b |= UI_PLUS;
	if (w & WPAD_BUTTON_MINUS || g & PAD_TRIGGER_L) b |= UI_MINUS;
	if (w & WPAD_BUTTON_HOME || g & PAD_BUTTON_START) b |= UI_HOME;
	if (w & WPAD_BUTTON_UP || g & PAD_BUTTON_UP) b |= UI_UP;
	if (w & WPAD_BUTTON_DOWN || g & PAD_BUTTON_DOWN) b |= UI_DOWN;
	if (w & WPAD_BUTTON_LEFT || g & PAD_BUTTON_LEFT) b |= UI_LEFT;
	if (w & WPAD_BUTTON_RIGHT || g & PAD_BUTTON_RIGHT) b |= UI_RIGHT;
	return b;
}

#ifdef TEST_DRIVE_ON_SD
static u32 test_button(void);
#endif

void app_frame(ui_in *in)
{
	static u32 held_for;
	const u32 arrows = UI_UP | UI_DOWN | UI_LEFT | UI_RIGHT;
	u32 held;
	ir_t ir;
	VIDEO_WaitVSync();
	g_shown = 0;
	WPAD_ScanPads();
	PAD_ScanPads();
	in->down = buttons(WPAD_ButtonsDown(0), PAD_ButtonsDown(0));
	held = buttons(WPAD_ButtonsHeld(0), PAD_ButtonsHeld(0)) & arrows;
	held_for = held ? held_for + 1 : 0;
	if (held_for > 24 && held_for % 5 == 0) in->down |= held;      /* holding an arrow repeats it */
	memset(&ir, 0, sizeof ir);
	WPAD_IR(0, &ir);
	in->point = ir.valid;
	in->x = in->point ? (int)ir.x : 0;
	in->y = in->point ? (int)ir.y : 0;
#ifdef TEST_DRIVE_ON_SD
	in->down |= test_button();
#endif
}

/* RGB to the TV's format (two pixels share their colour), then the pointer on top */
void app_show(const ui_in *in)
{
	const u32 *s = g_scr;
	u32 *d = (u32 *)MEM_K1_TO_K0(xfb[g_back]);
	int i, x, y;
	if (g_shown) VIDEO_WaitVSync();               /* (the other picture is still on its way out) */
	for (i = 0; i < SCR_W * SCR_H / 2; i++, s += 2) {
		int r0 = s[0] >> 16 & 255, g0 = s[0] >> 8 & 255, b0 = s[0] & 255, r1 = s[1] >> 16 & 255, g1 = s[1] >> 8 & 255, b1 = s[1] & 255;
		int r = r0 + r1, g = g0 + g1, b = b0 + b1;
		d[i] = (u32)((66 * r0 + 129 * g0 + 25 * b0 + 4224) >> 8) << 24 | (u32)((-38 * r - 74 * g + 112 * b + 65792) >> 9) << 16 |
		       (u32)((66 * r1 + 129 * g1 + 25 * b1 + 4224) >> 8) << 8 | (u32)((112 * r - 94 * g - 18 * b + 65792) >> 9);
	}
	if (in->point)
		for (y = -9; y <= 9; y++)
			for (x = -4; x <= 4; x++) {              /* a white dot with a dark edge */
				int q = x * 2 * (g_w == 640 ? 2 : 3) / 2, X = in->x * 320 / g_w + x, Y = in->y + y, m = q * q + y * y;
				if (m <= 81 && X >= 0 && X < 320 && Y >= 0 && Y < SCR_H) d[Y * 320 + X] = m > 40 ? 0x20802080 : 0xEB80EB80;
			}
	DCFlushRange(d, SCR_W * SCR_H * 2);
	VIDEO_SetNextFramebuffer(xfb[g_back]);
	VIDEO_Flush();
	g_back ^= 1;
	g_shown = 1;
}

#ifdef TEST_DRIVE_ON_SD                        /* (test/: no one at the buttons) */
#include "../test/buttons.h"
#endif

/* ---- the background thread (ra_data.c's work) ---- */
static mutex_t g_mdata, g_mfiles;
static lwp_t g_worker, g_disk;
static volatile int g_stop, g_stopped;
void data_lock(void) { LWP_MutexLock(g_mdata); }
void data_unlock(void) { LWP_MutexUnlock(g_mdata); }
void files_lock(void) { LWP_MutexLock(g_mfiles); }
void files_unlock(void) { LWP_MutexUnlock(g_mfiles); }
#ifdef TEST_SERVER
int data_account(char *u, int cap, char *t, int tcap) { snprintf(t, tcap, "x"); return snprintf(u, cap, "Player"); }
#else
int data_account(char *u, int cap, char *t, int tcap) { return hasher_account(u, cap, t, tcap); }
#endif
uint32_t data_today(void) { return (uint32_t)(time(NULL) / 86400); }

static void *work(void *arg)               /* arg: 0 = the network, else saved pictures */
{
	while (!g_stop) if (!(arg ? data_disk_step() : data_step())) usleep(arg ? 20000 : 50000);
	data_lock(); g_stopped++; data_unlock();
	return 0;
}

void app_status(char *o, int cap)
{
	snprintf(o, cap, "Games in the table: %d\nSD card: %s\nUSB drive: %s\n%s%s", g_n, g_have_sd ? "yes" : "none", g_usb_note,
	         g_user[0] ? "Signed in as " : "Not signed in", g_user);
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
	printf("Setting up the d2x cIOS Installer...\n\n");
	if (*(vu16 *)0xCD8005A0 == 0xCAFE) {
		printf("  This is a Wii U. RA-WiiFi hasn't been tested on one, so this stops here.\n");
		ui_wait();
		return;
	}
	for (k = 0; (root = drives_save_root(k)); k++) {
		snprintf(p, sizeof p, "%.8s/apps/d2x-cios-installer/boot.dol", root);
		if (!stat(p, &st)) break;
	}
	if (!root) {
		printf("  The d2x cIOS Installer isn't on the SD card.\n\n");
		printf("  On a PC, unzip d2x-v11-beta3.zip onto the card, then try again:\n");
		printf("  github.com/wiidev/d2x-cios/releases\n");
		ui_wait();
		return;
	}
	r = setup_installer(root);
	if (r >= 0) {
		r = hasher_save_authorities();
		printf("  %s\n\n", r ? "Ready, but the certificate list couldn't be saved to NAND." : "Ready. Nothing is installed yet.");
		printf("  Next, back in the Homebrew Channel:\n");
		printf("  1. If you have no NAND backup, make one with BootMii first.\n");
		printf("  2. Open the d2x cIOS Installer and choose:\n");
		printf("cIOS: d2x-v11-beta3-ra\n");
		printf("base: 56\n");
		printf("slot: an EMPTY one, such as 246 (not 248 to 251)\n");
		printf("revision: 65535\n");
		printf("  3. In USB Loader GX, set each game's Game IOS to Custom, and Custom Game IOS to that slot.\n");
	}
	ui_wait();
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
	int i, ok = 0, none = 0;
	printf("Checking %d games with RetroAchievements...\n\n", g_n);
	for (i = 0; i < g_n; i++) {
		long game;
		const char *st;
		g_tab[i].ra = hasher_gameid(g_tab[i].hash);
		st = ra_status(g_tab[i].ra, &game);
		if (g_tab[i].ra > 0 && g_tab[i].ra < 1000000000L) ok++;
		printf("  %s v%u  %s", g_tab[i].id, g_tab[i].ver, st);
		if (game > 0) printf(" %ld", game);
		printf("\n");
		if (g_tab[i].ra < 0) { g_tab[i].ra = 0; break; }   /* network trouble: stop here */
		if (!g_tab[i].ra) none++;
	}
	if (i < g_n) printf("\n  Stopped: RetroAchievements can't be reached. %d of %d games checked, %d have achievements.\n", i, g_n, ok);
	else printf("\n  %d of %d have achievements on RA.\n", ok, g_n);
	if (none) printf("  %d not on RA: if you made those copies without the disc's update partition (USB Loader GX leaves it out), \"Hash new games\" can often fix it.\n", none);
	save_copy();
	if (save_nand()) printf("  (couldn't update the NAND table)\n");
	ui_wait();
}

int main(int argc, char **argv)
{
	int wide, tool, i;
	(void)argc; (void)argv;
	VIDEO_Init();
	PAD_Init();
	WPAD_Init();
	rmode = VIDEO_GetPreferredMode(NULL);
	wide = CONF_GetAspectRatio() == CONF_ASPECT_16_9;
	gfx_init(wide);
	WPAD_SetDataFormat(WPAD_CHAN_0, WPAD_FMT_BTNS_ACC_IR);
	WPAD_SetVRes(WPAD_CHAN_0, g_w, SCR_H);
	if (rmode->xfbHeight > SCR_H) {                /* PAL's taller picture: 480 lines in the middle */
		rmode->viYOrigin += (rmode->viHeight - SCR_H) / 2;
		rmode->viHeight = rmode->xfbHeight = rmode->efbHeight = SCR_H;
	}
	for (i = 0; i < 2; i++) {
		xfb[i] = MEM_K0_TO_K1(SYS_AllocateFramebuffer(rmode));
		VIDEO_ClearFrameBuffer(rmode, xfb[i], COLOR_BLACK);
	}
	VIDEO_Configure(rmode);
	VIDEO_SetNextFramebuffer(xfb[1]);
	VIDEO_SetBlack(FALSE);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	if (rmode->viTVMode & VI_NON_INTERLACE) VIDEO_WaitVSync();

	LWP_MutexInit(&g_mdata, true);
	LWP_MutexInit(&g_mfiles, true);
	net_start();
	gfx_text(40, 220, FONT_TITLE, 0xEEEEEE, "RA-WiiFi");
	gfx_text(40, 250, FONT_TEXT, 0xC8C8C8, "Looking for the SD card and USB drives\xE2\x80\xA6");
	{ static const ui_in none; app_show(&none); }
	drives_start();
	ISFS_Initialize();
	load_nand();
	data_start(drives_save_root(0));
	LWP_CreateThread(&g_worker, work, 0, 0, 128 * 1024, 40);
	LWP_CreateThread(&g_disk, work, &g_disk, 0, 32 * 1024, 45);
	while ((tool = ui_run()) != TOOL_EXIT) {
		files_lock();                              /* the tools use the drives: no saving meanwhile */
		switch (tool) {
		case TOOL_HASH: hash_games(0); break;
		case TOOL_REHASH: hash_games(1); break;
		case TOOL_DISC: hash_disc(); break;
		case TOOL_CHECK: check_games(); break;
		case TOOL_SIGN_IN: hasher_login(); data_refresh(); break;
		case TOOL_SETUP: setup_cios(); break;
		}
		files_unlock();
	}
	g_stop = 1;
	for (i = 0; i < 180 && g_stopped < 2; i++) VIDEO_WaitVSync();
	files_lock();
#ifdef TEST_DRIVE_ON_SD
	{ FILE *f = fopen("usb1:/bye.txt", "wb"); if (f) { fprintf(f, "worker stopped: %d\n", g_stopped); fclose(f); } }
#endif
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
	ui_wait();
}

static void drop_game(entry *e)
{
	memmove(e, e + 1, (size_t)(&g_tab[--g_n] - e) * sizeof *e);
}

/* ---- copies without an update partition (rebuild.h) ---- */
static void title_of(image *d, char out[41])
{
	int i;
	if (image_read(d, 0x20, out, 40)) out[0] = 0;
	out[40] = 0;
	for (i = 0; out[i]; i++) if ((unsigned char)out[i] < 32 || (unsigned char)out[i] > 126) out[i] = ' ';
	while (i && out[i - 1] == ' ') out[--i] = 0;
}

/* Their own hash is of no use: RA doesn't know it. The missing part comes from a full copy or a
 * disc of any game with the same version of it, and the result counts only if RA knows it. A hash
 * that RA knows already (from the disc) stays. Returns how many lines changed. */
static int rebuild_games(const game_file *files, uint8_t (*hd)[8], const update *up, int n, int cut, int *failed, int *full)
{
	enum { DONE, TODO, UNKNOWN_TO_RA };
	static uint8_t todo[MAX_FILES];
	char why[NET_WHY], id[7], h[33], title[41];
	int i, k, changed = 0, fixed = 0, left = 0, strange = 0, other = 0;
	entry *e;
	image d;
	memset(todo, 0, sizeof todo);
	printf("\n  %d %s made without the disc's update partition. RetroAchievements needs it to recognise a game.\n", cut, cut == 1 ? "copy was" : "copies were");
	if (known_load(why)) {
		printf("  Can't sort that out now: %s Those games are left as they are.\n", why);
		return 0;
	}
	for (i = 0; i < n; i++) {
		if (!hd[i][0] || !up[i].missing) continue;
		memcpy(id, hd[i], 6); id[6] = 0;
		e = find(id, hd[i][7]);
		if (e && e->ra <= 0 && (e->ra = known_game(e->hash)) > 0) changed++;
		if (!e || e->ra <= 0) todo[i] = TODO;
	}
	lend_saved();
	/* k = -1: as it is. A few discs never had (all of) that part */
	for (k = -1; k < lend_count(); k++)
		for (i = 0; i < n; i++) {
			int fits = k < 0 ? !up[i].known : lend_fits(k, &up[i]), r;
			long ra;
			if (todo[i] != TODO || !fits) continue;
			memcpy(id, hd[i], 6); id[6] = 0;
			if (drives_open(&files[i], &d)) { image_close(&d); (*failed)++; todo[i] = DONE; continue; }
			title_of(&d, title);
			printf("  %s v%u  %.40s\n", id, hd[i][7], title);
			r = k < 0 ? image_ra_hash(&d, h, progress) : lend_hash(k, &d, h, progress);
			printf("\r");
			if (r == -2 && k >= 0) { printf("      can't read the saved part\n"); image_close(&d); continue; }
			if (r) { printf("      failed (%d)\n", r); image_close(&d); (*failed)++; todo[i] = DONE; continue; }
			ra = known_game(h);
			if (!ra && fits == 2) {                  /* listed as a version without achievements? */
				if ((ra = hasher_gameid(h)) < 0) ra = hasher_gameid(h);   /* (one more try) */
				if (ra < 0) { todo[i] = DONE; (*failed)++; image_close(&d); continue; }   /* (offline: it stays as it was) */
				if (!ra) todo[i] = UNKNOWN_TO_RA;
			}
			if (ra <= 0) { printf("      no match\n"); image_close(&d); continue; }
			image_close(&d);
			printf("      %s\n", h);
			if (ra >= 1000000000) printf("      The right hash, but RetroAchievements doesn't support this version of the game.\n");
			r = put_game(id, hd[i][7], h);
			todo[i] = DONE;
			if (r < 0) { *full = 1; continue; }
			find(id, hd[i][7])->ra = ra;
			changed++; fixed++;
		}
	/* what's left: a line that's there has the useless hash */
	for (i = 0; i < n; i++) {
		if (todo[i] == DONE) continue;
		memcpy(id, hd[i], 6); id[6] = 0;
		if ((e = find(id, hd[i][7])) && e->ra <= 0) { drop_game(e); changed++; }
		if (todo[i] == UNKNOWN_TO_RA) strange++; else if (up[i].known) left++; else other++;
	}
	if (fixed) printf("\n  %d of them can be recognised now.\n", fixed);
	for (i = 0; left && i < n; i++) {              /* the same version together */
		int shown = 0;
		if (todo[i] != TODO || !up[i].known) continue;
		printf("\n  Update partition \"%s\" is missing. Put in the disc of ONE of these games and choose \"Hash the disc\":\n", up[i].name);
		for (k = i; k < n; k++) {
			if (todo[k] != TODO || !up[k].known || memcmp(up[k].key, up[i].key, sizeof up[k].key)) continue;
			todo[k] = k == i ? todo[k] : DONE;
			if (shown++ < 8) {
				if (drives_open(&files[k], &d)) title[0] = 0; else title_of(&d, title);
				image_close(&d);
				printf("    %.6s  %.40s\n", (const char *)hd[k], title);
			}
		}
		if (shown > 8) printf("    and %d more\n", shown - 8);
		todo[i] = DONE;
	}
	if (other) printf("\n  %d don't say which update partition they had. \"Hash the disc\" with their own discs, or with a few others, can help.\n", other);
	if (strange) printf("\n  %d still aren't known to RetroAchievements. \"Hash the disc\" with their own discs to be sure.\n", strange);
	return changed;
}

/* A disc is in: do games on the drives miss the part it has? Then keep that part */
static void keep_part(image *disc)
{
	static game_file files[MAX_FILES];
	update u, w;
	int i, n, need = 0;
	if (update_look(disc, &u) || u.missing || !u.known) return;
	drives_usb();
	n = drives_games(files, MAX_FILES);
	lend_none();
	lend_saved();
	if (lend_has(&u)) return;
	for (i = 0; i < n; i++) {
		image d;
		if (!drives_open(&files[i], &d) && !update_look(&d, &w)) {
			if (w.missing) need += !w.known || !memcmp(w.key, u.key, sizeof w.key);
			else if (w.known && !memcmp(w.key, u.key, sizeof w.key)) { image_close(&d); return; }   /* a full copy has it */
		}
		image_close(&d);
	}
	if (!need) return;
	printf("  %d of your games may need this disc's update partition (\"%s\"). Saving it (33 MB)...\n", need, u.name);
	if (lend_save(disc, &u)) printf("  Couldn't save it. Is there room on the SD card?\n");
	else printf("  Saved. Now choose \"Hash new games\".\n");
}

/* A rehash only updates: games on a disc or a drive that isn't here stay in the table. */
static void hash_games(int rehash)
{
	static game_file files[MAX_FILES];
	static char done[MAX_GAMES];                   /* hashed in this run (the same game can be on SD and USB) */
	static uint8_t hd[MAX_FILES][8];
	static update up[MAX_FILES];                   /* does it have its update partition (rebuild.h) */
	int i, n, changed = 0, failed = 0, full = 0, cut = 0;
	s32 r;
	memset(done, 0, sizeof done);
	lend_none();
	printf("Looking for games...\n");
	drives_usb();
	n = drives_games(files, MAX_FILES);
	printf("  %d game%s found on the SD card and USB drive.\n\n", n, n == 1 ? "" : "s");
	for (i = 0; i < n; i++) {
		image d;
		entry *e;
		char id[7], h[33];
		const char *name = strrchr(files[i].path, '/');
		name = name ? name + 1 : files[i].path;
		if (drives_open(&files[i], &d) || image_read(&d, 0, hd[i], 8) || update_look(&d, &up[i])) {
			printf("  %-40.40s can't read\n", name);
			image_close(&d);
			failed++;
			hd[i][0] = 0;
			continue;
		}
		if (up[i].missing) { image_close(&d); cut++; continue; }   /* (after the others: rebuild_games) */
		lend_game(&files[i], &up[i]);
		memcpy(id, hd[i], 6); id[6] = 0;
		e = find(id, hd[i][7]);
		if (e && (!rehash || done[e - g_tab])) { image_close(&d); continue; }
		printf("  %s v%u  %-30.30s\n", id, hd[i][7], name);
		r = image_ra_hash(&d, h, progress);
		image_close(&d);
		if (r) { printf("\r      failed (%d)\n", (int)r); failed++; continue; }
		printf("\r      %s\n", h);
		r = put_game(id, hd[i][7], h);
		if (r > 0) changed++;
		if (r < 0) full = 1;
		else done[find(id, hd[i][7]) - g_tab] = 1;
	}
	if (cut) changed += rebuild_games(files, hd, up, n, cut, &failed, &full);
	lend_none();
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
	printf("Starting the disc (this can take a while)...\n");
	r = disc_open(&d);
	if (!r && image_read(&d, 0, hd, sizeof hd)) r = -4;
	if (r) {
		if (r != -3) disc_stop();
		printf("\n  Can't hash it: %s.\n", why[-r]);
		if (g_disc_note[0]) printf("  (%s)\n", g_disc_note);
			ui_wait();
		return;
	}
	memcpy(id, hd, 6); id[6] = 0;
	hd[0x5F] = 0;
	printf("\n  %s v%u  %.60s\n", id, hd[7], hd + 0x20);
	r = image_ra_hash(&d, h, progress);
	if (!r) {
		printf("\r      %s\n\n", h);
		keep_part(&d);
	}
	image_close(&d);
	disc_stop();
	if (r) {
		printf("\r      failed (%d): is the disc clean?\n", r);
		ui_wait();
		return;
	}
	r = put_game(id, hd[7], h);
	if (r < 0) printf("  The table is full (%d games).\n", MAX_GAMES);
	save_all(r > 0);
}
