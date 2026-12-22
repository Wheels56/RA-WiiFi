/* How much heap does rcheevos (rc_client, the wii-ra-adapter fork) use per game?
 * Replays the recorded server answers in ../sets/<game id>.json, loads each game,
 * runs 600 frames against all-zero memory, then unloads. All rcheevos heap calls
 * are counted (count_alloc.c). */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "count_alloc.h"
#include "rc_client_internal.h"
#include "rc_internal.h"
#include "../json_slim.h"
#include "wo_heap.h"
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
#include "wo_preparse.h"
#endif

/* MEASURE_FRAC: share of achievements treated as already unlocked (0..1);
 * MEASURE_RP: 1 = replace the rich presence script like the Wii does */
void census(rc_client_t* client);
uint32_t lbshape(rc_client_t* client, unsigned* n);
static unsigned long g_unl[4096];
static unsigned g_n_unl;
static size_t g_kept;
static char* g_resp_stand_in;
static unsigned g_streamed;

static char* g_set;
static size_t g_set_len;
static unsigned g_gid;
static char g_buf[512];
static int g_done, g_result;

uint32_t digest(rc_client_t* client);
extern volatile uint32_t g_rc_update_us, g_rc_eval_us, g_rc_lb_us, g_rc_post_us;
static unsigned long long g_reads, g_read_bytes, g_distinct, g_lines;
static int g_dupcheck;
static struct { uint32_t f, a, n; } g_seen[65521], g_line[65521];
static unsigned g_frame, g_fuzz, g_triggers, g_lb_ev[3];

/* MEASURE_DIFF: memory that changes every few frames, mostly small values, with
 * plausible pointers at aligned words so pointer chains lead somewhere */
