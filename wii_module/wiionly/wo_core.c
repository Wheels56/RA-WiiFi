/* wo_core.c: RetroAchievements on the Wii with no PC — the rcheevos side.
 *
 * Threads: the frame thread owns rcheevos (rc_client is single-threaded here,
 * RC_NO_THREADS) and calls wo_core_frame once per game frame. rc_client's
 * server calls are queued; the network thread takes them one at a time,
 * performs the HTTPS POST, streams the reply into the shared response buffer
 * (filtered by json_slim when it's the game data) and marks it done; the next
 * wo_core_frame hands the reply to rc_client's callback. So the frame thread
 * never waits on the network, and the network thread never touches rcheevos.
 *
 * The response buffer must be writable: rcheevos is built with
 * RC_JSON_INPLACE and decodes strings where they lie. */
#include <string.h>

#include "wo_core.h"
#include "json_slim.h"
#include "wo_preparse.h"
#include "wo_heap.h"

/* Longest achievement logic parsed while downloading (longer ones stay text).
 * The biggest seen in the 310 Wii sets is 63 KB. */
#ifndef WO_LB_TEST
#define WO_LB_TEST 1     /* speed testing: load and run leaderboards in softcore too (the
                          * hardcore workload). rcheevos never submits in softcore. */
#endif
#ifndef WO_KEEP_LB
#define WO_KEEP_LB 1     /* keep leaderboards (their logic parsed while it downloads) */
#endif
#define WO_RESP_STEP 0x4000u   /* the game data buffer grows 16 KB at a time */
#ifndef WO_RESP_MAX
#define WO_RESP_MAX 0x2C000u   /* ...up to 176 KB (wo_layout.h) */
#endif
#ifndef WO_SCRATCH
#define WO_SCRATCH 0x14000
#endif
#include "rc_api_runtime.h"
#include "rc_api_user.h"
#include "rc_client_internal.h"

/* Rich presence: a game's own script is kept when it's at most WO_RP_MAX bytes
 * (most are a few KB). A longer one is replaced by WO_RP_TEXT to save memory
 * (Mario Kart Wii's script is 57 KB). */
#ifndef WO_RP_TEXT
#define WO_RP_TEXT "Display:\\nOn Real Hardware!"   /* JSON-escaped */
#endif
/* The Wii-only module's release version. RA tells tools apart by the
 * User-Agent, so bump this with every release. */
#ifndef RA_WIIFI_VERSION
#define RA_WIIFI_VERSION "1.2.3"
#endif

#ifndef WO_PLATFORM
#define WO_PLATFORM "Wii"     /* (the GameCube engine has its own) */
#endif

#ifndef WO_RP_MAX
#define WO_RP_MAX 16384
#endif

/* rcheevos asks before parsing the rich presence script (RC_CLIENT_RICH_PRESENCE_GATE).
 * Parsed, a script takes about 4 times its length (LEGO Star Wars: 8.5 KB of text,
 * 33 KB parsed); allow it only if that leaves WO_RP_SPARE free while the game loads
 * (the load's buffers are freed right after), so a big set still loads. Without it the site gets "Playing <title>" plus the tag. */
#ifndef WO_RP_SPARE
#define WO_RP_SPARE 0x4000
#endif
int rc_client_rich_presence_gate(size_t script_len)
{
	wo_heap_stats st;
	wo_heap_get_stats(&st);
	return st.largest_free >= script_len * 5 + WO_RP_SPARE;
}

#define QLEN 8

enum { Q_EMPTY, Q_QUEUED, Q_TAKEN, Q_DONE };

typedef struct {
	volatile int state;
	char *url, *post, *ctype;
	int slim;
	rc_client_server_callback_t cb;
	void *cb_data;
	volatile int status;
	volatile uint32_t len;
} qslot;

static rc_client_t *g_client;
static qslot g_q[QLEN];
static volatile uint32_t g_q_head;            /* frame thread writes, network thread reads */
static uint32_t g_q_tail;                     /* frame thread only */
static char *g_resp;
static size_t g_resp_cap;
static char *g_resp_fixed;                    /* the area's buffer, for replies other than game data */
static size_t g_resp_fixed_cap;
static char *g_resp_heap;                     /* game data: on the heap, grown while it arrives */
static volatile uint32_t g_resp_len, g_body_in;
static slim_t g_slim;
static int g_slim_on;
static volatile int g_streaming;              /* the network thread is parsing: frame thread hands off */
static char *g_scratch;
static uint32_t (*g_clock_ms)(void);
static void (*g_unlock_hook)(uint32_t, uint32_t);
static char g_ua[96];
static wo_status g_st;

