/* extras.c: see extras.h (Wii + PC module, RA_LINK_NET builds). */
#include <string.h>

#include "ios.h"
#include "ipc.h"
#include "syscalls.h"
#include "types.h"

#include "ra_build.h"
#include "swi_mload.h"
#include "vi.h"

#if RA_LINK_NET

#define ALIGNED32 __attribute__((aligned(32)))
#define VBI_COUNTER 0x00002FF8u

#include "cheat_scan.h"
#include "game_table.h"
#include "icon_box.h"
#include "extras.h"

/* Leave the game's interrupt table alone until it has surely started: the
 * Wii-only module waits this long too (30 s, then Wi-Fi). */
#define REFRESH_AFTER_MS 35000u

static u32 ex_cheats;

static u32 ex_clock_ms(void)
{
	static u32 last, acc, ms;
	u32 t = vi_read_hw_timer();
	if (!last) last = t;
	acc += t - last;
	last = t;
	ms += acc / 1898u;
	acc %= 1898u;
	return ms;
}

void ra_extras_start(const u8 *game_id)
{
	const volatile u8 *p;
	__asm__ volatile("mov %0, #0" : "=r"(p));   /* (address 0: the game's 0x80000000) */
	os_sync_before_read((void *)0, 32);
	g_disc_ver = p[7];
	g_nand_state = nand_lookup(game_id, g_disc_ver);
	(void)ex_clock_ms();
}

u32 ra_extras_disc_version(void) { return g_disc_ver; }
const char *ra_extras_hash(void) { return g_nand_state == 1 ? g_nand_hash : 0; }
void ra_extras_icon(u32 icon) { icon_set(icon); }
u32 ra_extras_cheats(void) { return ex_cheats == CHEATS_FOUND; }

void ra_extras_step(void)
{
	static u32 last_scan, prev, last_change, runs, seen;
	u32 now = ex_clock_ms(), cur;

	/* the frame counter: standing still? how often has the game's hook run? */
	os_sync_before_read((void *)VBI_COUNTER, 4);
	cur = *(volatile u32 *)VBI_COUNTER;
	if (!seen || cur != prev) {
		if (seen)
			runs += cur - prev < 600u ? cur - prev : 1u;
		seen = 1;
		prev = cur;
		last_change = now;
	}

	/* cheat codes, and where the icon code is: once a second until it's found,
	 * then every 5 s (codes can be added mid-game) */
	if (!last_scan || now - last_scan >= (cheat_scan_icons ? 5000u : 1000u)) {
		u32 c = cheat_scan();
		last_scan = now ? now : 1u;
		if (ex_cheats != CHEATS_FOUND)
			ex_cheats = c;
	}
	icon_send();
	if (now >= REFRESH_AFTER_MS)
		rf_step(now, now - last_change, cur, runs, ex_cheats == CHEATS_FRAME_CODE_ONLY && cheat_scan_icons);
}

#endif /* RA_LINK_NET */
