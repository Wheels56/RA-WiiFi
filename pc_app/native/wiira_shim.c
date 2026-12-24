/*
 * wiira_shim.c — the C side of the RA-WiiFi PC app, built into wiira_rc.dll with rcheevos.
 *
 * Python does the networking and the protocol; this keeps the per-frame work in C:
 *   - a cache of the Wii's memory, filled from each snapshot (one byte per watched address);
 *   - rc_client's read_memory, served from that cache;
 *   - which addresses rcheevos needs next (rc_memrefs_get_pending_addresses, from the
 *     wii-ra-adapter fork of rcheevos): the watchlist, grown as pointer chains resolve;
 *   - rc_client events, queued for Python to collect after each frame.
 *
 * RetroAchievements addresses for the Wii equal the console's physical addresses:
 * $00000000-$017FFFFF is MEM1, $10000000-$13FFFFFF is MEM2 (rcheevos consoleinfo.c).
 */
#include <stdlib.h>
#include <string.h>

#include "rc_client.h"
#include "rc_hash.h"
#include "rcheevos/rc_internal.h"

#define EXPORT __declspec(dllexport)

/* rc_client.c in the wii-ra-adapter fork always touches these; memref.c defines them only in
 * its ESP32 build (RC_INCREMENTAL_UPD, which needs the adapter's help). Off on the PC. */
volatile uint32_t g_rc_u1_cursor = 0;
volatile int g_rc_u1_active = 0;

#define MEM1_SIZE 0x01800000u
#define MEM2_BASE 0x10000000u
#define MEM2_SIZE 0x04000000u

static uint8_t* g_mem;    /* MEM1 then MEM2 */
static uint8_t* g_have;   /* 0 = never seen; else the frame it came with, counted 1..255 (read plan: 1 always without) */
static uint8_t g_now;     /* read plan: this frame's count (0 = no plan) */
static uint32_t g_stray;  /* read plan: bytes read that this frame didn't bring */
static int g_stray_on = 1;

static int map(uint32_t address, uint32_t* index)
{
  if (address < MEM1_SIZE) {
    *index = address;
    return 1;
  }
  if (address >= MEM2_BASE && address - MEM2_BASE < MEM2_SIZE) {
    *index = MEM1_SIZE + (address - MEM2_BASE);
    return 1;
  }
  return 0;
}

EXPORT int wiira_cache_init(void)
{
  if (!g_mem) {
    g_mem = (uint8_t*)calloc(MEM1_SIZE + MEM2_SIZE, 1);
    g_have = (uint8_t*)calloc(MEM1_SIZE + MEM2_SIZE, 1);
  }
  return g_mem && g_have;
}

EXPORT void wiira_cache_reset(void)
{
  g_now = 0;
  if (g_mem) {
    memset(g_mem, 0, MEM1_SIZE + MEM2_SIZE);
    memset(g_have, 0, MEM1_SIZE + MEM2_SIZE);
  }
}

/* One snapshot: n watched byte addresses and their values, in watchlist order. */
EXPORT void wiira_cache_put(const uint32_t* addresses, const uint8_t* values, uint32_t n)
{
  uint32_t i, idx;
  for (i = 0; i < n; i++) {
    if (map(addresses[i], &idx)) {
      g_mem[idx] = values[i];
      g_have[idx] = 1;
    }
  }
}

/* Forget which bytes are known, except these: the rest aren't watched any more, so rcheevos has to ask
 * for them again (wiira_pending) when it needs them. */
EXPORT void wiira_cache_keep(const uint32_t* addresses, uint32_t count)
{
  uint32_t i, idx;
  if (!g_mem)
    return;
  for (i = 0; i < count; i++) {
    if (map(addresses[i], &idx) && g_have[idx])
      g_have[idx] = 2;
  }
  for (i = 0; i < MEM1_SIZE + MEM2_SIZE; i++)
    g_have[i] >>= 1;
}

/* The read plan's frames (wiira_plan.c): each brings every byte the achievements read. */
void wiira_frame_begin(void)
{
  g_now = (uint8_t)(g_now == 255 ? 1 : g_now + 1);
}

void wiira_frame_put(uint32_t address, uint32_t value, uint32_t width)
{
  uint32_t i, idx;
  for (i = 0; i < width; i++, value >>= 8) {
    if (map(address + i, &idx)) {
      g_mem[idx] = (uint8_t)value;
      g_have[idx] = g_now;
    }
  }
}

void wiira_stray_on(int on)
{
  g_stray_on = on;
}

/* What rcheevos would read there. 0: the frame didn't bring all of it. */
int wiira_frame_get(uint32_t address, uint32_t width, uint32_t* value)
{
  uint32_t i, idx, v = 0;
  for (i = 0; i < width; i++) {
    if (map(address + i, &idx)) {
      if (g_have[idx] != g_now)
        return 0;
      v |= (uint32_t)g_mem[idx] << (8 * i);
    }
  }
  *value = v;
  return 1;
}

/* Bytes read since the last call that the frame didn't bring: 0 unless the plan is wrong. */
EXPORT uint32_t wiira_stray_reads(void)
{
  uint32_t n = g_stray;
  g_stray = 0;
  return n;
}

