/* The app's screens: Wii and GameCube (what you've played and earned) and Tools (hashing, sign-in, setup). */
#ifndef UI_H
#define UI_H
enum { UI_A = 1, UI_B = 2, UI_1 = 4, UI_2 = 8, UI_PLUS = 16, UI_MINUS = 32, UI_HOME = 64,
       UI_UP = 128, UI_DOWN = 256, UI_LEFT = 512, UI_RIGHT = 1024 };
typedef struct { unsigned down; int point, x, y; } ui_in;   /* buttons pressed now; where the Wii Remote points */
enum { TOOL_EXIT = -1, TOOL_HASH, TOOL_DISC, TOOL_REHASH, TOOL_CHECK, TOOL_SIGN_IN, TOOL_SETUP, TOOLS };

int  ui_run(void);                 /* the tabs, until a tool is chosen: which one. Its text then goes to the panel: */
int  ui_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));  /* \r = write this line again */
void ui_clear(void);
void ui_wait(void);                /* any button */
int  ui_keyboard(const char *prompt, char *out, int cap, int hide);  /* length, -1 = cancelled */
/* main.c and test/ui_pc.c: */
void app_frame(ui_in *in);         /* wait for the next picture, read the buttons */
void app_show(const ui_in *in);    /* put g_scr on the TV, with the pointer */
void app_status(char *out, int cap);  /* lines for the Tools tab */
#endif