static char g_user[64], g_token[64], g_hash[40];
static int g_phase;                            /* 0 idle, 1 logging in, 2 logged in, 3 loading, 4 loaded, 5 fetching unlocks, 6 stopped (version not supported) */
static unsigned long *g_unl;                   /* unlocks fetched before the game data, for the filter */
static unsigned g_n_unl;
static uint32_t g_retry_at;

static void copy_str(char *d, size_t cap, const char *s)
{
	size_t i = 0;
	if (!cap) return;
	if (s)
		while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
	d[i] = 0;
}

static char *dup_str(const char *s)
{
	size_t n = s ? strlen(s) : 0;
	char *d = (char *)malloc(n + 1);
	if (d) { if (n) memcpy(d, s, n); d[n] = 0; }
	return d;
}

/* "r=awardachievement&u=..." -> "awardachievement" */
static void api_name(const char *post, char *out, size_t cap)
{
	const char *p = post ? strstr(post, "r=") : 0;
	size_t i = 0;
	if (p && (p == post || p[-1] == '&')) {
		p += 2;
		while (p[i] && p[i] != '&' && i + 1 < cap) { out[i] = p[i]; i++; }
	}
	out[i] = 0;
}

/* ---- rc_client callbacks (frame thread) ---------------------------------- */
static void RC_CCONV server_call(const rc_api_request_t *req, rc_client_server_callback_t cb,
                                 void *cb_data, rc_client_t *client)
{
	qslot *q = &g_q[g_q_tail % QLEN];
	rc_api_server_response_t resp;
	(void)client;
	if (g_q_tail - g_q_head >= QLEN || q->state != Q_EMPTY) {
		memset(&resp, 0, sizeof resp);
		resp.http_status_code = RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
		resp.body = "";
		cb(&resp, cb_data);
		return;
	}
	q->url = dup_str(req->url);
	q->post = dup_str(req->post_data);
	q->ctype = dup_str(req->content_type ? req->content_type : "application/x-www-form-urlencoded");
	q->slim = req->post_data && strstr(req->post_data, "r=achievementsets") != 0;
	q->cb = cb;
	q->cb_data = cb_data;
	q->status = 0;
	q->len = 0;
	g_q_tail++;
	q->state = Q_QUEUED;                       /* last: publishes the slot to the network thread */
}

static void dispatch(void)
{
	qslot *q;
	rc_api_server_response_t resp;
	if (g_q_head == g_q_tail)
		return;
	q = &g_q[g_q_head % QLEN];
	if (q->state != Q_DONE)
		return;
	memset(&resp, 0, sizeof resp);
	resp.http_status_code = q->status > 0 ? q->status : RC_API_SERVER_RESPONSE_RETRYABLE_CLIENT_ERROR;
	resp.body = q->status > 0 ? g_resp : "";
	resp.body_length = q->status > 0 ? q->len : 0;
	api_name(q->post, g_st.last_api, sizeof g_st.last_api);
	g_st.last_status = q->status;
	if (q->status > 0) g_st.req_ok++; else g_st.req_fail++;
	g_st.mark = q->slim ? "processing game data" : "processing a server reply";
	q->cb(&resp, q->cb_data);
	g_st.mark = "reply processed";
#ifdef WO_POISON
	memset(g_resp, 0x5A, g_resp_cap);          /* PC test: anything still pointing here turns to 'ZZZ' */
#endif
	if (g_resp_heap) {                         /* game data processed: its buffer goes back to the heap */
		free(g_resp_heap);
		g_resp_heap = 0;
		g_resp = g_resp_fixed;
		g_resp_cap = g_resp_fixed_cap;
	}
	free(q->url); free(q->post); free(q->ctype);
	q->url = q->post = q->ctype = 0;
	g_q_head++;
	q->state = Q_EMPTY;                        /* the response buffer is free again */
}

