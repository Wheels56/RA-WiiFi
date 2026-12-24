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
 * With the trophy, a chime plays on the first Wii Remote (see "chime" below).
 *
 * The cIOS module says what to show through the mailbox at the "RAWiiPop"
 * marker. Position-independent: no globals, all data comes after the code. */

typedef unsigned int u32;
typedef int s32;
typedef unsigned char u8;
typedef signed char s8;
typedef short s16;
typedef unsigned short u16;

#define VI_VTR    (*(volatile unsigned short *)0xCC002000)
#define VI_HSW    (*(volatile unsigned short *)0xCC002048)
                                 /* (the search starts at 0x80004000: entry.S) */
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

#define NOTES     6              /* resonators in the chime */
#define PACKET    40             /* samples in one packet to the remote: 1/150 s */
#define LEAD      4              /* silent packets first (as many as entry.S asks for) */
#define PACKETS   150            /* the chime, with a little silence at the end */

/* chime steps */
enum { QUIET, OPENING, SENDING, DONE };

typedef s32 (*fn_control)(s32 remote, u32 command, void *callback);
typedef s32 (*fn_remote)(s32 remote);
typedef void (*fn_alarm)(void *alarm, u32 unused, u32 start_hi, u32 start_lo, u32 every_hi, u32 every_lo, void *handler);

struct chime {
	u32 alarm[12];               /* the game's OSAlarm; first, so the handler finds the rest */
	u32 control, enabled, send, can_send, periodic;   /* the game's functions; 0 = not found */
	u32 wait, packet;            /* (wait: also counts late packets) */
	u8 step;
	u8 opened;                   /* we turned the speaker on, so we turn it off */
	u8 hush;                     /* silent packets to send: the remote's decoder starts afresh (entry.S sets it) */
	u8 spare;
	s32 pred;
	u32 size;                    /* what the remote's decoder has */
	s32 y[NOTES][2];
};
struct note { s16 k, amp; u16 r2; u8 from, to; };   /* from, to: packets */

/* The command has a 32-byte cache line to itself: the ARM writes whole lines
 * back, and so does this processor, so nothing else that changes may share it. */
struct data {
	u32 magic[2];                /* "RAWiiPop" */
	u32 cmd;                     /* written by the cIOS: number << 8 | icon; a new value starts it */
	/* fixed: fills the cache line (nothing this processor writes may be in it) */
	u32 pad;
	u8 size[8];                  /* loading dots: radius squared (quarter pixels / 4), leading dot first */
	u16 at[4];                   /* where in art: trophy, check, small and full glimmer */
	/* this processor's own (next cache line) */
	u32 started;                 /* entry.S: instruction cache cleared */
	u32 next;                    /* address of the game's "next picture" variable; 0 = not found yet */
	u32 scan;                    /* where the search has got to */
	u32 cur;                     /* command being shown */
	u32 t0;                      /* time base when it started */
	u32 icon;                    /* NONE when it has finished */
	struct chime ch;
	/* fixed from here on */
	struct note note[NOTES];
	u32 pal[14];                 /* YUYV words; 0 = see-through */
	s8 dot[8][2];                /* loading dots: centres, quarter pixels */
	u8 art[];                    /* runs of pixels: (length - 1) << 4 | colour */
};

/* the function that a is in or after: back to its first instruction */
static __attribute__((noinline)) u32 before(u32 a, u32 first)
{
	u32 i;
	for (i = 0; i < 64; i++)
		if (*(const u32 *)(a -= 4) == first)
			return a;
	return 0;
}

/* Finds VISetNextFrameBuffer() by the instructions the loader's hook looks
 * for, then reads the variable's address out of the code just before them:
 *   lis rN,hi / addi rN,rN,lo / stw rM,off(rN)   */
