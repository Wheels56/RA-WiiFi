#ifndef WO_CORE_H
#define WO_CORE_H

#include <stddef.h>
#include <stdint.h>

#include "rc_client.h"

/* The Wii-only core: rcheevos on the frame thread, its server requests handed
 * to the network thread one at a time. Builds unchanged on the PC (pc_wo_test.c)
 * and in the IOS module (wo_module.c). */

/* ---- frame thread ---- */
void wo_core_init(rc_client_read_memory_func_t read_memory, char *resp_buf, size_t resp_cap,
                  uint32_t (*clock_ms)(void));
void wo_core_start(const char *user, const char *token, const char *game_hash);
void wo_core_frame(void);          /* once per game frame */
void wo_core_idle(void);           /* when no frames are coming (e.g. loading) */
void wo_core_set_unlock_hook(void (*hook)(uint32_t id, uint32_t points));
/* replace rcheevos' memory peek (address, bytes, client) -> value, byte 0 lowest */
void wo_core_set_peek(uint32_t (*peek)(uint32_t address, uint32_t num_bytes, void *ud));
const char *wo_core_user_agent(void);
void wo_core_cheats_found(void);   /* cheat codes loaded: hardcore off */

/* ---- network thread ---- */
typedef struct {
	const char *url, *post, *content_type;
	int slim;                      /* game data: filter it while it downloads */
} wo_net_req;
int  wo_net_take(wo_net_req *req); /* 1 = a request to perform now */
int  wo_net_sink(void *ctx, const char *data, size_t n);   /* ra_sink: body into the response buffer */
void wo_net_begin_body(void);      /* before each request's body arrives */
void wo_net_finish(int http_status);   /* status <= 0: failed (retryable) */

/* ---- status, for the report ---- */
typedef struct {
	const char *step;
	uint32_t ra_guess;               /* RA game this unsupported disc version belongs to (0 = n/a) */
	char     last_error[120];
	char     log[4][100];          /* last rcheevos log lines (warnings and errors) */
	uint32_t log_count;
	uint32_t game_id;
	char     title[48];
	uint32_t ach_total, ach_unlocked, points_unlocked, points_total;
	uint32_t session_unlocks, last_unlock_id;
	uint32_t req_ok, req_fail;
	char     last_api[24];
	int      last_status;
	uint32_t last_body_in, last_body_kept, resp_cap;
	uint32_t frames, frame_us_max, frame_us_avg;
	uint32_t login_tries, load_tries;
	uint32_t prior_unlocks;        /* unlock list fetched before the game data (0 = none / failed) */
	uint32_t logic_skipped;        /* achievements whose logic the filter replaced by "0=1" */
	uint32_t logic_streamed;       /* achievements parsed while the game data downloaded */
	uint32_t logic_kept;           /* ... and those left as text for rc_client (too long, escapes, errors) */
	const char *volatile mark;     /* what the frame thread is doing right now */
} wo_status;
const wo_status *wo_core_status(void);
int wo_split_url(const char *url, char *host, size_t hcap, char *path, size_t pcap);
void wo_core_refresh_summary(void);

#endif
