/* Game copies without the disc's update partition.
 *
 * RetroAchievements' hash reads the first 32 MB of the disc: that's the update partition.
 * USB Loader GX and other tools leave it out of their copies by default, and then the hash
 * is one that RA has never seen. But Nintendo put the same update partition on many discs:
 * the user's own full copy, or disc, of any game with the same version has the missing part.
 * A hash made this way is only used if RetroAchievements knows it. */
#ifndef REBUILD_H
#define REBUILD_H
#include "drives.h"

typedef struct {
	uint8_t missing;         /* the update partition isn't (all) there */
	uint8_t known;           /* it says which version it was */
	uint8_t key[16];         /* that version, to compare */
	char name[16];           /* and to show: "US 22" */
} update;
int update_look(image *d, update *u);            /* 0 = fine */

/* the places a missing part can come from: full games on the drives, and parts saved from discs */
void lend_none(void);                            /* forget them (and free the memory) */
void lend_game(const game_file *g, const update *u);
void lend_saved(void);                           /* adds the saved ones */
int  lend_count(void);
int  lend_has(const update *u);                  /* is there one for this copy? */
int  lend_fits(int i, const update *u);          /* could number i be right? 2 = yes, 1 = maybe (the copy doesn't say), 0 = no */
/* the hash of a copy with number i's part in it: 0 fine, -1 can't read the copy, -2 can't read the part */
int  lend_hash(int i, image *d, char out[33], void (*progress)(int));
int  lend_save(image *disc, const update *u);    /* keep a disc's part on the card: 0 = saved */

/* RetroAchievements' list of Wii hashes: 0 = there, -1 = couldn't get it */
int  known_load(char *why);                      /* why: NET_WHY bytes */
long known_game(const char *hash);               /* RA's game number, 0 = not in the list */
#endif