static void RC_CCONV log_message(const char *message, const rc_client_t *client)
{
	(void)client;
	copy_str(g_st.log[g_st.log_count % 4], sizeof g_st.log[0], message);
	g_st.log_count++;
}

static void RC_CCONV event_handler(const rc_client_event_t *event, rc_client_t *client)
{
	(void)client;
	switch (event->type) {
	case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
		g_st.session_unlocks++;
		g_st.last_unlock_id = event->achievement->id;
		if (g_unlock_hook)
			g_unlock_hook(event->achievement->id, event->achievement->points);
		wo_core_refresh_summary();
		break;
	case RC_CLIENT_EVENT_SERVER_ERROR:
		copy_str(g_st.last_error, sizeof g_st.last_error, event->server_error->error_message);
		break;
	default:
		break;
	}
}

void wo_core_refresh_summary(void)
{
	rc_client_user_game_summary_t s;
	const rc_client_game_t *g;
	if (!g_client || g_phase != 4)
		return;
	memset(&s, 0, sizeof s);
	rc_client_get_user_game_summary(g_client, &s);
	g_st.ach_total = s.num_core_achievements;
	g_st.ach_unlocked = s.num_unlocked_achievements;
	g_st.points_total = s.points_core;
	g_st.points_unlocked = s.points_unlocked;
	g = rc_client_get_game_info(g_client);
	if (g) {
		g_st.game_id = g->id;
		copy_str(g_st.title, sizeof g_st.title, g->title);
	}
}

static void start_load(void);

static void drop_unlock_list(void)
{
	/* only read while the game data downloads; that has finished whenever this
	 * runs (after the load's replies, or before a new attempt starts) */
	if (g_unl) {
		free(g_unl);
		g_unl = 0;
		g_n_unl = 0;
	}
}

static void RC_CCONV load_done(int result, const char *error, rc_client_t *client, void *ud)
{
	(void)client; (void)ud;
	g_st.logic_skipped = g_slim.n_neutralized;
	g_st.logic_streamed = g_slim.n_streamed;
	g_st.logic_kept = g_slim.n_kept;
	drop_unlock_list();
	wo_preparse_reset();
	if (result == RC_OK) {
		g_phase = 4;
		g_st.step = "running";
		g_st.last_error[0] = 0;
		wo_core_refresh_summary();
	} else {
		g_phase = 2;
		g_st.step = "game load failed (retrying in 10 s)";
		copy_str(g_st.last_error, sizeof g_st.last_error, error ? error : rc_error_str(result));
#ifdef RC_ALIGN_CONDITIONS
		{
			wo_heap_stats hs;
			wo_heap_get_stats(&hs);
			if (hs.failures)
				wo_preparse_align = 0;         /* ran out of memory: retry without the padding */
		}
#endif
		g_retry_at = g_clock_ms() + 10000;   /* (the compressed download is short) */
	}
}

/* ---- before the game data: the game's ID, then the player's unlocks -----
 * Uses the same requests rc_client makes (rcheevos' own API helpers): hash ->
 * game ID, then a session start, whose reply lists the unlocks. Any failure
 * just loads the game without skipping anything. */
static void start_prefetch(void);

static void issue(rc_api_request_t *req, rc_client_server_callback_t cb)
{
	server_call(req, cb, 0, g_client);
	rc_api_destroy_request(req);
}

static void RC_CCONV prefetch_unlocks_done(const rc_api_server_response_t *resp, void *ud)
{
	rc_api_start_session_response_t r;
	(void)ud;
	memset(&r, 0, sizeof r);
	if (rc_api_process_start_session_server_response(&r, resp) == RC_OK && r.response.succeeded) {
		uint32_t n = r.num_unlocks + r.num_hardcore_unlocks, i, k = 0;
		g_unl = n ? (unsigned long *)malloc(n * sizeof *g_unl) : 0;
		if (g_unl) {
			for (i = 0; i < r.num_unlocks; i++) g_unl[k++] = r.unlocks[i].achievement_id;
			for (i = 0; i < r.num_hardcore_unlocks; i++) g_unl[k++] = r.hardcore_unlocks[i].achievement_id;
			g_n_unl = k;
		}
		g_st.prior_unlocks = g_n_unl;
	}
	rc_api_destroy_start_session_response(&r);
	start_load();
}

