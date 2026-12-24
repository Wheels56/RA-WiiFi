/* The player's Wii (and GameCube) games and achievements: fetched from RetroAchievements in the
 * background and kept in /rawifi/cache on the SD card or USB drive, so the next start
 * shows them at once. The screens call these with the data locked. */
#ifndef RA_DATA_H
#define RA_DATA_H
#include <stdint.h>
#include "gfx.h"
typedef struct {
	uint32_t id;
	char badge[12];
	uint16_t pts;
	uint8_t rarity, type;                  /* % of players; 0, 'p'rogression, 'w'in, 'm'issable */
	uint8_t got, hard;
	const char *title, *desc;              /* in the game's text */
} ach;
#ifndef GAMECUBE_TAB
#define GAMECUBE_TAB 0                          /* GameCube isn't ready yet: no tab for it */
#endif
enum { WII = 19, GAMECUBE = 16 };              /* RA's numbers for the consoles */
typedef struct {
	uint32_t id;
	int sys;                               /* which console */
	int n, got, hard;                      /* RA's counts */
	char title[96], icon[24];              /* icon: "/Images/123.png" */
	int state;                             /* 0 list not here yet, 1 here, -1 couldn't get it */
	ach *a;
	char *text;
	int na, pts, gotpts;
	uint32_t when;                         /* day the list was fetched */
	uint8_t checked;                       /* unlocks compared with RA in this run */
} game;
extern game *g_games;                          /* Wii games first, then GameCube */
extern int g_ngames;
extern int g_score;                            /* all points on the RA profile, casual and hardcore; -1 = not known */
enum { LIB_LOADING, LIB_OK, LIB_ERROR, LIB_SIGNED_OUT };
extern int g_lib;
extern char g_lib_why[128], g_user[64];
extern volatile unsigned g_data_v;             /* changes when there's something new to draw */

void data_start(const char *root);             /* "sd:" or "usb1:", 0 = nowhere to save */
void data_refresh(void);                       /* (after signing in, or when asked) */
void data_select(uint32_t id);                 /* the game on the screen goes first */
void data_frame(void);                         /* before drawing: which pictures are wanted starts afresh */
const uint16_t *data_picture(const char *path);/* 64x64, or 0 while it isn't here ("/Badge/123.png") */
int  data_step(void);                          /* the background work: one piece; 0 = nothing to do */
int  data_disk_step(void);                     /* the same for saved pictures: they don't wait for the network */
/* main.c (Wii) and test/ui_pc.c */
void data_lock(void); void data_unlock(void);
void files_lock(void); void files_unlock(void);/* the drives: not while the tools change them */
int  data_account(char *user, int cap, char *token, int tcap);
uint32_t data_today(void);
#endif
