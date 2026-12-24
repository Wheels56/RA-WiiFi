/* Runs the app's screens on a PC: ui_pc FIXDIR OUTDIR WIDE(0/1) SCRIPT
 * FIXDIR holds RA's replies (allprogress_19, allprogress_16, login2, gameinfolist, patch_ID, unlocks_ID_0..) and pictures by
 * name; OUTDIR gets shotN.rgb. SCRIPT: letters are buttons (ABudlr12+-H), '.' lets the
 * background work finish, 's' saves a picture, 'O' goes offline, 'X' signs out,
 * '@x,y;' points the Wii Remote there (and stays). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../source/gfx.h"
#include "../source/net.h"
#include "../source/ra_data.h"
#include "../source/ui.h"
static const char *fix, *out, *script;
static int px, py, shots, offline, signedout, calls;
void data_lock(void) {} void data_unlock(void) {} void files_lock(void) {} void files_unlock(void) {}
uint32_t data_today(void) { return 20809; }
int data_account(char *u, int c, char *t, int tc) { if (signedout) return 0; snprintf(u, c, "Player"); snprintf(t, tc, "x"); return 1; }
void net_urlenc(char *o, const char *s) { strcpy(o, s); }
unsigned net_days(void) { return 0; }
void app_status(char *o, int cap) { snprintf(o, cap, "Games in the table: 3\nSD card: yes\nUSB drive: none\nSigned in as Player"); }
int net_request(const char *host, const char *path, const char *post, ra_sink sink, void *ctx, ra_https_result *res, char why[NET_WHY])
{
	char p[400], b[1021]; const char *g; size_t n; FILE *f; int st = 200;
	calls++;
	if (offline) { snprintf(why, NET_WHY, "Couldn't connect to RetroAchievements (-116)."); return -1; }
	if (!post) snprintf(p, sizeof p, "%s/%s", fix, strrchr(path, '/') + 1);
	else {
		char r[40]; sscanf(post, "r=%39[a-z0-9]", r); g = strstr(post, "&g=");
		if (!strcmp(r, "allprogress")) snprintf(p, sizeof p, "%s/%s_%.2s", fix, r, strstr(post, "&c=") + 3);
		else if (!strcmp(r, "gameinfolist") || !strcmp(r, "login2")) snprintf(p, sizeof p, "%s/%s", fix, r);
		else if (!strcmp(r, "patch")) snprintf(p, sizeof p, "%s/patch_%s", fix, g + 3);
		else snprintf(p, sizeof p, "%s/unlocks_%s_%c", fix, g + 3, strstr(post, "h=")[2]);
	}
	memset(res, 0, sizeof *res);
	if (!(f = fopen(p, "rb"))) { FILE *m = fopen("missing.txt", "a"); fprintf(m, "%s %s\n", host, path); fclose(m); res->status = 404; return 0; }
	while ((n = fread(b, 1, sizeof b, f))) if (sink(ctx, b, n)) { st = 0; break; }
	fclose(f); res->status = st; return st ? 0 : -1;
}
void app_show(const ui_in *in) { (void)in; }
void app_frame(ui_in *in)
{
	static const char k[] = "AB12+-Hudlr"; const char *q;
	memset(in, 0, sizeof *in);
	if (*script == '@') { sscanf(script, "@%d,%d;", &px, &py); script = strchr(script, ';') + 1; }
	in->point = px > 0; in->x = px; in->y = py;
	if (!*script) { fprintf(stderr, "%d requests\n", calls); exit(0); }
	if (*script == '.') { while (data_disk_step() | data_step()) ; }
	else if (*script == 's') { char p[300]; FILE *f; snprintf(p, sizeof p, "%s/shot%d.rgb", out, shots++); f = fopen(p, "wb"); fwrite(g_scr, 1, sizeof g_scr, f); fclose(f); }
	else if (*script == 'O') { offline = 1; data_refresh(); }
	else if (*script == 'X') { signedout = 1; data_refresh(); }
	else if ((q = strchr(k, *script))) in->down = 1u << (q - k);
	script++;
}
int main(int c, char **v)
{
	char u[64] = "Player";
	if (c < 5) return 1;
	fix = v[1]; out = v[2]; script = v[4];
	gfx_init(atoi(v[3])); data_start(out);
	for (;;) {
		int t = ui_run();
		if (t < 0) return 0;
		if (t == TOOL_SIGN_IN) { ui_keyboard("RetroAchievements user name", u, sizeof u, 0); ui_printf("  Signed in as %s. Saved to NAND.\n", u); }
		else { int i; ui_printf("Looking for games...\n  2 games found on the SD card and USB drive.\n\n");
			for (i = 0; i <= 100; i += 50) ui_printf("\r%3d%%", i);
			ui_printf("\r      4b1d8f7a8b2f1c0e9d3a5c7e6f8b0a12\n\n  1 added or changed, 0 failed, 3 in the table.\n  Codes in sd:/codes: 1 written, 2 already there.\n  (USB Loader GX: turn Ocarina on, hook type VBI.)\n  Saved to NAND (/shared2/rawifi.txt).\n"); }
		ui_wait();
	}
}