static void RC_CCONV prefetch_id_done(const rc_api_server_response_t *resp, void *ud)
{
	rc_api_resolve_hash_response_t r;
	(void)ud;
	memset(&r, 0, sizeof r);
	if (rc_api_process_resolve_hash_server_response(&r, resp) == RC_OK && r.response.succeeded && r.game_id >= 1000000000u) {
		/* RA's flags on the reply: +1,000,000,000 = hash not listed for any game (the
		 * rest is only RA's guess at the game); +1,100,000,000 = listed, but no
		 * achievements support this version. Either way there is nothing to run. */
		int listed = r.game_id >= 1100000000u;
		g_st.game_id = 0;
		g_st.ra_guess = r.game_id - (listed ? 1100000000u : 1000000000u);
		g_st.step = listed ? "RA has no achievements for this disc version (hash listed, unsupported)"
		                   : "RA doesn't list this disc version's hash (not supported)";
		copy_str(g_st.last_error, sizeof g_st.last_error, g_st.step);
		rc_api_destroy_resolve_hash_response(&r);
		g_phase = 6;
		return;
	}
#ifdef WO_UNKNOWN_ENDS                       /* (GameCube: no list of known games was made beforehand) */
	if (r.response.succeeded && !r.game_id && r.response.error_message == 0) {
		g_st.step = "RA doesn't know this disc";
		copy_str(g_st.last_error, sizeof g_st.last_error, g_st.step);
		rc_api_destroy_resolve_hash_response(&r);
		g_phase = 6;
		return;
	}
#endif
	if (r.response.succeeded && r.game_id) {
		rc_api_start_session_request_t p;
		rc_api_request_t req;
		memset(&p, 0, sizeof p);
		p.username = g_user;
		p.api_token = g_token;
		p.game_id = r.game_id;
		p.game_hash = g_hash;
		rc_api_destroy_resolve_hash_response(&r);
		if (rc_api_init_start_session_request(&req, &p) == RC_OK) {
			issue(&req, prefetch_unlocks_done);
			return;
		}
	} else {
		rc_api_destroy_resolve_hash_response(&r);
	}
	start_load();
}

static void start_prefetch(void)
{
	rc_api_resolve_hash_request_t p;
	rc_api_request_t req;
	g_phase = 5;
	g_st.step = "checking your unlocks";
	drop_unlock_list();
	memset(&p, 0, sizeof p);
	p.game_hash = g_hash;
	if (rc_api_init_resolve_hash_request(&req, &p) == RC_OK)
		issue(&req, prefetch_id_done);
	else
		start_load();
}

static void RC_CCONV login_done(int result, const char *error, rc_client_t *client, void *ud)
{
	(void)client; (void)ud;
	if (result == RC_OK) {
		g_phase = 2;
		g_st.step = "signed in";
		start_prefetch();
	} else {
		g_phase = 0;
		g_st.step = "sign-in failed (retrying in 30 s)";
		copy_str(g_st.last_error, sizeof g_st.last_error, error ? error : rc_error_str(result));
		g_retry_at = g_clock_ms() + 30000;
	}
}

static void start_login(void)
{
	g_phase = 1;
	g_st.step = "signing in";
	g_st.login_tries++;
	rc_client_begin_login_with_token(g_client, g_user, g_token, login_done, 0);
}

static void start_load(void)
{
	g_phase = 3;
	g_st.step = "loading game data";
	g_st.load_tries++;
	rc_client_begin_load_game(g_client, g_hash, load_done, 0);
}

static void housekeeping(void)
{
	if (g_streaming)
		return;                            /* the network thread is parsing into the loading game */
	dispatch();
	if (g_retry_at && (int32_t)(g_clock_ms() - g_retry_at) >= 0) {
		g_retry_at = 0;
		if (g_phase == 0) start_login();
		else if (g_phase == 2) start_prefetch();
	}
}

static rc_clock_t RC_CCONV get_time_ms(const rc_client_t *client)
{
	static uint32_t last, wraps;
	uint32_t now = g_clock_ms();
	(void)client;
	if (now < last) wraps++;
	last = now;
	return ((rc_clock_t)wraps << 32) | now;
}

