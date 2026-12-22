/* cheat_scan.h: are cheat codes loaded? (both RA-WiiFi modules)
 *
 * With Ocarina on, USB Loader GX copies the Gecko code handler and the game's
 * .gct codes into low MEM1: the code list starts with 00D0C0DE 00D0C0DE and
 * ends with F0000000 00000000, between the handler (0x1800) and the frame
 * counter at 0x2FF8. The only codes RA-WiiFi itself uses are the frame counter
 * (wiionly/make_frame_gct.py) and the frame counter with on-screen icons
 * (wii_popup, recognised by checksum); any other code counts as a cheat, and
 * hardcore mode is switched off. (Codes loaded some other way, or changed game files,
 * aren't seen here.)
 *
 * Include after the IOS headers (needs os_sync_before_read and u32). */
#ifndef CHEAT_SCAN_H
#define CHEAT_SCAN_H

#include "../../wii_popup/popup_id.h"

#define CHEAT_SCAN_LO  0x00001800u
#define CHEAT_SCAN_HI  0x00002FF8u

enum { CHEATS_NO_CODES = 0, CHEATS_FRAME_CODE_ONLY = 1, CHEATS_FOUND = 2 };

/* The frame counter: C0 code of 3 lines (lis/lwz/addi/stw/blr/nop). */
static const u32 cheat_scan_frame_code[8] = {
	0xC0000000u, 0x00000003u, 0x3D60C000u, 0x818B2FF8u,
	0x398C0001u, 0x918B2FF8u, 0x4E800020u, 0x60000000u,
};

/* Physical address of the icon code's "RAWiiPop" marker, 0 = not loaded. The
 * word 8 bytes after it says what to show (wii_popup/popup.c). */
static u32 cheat_scan_icons;

static int cheat_scan_is_popup(const volatile u32 *c)
{
	u32 a = 0x811C9DC5u, b = 0x52415769u, k;
	for (k = 0; k < POPUP_WORDS; k++) {
		if (k == POPUP_MARK + 2u)
			k += POPUP_VAR;              /* the words that change while it runs */
		a = (a ^ c[k]) * 0x01000193u;
		b = (b + c[k]) * 0x9E3779B1u;
		b ^= b >> 15;
	}
	return a == POPUP_MIX_A && b == POPUP_MIX_B;
}

static u32 cheat_scan(void)
{
	const volatile u32 *w = (const volatile u32 *)CHEAT_SCAN_LO;
	const u32 n = (CHEAT_SCAN_HI - CHEAT_SCAN_LO) / 4u;
	u32 i, j, k, icons = 0, ret = CHEATS_NO_CODES;

	os_sync_before_read((void *)CHEAT_SCAN_LO, CHEAT_SCAN_HI - CHEAT_SCAN_LO);
	for (i = 0; i + 1 < n; i++) {
		if (w[i] != 0x00D0C0DEu || w[i + 1] != 0x00D0C0DEu)
			continue;
		ret = CHEATS_FOUND;
		j = i + 2;
		if (j + POPUP_WORDS < n && cheat_scan_is_popup(w + j)) {
			icons = CHEAT_SCAN_LO + (j + POPUP_MARK) * 4u;
			j += POPUP_WORDS;
		} else if (j + 8u < n && w[j] == 0xC0000000u) {
			for (k = 0; k < 8u && w[j + k] == cheat_scan_frame_code[k]; k++)
				;
			if (k == 8u)
				j += 8u;
		}
		if (j + 1 < n && w[j] == 0xF0000000u && w[j + 1] == 0)
			ret = CHEATS_FRAME_CODE_ONLY;   /* nothing but ours (or an empty list) */
		break;
	}
	cheat_scan_icons = icons;
	return ret;
}

#endif
