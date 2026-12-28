/* ui.c: see ui.h. Colours are RetroAchievements' own dark theme. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gfx.h"
#include "ra_data.h"
#include "ui.h"

#define BG      0x1A1A1Au
#define BAR     0x161616u
#define BOX     0x232323u
#define ROW     0x1D1D1Du
#define PICKED  0x2A2A2Au
#define TRACK   0x0F0F0Fu
#define HEADING 0xEEEEEEu
#define TEXT    0xC8C8C8u
#define DIM     0xB4B4B4u
#define LINK    0x60A5FAu
#define GOLD    0xE0A800u
#define FILL    0xCC9900u
#define EDGE    0x5A5A5Au

#define TOP     62
#define BODY    78                 /* the lists and the panel */
#define BODY_H  334
#define FOOT    424
static int side(void) { return g_w > 700 ? 40 : 32; }                /* TVs hide the edges */
static int list_w(void) { return g_w > 700 ? 290 : 214; }
static int panel_x(void) { return side() + list_w() + 18; }
static int panel_w(void) { return g_w - side() - panel_x(); }

enum { T_WII, T_GC, T_TOOLS, TABS };
static const char *const tab_name[TABS] = { "Wii", "GameCube", "Tools" };
static int g_tab, g_open;          /* g_open: in the achievements / a tool's text */
static struct { uint32_t game; int i, top; } at[TABS];   /* each console's picked game and list position */
static game *gs;                   /* the games in this tab */
static int ngs;
static int g_tool, g_ai, g_atop, g_filter, g_sort;
static int g_shown;                /* achievements that fit, from g_atop */
static int g_more;                 /* a tool's text: a button goes on */

/* what the pointer can pick */
enum { H_TAB, H_GAME, H_ACH, H_TOOL, H_KEY, H_PANEL, H_BADGE };
static struct { int x, y, w, h, kind, i; } hit[128];
static int hits;
static void spot(int x, int y, int w, int h, int kind, int i)
{
	if (hits < 128) { hit[hits].x = x; hit[hits].y = y; hit[hits].w = w; hit[hits].h = h; hit[hits].kind = kind; hit[hits++].i = i; }
}
static int under(const ui_in *in)
{
	int k;
	for (k = 0; in->point && k < hits; k++)
		if (in->x >= hit[k].x && in->x < hit[k].x + hit[k].w && in->y >= hit[k].y && in->y < hit[k].y + hit[k].h) return k;
	return -1;
}

/* ---- pieces ---- */
static void framed(int x, int y, int w, int h, int r, uint32_t fill, uint32_t edge, int t)
{
	gfx_round(x - t, y - t, w + 2 * t, h + 2 * t, r + t, edge);
	gfx_round(x, y, w, h, r, fill);
}

static void meter(int x, int y, int w, int h, int part, int all)
{
	int f = all > 0 ? w * part / all : 0;
	gfx_round(x, y, w, h, h / 2, TRACK);
	if (part > 0) gfx_round(x, y, f < h ? h : f, h, h / 2, FILL);
}

static void picture(int x, int y, int size, const char *path, int grey)
{
	const uint16_t *p = data_picture(path);
	if (p) gfx_image(x, y, size, 5, p, grey);
	else gfx_round(x, y, size, size, 5, 0x303030);
}

static void badge(int x, int y, int size, const ach *a)
{
	char p[24];
	snprintf(p, sizeof p, "/Badge/%s.png", a->badge);
	if (a->hard) gfx_round(x - 2, y - 2, size + 4, size + 4, 7, GOLD);
	picture(x, y, size, p, !a->got);
}

static int hint(int x, const char *key, const char *what)
{
	int w = gfx_width(FONT_KEY, key), b = w + 14 < 26 ? 26 : w + 14;
	gfx_round(x, FOOT + 11, b, 26, 13, 0xE5E5E5);
	gfx_text(x + (b - w) / 2, FOOT + 14, FONT_KEY, 0x171717, key);
	x += b + 8;
	return x + gfx_text(x, FOOT + 14, FONT_TEXT, TEXT, what) + (g_w > 700 ? 26 : 16);
}