/* ---- public: frame thread ------------------------------------------------- */
void wo_core_init(rc_client_read_memory_func_t read_memory, char *resp_buf, size_t resp_cap,
                  uint32_t (*clock_ms)(void))
{
	size_t n;
	memset(&g_st, 0, sizeof g_st);
	g_st.step = "starting";
	g_resp = g_resp_fixed = resp_buf;
	g_resp_cap = g_resp_fixed_cap = resp_cap;
	g_st.resp_cap = (uint32_t)resp_cap;
	g_clock_ms = clock_ms;
	g_client = rc_client_create(read_memory, server_call);
	rc_client_enable_logging(g_client, RC_CLIENT_LOG_LEVEL_WARN, log_message);
	rc_client_set_event_handler(g_client, event_handler);
	rc_client_set_hardcore_enabled(g_client, 0);
	g_client->state.allow_leaderboards_in_softcore = WO_LB_TEST;
	/* rcheevos' default clock divides by CLOCKS_PER_SEC / 1000, which is 0 with
	 * the ARM toolchain's C library (CLOCKS_PER_SEC 100): GCC turns that into a
	 * trap instruction, and the first call (as a game finishes loading) halted
	 * IOS. Our own clock, with its 32-bit wraps counted, avoids that code. */
	rc_client_set_get_time_millisecs_function(g_client, get_time_ms);
	copy_str(g_ua, sizeof g_ua, "RA-WiiFi/" RA_WIIFI_VERSION " (" WO_PLATFORM ") ");
	n = strlen(g_ua);
	rc_client_get_user_agent_clause(g_client, g_ua + n, sizeof g_ua - n);
}

/* Cheat codes are loaded (cheat_scan.h): hardcore goes off for the rest of
 * the session, as emulators do. (RA-WiiFi plays casual today; this keeps a
 * future hardcore mode honest.) Casual unlocks are not blocked. */
void wo_core_cheats_found(void)
{
	if (g_client && rc_client_get_hardcore_enabled(g_client)) {
		rc_client_set_hardcore_enabled(g_client, 0);
		log_message("Cheat codes detected: hardcore mode switched off", g_client);
	}
}

const char *wo_core_user_agent(void)
{
	return g_ua;
}

void wo_core_start(const char *user, const char *token, const char *game_hash)
{
	copy_str(g_user, sizeof g_user, user);
	copy_str(g_token, sizeof g_token, token);
	copy_str(g_hash, sizeof g_hash, game_hash);
	start_login();
}

void wo_core_set_peek(uint32_t (*peek)(uint32_t address, uint32_t num_bytes, void *ud))
{
	g_client->state.legacy_peek = peek;     /* every memref and pointer-chain read goes through it */
}

void wo_core_set_unlock_hook(void (*hook)(uint32_t id, uint32_t points))
{
	g_unlock_hook = hook;
}

void wo_core_frame(void)
{
	housekeeping();
	if (g_phase == 4) {
		uint32_t t0 = g_clock_ms(), us;
		g_st.mark = g_st.frames ? "checking a frame" : "checking the first frame";
		rc_client_do_frame(g_client);
		g_st.mark = "between frames";
		us = (g_clock_ms() - t0) * 1000u;
		g_st.frames++;
		if (us > g_st.frame_us_max) g_st.frame_us_max = us;
		g_st.frame_us_avg = (g_st.frame_us_avg * 63u + us) / 64u;
	} else if (!g_streaming) {
		rc_client_idle(g_client);
	}
}

void wo_core_idle(void)
{
	housekeeping();
	if (!g_streaming)
		rc_client_idle(g_client);
}

/* "https://host/path" -> host, path */
int wo_split_url(const char *url, char *host, size_t hcap, char *path, size_t pcap)
{
	const char *p = strstr(url, "://"), *slash;
	size_t n;
	if (!p) return 0;
	p += 3;
	slash = strchr(p, '/');
	n = slash ? (size_t)(slash - p) : strlen(p);
	if (n + 1 > hcap) return 0;
	memcpy(host, p, n);
	host[n] = 0;
	copy_str(path, pcap, slash ? slash : "/");
	return 1;
}

const wo_status *wo_core_status(void)
{
	return &g_st;
}

/* ---- public: network thread ----------------------------------------------- */
static qslot *g_taken;
static uint32_t g_net_next;                    /* network thread: next request to take */

