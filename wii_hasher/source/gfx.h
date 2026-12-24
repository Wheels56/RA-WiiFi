/* Drawing for the app's screens, all in software: into a 640x480 RGB picture that main.c
 * shows (test/ui_pc.c: a PC file). Positions are in a picture g_w wide (854 on a 16:9 TV,
 * 640 on 4:3) and 480 high, so circles stay round on both. */
#ifndef GFX_H
#define GFX_H
#include <stdint.h>
#define SCR_W 640
#define SCR_H 480
enum { FONT_SMALL, FONT_TEXT, FONT_BOLD, FONT_TITLE, FONT_KEY };
extern uint32_t g_scr[SCR_W * SCR_H];          /* 0x00RRGGBB */
extern int g_w;
void gfx_init(int wide);
void gfx_clip(int x, int y, int w, int h);     /* w 0 = everything */
void gfx_rect(int x, int y, int w, int h, uint32_t rgb);
void gfx_round(int x, int y, int w, int h, int r, uint32_t rgb);     /* round corners */
int  gfx_text(int x, int y, int font, uint32_t rgb, const char *s);  /* y: top of the line; returns the width */
int  gfx_text_fit(int x, int y, int w, int font, uint32_t rgb, const char *s);   /* cut with "..." to fit */
int  gfx_width(int font, const char *s);
int  gfx_line(int font);                       /* line height */
/* the next line of s that fits in w, word-wrapped, into out; returns where the rest starts, 0 = that was all */
const char *gfx_wrap(const char *s, int font, int w, char *out, int cap);
#define IMG 64                                 /* pictures are kept at 64x64, RGB565 */
void gfx_image(int x, int y, int size, int r, const uint16_t *px, int grey);
#endif
