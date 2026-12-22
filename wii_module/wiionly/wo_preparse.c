/* wo_preparse.c: parse each achievement's logic while the game data downloads.
 *
 * rc_client keeps the whole game data reply in memory and parses all the logic
 * at the end, so for big sets the reply and the parsed logic are in memory at
 * once (DJ Hero 2: 2.4 MB of text plus 2.5 MB parsed). Instead, the download
 * filter (json_slim) hands over each achievement's logic as soon as it has
 * arrived; wo_preparse_one parses it into the loading game's own buffer and
 * memrefs, exactly as rc_client_copy_achievements would, and the filter keeps
 * only "#<n>" in the reply. rc_client (built with RC_CLIENT_PREPARSED_TRIGGERS)
 * then takes trigger n from rc_client_preparsed_trigger instead of parsing.
 *
 * Threads: this runs on whichever thread feeds the filter. The caller makes sure
 * no other rc_client call runs meanwhile (wo_core: the frame thread skips
 * rcheevos while a stream is open). */
#include <stdlib.h>
#include <string.h>

#include "rc_client_internal.h"
#include "rcheevos/rc_internal.h"
#include "wo_preparse.h"

static rc_client_t *g_pp_client;
static rc_trigger_t **g_pp;
static unsigned g_pp_n, g_pp_cap;
static rc_client_game_info_t *g_pp_game;      /* the game they were parsed for */
static unsigned g_pp_fail;
/* leaderboards, the same way: their parsed logic and the hash rc_client keeps of
 * the value part (leaderboards with the same value share one tracker) */
typedef struct { rc_lboard_t *lboard; uint32_t value_djb2; } wo_pp_lb_t;
static wo_pp_lb_t *g_lb;
static unsigned g_lb_n, g_lb_cap;

rc_client_game_info_t *rc_client_loading_game(rc_client_t *client);   /* rc_client.c */

static rc_client_game_info_t *loading_game(void)
{
	return rc_client_loading_game(g_pp_client);
}

void wo_preparse_begin(rc_client_t *client)
{
	rc_client_game_info_t *game;
	g_pp_client = client;
	g_pp_n = 0;
	g_lb_n = 0;
	g_pp_fail = 0;
	game = loading_game();
	g_pp_game = game;
	if (game)
		rc_memrefs_index_begin(game->runtime.memrefs);   /* fast dedup, as rc_client does */
}

void wo_preparse_end(void)
{
	rc_client_game_info_t *game = loading_game();
	if (game && game == g_pp_game)
		rc_memrefs_index_end(game->runtime.memrefs);    /* rc_client builds its own again */
}

/* done with the table (after the load, or before a new one) */
void wo_preparse_reset(void)
{
	free(g_pp);
	g_pp = 0;
	g_pp_n = g_pp_cap = 0;
	free(g_lb);
	g_lb = 0;
	g_lb_n = g_lb_cap = 0;
	g_pp_game = 0;
}

unsigned wo_preparse_count(void) { return g_pp_n; }
unsigned wo_preparse_failures(void) { return g_pp_fail; }
unsigned wo_preparse_lb_count(void) { return g_lb_n; }

static int chunk_has_room(const rc_buffer_t *b, size_t n)
{
	const rc_buffer_chunk_t *c;
	for (c = &b->chunk; c; c = c->next)
		if ((size_t)(c->end - c->write) >= n) return 1;
	return 0;
}

/* room for `size` bytes starting on a 32-byte cache line (condset.c pads each group's
 * conditions to one); *raw is what rc_buffer_consume needs as the start */
static uint8_t *reserve_aligned(rc_buffer_t *b, size_t size, uint8_t **raw)
{
	uint8_t *p = rc_buffer_reserve(b, size + 31u);
	*raw = p;
	return p ? (uint8_t *)(((uintptr_t)p + 31u) & ~(uintptr_t)31u) : 0;
}

int wo_preparse_align = 1;
#ifdef RC_ALIGN_CONDITIONS
#define ALIGN_ON()  (g_rc_align_conditions = wo_preparse_align)
#define ALIGN_OFF() (g_rc_align_conditions = 0)
#else
#define ALIGN_ON()  ((void)0)
#define ALIGN_OFF() ((void)0)
#endif

