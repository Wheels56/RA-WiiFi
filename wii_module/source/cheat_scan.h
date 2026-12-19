/* cheat_scan.h: are cheat codes loaded? (both RA-WiiFi modules)
 *
 * With Ocarina on, USB Loader GX copies the Gecko code handler and the game's
 * .gct codes into low MEM1: the code list starts with 00D0C0DE 00D0C0DE and
 * ends with F0000000 00000000, between the handler (0x1800) and the frame
 * counter at 0x2FF8. The only code RA-WiiFi itself uses is the frame counter
 * (wiionly/make_frame_gct.py); any other code counts as a cheat, and hardcore
 * mode is switched off. (Codes loaded some other way, or changed game files,
 * aren't seen here.)
 *
 * Include after the IOS headers (needs os_sync_before_read and u32). */
#ifndef CHEAT_SCAN_H
#define CHEAT_SCAN_H

#define CHEAT_SCAN_LO  0x00001800u
#define CHEAT_SCAN_HI  0x00002FF8u

enum { CHEATS_NO_CODES = 0, CHEATS_FRAME_CODE_ONLY = 1, CHEATS_FOUND = 2 };

/* The frame counter: C0 code of 3 lines (lis/lwz/addi/stw/blr/nop). */
static const u32 cheat_scan_frame_code[8] = {
	0xC0000000u, 0x00000003u, 0x3D60C000u, 0x818B2FF8u,
	0x398C0001u, 0x918B2FF8u, 0x4E800020u, 0x60000000u,
};

static u32 cheat_scan(void)
{
	const volatile u32 *w = (const volatile u32 *)CHEAT_SCAN_LO;
	const u32 n = (CHEAT_SCAN_HI - CHEAT_SCAN_LO) / 4u;
	u32 i, j, k;

	os_sync_before_read((void *)CHEAT_SCAN_LO, CHEAT_SCAN_HI - CHEAT_SCAN_LO);
	for (i = 0; i + 1 < n; i++) {
		if (w[i] != 0x00D0C0DEu || w[i + 1] != 0x00D0C0DEu)
			continue;
		for (j = i + 2; j + 1 < n; j += 2)   /* codes are 8-byte lines */
			if (w[j] == 0xF0000000u && w[j + 1] == 0)
				break;
		if (j + 1 >= n)
			return CHEATS_FOUND;   /* no end before the counter: bigger than ours */
		if (j == i + 2)
			return CHEATS_FRAME_CODE_ONLY;   /* an empty list */
		if (j - (i + 2) != 8u)
			return CHEATS_FOUND;
		for (k = 0; k < 8u; k++)
			if (w[i + 2 + k] != cheat_scan_frame_code[k])
				return CHEATS_FOUND;
		return CHEATS_FRAME_CODE_ONLY;
	}
	return CHEATS_NO_CODES;
}

#endif