#include <windows.h>
static double now_us(void) { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart * 1e6 / (double)f.QuadPart; }
static uint32_t hsh(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
static uint8_t fuzz_byte(uint32_t a)
{
  static int slow; if (!slow) { slow = getenv("MEASURE_SLOW") ? atoi(getenv("MEASURE_SLOW")) : 1; }
  uint32_t epoch = g_frame / ((3 + (hsh(a >> 6) & 15)) * slow);       /* regions change at different speeds */
  uint32_t w = a & ~3u, r = hsh(w * 2654435761u ^ epoch * 40503u);
  if ((r & 7) == 0) {                                        /* a pointer into MEM1 */
    uint32_t p = 0x80000000u | (hsh(r) & 0x017FFFFCu);
    return (uint8_t)(p >> (24 - 8 * (a & 3)));
  }
  r = hsh(a ^ epoch * 0x9E3779B9u);
  return (r & 3) ? 0 : (uint8_t)((r >> 8) & ((r & 0x100) ? 0xFF : 3));
}
static uint32_t read_memory(uint32_t address, uint8_t* buffer, uint32_t n, rc_client_t* c)
{
  uint32_t i;
  (void)c;
  g_reads++; g_read_bytes += n;
  if (g_dupcheck) {                              /* distinct (address, size) and 32-byte lines this frame */
    uint32_t k = address * 2654435761u ^ n, h = k % 65521u, l = (address >> 5) % 65521u;
    while (g_seen[h].f == g_frame + 1 && (g_seen[h].a != address || g_seen[h].n != n)) h = (h + 1) % 65521u;
    if (g_seen[h].f != g_frame + 1) { g_seen[h].f = g_frame + 1; g_seen[h].a = address; g_seen[h].n = n; g_distinct++; }
    while (g_line[l].f == g_frame + 1 && g_line[l].a != (address >> 5)) l = (l + 1) % 65521u;
    if (g_line[l].f != g_frame + 1) { g_line[l].f = g_frame + 1; g_line[l].a = address >> 5; g_lines++; }
  }
  if (!g_fuzz) { memset(buffer, 0, n); return n; }
  for (i = 0; i < n; i++) buffer[i] = fuzz_byte(address + i);
  {   /* MEASURE_ID=RMCE: the disc ID at address 0, so checks guarded by it run */
    static const char* id; static int got;
    if (!got) { id = getenv("MEASURE_ID"); got = 1; }
    if (id) for (i = 0; i < n; i++) if (address + i < 4) buffer[i] = (uint8_t)id[address + i];
  }
  return n;
}

static void server_call(const rc_api_request_t* req, rc_client_server_callback_t cb, void* data, rc_client_t* c)
{
  rc_api_server_response_t resp;
  const char* post = req->post_data ? req->post_data : "";
  const char* body = "{\"Success\":true}";
  size_t len;
  (void)c;
  if (strstr(post, "r=login2"))
    body = "{\"Success\":true,\"User\":\"test\",\"AvatarUrl\":\"\",\"Token\":\"x\",\"Score\":0,\"SoftcoreScore\":0,"
           "\"Messages\":0,\"Permissions\":1,\"AccountType\":\"Registered\"}";
  else if (strstr(post, "r=gameid")) {
    snprintf(g_buf, sizeof g_buf, "{\"Success\":true,\"GameID\":%u}", g_gid); body = g_buf;
  } else if (strstr(post, "r=achievementsets")) {
    body = g_set;
  } else if (strstr(post, "r=startsession")) {
    snprintf(g_buf, sizeof g_buf, "{\"Success\":true,\"Unlocks\":[],\"HardcoreUnlocks\":[],\"ServerNow\":%lld}",
             (long long)time(NULL)); body = g_buf;
  }
  len = body == g_set ? g_set_len : strlen(body);
  memset(&resp, 0, sizeof resp);
  {
    /* a writable copy, like a download buffer (RC_JSON_INPLACE decodes into it);
     * not counted: on the Wii this is the download buffer, reported as json_KB */
    char* w = (char*)malloc(len + 1);
    memcpy(w, body, len); w[len] = 0;
    if (body == g_set) {                       /* the Wii's download filter, in place */
      slim_t sl;
      slim_init(&sl);
      sl.unlocked = g_unl; sl.n_unlocked = g_n_unl;
      sl.rp_text = getenv("MEASURE_RP") && atoi(getenv("MEASURE_RP")) ? "Display:\\nOn Real Hardware!" : 0;
      if (sl.rp_text) sl.rp_max = 16384;      /* as the module: keep scripts up to 16 KB */
      sl.keep_lb = getenv("MEASURE_LB") && atoi(getenv("MEASURE_LB"));
#ifdef RC_API_SLIM_FIELDS
      sl.drop_fields = !getenv("MEASURE_NODROP");
#endif
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
      {   /* parse each achievement's logic as it "arrives", in 1460-byte pieces */
        static char scratch_st[0x14000];
        /* MEASURE_RESPHEAP: the download buffer comes from the heap too (176 KB), and is cut
         * to what the filtered data needs once the download ends (stand-in: the data stays in w) */
        /* (it starts at 16 KB and grows in 16 KB steps to hold the output plus one more piece) */
        size_t resp_cap = 0x4000;
        char* resp = getenv("MEASURE_RESPHEAP") ? (char*)ca_malloc(resp_cap) : 0;
        char* scratch = getenv("MEASURE_WOHEAP") ? (char*)ca_malloc(0x14000) : scratch_st;   /* WO_SCRATCH, from the heap as on the Wii */
        size_t off = 0, o = 0;
        if (!scratch) { fprintf(stderr, "no scratch\n"); scratch = scratch_st; }
        sl.parse = wo_preparse_one; sl.parse_lb = getenv("MEASURE_LB_TEXT") ? 0 : wo_preparse_lb_one; sl.scratch = scratch; sl.scratch_cap = sizeof scratch_st;
        wo_preparse_begin(c);
        while (off < len) {
          size_t k = len - off > 1460 ? 1460 : len - off;
          if (resp && o + k + 1 > resp_cap) {
            char* r2;
            while (o + k + 1 > resp_cap) resp_cap += 0x4000;
            r2 = (char*)ca_realloc(resp, resp_cap);
            if (r2) resp = r2; else fprintf(stderr, "buffer could not grow to %u\n", (unsigned)resp_cap);
          }
          {   /* (as wo_net_sink: a too-long rich presence script is taken back out) */
            size_t out = slim_feed(&sl, w + off, k, w + o);
            if (sl.retract) { memmove(w + o - sl.retract, w + o, out); o -= sl.retract; sl.retract = 0; }
            o += out;
          }
          off += k;
        }
        wo_preparse_end();
        if (scratch != scratch_st) ca_free(scratch);
        if (resp) g_resp_stand_in = (char*)ca_realloc(resp, o + 1);
        len = o;
        g_streamed = sl.n_streamed;
        fprintf(stderr, "streamed %u kept %u\n", sl.n_streamed, sl.n_kept);
      }
#else
      len = slim_feed(&sl, w, len, w);
#endif
      w[len] = 0;
      if (getenv("MEASURE_DUMP")) { FILE* df = fopen(getenv("MEASURE_DUMP"), "wb"); if (df) { fwrite(w, 1, len, df); fclose(df); } }
      g_kept = len;
    }
    resp.body = w; resp.body_length = len; resp.http_status_code = 200;
    cb(&resp, data);
    free(w);
  }
}

static void RC_CCONV on_event(const rc_client_event_t* e, rc_client_t* c)
{ (void)c; if (e->type == RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED) g_triggers++;
  else if (e->type == RC_CLIENT_EVENT_LEADERBOARD_STARTED) g_lb_ev[0]++;
  else if (e->type == RC_CLIENT_EVENT_LEADERBOARD_SUBMITTED) g_lb_ev[1]++;
  else if (e->type == RC_CLIENT_EVENT_LEADERBOARD_FAILED) g_lb_ev[2]++; }

static void done(int result, const char* err, rc_client_t* c, void* ud)
{ (void)err; (void)c; (void)ud; g_result = result; g_done = 1; }

#ifdef RC_TALLY_CHECK
#include <stdlib.h>
uint32_t g_rc_tally_ok, g_rc_tally_bad, g_rc_holds, g_rc_skips, g_rc_lb_skips;
unsigned g_pp_same, g_pp_differ;
static void tally_report(void) { printf("tally check: %u short clears, %u counts left non-zero, %u held scans; skipped %u achievements, %u leaderboards; parse passes same size %u, different %u\n", g_rc_tally_ok, g_rc_tally_bad, g_rc_holds, g_rc_skips, g_rc_lb_skips, g_pp_same, g_pp_differ); fflush(stdout); }
#endif
int main(int argc, char** argv)
{
#ifdef RC_TALLY_CHECK
    atexit(tally_report);
#endif
  static unsigned games[4096] = { 11088, 34581, 189, 11071, 195, 100, 204, 202 };
  unsigned n_games = 8;
  rc_client_t* client;
  unsigned i, f;
  setvbuf(stdout, NULL, _IONBF, 0);
  fprintf(stderr, "create\n");
  client = rc_client_create(read_memory, server_call);
  fprintf(stderr, "created %p\n", (void*)client);
  rc_client_set_hardcore_enabled(client, getenv("MEASURE_HC") && atoi(getenv("MEASURE_HC")));
  rc_client_set_event_handler(client, on_event);
  g_fuzz = getenv("MEASURE_DIFF") != NULL;
  g_done = 0;
  rc_client_begin_login_with_token(client, "test", "x", done, NULL);
  printf("login %d, heap after login %zu\n\n", g_result, ca_stats.cur);
  printf("%-6s %8s %5s %10s %10s %10s %10s %8s %s\n", "game", "json_KB", "ach", "load_peak", "loaded",
         "frames_pk", "after_600", "leak", "title");
  if (argc > 2) {                              /* game IDs after the folder */
    for (n_games = 0; (int)n_games + 2 < argc && n_games < 4096; n_games++) games[n_games] = (unsigned)atoi(argv[n_games + 2]);
  }
  for (i = 0; i < n_games; i++) {
    char path[256], hash[40];
    FILE* fp;
    size_t base, load_peak, loaded, after;
    rc_client_user_game_summary_t sm;
    const rc_client_game_t* g;
    g_gid = games[i];
    snprintf(path, sizeof path, "%s/%u.json", argc > 1 ? argv[1] : "sets", g_gid);
    fp = fopen(path, "rb");
    if (!fp) { printf("%u: no %s\n", g_gid, path); continue; }
    fseek(fp, 0, SEEK_END); g_set_len = (size_t)ftell(fp); fseek(fp, 0, SEEK_SET);
    g_set = (char*)malloc(g_set_len + 1); fread(g_set, 1, g_set_len, fp); g_set[g_set_len] = 0; fclose(fp);
    {   /* every k-th achievement ID counts as unlocked, for the chosen share */
      double frac = getenv("MEASURE_FRAC") ? atof(getenv("MEASURE_FRAC")) : 0;
      const char* p = g_set; unsigned seen = 0; g_n_unl = 0;
      while ((p = strstr(p, "{\"ID\":")) != NULL && g_n_unl < 4096) {
        unsigned long id = strtoul(p + 6, NULL, 10);
        p += 6;
        seen++;
        if (frac > 0 && (unsigned)(seen * frac) != (unsigned)((seen - 1) * frac)) g_unl[g_n_unl++] = id;
      }
    }
    snprintf(hash, sizeof hash, "%032x", g_gid);
    base = ca_stats.cur; ca_stats.peak = base; ca_stats.biggest = 0;
    g_done = 0;
    rc_client_begin_load_game(client, hash, done, NULL);
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
    wo_preparse_reset();
#endif
    if (g_resp_stand_in) { ca_free(g_resp_stand_in); g_resp_stand_in = 0; }   /* (the module keeps a small one) */
    load_peak = ca_stats.peak - base; loaded = ca_stats.cur - base;
    ca_stats.peak = ca_stats.cur;
    if (g_fuzz) {
      /* fingerprint after every frame; print a running hash of them */
      unsigned nf = (unsigned)atoi(getenv("MEASURE_DIFF")), changed = 0;
      uint32_t run = 0, prev = 0;
      double work = 0, w_upd = 0, w_eval = 0, w_lb = 0, w_post = 0;
      g_reads = g_read_bytes = g_distinct = g_lines = 0;
      g_dupcheck = getenv("MEASURE_DUP") != NULL;
      g_triggers = 0; g_lb_ev[0] = g_lb_ev[1] = g_lb_ev[2] = 0;
      for (f = 0; f < nf; f++) {
        uint32_t d;
        g_frame = f;
        { double w0 = now_us(); rc_client_do_frame(client); work += now_us() - w0;
          w_upd += g_rc_update_us; w_eval += g_rc_eval_us; w_lb += g_rc_lb_us; w_post += g_rc_post_us; }
        d = digest(client);
        if (getenv("MEASURE_TRACE")) printf("      f%u %08x\n", f, d);
        if (d != prev) changed++;
        prev = d;
        run = run * 31u + d;
      }
      printf("    diff %u frames: fingerprint %08x, state changed on %u frames, %u unlocks, lb %u/%u/%u, %.1f us/frame\n", nf, run, changed, g_triggers, g_lb_ev[0], g_lb_ev[1], g_lb_ev[2],
             work / (nf ? nf : 1));
      if (g_dupcheck) printf("    reads/frame %.0f, distinct address+size %.0f, distinct 32-byte lines %.0f\n",
                             (double)g_reads / nf, (double)g_distinct / nf, (double)g_lines / nf);
      printf("    split us/frame: update %.0f (%.0f reads, %.0f bytes, memrefs %u, chains %u), achievements %.0f, leaderboards %.0f, after %.0f\n",
             w_upd / (nf ? nf : 1), (double)g_reads / (nf ? nf : 1), (double)g_read_bytes / (nf ? nf : 1),
             rc_memrefs_count_memrefs(client->game->runtime.memrefs), rc_memrefs_count_modified_memrefs(client->game->runtime.memrefs), (w_eval - w_lb) / (nf ? nf : 1), w_lb / (nf ? nf : 1), w_post / (nf ? nf : 1));
#if defined(RC_GROUP_CACHE) && defined(RC_EVAL_COUNTS)
      { extern uint32_t g_rc_gc_hits; extern volatile uint32_t g_rc_n_group, g_rc_n_cond;
        printf("    groups/frame %.0f (reused %.0f), conditions/frame %.0f\n", (double)g_rc_n_group / nf, (double)g_rc_gc_hits / nf, (double)g_rc_n_cond / nf);
#ifdef RC_GC_STATS
        { extern uint32_t g_rc_gc_dirty, g_rc_gc_inel, g_rc_gc_never, g_rc_gc_ht_clean;
          printf("    stateless but changed %.0f, with hit counts %.0f (of those unchanged %.0f), unfollowable %.0f\n", (double)g_rc_gc_dirty / nf, (double)g_rc_gc_inel / nf, (double)g_rc_gc_ht_clean / nf, (double)g_rc_gc_never / nf); }
#endif
        g_rc_gc_hits = g_rc_n_group = g_rc_n_cond = 0; }
#elif defined(RC_EVAL_COUNTS)
      { extern volatile uint32_t g_rc_n_group, g_rc_n_cond;
        printf("    groups/frame %.0f, conditions/frame %.0f\n", (double)g_rc_n_group / nf, (double)g_rc_n_cond / nf);
        g_rc_n_group = g_rc_n_cond = 0; }
#endif
    } else
    for (f = 0; f < 600; f++) rc_client_do_frame(client);
    after = ca_stats.cur - base;
    rc_client_get_user_game_summary(client, &sm);
    g = rc_client_get_game_info(client);
    printf("%-6u %8zu %5u %10zu %10zu %10zu %10zu", g_gid, g_kept / 1024, sm.num_core_achievements,
           load_peak, loaded, ca_stats.peak - base, after);
    {
      char title[80];
      snprintf(title, sizeof title, "%s", g && g->title ? g->title : "?");
      if (getenv("MEASURE_CENSUS")) census(client);
      if (getenv("MEASURE_LBID")) { void lbdump(rc_client_t*, unsigned); lbdump(client, (unsigned)atoi(getenv("MEASURE_LBID"))); }
      if (getenv("MEASURE_LBSHAPE")) { unsigned nlb; uint32_t sh = lbshape(client, &nlb); printf(" [lb logic %08x, %u parsed]", sh, nlb); }
      rc_client_unload_game(client);
      if (getenv("MEASURE_WOHEAP")) { wo_heap_stats hs; wo_heap_get_stats(&hs); printf(" [wo peak %u fail %u]", hs.peak, hs.failures); }
      printf(" %8zd big %7zu %s%s\n", (ptrdiff_t)(ca_stats.cur - base), ca_stats.biggest, title, g_result ? "  (LOAD FAILED)" : "");
    }
    free(g_set);
  }
  return 0;
}
