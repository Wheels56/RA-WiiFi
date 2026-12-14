/* forced into rcheevos and the core for the Wii build: the fork's rc_client
 * always touches these ESP32 globals (defined in wo_module.c) */
#include <stdint.h>
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
/* The ARM toolchain's newlib says CLOCKS_PER_SEC is 100, but our clock()
 * (wo_libc.c) counts milliseconds. rcheevos divides by CLOCKS_PER_SEC / 1000,
 * which with 100 is a division by zero that GCC compiles into a trap. */
#include <time.h>
#undef CLOCKS_PER_SEC
#define CLOCKS_PER_SEC 1000