static void find_next(struct data *d)
{
	const u32 *p = (const u32 *)d->scan, *e = p + SCAN_STEP / 4;
	struct chime *c = &d->ch;
	do {
		s32 i;
		u32 base = 0, have = 0, two = p[1] + p[2], three = two + p[3];   /* (sums: shorter than comparing each) */
		/* the remote's functions: WPADControlSpeaker (just before the next one),
		 * WPADSendStreamData, OSSetPeriodicAlarm */
		if (p[0] == 0x9421FA00u && p[1] == 0x7C0802A6u && !c->send)
			c->enabled = before(c->control = (u32)p, 0x9421FFF0u);   /* WPADIsSpeakerEnabled */
		if (p[0] == 0x57861E38u && two == 0x7140002Du)   /* 38600018 38E00015 */
			c->can_send = before(c->send = before((u32)p, 0x9421FF80u), 0x9421FFE0u);   /* WPADCanSendStreamData */
		if (p[0] == 0x93FA001Cu && three == 0x7B67DA68u)   /* 7C7F1B78 7F64DB78 7F83E378 */
			c->periodic = (u32)(p - 12);
		if (p[0] != 0x7CE33B78u || three != 0xA9F500B8u)   /* 38870034 38A70038 38C7004C */
			continue;                /* (to the while) */
		for (i = -8; i < 0; i++) {
			u32 w = p[i];
			if ((w >> 16) == 0x3CE0) {                       /* lis r7 */
				base = w << 16;
				have = 1;
			} else if (have && (w >> 16) == 0x38E7) {        /* addi r7,r7 */
				base += (u32)(s32)(short)w;
			} else if (have && (w & 0xFC1F0000u) == 0x90070000u) {
				d->next = base + (u32)(s32)(short)w;     /* stw rM,off(r7) */
				break;
			}
		}
	} while (++p < e);
	d->scan = (u32)e;
}

static u32 now(void)
{
	u32 t;
	__asm__ volatile("mftb %0" : "=r"(t));
	return t;
}

/* ---- chime ----
 * Four rising notes on the first Wii Remote's speaker, through the game's own
 * remote library (every game's HOME menu has it). The remote takes 6000 samples a
 * second, 4 bits each, 40 to a packet; the library holds one packet at a time, so
 * they're sent from a timer of the game's, 150 a second, as the HOME menu does.
 * The notes are made here, by decaying resonators: a recording wouldn't fit. */

/* how far from the data the timer and the two hooks are (negative; link.ld) */
extern char tick_at[], send_hook_at[], control_hook_at[];

/* While the chime plays, the game's own remote sounds are muted: two senders at once crackle.
 * The first instruction of its send and control functions becomes a branch to entry.S. The
 * game's packets are taken as sent, so its sound goes on, unheard. Its commands go through. */
extern s32 send_over(s32 remote, const void *data, u32 bytes, u32 from);   /* the game's send, past the branch */

/* puts the branch in, or the function's own instruction back */
static __attribute__((noinline)) void flip(u32 at, u32 first, u32 hook)
{
	*(volatile u32 *)at ^= first ^ (0x48000000u | ((hook - at) & 0x3FFFFFCu));
	__asm__ volatile("dcbst 0,%0; sync; icbi 0,%0; isync" : : "r"(at) : "memory");
}

static __attribute__((noinline)) void mute(struct data *d)
{
	flip(d->ch.send, 0x9421FF80u, (u32)d + (u32)send_hook_at);
	flip(d->ch.control, 0x9421FA00u, (u32)d + (u32)control_hook_at);
}

/* the timer: runs in an interrupt, so no floating point */
void chime_tick(struct chime *c)
{
	const struct note *t = ((struct data *)((u8 *)c - __builtin_offsetof(struct data, ch)))->note;
	u8 out[PACKET / 2];
	s32 i, j, n = (s32)c->packet - LEAD;
	u32 acc = 0;

	if (c->step != SENDING)
		return;
	if (!((fn_remote)c->can_send)(0)) {
		if (++c->wait > 600)
			c->step = DONE;                 /* 4 seconds: remote gone */
		return;
	}
	for (j = 0; j < NOTES; j++)
		if (n == t[j].from) {
			c->y[j][0] = t[j].amp;
			c->y[j][1] = 0;
		}
	for (i = 0; i < PACKET; i++) {
		s32 s = 0;
		u32 code, size = c->size, m;
		for (j = 0; j < NOTES; j++) {
			s32 a = c->y[j][0], b = c->y[j][1];
			if ((u32)n >= t[j].to) {                /* the note's end: fade in a few ms (before the start too) */
				a -= a >> 5;
				b -= b >> 5;
			}
			s += b;
			c->y[j][0] = ((t[j].k * a) >> 14) - ((t[j].r2 * b) >> 15);
			c->y[j][1] = a;
		}
		/* Yamaha ADPCM, keeping step with the remote's decoder */
		if (c->hush) {
			s = c->pred = 0;
			size = 127;
		}
		s -= c->pred;
		m = (u32)(s < 0 ? -s : s) * 4 / size;
		if (m > 7)
			m = 7;
		code = m;
		j = (s32)(size * (2 * m + 1) >> 3);
		if (s < 0) {
			code += 8;
			j = -j;
		}
		c->pred += j;
		size = size * (m < 4 ? 230 : m * 102 + (m >> 1) - 103) >> 8;   /* 307, 409, 512, 614 */
		if (size < 127)
			size = 127;
		if (size > 24576)
			size = 24576;
		c->size = size;
		acc = acc << 4 | code;
		out[i >> 1] = (u8)acc;                   /* first sample in the high half */
	}
	if (c->hush)
		c->hush--;
	send_over(0, out, sizeof out, c->send + 4);
	if (++c->packet >= LEAD + PACKETS)
		c->step = DONE;
}

