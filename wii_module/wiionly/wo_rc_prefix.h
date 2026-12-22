/* forced into rcheevos and the core for the Wii build: the fork's rc_client
 * always touches these ESP32 globals (defined in wo_module.c) */
#include <stdint.h>
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
int64_t esp_timer_get_time(void);
/* rc_client's pointer-chain loop reads game memory inline with this (the same
 * rules as wo_module.c's fast_peek, which rcheevos uses everywhere else) */
#include "wo_peek.h"
extern volatile unsigned int g_mem2_hi, g_rd_count;
static inline uint32_t wo_rc_peek(uint32_t addr, uint32_t n)
{
	uint32_t end = addr + n - 1;
	g_rd_count++;
	if (end < addr || !(end < 0x01800000u || (addr >= 0x10000000u && end < g_mem2_hi)))
		return 0;
	return wo_peek_be(addr, n);
}
#define RC_INLINE_PEEK(addr, n) wo_rc_peek((addr), (n))   /* (wo_libc.c; the PC stand-in header only defines it on Windows) */
/* The ARM toolchain's newlib says CLOCKS_PER_SEC is 100, but our clock()
 * (wo_libc.c) counts milliseconds. rcheevos divides by CLOCKS_PER_SEC / 1000,
 * which with 100 is a division by zero that GCC compiles into a trap. */
#include <time.h>
#undef CLOCKS_PER_SEC
#define CLOCKS_PER_SEC 1000