/* this tab's part of the list */
static void this_tab(void)
{
	int i, sys = g_tab == T_WII ? WII : g_tab == T_GC ? GAMECUBE : 0;
	for (i = ngs = 0; i < g_ngames; i++) if (g_games[i].sys == sys && !ngs++) gs = &g_games[i];
}

static void page_top(void)
{
	char t[64];
	int x = side(), i, w, pts = 0, got = 0, all = 1;
	hits = 0;
	gfx_clip(0, 0, 0, 0);
	gfx_rect(0, 0, g_w, SCR_H, BG);
	gfx_rect(0, 0, g_w, TOP, BAR);
	gfx_rect(0, FOOT, g_w, SCR_H - FOOT, BAR);
	x += gfx_text(x, 23, FONT_TITLE, HEADING, "RA-WiiFi") + 28;
	for (i = 0; i < TABS; i++) {
		w = gfx_text(x, 25, i == g_tab ? FONT_BOLD : FONT_TEXT, i == g_tab ? HEADING : TEXT, tab_name[i]);
		if (i == g_tab) gfx_rect(x, 49, w, 3, GOLD);
		spot(x - 10, 10, w + 20, 48, H_TAB, i);
		x += w + (g_w > 700 ? 28 : 20);
	}
	for (i = 0; i < ngs; i++) { pts += gs[i].gotpts; got += gs[i].got; all &= gs[i].state == 1; }
	if (g_lib == LIB_SIGNED_OUT || !g_user[0]) { snprintf(t, sizeof t, "Not signed in"); w = gfx_width(FONT_TEXT, t); gfx_text(g_w - side() - w, 25, FONT_TEXT, TEXT, t); return; }
	if (g_tab == T_TOOLS) snprintf(t, sizeof t, "%d points", g_score);          /* everything on the RA profile */
	else if (all) snprintf(t, sizeof t, "%d %s points", pts, tab_name[g_tab]); else snprintf(t, sizeof t, "%d unlocked", got);
	w = gfx_width(FONT_BOLD, t);
	i = g_w - side() - w;
	if (g_tab == T_TOOLS ? g_score >= 0 : ngs) gfx_text(i, 25, FONT_BOLD, GOLD, t); else i = g_w - side();
	w = gfx_width(FONT_TEXT, g_user);
	if (w > i - 12 - x) w = i - 12 - x;
	if (w > 30) gfx_text_fit(i - 12 - w, 25, w, FONT_TEXT, TEXT, g_user);
}

/* wrapped text; returns the y under it */
static int para(int x, int y, int w, int font, uint32_t rgb, const char *s, int max)
{
	char l[256];
	while (s && max--) {
		if (!max && gfx_width(font, s) > w) { gfx_text_fit(x, y, w, font, rgb, s); return y + gfx_line(font); }
		s = gfx_wrap(s, font, w, l, sizeof l);
		gfx_text(x, y, font, rgb, l);
		y += gfx_line(font);
	}
	return y;
}
static int lines(int w, int font, const char *s, int max)
{
	char l[256];
	int n = 0;
	while (s && n < max) { s = gfx_wrap(s, font, w, l, sizeof l); n++; }
	return n;
}

/* ---- Games ---- */
#define GAME_H 77
#define GAME_GAP 8

static game *picked(void)
{
	int i;
	if (!ngs) return 0;
	for (i = 0; i < ngs; i++) if (gs[i].id == at[g_tab].game) { at[g_tab].i = i; return &gs[i]; }
	if (at[g_tab].i >= ngs) at[g_tab].i = ngs - 1;
	at[g_tab].game = gs[at[g_tab].i].id;
	return &gs[at[g_tab].i];
}

