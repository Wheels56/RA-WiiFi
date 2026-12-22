/* json_slim.c: shrink RetroAchievements' game data while it downloads.
 *
 * The "achievementsets" answer carries, besides each achievement's logic,
 * things a Wii with no screen and casual-mode play never uses. This filter
 * sees the answer in whatever pieces the network delivers and writes a smaller
 * but still valid JSON, so the full answer never has to be in memory:
 *
 *   - every "Leaderboards" array becomes []        (leaderboards only submit in hardcore)
 *     unless keep_lb is set; then, with parse_lb, each leaderboard's logic ("Mem")
 *     is handed over like an achievement's and replaced by "#<token>"
 *   - inside achievements and leaderboards, "Title", "Description", "Author",
 *     "BadgeName", "BadgeURL" and "BadgeLockedURL" become ""   (text and pictures for a screen)
 *
 * Optional (set after slim_init):
 *   - unlocked: for achievements already unlocked, the logic ("MemAddr")
 *     becomes "0=1", a condition that is never true and watches no memory.
 *     rcheevos doesn't check unlocked achievements in casual mode, so nothing
 *     is lost, and big sets shrink with the player's progress. An achievement
 *     whose ID hasn't been read before its logic is left alone.
 *   - rp_text: the rich presence script becomes this one (when the original
 *     is at least as long; otherwise it becomes "", no rich presence).
 *     With rp_max, a script up to rp_max bytes is kept as it is: it's passed
 *     through, and once it passes rp_max it's taken back out (retract) and
 *     replaced like a dropped one.
 *
 *   - drop_fields: those fields, plus "Rarity", "RarityHardcore", "Created" and
 *     "Modified", are taken out entirely, separator and name included
 *
 * Kept: IDs, points, flags, the logic of achievements still to get, and the
 * game's title. The fields stay present because rcheevos requires them.
 * A replaced string is dropped while it's read and its replacement written
 * only at its closing quote, so the output still never outgrows the input.
 *
 * Output is never longer than input, so slim_feed can write into the same
 * buffer it reads from (out == in), and the download needs no second buffer.
 */
#include "json_slim.h"

static int key_is(const slim_t *s, const char *k)
{
	unsigned i = 0;
	while (k[i] && i < s->key_len && s->key[i] == k[i])
		i++;
	return !k[i] && i == s->key_len;
}

static int is_unlocked(const slim_t *s, unsigned long id)
{
	unsigned i;
	for (i = 0; i < s->n_unlocked; i++)
		if (s->unlocked[i] == id) return 1;
	return 0;
}

static unsigned slen(const char *t) { unsigned n = 0; while (t[n]) n++; return n; }

static int drop_key(const slim_t *s)
{
	return key_is(s, "Title") || key_is(s, "Description") || key_is(s, "Author") ||
	       key_is(s, "BadgeName") || key_is(s, "BadgeURL") || key_is(s, "BadgeLockedURL") ||
	       key_is(s, "Rarity") || key_is(s, "RarityHardcore") || key_is(s, "Created") || key_is(s, "Modified");
}

static int text_key(const slim_t *s)
{
	return key_is(s, "Title") || key_is(s, "Description") || key_is(s, "Author") ||
	       key_is(s, "BadgeName") || key_is(s, "BadgeURL") || key_is(s, "BadgeLockedURL");
}

void slim_init(slim_t *s)
{
	unsigned i;
	for (i = 0; i < sizeof *s; i++)
		((unsigned char *)s)[i] = 0;
}

