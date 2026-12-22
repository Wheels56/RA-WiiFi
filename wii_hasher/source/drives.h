/* Where the games are: SD card, USB drive (FAT32, NTFS, WBFS) and the disc drive. */
#ifndef DRIVES_H
#define DRIVES_H
#include "image.h"

#define MAX_FILES 1024
typedef struct { short vol; short slot; char path[252]; } game_file;   /* vol -1: path is a normal file */
extern int g_have_sd, g_have_usb;
extern char g_usb_note[96];                  /* what's on the USB drive, for the screen */

void drives_start(void);                     /* the SD card, and a USB drive if there is one */
void drives_stop(void);
int  drives_usb(void);                       /* look for a USB drive again; 1 = there is one */
int  drives_games(game_file *out, int max);  /* the games in /wbfs everywhere */
int  drives_open(const game_file *g, image *d);       /* 0 = fine */
/* folders to write to, "sd:" and "usb1:"..: 0 when i is past the last. The USB
 * ones only when USB Loader GX is installed there (or there is no SD card). */
const char *drives_save_root(int i);

/* the disc in the drive: 0 fine, -1 no answer from the drive, -2 no disc (or
 * the lid is open), -3 no access to the drive, -4 it can't read the disc, -5 not a Wii disc */
int  disc_open(image *d);
extern char g_disc_note[96];                 /* details after a failed disc_open */
void disc_stop(void);                        /* let the disc stop spinning */
#endif