/* the achievements in the order they're shown */
static const game *cmp_game;
static int by_order(const void *a, const void *b)
{
	const ach *x = &cmp_game->a[*(const short *)a], *y = &cmp_game->a[*(const short *)b];
	if (g_sort == 0 && x->got != y->got) return y->got - x->got;
	if (g_sort == 1 && x->pts != y->pts) return y->pts - x->pts;
	if (g_sort == 2 && x->rarity != y->rarity) return y->rarity - x->rarity;
	return *(const short *)a - *(const short *)b;
}
static int in_order(const game *g, short *o, int max)
{
	int i, n = 0;
	for (i = 0; i < g->na && n < max; i++)
		if (!g_filter || !g_open || (g_filter == 1) == g->a[i].got) o[n++] = (short)i;
	cmp_game = g;
	qsort(o, (size_t)n, sizeof *o, by_order);
	return n;
}
static short ord[4096];

static void game_list(void)
{
	int i, x = side(), w = list_w(), ic = g_w > 700 ? 56 : 44, fit = (BODY_H + GAME_GAP) / (GAME_H + GAME_GAP);
	char t[48];
	if (at[g_tab].i < at[g_tab].top) at[g_tab].top = at[g_tab].i;
	if (at[g_tab].i >= at[g_tab].top + fit) at[g_tab].top = at[g_tab].i - fit + 1;
	for (i = at[g_tab].top; i < ngs && i < at[g_tab].top + fit; i++) {
		const game *g = &gs[i];
		int y = BODY + (i - at[g_tab].top) * (GAME_H + GAME_GAP), tx = x + 11 + ic + 12, tw = w - ic - 34;
		if (i == at[g_tab].i) framed(x, y, w, GAME_H, 6, PICKED, g_open ? EDGE : LINK, g_open ? 2 : 3);
		else gfx_round(x, y, w, GAME_H, 6, BOX);
		picture(x + 11, y + (GAME_H - ic) / 2, ic, g->icon, 0);
		gfx_text_fit(tx, y + 9, tw, FONT_BOLD, HEADING, g->title);
		meter(tx, y + 36, tw, 8, g->got, g->n);
		snprintf(t, sizeof t, "%d of %d", g->got, g->n);
		gfx_text(tx, y + 50, FONT_SMALL, DIM, t);
		spot(x, y, w, GAME_H + GAME_GAP, H_GAME, i);
	}
	if (ngs > fit) {                       /* where this part of the list is */
		int h = BODY_H * fit / ngs, y = BODY + (BODY_H - h) * at[g_tab].top / (ngs - fit);
		gfx_round(x + w + 7, y, 5, h, 2, EDGE);
	}
}

static int game_header(const game *g, int x, int y, int w, int ic)
{
	char t[96];
	picture(x, y, ic, g->icon, 0);
	gfx_text_fit(x + ic + 14, y + ic / 2 - 25, w - ic - 14, FONT_TITLE, HEADING, g->title);
	if (g->state == 1) snprintf(t, sizeof t, g_w > 700 ? "%d of %d achievements, %d of %d points" : "%d of %d, %d of %d points", g->got, g->n, g->gotpts, g->pts);
	else snprintf(t, sizeof t, "%d of %d achievements", g->got, g->n);
	gfx_text_fit(x + ic + 14, y + ic / 2 + 3, w - ic - 14, FONT_TEXT, TEXT, t);
	return y + ic;
}

static void overview(const game *g, int x, int y, int w)
{
	int n, i, bx, by, cols = (w + 8) / 52, gap = cols > 1 ? (w - cols * 44) / (cols - 1) : 0, rows;
	y = game_header(g, x, y, w, 64) + 12;
	meter(x, y, w, 12, g->got, g->n);
	y += 24;
	if (g->state != 1) { gfx_text(x, y, FONT_TEXT, DIM, g->state ? "Couldn't load this game's achievements." : "Loading achievements\xE2\x80\xA6"); return; }
	gfx_text(x, y, FONT_BOLD, 0xD2D2D2, "Achievements");
	y += 30;
	rows = (BODY + BODY_H - 8 - y) / 52;
	n = in_order(g, ord, 4096);
	for (i = 0; i < n && i < cols * rows; i++) {
		bx = x + i % cols * (44 + gap); by = y + i / cols * 52;
		badge(bx, by, 44, &g->a[ord[i]]);
		spot(bx, by, 44, 44, H_BADGE, i);
	}
}

