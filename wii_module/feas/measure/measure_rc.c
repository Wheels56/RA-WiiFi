/* How much heap does rcheevos (rc_client, the wii-ra-adapter fork) use per game?
 * Replays the recorded server answers in ../sets/<game id>.json, loads each game,
 * runs 600 frames against all-zero memory, then unloads. All rcheevos heap calls
 * are counted (count_alloc.c). */
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "count_alloc.h"
#include "rc_client.h"
#include "../json_slim.h"
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
#include "wo_preparse.h"
#endif

/* MEASURE_FRAC: share of achievements treated as already unlocked (0..1);
 * MEASURE_RP: 1 = replace the rich presence script like the Wii does */
void census(rc_client_t* client);
static unsigned long g_unl[4096];
static unsigned g_n_unl;
static size_t g_kept;
static unsigned g_streamed;

static char* g_set;
static size_t g_set_len;
static unsigned g_gid;
static char g_buf[512];
static int g_done, g_result;

uint32_t digest(rc_client_t* client);
static unsigned g_frame, g_fuzz, g_triggers;

/* MEASURE_DIFF: memory that changes every few frames, mostly small values, with
 * plausible pointers at aligned words so pointer chains lead somewhere */
static uint32_t hsh(uint32_t x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
static uint8_t fuzz_byte(uint32_t a)
{
  uint32_t epoch = g_frame / (3 + (hsh(a >> 6) & 15));       /* regions change at different speeds */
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
  if (!g_fuzz) { memset(buffer, 0, n); return n; }
  for (i = 0; i < n; i++) buffer[i] = fuzz_byte(address + i);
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
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
      {   /* parse each achievement's logic as it "arrives", in 1460-byte pieces */
        static char scratch[0x14000];
        size_t off = 0, o = 0;
        sl.parse = wo_preparse_one; sl.scratch = scratch; sl.scratch_cap = sizeof scratch;
        wo_preparse_begin(c);
        while (off < len) {
          size_t k = len - off > 1460 ? 1460 : len - off;
          o += slim_feed(&sl, w + off, k, w + o);
          off += k;
        }
        wo_preparse_end();
        len = o;
        g_streamed = sl.n_streamed;
        fprintf(stderr, "streamed %u kept %u\n", sl.n_streamed, sl.n_kept);
      }
#else
      len = slim_feed(&sl, w, len, w);
#endif
      w[len] = 0;
      g_kept = len;
    }
    resp.body = w; resp.body_length = len; resp.http_status_code = 200;
    cb(&resp, data);
    free(w);
  }
}

static void RC_CCONV on_event(const rc_client_event_t* e, rc_client_t* c)
{ (void)c; if (e->type == RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED) g_triggers++; }

static void done(int result, const char* err, rc_client_t* c, void* ud)
{ (void)err; (void)c; (void)ud; g_result = result; g_done = 1; }

int main(int argc, char** argv)
{
  static unsigned games[4096] = { 11088, 34581, 189, 11071, 195, 100, 204, 202 };
  unsigned n_games = 8;
  rc_client_t* client;
  unsigned i, f;
  setvbuf(stdout, NULL, _IONBF, 0);
  fprintf(stderr, "create\n");
  client = rc_client_create(read_memory, server_call);
  fprintf(stderr, "created %p\n", (void*)client);
  rc_client_set_hardcore_enabled(client, 0);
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
    base = ca_stats.cur; ca_stats.peak = base;
    g_done = 0;
    rc_client_begin_load_game(client, hash, done, NULL);
#ifdef RC_CLIENT_PREPARSED_TRIGGERS
    wo_preparse_reset();
#endif
    load_peak = ca_stats.peak - base; loaded = ca_stats.cur - base;
    ca_stats.peak = ca_stats.cur;
    if (g_fuzz) {
      /* fingerprint after every frame; print a running hash of them */
      unsigned nf = (unsigned)atoi(getenv("MEASURE_DIFF")), changed = 0;
      uint32_t run = 0, prev = 0;
      g_triggers = 0;
      for (f = 0; f < nf; f++) {
        uint32_t d;
        g_frame = f;
        rc_client_do_frame(client);
        d = digest(client);
        if (d != prev) changed++;
        prev = d;
        run = run * 31u + d;
      }
      printf("    diff %u frames: fingerprint %08x, state changed on %u frames, %u unlocks\n", nf, run, changed, g_triggers);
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
      rc_client_unload_game(client);
      printf(" %8zd %s%s\n", (ptrdiff_t)(ca_stats.cur - base), title, g_result ? "  (LOAD FAILED)" : "");
    }
    free(g_set);
  }
  return 0;
}
