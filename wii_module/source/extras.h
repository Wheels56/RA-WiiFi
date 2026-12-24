/* extras.h: what the Wii + PC module shares with the Wii-only one: the hasher
 * app's hashes, the on-screen icons and chime, and the look for cheat codes. */
#ifndef RA_EXTRAS_H
#define RA_EXTRAS_H

enum { EXTRA_ICON_NONE, EXTRA_ICON_LOADING, EXTRA_ICON_READY, EXTRA_ICON_TROPHY };

/* All from the RA thread. */
void ra_extras_start(const u8 *game_id);   /* once, when the game has been detected */
void ra_extras_step(void);                 /* often (every few ms): never waits */
void ra_extras_icon(u32 icon);
u32  ra_extras_cheats(void);               /* 1 = codes besides RA-WiiFi's own are loaded */
u32  ra_extras_disc_version(void);
const char *ra_extras_hash(void);          /* 32 characters, or 0: not in the hasher's table */

#endif
