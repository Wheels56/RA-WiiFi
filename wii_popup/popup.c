/* RA-WiiFi on-screen icons: loading dots while signing in and downloading, a
 * check mark for 5 s when the achievements are ready, a trophy for 5 s at an
 * unlock. Bottom right corner.
 *
 * A Gecko C0 code. USB Loader GX's "VBI" hook is the end of the game's
 * VISetNextFrameBuffer(), i.e. the moment the game hands over a finished
 * picture that will be shown from the next refresh. The icon is drawn into
 * THAT picture, never into the one on screen (which is about to go away:
 * drawing there made the first popup flicker).
 *
 * The cIOS module says what to show through the mailbox at the "RAWiiPop"
 * marker. Position-independent: no globals, all data comes after the code. */

typedef unsigned int u32;
typedef int s32;
typedef unsigned char u8;
typedef signed char s8;

#define VI_VTR    (*(volatile unsigned short *)0xCC002000)
#define VI_HSW    (*(volatile unsigned short *)0xCC002048)
#define SCAN_FROM 0x80004000u
#define SCAN_TO   0x80900000u
#define SCAN_STEP 0x40000u       /* bytes searched per call until found */
#define TB_SEC    60750000u      /* time base ticks a second */
#define UNCACHED  0x40000000u    /* 0x8xxxxxxx -> 0xCxxxxxxx */

#define N         24             /* icon size in art pixels; each is 2x2 on screen */
#define RAYS      10             /* rows of glimmer above the trophy */
#define MARGIN    28             /* kept free below and to the right: TVs crop the edges */
#define SHOW      (5u * TB_SEC)  /* check mark and trophy */
#define LOAD_MAX  (180u * TB_SEC) /* loading dots stop by themselves if the module never says more */

enum { NONE, LOADING, READY, TROPHY };

/* The command has a 32-byte cache line to itself: the ARM writes whole lines
 * back, and so does this processor, so nothing else that changes may share it. */
struct data {
	u32 magic[2];                /* "RAWiiPop" */
	u32 cmd;                     /* written by the cIOS: number << 8 | icon; a new value starts it */
	u32 pad[5];
	/* this processor's own (next cache line) */
	u32 started;                 /* entry.S: instruction cache cleared */
	u32 next;                    /* address of the game's "next picture" variable; 0 = not found yet */
	u32 scan;                    /* where the search has got to */
	u32 draws;                   /* pictures drawn into (for tests) */
	u32 cur;                     /* command being shown */
	u32 t0;                      /* time base when it started */
	u32 icon;                    /* NONE when it has finished */
	u32 pad2;
	/* fixed from here on */
	u32 pal[16];                 /* YUYV words; 0 = see-through */
	u8 art[2][N * N / 2];        /* trophy, check: 4 bits a pixel */
	s8 dot[8][2];                /* loading dots: centres, quarter pixels */
	u8 size[8];                  /* radius squared (quarter pixels / 4): leading dot first */
	u8 ray[2][N * RAYS / 2];     /* glimmer: small, full */
};

/* Finds VISetNextFrameBuffer() by the instructions the loader's hook looks
 * for, then reads the variable's address out of the code just before them:
 *   lis rN,hi / addi rN,rN,lo / stw rM,off(rN)   */
static void find_next(struct data *d)
{
	const u32 *p = (const u32 *)(d->scan ? d->scan : SCAN_FROM), *e = p + SCAN_STEP / 4;
	if ((u32)p >= SCAN_TO)
		return;
	for (; p < e; p++) {
		s32 i;
		u32 base = 0, have = 0;
		if (p[0] != 0x7CE33B78u || p[1] != 0x38870034u || p[2] != 0x38A70038u || p[3] != 0x38C7004Cu)
			continue;
		for (i = -8; i < 0; i++) {
			u32 w = p[i];
			if ((w >> 16) == 0x3CE0) {                       /* lis r7 */
				base = w << 16;
				have = 1;
			} else if (have && (w >> 16) == 0x38E7) {        /* addi r7,r7 */
				base += (u32)(s32)(short)w;
			} else if (have && (w & 0xFC1F0000u) == 0x90070000u) {
				d->next = base + (u32)(s32)(short)w;     /* stw rM,off(r7) */
				return;
			}
		}
	}
	d->scan = (u32)e;
}