size_t slim_feed(slim_t *s, const char *in, size_t n, char *out)
{
	size_t i, o = 0;
	size_t base = s->total;                /* (net output before this call; minus s->retract, plus o, is "now") */
	if (s->skip == 6)
		s->rp_base = s->cap_len;          /* the script's bytes so far are all in earlier output */
	for (i = 0; i < n; i++) {
		char c = in[i];

		if (s->skip == 5) {               /* capturing an achievement's logic */
			if (s->esc) { s->esc = 0; if (c == 'u') s->cap_esc = 2; else if (!s->cap_esc) s->cap_esc = 1; }
			else if (c == '\\') s->esc = 1;
			else if (c == '"') {
				char tok[12];
				unsigned k, n = 0, dlen = s->cap_len;
				int t = -1;
				s->in_str = 0;
				s->skip = 0;
				if (s->cap_esc == 1) {             /* simple escapes (\/ for division...): decode in place */
					unsigned j = 0;
					for (k = 0; k < s->cap_len; k++) {
						char ch = s->scratch[k];
						if (ch == '\\' && k + 1 < s->cap_len) {
							ch = s->scratch[++k];
							ch = ch == 'n' ? '\n' : ch == 't' ? '\t' : ch == 'r' ? '\r' : ch == 'b' ? '\b' : ch == 'f' ? '\f' : ch;
						}
						s->scratch[j++] = ch;
					}
					dlen = j;
				}
				s->scratch[dlen] = 0;
				if (s->cap_esc != 2)               /* (\uXXXX: left as text) */
					t = (s->cap_lb ? s->parse_lb : s->parse)(s->parse_ctx, s->scratch, dlen);
				if (t >= 0) {
					unsigned v = (unsigned)t;
					char d[10];
					unsigned nd = 0;
					do { d[nd++] = (char)('0' + v % 10u); v /= 10u; } while (v);
					tok[n++] = '#';
					while (nd) tok[n++] = d[--nd];
				}
				if (t >= 0 && n <= s->cap_len) {
					for (k = 0; k < n; k++) out[o++] = tok[k];
					s->n_streamed++;
				} else if (s->cap_esc == 1) {      /* keep it: escape again (never longer than it came) */
					for (k = 0; k < dlen; k++) {
						char ch = s->scratch[k];
						if (ch == '"' || ch == '\\') { out[o++] = '\\'; out[o++] = ch; }
						else if (ch == '\n') { out[o++] = '\\'; out[o++] = 'n'; }
						else if (ch == '\t') { out[o++] = '\\'; out[o++] = 't'; }
						else if (ch == '\r') { out[o++] = '\\'; out[o++] = 'r'; }
						else if (ch == '\b') { out[o++] = '\\'; out[o++] = 'b'; }
						else if (ch == '\f') { out[o++] = '\\'; out[o++] = 'f'; }
						else out[o++] = ch;
					}
					s->n_kept++;
				} else {                   /* keep the text as it was */
					for (k = 0; k < s->cap_len; k++) out[o++] = s->scratch[k];
					s->n_kept++;
				}
				out[o++] = '"';
				continue;
			}
			if (s->cap_len + 1 < s->scratch_cap) {
				s->scratch[s->cap_len++] = c;
			} else {                       /* too long to hold: give it back, read on as text */
				unsigned k;
				for (k = 0; k < s->cap_len; k++) out[o++] = s->scratch[k];
				out[o++] = c;
				s->skip = 0;
				s->n_kept++;
			}
			continue;
		}

		if (s->skip == 7) {               /* a dropped number, null or true/false */
			if (c != ',' && c != '}' && c != ']')
				continue;
			s->skip = 0;                      /* its end: read on as usual */
		}

		if (s->skip == 8) {               /* a dropped string: nothing written, not even quotes */
			if (s->esc) s->esc = 0;
			else if (c == '\\') s->esc = 1;
			else if (c == '"') { s->in_str = 0; s->skip = 0; }
			continue;
		}

		if (s->skip == 6) {               /* passing the rich presence script through */
			if (s->esc) s->esc = 0;
			else if (c == '\\') s->esc = 1;
			else if (c == '"') {              /* it fitted: keep it */
				out[o++] = '"';
				s->skip = 0;
				s->in_str = 0;
				continue;
			}
			if (s->cap_len < s->rp_max) {
				out[o++] = c;
				s->cap_len++;
			} else {                          /* too long: take it back out; the stand-in follows at its end */
				o -= s->cap_len - s->rp_base;  /* its bytes from this call */
				s->retract += s->rp_base;      /* and from earlier calls */
				s->skip = 4;
				s->dropped = s->cap_len + 1;
			}
			continue;
		}

		if (s->skip) {                    /* inside a dropped value */
			if (s->in_str) {
				if (s->esc) s->esc = 0;
				else if (c == '\\') s->esc = 1;
				else if (c == '"') {
					s->in_str = 0;
					if (s->skip >= 2) {             /* dropped string ends */
						const char *r = s->skip == 3 ? "0=1" : s->skip == 4 ? s->rp_text : "";
						unsigned k, n = slen(r);
						if (n > s->dropped) n = 0;  /* (shorter original: leave it empty) */
						for (k = 0; k < n; k++) out[o++] = r[k];
						if (s->skip == 3 && n) s->n_neutralized++;
						out[o++] = '"';
						s->skip = 0;
					}
					continue;
				}
				s->dropped++;
				continue;
			}
			if (c == '"') { s->in_str = 1; continue; }
			if (c == '[' || c == '{') s->skip_depth++;
			else if ((c == ']' || c == '}') && --s->skip_depth == 0) {
				out[o++] = ']';            /* dropped array ends */
				s->skip = 0;
			}
			continue;
		}

		out[o++] = c;
		if (s->in_id) {                    /* digits of an achievement's "ID" */
			if (c >= '0' && c <= '9') { s->cur_id = s->cur_id * 10u + (unsigned long)(c - '0'); continue; }
			s->in_id = 0;
		}
		if (s->in_str) {
			if (s->esc) { s->esc = 0; c = 0; }
			else if (c == '\\') { s->esc = 1; continue; }
			if (c == '"') { s->in_str = 0; s->after_str = 1; continue; }
			if (s->key_len < sizeof s->key) s->key[s->key_len] = c;
			if (s->key_len < 255) s->key_len++;
			continue;
		}
		if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
			continue;
		if (c == ',' && s->depth == 5)
			s->comma_abs = base - s->retract + o - 1;   /* a field may follow */
		if (c == ':' && s->after_str) {   /* the string just read was a key */
			s->after_str = 0;
			s->value_next = 1;
			continue;
		}
		s->after_str = 0;
		if (s->value_next) {
			s->value_next = 0;
			/* depth: 1 = top object, 2 = Sets, 3 = a set, 4 = Achievements/Leaderboards, 5 = one of them */
			if (c == '[' && s->depth == 3 && key_is(s, "Leaderboards")) {
				if (s->keep_lb)
					s->in_lb = 1;              /* until the array closes (depth back to 3) */
				else {
					s->skip = 1;           /* keep the '[' just written, drop the rest */
					s->skip_depth = 1;
					continue;
				}
			}
			if (s->drop_fields && s->depth == 5 && s->comma_abs != (size_t)-1 && drop_key(s) &&
			    (c == '"' || c == '-' || (c >= '0' && c <= '9') || c == 'n' || c == 't' || c == 'f')) {
				/* take out ',"Name":' and the value's first character, all written already */
				size_t n = base - s->retract + o - s->comma_abs;
				if (n <= o) o -= n;
				else { s->retract += n - o; o = 0; }  /* partly in earlier output */
				s->comma_abs = (size_t)-1;
				if (c == '"') { s->skip = 8; s->in_str = 1; }
				else s->skip = 7;
				continue;
			}
			if (c == '"' && s->depth >= 5 && text_key(s)) {
				s->skip = 2;               /* keep the opening quote, drop the text */
				s->in_str = 1;
				s->dropped = 0;
				continue;
			}
			if (s->depth == 5 && key_is(s, "ID") && c >= '0' && c <= '9') {
				s->cur_id = (unsigned long)(c - '0');
				s->in_id = 1;
				continue;
			}
			if (c == '"' && s->depth == 5 && key_is(s, "MemAddr") && s->n_unlocked && s->cur_id &&
			    is_unlocked(s, s->cur_id)) {
				s->skip = 3;               /* unlocked already: logic becomes "0=1" */
				s->in_str = 1;
				s->dropped = 0;
				continue;
			}
			if (c == '"' && s->depth == 5 && key_is(s, "MemAddr") && s->parse && s->scratch_cap > 1) {
				s->skip = 5;               /* hold it until it's complete, then hand it over */
				s->in_str = 1;
				s->cap_len = 0;
				s->cap_esc = 0;
				s->cap_lb = 0;
				continue;
			}
			if (c == '"' && s->depth == 5 && s->in_lb && key_is(s, "Mem") && s->parse_lb && s->scratch_cap > 1) {
				s->skip = 5;               /* a leaderboard's logic: the same, with parse_lb */
				s->in_str = 1;
				s->cap_len = 0;
				s->cap_esc = 0;
				s->cap_lb = 1;
				continue;
			}
			if (c == '"' && s->depth == 1 && key_is(s, "RichPresencePatch") && s->rp_text) {
				s->skip = s->rp_max ? 6 : 4;
				s->cap_len = 0;
				s->rp_base = 0;
				s->in_str = 1;
				s->dropped = 0;
				continue;
			}
		}
		if (c == '"') { s->in_str = 1; s->key_len = 0; continue; }
		if (c == '{' || c == '[') {
			s->depth++;
			if (c == '{' && s->depth == 5) {
				s->cur_id = 0;                 /* a new achievement: no ID read yet */
				s->comma_abs = (size_t)-1;     /* and no separator in it yet */
			}
		}
		else if (c == '}' || c == ']') {
			if (--s->depth == 3) s->in_lb = 0;
		}
	}
	s->total = base - s->retract + o;
	return o;
}
