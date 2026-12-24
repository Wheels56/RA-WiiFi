/* gfx.c: see gfx.h */
#include <string.h>
#include <stdio.h>
#include "gfx.h"

__asm__(
#ifdef __powerpc__
	".section .rodata\n.balign 4\n.globl font_bin\nfont_bin:\n.incbin \"" FONT_BIN "\"\n.previous\n"
#else
	".section .rodata\n.balign 4\n.globl font_bin\nfont_bin:\n.incbin \"" FONT_BIN "\"\n.text\n"
#endif
);
extern const uint8_t font_bin[];

uint32_t g_scr[SCR_W * SCR_H];
int g_w = 854;
static int g_wide = 1, cx0, cy0, cx1 = SCR_W, cy1 = SCR_H;

static uint32_t u16be(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t u32be(const uint8_t *p) { return u16be(p) << 16 | u16be(p + 2); }

static int px(int x) { return g_wide ? (x * 640 + (x < 0 ? -427 : 427)) / 854 : x; }

void gfx_init(int wide) { g_wide = wide; g_w = wide ? 854 : 640; gfx_clip(0, 0, 0, 0); }

void gfx_clip(int x, int y, int w, int h)
{
	if (!w) { cx0 = cy0 = 0; cx1 = SCR_W; cy1 = SCR_H; return; }
	cx0 = px(x); cx1 = px(x + w); cy0 = y; cy1 = y + h;
	if (cx0 < 0) cx0 = 0;
	if (cy0 < 0) cy0 = 0;
	if (cx1 > SCR_W) cx1 = SCR_W;
	if (cy1 > SCR_H) cy1 = SCR_H;
}

/* a: 0..256 */
static inline uint32_t mix(uint32_t d, uint32_t s, uint32_t a)
{
	uint32_t rb = ((d & 0xFF00FF) * (256 - a) + (s & 0xFF00FF) * a) >> 8;
	uint32_t g = ((d & 0x00FF00) * (256 - a) + (s & 0x00FF00) * a) >> 8;
	return (rb & 0xFF00FF) | (g & 0x00FF00);
}

static void span(int x0, int x1, int y, uint32_t c)
{
	uint32_t *p;
	if (y < cy0 || y >= cy1) return;
	if (x0 < cx0) x0 = cx0;
	if (x1 > cx1) x1 = cx1;
	for (p = g_scr + y * SCR_W + x0; x0 < x1; x0++) *p++ = c;
}

void gfx_rect(int x, int y, int w, int h, uint32_t c)
{
	int i;
	for (i = 0; i < h; i++) span(px(x), px(x + w), y + i, c);
}

/* how much of the pixel (column i, row j from the corner's outer edge) a round corner covers, 0..256 */
static uint32_t corner(int i, int j, int r)
{
	int a, b, n = 0, rr = r * 8;
	for (b = 1; b < 8; b += 2)
		for (a = 1; a < 8; a += 2) {
			int dx = rr - (g_wide ? ((i * 8 + a) * 854) / 640 : i * 8 + a), dy = rr - (j * 8 + b);
			if (dx <= 0 || dy <= 0 || dx * dx + dy * dy <= rr * rr) n++;
		}
	return (uint32_t)n * 16;
}

static uint32_t cover(int i, int j, int w, int h, int r)
{
	int ii = i < w - 1 - i ? i : w - 1 - i, jj = j < h - 1 - j ? j : h - 1 - j;
	return ii < r && jj < r ? corner(ii, jj, r) : 256;
}

void gfx_round(int x, int y, int w, int h, int r, uint32_t c)
{
	int x0 = px(x), x1 = px(x + w), i, j;
	if (r * 2 > h) r = h / 2;
	if (r * 2 > w) r = w / 2;
	for (j = 0; j < h; j++) {
		if (j >= r && j < h - r) { span(x0, x1, y + j, c); continue; }
		if (y + j < cy0 || y + j >= cy1) continue;
		if (x1 - x0 > 2 * r) span(x0 + r, x1 - r, y + j, c);
		for (i = 0; i < x1 - x0; i++) {
			int X = x0 + i;
			if (i == r && x1 - x0 > 2 * r) { i = x1 - x0 - r - 1; continue; }
			if (X < cx0 || X >= cx1) continue;
			g_scr[(y + j) * SCR_W + X] = mix(g_scr[(y + j) * SCR_W + X], c, cover(i, j, x1 - x0, h, r));
		}
	}
}

/* ---- text ---- */
static const uint8_t *face(int f) { return font_bin + 6 + 8 * (f + (g_wide ? 5 : 0)); }

static const uint8_t *glyph(const uint8_t *fc, uint32_t c)
{
	const uint8_t *t = font_bin + u32be(fc + 4);
	int lo = 0, hi = (int)u16be(fc) - 1;
	while (lo <= hi) {
		int m = (lo + hi) / 2;
		uint32_t v = u16be(t + 12 * m);
		if (v == c) return t + 12 * m;
		if (v < c) lo = m + 1; else hi = m - 1;
	}
	return c == '?' ? t : glyph(fc, '?');
}

static uint32_t utf8(const char **s)
{
	const uint8_t *p = (const uint8_t *)*s;
	uint32_t c = *p++;
	int n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
	if (n) c &= 0x3F >> n;
	while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
	*s = (const char *)p;
	return c == 0xA0 ? ' ' : c;
}

/* width in 1/64 screen pixels of the first n bytes (n < 0: all) */
static int width64(int f, const char *s, int n)
{
	const uint8_t *fc = face(f);
	const char *e = n < 0 ? s + strlen(s) : s + n;
	int w = 0;
	while (s < e) w += (int)u16be(glyph(fc, utf8(&s)) + 6);
	return w;
}

static int virt(int w64) { return g_wide ? (w64 * 427 / 320 + 63) / 64 : (w64 + 63) / 64; }
int gfx_width(int f, const char *s) { return virt(width64(f, s, -1)); }
int gfx_line(int f) { return face(f)[2]; }

static int draw(int x, int y, int f, uint32_t rgb, const char *s, const char *e)
{
	const uint8_t *fc = face(f);
	int X = (g_wide ? x * 640 * 64 / 854 : x * 64), start = X, base = y + fc[3] + (fc[2] - fc[3]) / 4;
	while (s < e) {
		const uint8_t *g = glyph(fc, utf8(&s)), *p = font_bin + u32be(g + 8);
		int w = g[2], h = g[3], i, j, sx = ((X + 32) >> 6) + (int8_t)g[4], sy = base + (int8_t)g[5];
		for (j = 0; j < h; j++, p += (w + 1) / 2) {
			uint32_t *d = g_scr + (sy + j) * SCR_W + sx;
			if (sy + j < cy0 || sy + j >= cy1) continue;
			for (i = 0; i < w; i++) {
				uint32_t a = i & 1 ? p[i >> 1] & 15 : p[i >> 1] >> 4;
				if (a && sx + i >= cx0 && sx + i < cx1) d[i] = mix(d[i], rgb, a * 273 >> 4);
			}
		}
		X += (int)u16be(g + 6);
	}
	return virt(X - start);
}

int gfx_text(int x, int y, int f, uint32_t rgb, const char *s) { return draw(x, y, f, rgb, s, s + strlen(s)); }

int gfx_text_fit(int x, int y, int w, int f, uint32_t rgb, const char *s)
{
	const char *p = s, *fit = s;
	int dots;
	if (gfx_width(f, s) <= w) return gfx_text(x, y, f, rgb, s);
	dots = gfx_width(f, "\xE2\x80\xA6");
	while (*p) {
		(void)utf8(&p);
		if (virt(width64(f, s, (int)(p - s))) + dots > w) break;
		fit = p;
	}
	while (fit > s && fit[-1] == ' ') fit--;
	w = draw(x, y, f, rgb, s, fit);
	return w + gfx_text(x + w, y, f, rgb, "\xE2\x80\xA6");
}

const char *gfx_wrap(const char *s, int f, int w, char *out, int cap)
{
	const char *p = s, *brk = 0;
	int n;
	for (;;) {
		const char *q = p;
		if (!*p || *p == '\n') { brk = p; break; }
		if (*p == ' ' && p > s) brk = p;
		(void)utf8(&q);
		if (virt(width64(f, s, (int)(q - s))) > w && p > s) { if (!brk) brk = p; break; }
		p = q;
	}
	n = (int)(brk - s);
	if (n > cap - 1) n = cap - 1;
	memcpy(out, s, (size_t)n);
	out[n] = 0;
	if (*brk == '\n') return brk + 1;
	while (*brk == ' ') brk++;
	return *brk ? brk : 0;
}

/* ---- pictures ---- */
void gfx_image(int x, int y, int size, int r, const uint16_t *im, int grey)
{
	int x0 = px(x), w = px(x + size) - x0, h = size, i, j, a, b;
	for (j = 0; j < h; j++) {
		if (y + j < cy0 || y + j >= cy1) continue;
		for (i = 0; i < w; i++) {
			uint32_t R = 0, G = 0, B = 0, n = 0, c, *d;
			int u0 = i * IMG / w, u1 = (i + 1) * IMG / w, v0 = j * IMG / h, v1 = (j + 1) * IMG / h;
			if (x0 + i < cx0 || x0 + i >= cx1) continue;
			if (u1 == u0) u1++;
			if (v1 == v0) v1++;
			for (b = v0; b < v1; b++)
				for (a = u0; a < u1; a++) {
					uint32_t t = im[b * IMG + a];
					R += t >> 11 << 3 | t >> 13; G += (t >> 5 & 63) << 2 | (t >> 9 & 3); B += (t & 31) << 3 | (t >> 2 & 7);
					n++;
				}
			R /= n; G /= n; B /= n;
			if (grey) { c = (R * 77 + G * 150 + B * 29) >> 8; c = 24 + c * 110 / 256; R = G = B = c; }
			d = g_scr + (y + j) * SCR_W + x0 + i;
			*d = mix(*d, R << 16 | G << 8 | B, cover(i, j, w, h, r));
		}
	}
}