int wo_preparse_one(void *ctx, const char *text, unsigned len)
{
	rc_client_game_info_t *game = loading_game();
	rc_preparse_state_t preparse;
	rc_trigger_t *trigger;
	const char *memaddr;
	uint8_t *raw;
	int size;
	(void)ctx; (void)len;
	if (!game || game != g_pp_game)
		return -1;
	if (g_pp_n == g_pp_cap) {
		unsigned cap = g_pp_cap ? g_pp_cap * 2 : 256;
		rc_trigger_t **p = (rc_trigger_t **)realloc(g_pp, cap * sizeof *p);
		if (!p) return -1;
		g_pp = p;
		g_pp_cap = cap;
	}

	/* the same two passes as rc_client_copy_achievements: size, then parse
	 * into the game's buffer using the communal memrefs pool */
	rc_init_preparse_state(&preparse);
	preparse.parse.existing_memrefs = game->runtime.memrefs;
	trigger = RC_ALLOC(rc_trigger_t, &preparse.parse);
	memaddr = text;
	ALIGN_ON();
	rc_parse_trigger_internal(trigger, &memaddr, &preparse.parse);
	ALIGN_OFF();
	size = preparse.parse.offset;
	if (size < 0) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;                         /* rc_client parses the text and reports the error */
	}
	/* rc_buffer makes a chunk exactly as big as asked for, rounded up to 256 bytes:
	 * small triggers would each waste a tail, so they share 16 KB chunks (big ones
	 * still get their own, exact) */
	if ((size_t)size < 0x1000u && !chunk_has_room(&game->buffer, (size_t)size + 31u) &&
	    !rc_buffer_reserve(&game->buffer, 0x4000u)) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_reset_parse_state(&preparse.parse, reserve_aligned(&game->buffer, (size_t)size, &raw));
	if (!preparse.parse.buffer) {              /* out of memory */
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_preparse_reserve_memrefs(&preparse, game->runtime.memrefs);
	trigger = RC_ALLOC(rc_trigger_t, &preparse.parse);
	memaddr = text;
	ALIGN_ON();
	rc_parse_trigger_internal(trigger, &memaddr, &preparse.parse);
	ALIGN_OFF();
#ifdef RC_TALLY_CHECK   /* test builds: did both passes need the same room? */
	{ extern unsigned g_pp_same, g_pp_differ; if (preparse.parse.offset == size) g_pp_same++; else g_pp_differ++; }
#endif
	if (preparse.parse.offset < 0) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_buffer_consume(&game->buffer, raw,
	                  (uint8_t *)preparse.parse.buffer + preparse.parse.offset);
	rc_destroy_preparse_state(&preparse);
	g_pp[g_pp_n] = trigger;
	return (int)g_pp_n++;
}

rc_trigger_t *rc_client_preparsed_trigger(const char *token)
{
	unsigned v = 0;
	if (!token || !*token || loading_game() != g_pp_game)
		return 0;
	while (*token >= '0' && *token <= '9')
		v = v * 10u + (unsigned)(*token++ - '0');
	if (*token || v >= g_pp_n)
		return 0;
	return g_pp[v];
}

/* the same two passes as rc_client_copy_leaderboards */
int wo_preparse_lb_one(void *ctx, const char *text, unsigned len)
{
	rc_client_game_info_t *game = loading_game();
	rc_preparse_state_t preparse;
	rc_lboard_t *lboard;
	const char *ptr;
	uint32_t hash = 5381;
	uint8_t *raw;
	int size;
	(void)ctx; (void)len;
	if (!game || game != g_pp_game)
		return -1;
	if (g_lb_n == g_lb_cap) {
		unsigned cap = g_lb_cap ? g_lb_cap * 2 : 64;
		wo_pp_lb_t *p = (wo_pp_lb_t *)realloc(g_lb, cap * sizeof *p);
		if (!p) return -1;
		g_lb = p;
		g_lb_cap = cap;
	}
	ptr = strstr(text, "VAL:");               /* DJB2 of the VAL part, as rc_client does */
	if (ptr) {
		ptr += 4;
		while (*ptr && (ptr[0] != ':' || ptr[1] != ':'))
			hash = (hash << 5) + hash + (uint32_t)*ptr++;
	}

	rc_init_preparse_state(&preparse);
	preparse.parse.existing_memrefs = game->runtime.memrefs;
	lboard = RC_ALLOC(rc_lboard_t, &preparse.parse);
	ALIGN_ON();
	rc_parse_lboard_internal(lboard, text, &preparse.parse);
	ALIGN_OFF();
	size = preparse.parse.offset;
	if (size < 0) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;                         /* rc_client parses the text and reports the error */
	}
	if ((size_t)size < 0x1000u && !chunk_has_room(&game->buffer, (size_t)size + 31u) &&
	    !rc_buffer_reserve(&game->buffer, 0x4000u)) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_reset_parse_state(&preparse.parse, reserve_aligned(&game->buffer, (size_t)size, &raw));
	if (!preparse.parse.buffer) {              /* out of memory */
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_preparse_reserve_memrefs(&preparse, game->runtime.memrefs);
	lboard = RC_ALLOC(rc_lboard_t, &preparse.parse);
	ALIGN_ON();
	rc_parse_lboard_internal(lboard, text, &preparse.parse);
	ALIGN_OFF();
#ifdef RC_TALLY_CHECK   /* test builds: did both passes need the same room? */
	{ extern unsigned g_pp_same, g_pp_differ; if (preparse.parse.offset == size) g_pp_same++; else g_pp_differ++; }
#endif
	if (preparse.parse.offset < 0) {
		rc_destroy_preparse_state(&preparse);
		g_pp_fail++;
		return -1;
	}
	rc_buffer_consume(&game->buffer, raw,
	                  (uint8_t *)preparse.parse.buffer + preparse.parse.offset);
	rc_destroy_preparse_state(&preparse);
	g_lb[g_lb_n].lboard = lboard;
	g_lb[g_lb_n].value_djb2 = ptr ? hash : 0;
	return (int)g_lb_n++;
}

rc_lboard_t *rc_client_preparsed_lboard(const char *token, uint32_t *value_djb2)
{
	unsigned v = 0;
	if (!token || !*token || loading_game() != g_pp_game)
		return 0;
	while (*token >= '0' && *token <= '9')
		v = v * 10u + (unsigned)(*token++ - '0');
	if (*token || v >= g_lb_n)
		return 0;
	*value_djb2 = g_lb[v].value_djb2;
	return g_lb[v].lboard;
}
