/* PC stand-in for the wii-ra-adapter fork's rc_game_arena.c (an ESP32 PSRAM heap):
 * on a PC every allocation simply uses the normal heap. */
#include <stdlib.h>
#include <string.h>
#include "rc_game_arena.h"

size_t rc_arena_init(size_t bytes) { (void)bytes; return 0; }
void rc_arena_window(int open) { (void)open; }
int rc_arena_owns(const void* ptr) { (void)ptr; return 0; }
void* rc_arena_alloc(size_t size) { (void)size; return NULL; }
void* rc_arena_malloc(size_t size) { return malloc(size); }
void* rc_arena_calloc(size_t n, size_t size) { return calloc(n, size); }
void* rc_arena_realloc(void* ptr, size_t size) { return realloc(ptr, size); }
void rc_arena_free(void* ptr) { free(ptr); }
void rc_arena_get_info(rc_arena_info_t* info) { memset(info, 0, sizeof(*info)); }
