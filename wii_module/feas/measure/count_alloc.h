/* Force-included into every rcheevos file of the measuring build: route the
 * heap calls through counters (count_alloc.c). Also the declarations the
 * wii-ra-adapter fork's rc_client.c expects (as pc_app/native/pc_compat/wiira_pc.h). */
#ifndef COUNT_ALLOC_H
#define COUNT_ALLOC_H
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
void* ca_malloc(size_t n);
void* ca_calloc(size_t n, size_t s);
void* ca_realloc(void* p, size_t n);
void  ca_free(void* p);
char* ca_strdup(const char* s);
#ifndef CA_IMPL
#define malloc(n) ca_malloc(n)
#define calloc(n, s) ca_calloc(n, s)
#define realloc(p, n) ca_realloc(p, n)
#define free(p) ca_free(p)
#define strdup(s) ca_strdup(s)
#define _strdup(s) ca_strdup(s)
#endif
typedef struct { size_t cur, peak, calls, biggest; } ca_stats_t;
extern ca_stats_t ca_stats;
#endif