static uint32_t RC_CCONV read_memory(uint32_t address, uint8_t* buffer, uint32_t num_bytes, rc_client_t* client)
{
  uint32_t i, idx;
  (void)client;
  /* Outside RAM reads as zeros rather than "invalid": a pointer chain can briefly point
   * anywhere while the game loads, and an invalid read would switch the achievement off
   * for the rest of the session. */
  for (i = 0; i < num_bytes; i++) {
    buffer[i] = 0;
    if (map(address + i, &idx)) {
      buffer[i] = g_mem[idx];
      if (g_now && g_have[idx] != g_now && g_stray_on)
        g_stray++;
    }
  }
  return num_bytes;
}

static uint32_t RC_CCONV peek(uint32_t address, uint32_t num_bytes, void* ud)
{
  uint8_t b[4] = {0, 0, 0, 0};
  (void)ud;
  if (num_bytes > 4)
    num_bytes = 4;
  read_memory(address, b, num_bytes, NULL);
  /* rcheevos peeks assemble bytes little-endian (the BE sizes swap afterwards) */
  return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static int RC_CCONV is_cached(uint32_t address, uint32_t num_bytes, void* ud)
{
  uint32_t i, idx;
  (void)ud;
  for (i = 0; i < num_bytes; i++) {
    if (!map(address + i, &idx))
      return 1;   /* outside RAM: never fetchable, don't keep asking */
    if (!g_have[idx])
      return 0;
  }
  return 1;
}

/* Addresses rcheevos needs that the cache doesn't have yet (with their byte counts).
 * Empty cache: the static roots. Later: the next level of each pointer chain. */
EXPORT uint32_t wiira_pending(rc_client_t* client, uint32_t* out_addresses, uint8_t* out_sizes, uint32_t capacity)
{
  const rc_memrefs_t* memrefs = rc_client_get_memrefs(client);
  if (!memrefs)
    return 0;
  return rc_memrefs_get_pending_addresses(memrefs, out_addresses, out_sizes, capacity, peek, is_cached, NULL);
}

/* Every address rcheevos reads directly (plus pointer chains as last resolved). Pending
 * addresses only cover chains still waiting on the cache, so the watchlist starts from both. */
EXPORT uint32_t wiira_addresses(rc_client_t* client, uint32_t* out_addresses, uint8_t* out_sizes, uint32_t capacity)
{
  const rc_memrefs_t* memrefs = rc_client_get_memrefs(client);
  if (!memrefs)
    return 0;
  return rc_memrefs_get_addresses(memrefs, out_addresses, out_sizes, capacity, peek, NULL);
}

EXPORT rc_client_t* wiira_create(rc_client_server_call_t server_call)
{
  return rc_client_create(read_memory, server_call);
}

/* ---- events ---------------------------------------------------------------------- */
#define EVQ 64
typedef struct {
  uint32_t type, id, points;
  char text[256];
} wiira_event_t;
static wiira_event_t g_events[EVQ];
static int g_ev_head, g_ev_count;

static void push_event(uint32_t type, uint32_t id, uint32_t points, const char* a, const char* b)
{
  wiira_event_t* e;
  if (g_ev_count == EVQ)
    return;
  e = &g_events[(g_ev_head + g_ev_count) % EVQ];
  e->type = type;
  e->id = id;
  e->points = points;
  e->text[0] = 0;
  if (a)
    strncat(e->text, a, sizeof(e->text) - 1);
  if (b) {
    strncat(e->text, " - ", sizeof(e->text) - 1 - strlen(e->text));
    strncat(e->text, b, sizeof(e->text) - 1 - strlen(e->text));
  }
  g_ev_count++;
}

static void RC_CCONV event_handler(const rc_client_event_t* event, rc_client_t* client)
{
  (void)client;
  switch (event->type) {
    case RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED:
      push_event(event->type, event->achievement->id, event->achievement->points,
                 event->achievement->title, event->achievement->description);
      break;
    case RC_CLIENT_EVENT_SERVER_ERROR:
      push_event(event->type, 0, 0, event->server_error->api, event->server_error->error_message);
      break;
    case RC_CLIENT_EVENT_GAME_COMPLETED:
      push_event(event->type, 0, 0, "Set mastered", NULL);
      break;
    default:
      push_event(event->type, 0, 0, NULL, NULL);
      break;
  }
}

EXPORT void wiira_install_events(rc_client_t* client)
{
  rc_client_set_event_handler(client, event_handler);
}

/* Oldest queued event: 1 and fills the fields, or 0 when there are none. */
EXPORT int wiira_next_event(uint32_t* type, uint32_t* id, uint32_t* points, char* text, int cap)
{
  wiira_event_t* e;
  if (!g_ev_count)
    return 0;
  e = &g_events[g_ev_head];
  *type = e->type;
  *id = e->id;
  *points = e->points;
  text[0] = 0;
  if (cap > 0)
    strncat(text, e->text, (size_t)cap - 1);
  g_ev_head = (g_ev_head + 1) % EVQ;
  g_ev_count--;
  return 1;
}

/* RetroAchievements hash of a Wii disc image (ISO), for the games list. */
EXPORT int wiira_hash_file(const char* path, char* out_hash33)
{
  return rc_hash_generate_from_file(out_hash33, RC_CONSOLE_WII, path);
}