/* Requests are taken strictly in order, and only once the frame thread has
 * handed every earlier reply to rcheevos: there is one response buffer. */
int wo_net_take(wo_net_req *req)
{
	qslot *q = &g_q[g_net_next % QLEN];
	if (g_taken || g_q_head != g_net_next || q->state != Q_QUEUED)
		return 0;
	q->state = Q_TAKEN;
	g_taken = q;
	g_net_next++;
	req->url = q->url;
	req->post = q->post;
	req->content_type = q->ctype;
	req->slim = q->slim;
	return 1;
}

void wo_net_begin_body(void)
{
	g_resp_len = 0;
	g_body_in = 0;
	g_slim_on = g_taken && g_taken->slim;
	if (g_slim_on) {
		g_streaming = 1;                      /* first: from here the frame thread leaves rcheevos alone */
		slim_init(&g_slim);
		/* (and the heap: so the buffer can come from it and grow, while the game data's
		 * logic is parsed into it too; the filtered data is usually far smaller than 176 KB) */
		if (!g_resp_heap) {                   /* (a retried download keeps the one it has) */
			g_resp_heap = (char *)malloc(WO_RESP_STEP);
			if (g_resp_heap) {
				g_resp = g_resp_heap;
				g_resp_cap = WO_RESP_STEP;
			}
		}
		g_scratch = (char *)malloc(WO_SCRATCH);
		if (g_scratch) {
			wo_preparse_begin(g_client);
			g_slim.parse = wo_preparse_one;
			g_slim.parse_lb = wo_preparse_lb_one;
			/* leaderboards only activate in hardcore: in softcore they would just cost
			 * parse time, memory and a memory refresh every check */
			g_slim.keep_lb = WO_KEEP_LB && (rc_client_get_hardcore_enabled(g_client) || WO_LB_TEST);
			g_slim.scratch = g_scratch;
			g_slim.scratch_cap = WO_SCRATCH;
		}
		g_slim.drop_fields = 1;             /* (rcheevos built with RC_API_SLIM_FIELDS) */
		g_slim.unlocked = g_unl;              /* stays allocated until the game has loaded */
		g_slim.n_unlocked = g_n_unl;
		g_slim.rp_text = WO_RP_TEXT[0] ? WO_RP_TEXT : 0;
		g_slim.rp_max = WO_RP_MAX;
	}
}


int wo_net_sink(void *ctx, const char *data, size_t n)
{
	(void)ctx;
	g_body_in += (uint32_t)n;
	if (g_resp_len + n + 1 > g_resp_cap) {
		size_t cap = g_resp_cap;
		char *p;
		if (!g_resp_heap || !g_slim_on)
			return 1;                      /* too big for the buffer */
		while (g_resp_len + n + 1 > cap) cap += WO_RESP_STEP;
		if (cap > WO_RESP_MAX)
			return 1;
		p = (char *)realloc(g_resp_heap, cap); /* (only the network thread is in the heap now) */
		if (!p)
			return 1;
		g_resp = g_resp_heap = p;
		g_resp_cap = cap;
	}
	if (g_slim_on) {                       /* filter: output never longer than input */
		n = slim_feed(&g_slim, data, n, g_resp + g_resp_len);
		if (g_slim.retract) {              /* a too-long rich presence script taken back out */
			memmove(g_resp + g_resp_len - g_slim.retract, g_resp + g_resp_len, n);
			g_resp_len -= (uint32_t)g_slim.retract;
			g_slim.retract = 0;
		}
	} else
		memcpy(g_resp + g_resp_len, data, n);
	g_resp_len += (uint32_t)n;
	g_resp[g_resp_len] = 0;
	return 0;
}

void wo_net_finish(int http_status)
{
	qslot *q = g_taken;
	if (!q)
		return;
	if (g_slim_on) {
		if (g_scratch) wo_preparse_end();
		free(g_scratch);
		g_scratch = 0;
		g_streaming = 0;
	}
	g_st.last_body_in = g_body_in;
	g_st.last_body_kept = g_resp_len;
	q->len = http_status > 0 ? g_resp_len : 0;
	q->status = http_status;
	g_taken = 0;
	q->state = Q_DONE;                     /* last: publishes the reply to the frame thread */
}
