#ifndef WO_PREPARSE_H
#define WO_PREPARSE_H
#include "rc_client.h"

void wo_preparse_begin(rc_client_t *client);   /* the game data download starts */
int  wo_preparse_one(void *ctx, const char *text, unsigned len);   /* json_slim's parse hook */
int  wo_preparse_lb_one(void *ctx, const char *text, unsigned len);   /* json_slim's parse_lb hook */
unsigned wo_preparse_lb_count(void);
void wo_preparse_end(void);                    /* the download has ended */
void wo_preparse_reset(void);                  /* the load has finished: drop the table */
unsigned wo_preparse_count(void);
unsigned wo_preparse_failures(void);

extern int wo_preparse_align;   /* 1 = conditions on cache lines (faster, a little more memory) */
#endif
