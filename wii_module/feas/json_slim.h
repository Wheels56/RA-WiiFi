#ifndef JSON_SLIM_H
#define JSON_SLIM_H

#include <stddef.h>

typedef struct {
	unsigned char in_str, esc, after_str, value_next, skip, in_id, in_lb, cap_lb;
	unsigned depth, skip_depth, key_len, dropped;
	char key[24];
	unsigned long cur_id;                  /* ID of the achievement being read (0 = not seen yet) */
	/* options, set after slim_init: */
	const unsigned long *unlocked;         /* achievements already unlocked: their logic becomes "0=1" */
	unsigned n_unlocked;
	const char *rp_text;                   /* JSON-escaped replacement rich presence script, or 0 to keep */
	unsigned keep_lb;                      /* 1 = keep the leaderboards (default: dropped) */
	unsigned drop_fields;                  /* 1 = inside achievements and leaderboards, take the text,
	                                        * picture, rarity and date fields out entirely (rcheevos
	                                        * built with RC_API_SLIM_FIELDS, which makes them optional) */
	size_t total, comma_abs;               /* (output so far; where the last field separator is) */
	unsigned rp_max;                       /* keep the game's own script when it's at most this long */
	unsigned rp_base;                      /* (its bytes written before this call) */
	size_t retract;                        /* after slim_feed: drop this many bytes from the end of the
	                                        * earlier output and move this call's output back to meet it */
	/* parse: called with each achievement's logic ("MemAddr", NUL-terminated, raw
	 * JSON text) as soon as it has arrived; returns a token number, or -1 to keep
	 * the text. The logic is then replaced by "#<token>", so the reply no longer
	 * holds it. Needs scratch (as big as the longest logic, else it's kept). */
	int (*parse)(void *ctx, const char *text, unsigned len);
	/* parse_lb: the same for each kept leaderboard's logic ("Mem"), with its own token numbers */
	int (*parse_lb)(void *ctx, const char *text, unsigned len);
	void *parse_ctx;
	char *scratch;
	unsigned scratch_cap, cap_len;
	unsigned char cap_esc;               /* 1: simple escapes seen, 2: \\u escape seen */
	/* counts, for reports */
	unsigned n_neutralized, n_streamed, n_kept;
} slim_t;

void   slim_init(slim_t *s);   /* clears everything, options included */
/* Filter the next n bytes; writes at most n bytes to out (out may equal in). Returns bytes written.
 * out must directly follow the previous output: with rp_max set, a rich presence script found
 * to be too long is taken back out, see retract. */
size_t slim_feed(slim_t *s, const char *in, size_t n, char *out);

#endif