static int ach_h(const ach *a, int w, int sel) { return sel ? 16 + 20 + 19 * lines(w, FONT_SMALL, a->desc, 3) + 22 : 60; }

static void achievements(const game *g, int x, int y, int w)
{
	static const char *const none[] = { "", "Nothing unlocked yet.", "You've unlocked them all!" };
	int n, i, end = BODY + BODY_H - 30, tw = w - 20 - 44 - 12 - 44, used;
	char t[96];
	y = game_header(g, x, y, w, 56) + 12;
	if (g->state != 1) { gfx_text(x, y, FONT_TEXT, DIM, g->state ? "Couldn't load them. B goes back." : "Loading achievements\xE2\x80\xA6"); g_shown = 0; return; }
	n = in_order(g, ord, 4096);
	if (g_ai >= n) g_ai = n ? n - 1 : 0;
	if (g_atop > g_ai) g_atop = g_ai;
	for (;; g_atop++) {                          /* the picked one, which is taller, has to fit */
		for (used = 0, i = g_atop; i <= g_ai && i < n; i++) used += ach_h(&g->a[ord[i]], tw, i == g_ai) + 8;
		if (y + used - 8 <= end || g_atop >= g_ai) break;
	}
	if (!n) gfx_text(x, y + 6, FONT_TEXT, TEXT, none[g_filter]);
	for (i = g_atop; i < n; i++) {
		const ach *a = &g->a[ord[i]];
		int sel = i == g_ai, h = ach_h(a, tw, sel), tx = x + 10 + 44 + 12;
		if (y + h > end) {                       /* room for the top of one more: a hint there's more below */
			if (end - y < 28) break;
			gfx_clip(x - 3, 0, w + 6, end);
		}
		if (sel) framed(x, y, w, h, 5, PICKED, LINK, 3); else gfx_round(x, y, w, h, 5, ROW);
		badge(x + 10, y + 8, 44, a);
		gfx_text_fit(tx, y + 8, tw, FONT_BOLD, a->got ? LINK : TEXT, a->title);
		if (sel) {
			int yy = para(tx, y + 30, tw, FONT_SMALL, TEXT, a->desc, 3);
			snprintf(t, sizeof t, "Unlocked by %d%% of players%s", a->rarity, a->type == 'm' ? ", missable" : a->type == 'p' ? ", progression" : a->type == 'w' ? ", win condition" : "");
			gfx_text_fit(tx, yy + 2, tw + 34, FONT_SMALL, 0xA3A3A3, t);
		} else gfx_text_fit(tx, y + 30, tw, FONT_SMALL, DIM, a->desc);
		snprintf(t, sizeof t, "%d", a->pts);
		gfx_text(x + w - 12 - gfx_width(FONT_BOLD, t), y + 8, FONT_BOLD, a->got ? GOLD : 0xA3A3A3, t);
		if (y + h > end) { gfx_clip(0, 0, 0, 0); break; }
		spot(x, y, w, h + 8, H_ACH, i);
		y += h + 8;
	}
	g_shown = i - g_atop;
	{
		static const char *const f[] = { "", " unlocked", " locked" }, *const s[] = { "unlocked first", "most points first", "easiest first" };
		if (n) snprintf(t, sizeof t, "%d of %d%s, %s", g_ai + 1, n, f[g_filter], g_filter && !g_sort ? "in the set's order" : s[g_sort]); else t[0] = 0;
		gfx_text(x + w - gfx_width(FONT_SMALL, t), BODY + BODY_H - 25, FONT_SMALL, DIM, t);
	}
}

