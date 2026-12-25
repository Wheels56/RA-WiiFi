/* gc_core.c: the Wii-only module's rcheevos side, unchanged, plus what the GameCube
 * engine asks of it.
 * SPDX-License-Identifier: GPL-2.0-only */
#include "../../wii_module/wiionly/wo_core.c"
#include "gc_core.h"

int gc_core_phase(void) { return g_phase; }
int gc_core_busy(void)  { return g_q_head != g_q_tail || g_streaming; }

rc_client_t *gc_core_client(void) { return g_client; }