/* once a frame: turns the speaker on, starts the timer, and puts all back after */
static void chime_frame(struct data *d)
{
	struct chime *c = &d->ch;
	fn_control control = (fn_control)c->control;
	u32 w = c->wait++;

	if (c->step == OPENING) {
		if (w == 0) {
			c->packet = 0;                   /* (counts the extra frames below) */
			c->opened = !((fn_remote)c->enabled)(0);
			if (c->opened)
				control(0, 1, 0);        /* on: takes the remote a few frames */
		} else if (w == 12) {
			if (!((fn_remote)c->enabled)(0)) {
				c->wait = 12;            /* the remote hasn't answered yet: look again */
				if (++c->packet > 90)
					c->step = QUIET; /* no remote */
			} else {
				mute(d);
				control(0, 4, 0);        /* play: the remote's decoder starts afresh */
			}
		} else if (w == 16) {
			c->packet = c->wait = 0;
			c->step = SENDING;
			((fn_alarm)c->periodic)(c, 0, 0, 0, 0, TB_SEC / 150,
			                        (u8 *)d + (u32)tick_at);
		}
	} else if (c->step == DONE) {
		/* OSCancelAlarm: the next function; newer games pad to 16 bytes */
		((void (*)(void *))(c->periodic + (*(u32 *)(c->periodic + 0x84) ? 0x84 : 0x90)))(c);
		mute(d);                         /* the game's sounds are heard again */
		if (c->opened)
			control(0, 0, 0);                /* off */
		c->step = QUIET;
	}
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
	const u8 *src = 0;                   /* picture being unpacked; 0 = no glimmer */
	u32 run = 0, col = 0;

	if (d->scan < SCAN_TO)
		find_next(d);
	if (!d->next)
		return;
	cmd = ((volatile struct data *)((u32)d | UNCACHED))->cmd;
#ifdef DEMO                                  /* test builds: each icon in turn */
	cmd = *(volatile u32 *)0xC0002FF8 / DEMO;
	cmd = cmd ? cmd << 8 | (cmd % 3 + 1) : 0;
#endif
	if (cmd != d->cur) {
		d->cur = cmd;
		d->icon = cmd & 255;
		d->t0 = now();
		if (d->icon == TROPHY && !d->ch.step && d->ch.enabled && d->ch.can_send && d->ch.periodic) {
			d->ch.step = OPENING;
			d->ch.wait = 0;
		}
	}
	chime_frame(d);
	t = now() - d->t0;
	if (t >> 16 >= (d->icon == LOADING ? LOAD_MAX >> 16 : SHOW >> 16))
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
		src = d->art + d->at[(t & 7) != 0 && (t & 7) != 5 ? 3 : 2];
	for (y = -RAYS; y < N; y++, xfb += 2 * line) {
		if (y < 0 && !src)
			continue;
		if (y == 0) {
			src = d->art + d->at[d->icon != TROPHY];
			run = 0;
		}
		for (x = 0; x < N; x++) {
			u32 c;
			if (d->icon == LOADING) {
				c = dots(d, x, y, t);
			} else {
				if (!run--) {
					col = *src++;
					run = col >> 4;
				}
				c = d->pal[col & 15];
			}
			if (c) {
				((volatile u32 *)xfb)[x] = c;
				((volatile u32 *)(xfb + line))[x] = c;
			}
		}
	}
}