static void message(int x, int y, int w, const char *title, const char *text)
{
	gfx_text_fit(x, y, w, FONT_TITLE, HEADING, title);
	para(x, y + 34, w, FONT_TEXT, TEXT, text, 9);
}

static void draw_games(void)
{
	game *g = picked();
	int x = panel_x(), w = panel_w(), f = side(), gc = g_tab == T_GC;
	if (g) {
		game_list();
		gfx_round(x, BODY, w, BODY_H, 6, BOX);
		if (g_open) achievements(g, x + 14, BODY + 14, w - 28); else { overview(g, x + 14, BODY + 14, w - 28); spot(x, BODY, w, BODY_H, H_PANEL, 0); }   /* (after the badges: the first spot found counts) */
	} else {
		x = side(); w = g_w - 2 * x;
		gfx_round(x, BODY, w, BODY_H, 6, BOX);
		x += 24; w -= 48;
		if (g_lib == LIB_SIGNED_OUT) message(x, BODY + 24, w, "See your achievements here", gc ? "Sign in to RetroAchievements and this shows the GameCube games you've played and what you've unlocked in them.\n\nPress A to sign in." : "Sign in to RetroAchievements and this shows the Wii games you've played and what you've unlocked in them.\n\nPress A to sign in.");
		else if (g_lib == LIB_ERROR) message(x, BODY + 24, w, "Couldn't load your games", g_lib_why);
		else if (g_lib == LIB_LOADING) message(x, BODY + 24, w, "Loading your games\xE2\x80\xA6", gc ? "Asking RetroAchievements which GameCube games you've played." : "Asking RetroAchievements which Wii games you've played.");
		else message(x, BODY + 24, w, "No achievements yet", gc ? "Unlock one in a GameCube game and it shows up here. Start your GameCube games with RA-WiiFi's Nintendont. They don't need \"Hash new games\"." : "Unlock one in a Wii game and it shows up here. If you haven't set up your games yet, start with \"Hash new games\" in Tools.");
	}
	if (g && g_open) {
		static const char *const f1[] = { "Unlocked only", "Locked only", "Show all" };
		f = hint(f, "B", g_w > 700 ? "Back to games" : "Back"); f = hint(f, "1", f1[g_filter]); f = hint(f, "2", "Sort"); hint(f, "HOME", "Exit");
		return;
	}
	if (g) f = hint(f, "A", "See achievements"); else if (g_lib == LIB_SIGNED_OUT) f = hint(f, "A", "Sign in");
	f = hint(f, "\xE2\x88\x92 +", g_w > 700 ? "Switch tab" : "Tab");
	if (g_lib != LIB_SIGNED_OUT) f = hint(f, "2", g_lib == LIB_ERROR ? "Try again" : "Refresh");
	f = hint(f, "HOME", "Exit");
	if (g && g_lib == LIB_ERROR && f < g_w - side() - 60) gfx_text_fit(f, FOOT + 14, g_w - side() - f, FONT_TEXT, GOLD, "Offline: saved copy");
}

/* ---- Tools ---- */
static const struct { const char *name, *what; } tool[TOOLS] = {
	{ "Hash new games", "Finds the Wii games on your SD card and USB drive that aren't in the table yet, so RetroAchievements can recognise them. Do this after adding games. It also repairs games that were copied without the disc's update partition, if it can. GameCube games don't need it." },
	{ "Hash the disc", "Adds the game disc in the drive to the table. You only need to do this once for each disc. If your copies of other games miss something that this disc has, it saves that too." },
	{ "Rehash everything", "Works out every game's hash again. Use this if you replaced a game file. It can take several minutes for each game." },
	{ "Check my games", "Asks RetroAchievements which of the games in the table have achievements." },
	{ "Sign in", "Signs in to RetroAchievements. Your password is sent once and never saved." },
	{ "Set up the cIOS", "Gets the d2x cIOS Installer ready to install RA-WiiFi. For the first time, or after an update." },
};
#define TOOL_H 47
#define TOOL_GAP 10

