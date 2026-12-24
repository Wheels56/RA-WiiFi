/* icon_box.h: the on-screen icons and the refresh code for games that need it (both
 * RA-WiiFi modules). Include after cheat_scan.h. */
#ifndef ICON_BOX_H
#define ICON_BOX_H

/* ---- on-screen icons (wii_popup): written into the game's code list ----
 * The hasher app's code file draws them; this only says which one. Without that
 * code loaded (Ocarina off, an older file) nothing is written. */
enum { ICON_NONE, ICON_LOADING, ICON_READY, ICON_TROPHY };
static u32 icon_want, icon_sent, icon_n, icon_writes;

static void icon_set(u32 icon)
{
	icon_want = ++icon_n << 8 | icon;
}

/* runs that code in games that don't hand over a new picture every frame */
#define RF_RD(a)       (*(volatile u32 *)(a))
#define RF_WR(a, v)    (*(volatile u32 *)(a) = (v))
#define RF_FRESH(a)    os_sync_before_read((void *)(a), 32)
#define RF_FLUSH(a)    os_sync_after_write((void *)(a), 32)
#include "../wiionly/wo_refresh.h"

/* pass on the newest one, once the icon code is there */
static void icon_send(void)
{
	if (cheat_scan_icons && icon_sent != icon_want) {
		volatile u32 *m = (volatile u32 *)cheat_scan_icons;
		os_sync_before_read((void *)m, 32);
		if (m[0] == 0x52415769u && m[1] == 0x69506F70u) {   /* "RAWiiPop", still there */
			m[2] = icon_want;                /* (alone in its cache line: popup.c) */
			os_sync_after_write((void *)m, 32);
			icon_sent = icon_want;
			icon_writes++;
		}
	}
}

#endif