static u32 now(void)
{
	u32 t;
	__asm__ volatile("mftb %0" : "=r"(t));
	return t;
}

/* colour of art pixel (x, y) of the loading dots; head = the leading dot */
static u32 dots(const struct data *d, s32 x, s32 y, u32 head)
{
	u32 i;
	for (i = 0; i < 8; i++) {
		s32 dx = x * 4 - d->dot[i][0], dy = y * 4 - d->dot[i][1];
		u32 behind = (head - i) & 7;
		if (((dx * dx + dy * dy) >> 3) <= d->size[behind])
			return 0x50805080u + behind * 0x13001300u;    /* dark grey, lighter further back */
	}
	return 0;
}

void popup_frame(struct data *d)
{
	u32 cmd, xfb, line, std, wpl, height, t;
	s32 x, y;
	const u8 *ray = 0;

	if (!d->next) {
		find_next(d);
		return;
	}
	cmd = ((volatile struct data *)((u32)d | UNCACHED))->cmd;
#ifdef DEMO                                  /* test builds: each icon in turn */
	cmd = *(volatile u32 *)0xC0002FF8 / DEMO;
	cmd = cmd ? cmd << 8 | (cmd % 3 + 1) : 0;
#endif
	if (cmd != d->cur) {
		d->cur = cmd;
		d->icon = cmd & 255;
		d->t0 = now();
	}
	t = now() - d->t0;
	if (t >= (d->icon == LOADING ? LOAD_MAX : SHOW))
		d->icon = NONE;
	if (!d->icon)
		return;

	/* picture layout from the video interface: 16-pixel units */
	std = VI_HSW & 255;
	wpl = (VI_HSW >> 8) & 127;
	height = (VI_VTR >> 4) & 0x3FF;
	if (std >= 2 * wpl) {                /* interlaced: each field skips every other line */
		std >>= 1;
		height <<= 1;
	}
	line = std * 32;
	xfb = *(volatile u32 *)d->next & 0x3FFFFFFFu;
#ifdef OLD                                   /* test: the first version's way, the picture on screen */
	xfb = *(volatile u32 *)0xCC00201C;
	xfb = xfb & 0x10000000u ? (xfb & 0xFFFFFFu) << 5 : xfb & 0xFFFFFFu;
	xfb &= ~31u;
#endif
	if (line < 1024 || line > 1440 || height < 400 || height > 580 || (xfb & 31) ||
	    !((xfb >= 0x4000u && xfb + height * line <= 0x01800000u) ||
	      (xfb >= 0x10000000u && xfb + height * line <= 0x14000000u)))
		return;

	/* one YUYV word is two screen pixels: one art pixel wide */
	xfb = (xfb | 0xC0000000u) + (height - MARGIN - 2 * N - 2 * RAYS) * line + (wpl * 16 - MARGIN - 2 * N) * 2;
	t /= TB_SEC / 8;                     /* the dots move on 8 times a second */
	if (d->icon == TROPHY && (t & 7) < 6)    /* glimmer once a second: small, full, small, gone */
		ray = d->ray[(t & 7) != 0 && (t & 7) != 5];
	for (y = -RAYS; y < N; y++, xfb += 2 * line) {
		if (y < 0 && !ray)
			continue;
		for (x = 0; x < N; x++) {
			u32 c;
			if (y < 0) {
				c = ray[((y + RAYS) * N + x) >> 1];
				c = d->pal[x & 1 ? c & 15 : c >> 4];
			} else if (d->icon == LOADING) {
				c = dots(d, x, y, t);
			} else {
				c = d->art[d->icon != TROPHY][(y * N + x) >> 1];
				c = d->pal[x & 1 ? c & 15 : c >> 4];
			}
			if (c) {
				((volatile u32 *)xfb)[x] = c;
				((volatile u32 *)(xfb + line))[x] = c;
			}
		}
	}
	d->draws++;
}