#define LOG_LINES 64
static char lg[LOG_LINES][200];
static int lg_n;                   /* lines so far; the last one is still being written */

static void tool_text(int x, int y, int w)
{
	static char show[LOG_LINES * 2][200];
	int i, n = 0, fit = (BODY_H - 24) / gfx_line(FONT_SMALL);
	for (i = lg_n - LOG_LINES < 0 ? 0 : lg_n - LOG_LINES + 1; i <= lg_n; i++) {
		const char *s = lg[i % LOG_LINES];
		while (s && n < LOG_LINES * 2) s = gfx_wrap(s, FONT_SMALL, w, show[n++], sizeof show[0]);
	}
	while (n && !show[n - 1][0]) n--;
	for (i = n > fit ? n - fit : 0; i < n; i++, y += gfx_line(FONT_SMALL)) gfx_text(x, y, FONT_SMALL, TEXT, show[i]);
}

static void draw_tools(void)
{
	int i, x = side(), w = list_w(), f = side();
	char t[400];
	for (i = 0; i < TOOLS; i++) {
		int y = BODY + i * (TOOL_H + TOOL_GAP);
		if (i == g_tool) framed(x, y, w, TOOL_H, 6, PICKED, g_open ? EDGE : LINK, g_open ? 2 : 3); else gfx_round(x, y, w, TOOL_H, 6, BOX);
		gfx_text_fit(x + 16, y + 14, w - 32, FONT_BOLD, i == g_tool ? HEADING : TEXT, tool[i].name);
		spot(x, y, w, TOOL_H + TOOL_GAP, H_TOOL, i);
	}
	x = panel_x(); w = panel_w();
	gfx_round(x, BODY, w, BODY_H, 6, BOX);
	if (g_open) {
		tool_text(x + 14, BODY + 12, w - 28);
		if (g_more) hint(f, "A", "Continue"); else gfx_text(f, FOOT + 14, FONT_TEXT, DIM, "Working\xE2\x80\xA6 don't turn the Wii off.");
		return;
	}
	gfx_text_fit(x + 14, BODY + 14, w - 28, FONT_TITLE, HEADING, tool[g_tool].name);
	i = para(x + 14, BODY + 48, w - 28, FONT_TEXT, TEXT, tool[g_tool].what, 8) + 18;
	app_status(t, sizeof t);
	para(x + 14, i, w - 28, FONT_SMALL, DIM, t, (BODY + BODY_H - 10 - i) / gfx_line(FONT_SMALL));
	f = hint(f, "A", "Start"); f = hint(f, "\xE2\x88\x92 +", g_w > 700 ? "Switch tab" : "Tab"); hint(f, "HOME", "Exit");
}

static void draw(void)
{
	data_lock();
	data_frame();
	this_tab();
	page_top();
	if (g_tab == T_TOOLS) draw_tools(); else draw_games();
	data_unlock();
}

/* ---- the buttons ---- */
static void pick_game(int i)
{
	if (i < 0 || i >= ngs || i == at[g_tab].i) return;
	at[g_tab].i = i; at[g_tab].game = gs[i].id; g_ai = g_atop = 0;
	data_select(at[g_tab].game);
}

