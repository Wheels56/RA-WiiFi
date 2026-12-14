/* Bare-metal harness for running the Wii build of the core in an ARM
 * emulator (run_emu.py): same objects as the module, canned server replies,
 * zeroed game memory. The emulator watches every write. */
#include <stdint.h>
#include <string.h>
#include "wo_core.h"
#include "wo_heap.h"
#include "wo_layout.h"

#define RESP_TABLE 0x30000000u      /* filled by run_emu.py: n, then {addr, len} pairs */

volatile uint32_t g_rc_u1_cursor;
volatile int g_rc_u1_active;
volatile uint32_t emu_stage, emu_frames, emu_unlocks, emu_req, emu_skipped, emu_ach, emu_heap_peak;

static uint32_t g_ms;
static uint32_t clock_ms(void) { return g_ms; }
uint32_t wo_unix_time(void) { return 1797134002u + g_ms / 1000u; }
uint32_t wo_uptime_ms(void) { return g_ms; }

static uint32_t RC_CCONV read_mem(uint32_t a, uint8_t *b, uint32_t n, rc_client_t *c)
{ (void)a; (void)c; memset(b, 0, n); return n; }

static void on_unlock(uint32_t id, uint32_t pts) { (void)id; (void)pts; emu_unlocks++; }

void emu_done(void) __attribute__((noinline));
void emu_done(void) { __asm__ volatile ("bkpt #1"); for (;;) ; }

int main(void)
{
	const volatile uint32_t *tbl = (const volatile uint32_t *)RESP_TABLE;
	uint32_t n_resp = tbl[0], next = 0, i;
	wo_net_req q;

	wo_heap_init((void *)(WO_AREA_BASE + WO_TLS_SIZE + WO_RESP_SIZE), WO_HEAP_SIZE);
	wo_core_init(read_mem, (char *)(WO_AREA_BASE + WO_TLS_SIZE), WO_RESP_SIZE, clock_ms);
	wo_core_set_unlock_hook(on_unlock);
	wo_core_start("emu", "xxxxxxxxxxxxxxxx", "239aff994ae430e60f42a37e1e941f13");
	emu_stage = 1;
	for (i = 0; i < 2000; i++) {
		g_ms += 16;
		wo_core_frame();
		emu_frames = wo_core_status()->frames;
		emu_skipped = wo_core_status()->logic_skipped;
		emu_ach = wo_core_status()->ach_unlocked;
		if (wo_net_take(&q)) {
			emu_req++;
			wo_net_begin_body();
			if (strstr(q.post, "r=awardachievement") || next >= n_resp) {
				static const char fake[] = "{\"Success\":true,\"Score\":0,\"SoftcoreScore\":0,\"AchievementID\":0,\"AchievementsRemaining\":1}";
				wo_net_sink(0, fake, sizeof fake - 1);
			} else {
				const char *d = (const char *)tbl[1 + next * 2];
				uint32_t len = tbl[2 + next * 2], off = 0;
				next++;
				while (off < len) {                      /* in TCP-sized pieces, like the Wii */
					uint32_t k = len - off > 1460u ? 1460u : len - off;
					if (wo_net_sink(0, d + off, k) < 0) break;
					off += k;
				}
			}
			wo_net_finish(200);
			emu_stage = 10 + next;
		}
	}
	{ wo_heap_stats hs; wo_heap_get_stats(&hs); emu_heap_peak = hs.peak; }
	emu_stage = 99;
	emu_done();
	return 0;
}