int ui_run(void)
{
	ui_in in, last = { 0, 0, 0, 0 };
	unsigned seen = g_data_v - 1;
	int dirty = 1;
	g_more = 0;
	if (g_tab == T_TOOLS) g_open = 0;                       /* (back from a tool) */
	for (;;) {
		unsigned b;
		int k, moved;
		app_frame(&in);
		b = in.down;
		moved = in.point != last.point || in.x != last.x || in.y != last.y;
		k = under(&in);
		data_lock();
		this_tab();
		picked();
		data_select(at[g_tab].game);
		if (k >= 0 && (moved || (b & UI_A))) {      /* pointing at something picks it */
			int i = hit[k].i;
			if (hit[k].kind == H_GAME && (!g_open || (b & UI_A)) && i != at[g_tab].i) { pick_game(i); dirty = 1; if (g_open) b = 0; }
			else if (hit[k].kind == H_GAME && g_open && (b & UI_A)) { g_open = 0; b = 0; dirty = 1; }
			if (hit[k].kind == H_BADGE && (b & UI_A)) { g_open = 1; g_filter = 0; g_ai = g_atop = i; b = 0; dirty = 1; }   /* the list, at this one */
			if (hit[k].kind == H_ACH && i != g_ai) { g_ai = i; dirty = 1; }
			if (hit[k].kind == H_TOOL && i != g_tool) { g_tool = i; dirty = 1; }
			if (hit[k].kind == H_TAB && (b & UI_A)) { if (g_tab != i) { g_tab = i; g_open = 0; } b = 0; dirty = 1; }
		}
		if (b) dirty = 1;
		if (b & (UI_PLUS | UI_MINUS)) { g_tab = (g_tab + (b & UI_PLUS ? 1 : TABS - 1)) % TABS; g_open = 0; }
		else if (g_tab == T_TOOLS) {
			if (b & UI_UP) g_tool = (g_tool + TOOLS - 1) % TOOLS;
			if (b & UI_DOWN) g_tool = (g_tool + 1) % TOOLS;
		} else if (g_open) {
			if ((b & UI_UP) && g_ai) g_ai--;
			if (b & UI_DOWN) g_ai++;                 /* (the drawing keeps it in range) */
			if (b & UI_RIGHT) { g_ai += g_shown > 1 ? g_shown : 1; g_atop = g_ai; }
			if (b & UI_LEFT) g_ai = g_ai > 3 ? g_ai - 3 : 0;
			if (b & UI_1) { g_filter = (g_filter + 1) % 3; g_ai = g_atop = 0; }
			if (b & UI_2) { g_sort = (g_sort + 1) % 3; g_ai = g_atop = 0; }
			if (b & UI_B) g_open = 0;
		} else {
			if (b & UI_UP) pick_game(at[g_tab].i - 1);
			if (b & UI_DOWN) pick_game(at[g_tab].i + 1);
			if ((b & (UI_A | UI_RIGHT)) && ngs) { g_open = 1; b = 0; g_ai = g_atop = 0; }
			if ((b & UI_2) && g_lib != LIB_SIGNED_OUT) data_refresh();
		}
		data_unlock();
		if (b & UI_HOME) return TOOL_EXIT;
		if ((b & UI_A) && (g_tab == T_TOOLS || (!g_open && g_lib == LIB_SIGNED_OUT))) {
			if (g_tab != T_TOOLS) { g_tab = T_TOOLS; g_tool = TOOL_SIGN_IN; }
			g_open = 1;
			ui_clear();
			return g_tool;
		}
		if (dirty || seen != g_data_v) { seen = g_data_v; draw(); dirty = 0; app_show(&in); }
		else if (moved) app_show(&in);
		last = in;
	}
}

/* ---- a tool's text ---- */
static void show_text(void)
{
	static const ui_in none = { 0, 0, 0, 0 };
	draw();
	app_show(&none);
}

void ui_clear(void) { memset(lg, 0, sizeof lg); lg_n = 0; }

int ui_printf(const char *fmt, ...)
{
	static char t[1024];
	const char *p;
	va_list ap;
	int n;
	va_start(ap, fmt);
	n = vsnprintf(t, sizeof t, fmt, ap);
	va_end(ap);
	for (p = t; *p; p++) {
		char *l = lg[lg_n % LOG_LINES];
		size_t k = strlen(l);
		if (*p == '\n') { lg_n++; lg[lg_n % LOG_LINES][0] = 0; }
		else if (*p == '\r') l[0] = 0;
		else if ((*p != ' ' || k) && k < sizeof lg[0] - 1) { l[k] = *p; l[k + 1] = 0; }
	}
	show_text();
	return n;
}

void ui_wait(void)
{
	ui_in in;
	g_more = 1;
	show_text();
	do app_frame(&in); while (!in.down);
	g_more = 0;
}

/* ---- the keyboard ---- */
static const char *const rows[] = {
	"1234567890-=!@#$",
	"qwertyuiop[]%^&*",
	"asdfghjkl;'()_+~",
	"zxcvbnm,./?<>{}|",
	"QWERTYUIOPASDFGH",
	"JKLZXCVBNM:\"`\\ ",
};
#define NROWS 6
#define NCOLS 16

int ui_keyboard(const char *prompt, char *out, int cap, int hide)
{
	int r = 1, c = 0, n = (int)strlen(out), i, j, k, dirty = 1;
	ui_in in, last = { 0, 0, 0, 0 };
	for (;;) {
		int moved;
		if (dirty) {
			int x = side(), w = g_w - 2 * x, kw = w / NCOLS, f = side();
			char t[132];
			hits = 0;
			gfx_clip(0, 0, 0, 0);
			gfx_rect(0, 0, g_w, SCR_H, BG);
			gfx_rect(0, FOOT, g_w, SCR_H - FOOT, BAR);
			gfx_text_fit(x, 28, w, FONT_TITLE, HEADING, prompt);
			framed(x, 66, w, 46, 6, BAR, EDGE, 2);
			for (i = 0; i < n && i < 130; i++) t[i] = hide ? '*' : out[i];
			t[i] = 0;
			for (k = 0; gfx_width(FONT_TITLE, t + k) > w - 40; k++) ;
			i = gfx_text(x + 14, 77, FONT_TITLE, HEADING, t + k);
			gfx_rect(x + 16 + i, 76, 3, 26, LINK);
			for (i = 0; i < NROWS; i++)
				for (j = 0; j < NCOLS; j++) {
					int kx = x + j * kw, ky = 130 + i * 47, sel = i == r && j == c;
					char s[2] = { rows[i][j], 0 };
					if (!s[0]) break;
					if (sel) framed(kx + 2, ky, kw - 4, 41, 5, PICKED, LINK, 3); else gfx_round(kx + 2, ky, kw - 4, 41, 5, BOX);
					if (s[0] == ' ') gfx_rect(kx + kw / 4, ky + 26, kw / 2, 3, HEADING);
					else gfx_text(kx + (kw - gfx_width(FONT_TITLE, s)) / 2, ky + 8, FONT_TITLE, HEADING, s);
					spot(kx, ky, kw, 47, H_KEY, i * NCOLS + j);
				}
			f = hint(f, "A", "Type"); f = hint(f, "B", "Delete"); f = hint(f, "+", "Done"); hint(f, "HOME", "Cancel");
		}
		app_frame(&in);
		moved = in.point != last.point || in.x != last.x || in.y != last.y;
		k = under(&in);
		if (k >= 0 && (moved || (in.down & UI_A)) && hit[k].i != r * NCOLS + c) { r = hit[k].i / NCOLS; c = hit[k].i % NCOLS; dirty = 2; }
		if (in.down & UI_HOME) return -1;
		if (in.down & UI_PLUS) return n;
		if (in.down & UI_UP) r = (r + NROWS - 1) % NROWS;
		if (in.down & UI_DOWN) r = (r + 1) % NROWS;
		if (in.down & UI_LEFT) c = (c + NCOLS - 1) % NCOLS;
		if (in.down & UI_RIGHT) c = (c + 1) % NCOLS;
		if (!rows[r][c]) c = (in.down & UI_RIGHT) ? 0 : (int)strlen(rows[r]) - 1;
		if ((in.down & UI_A) && n < cap - 1) { out[n++] = rows[r][c]; out[n] = 0; }
		if ((in.down & UI_B) && n > 0) out[--n] = 0;
		if (in.down) dirty = 2;
		if (dirty == 1) { app_show(&in); dirty = 0; }        /* just drawn */
		else if (dirty) dirty = 1;                            /* draw it on the next round */
		else if (moved) app_show(&in);
		last = in;
	}
}
