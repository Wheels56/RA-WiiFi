typedef unsigned int u32;
static void os_sync_before_read(void *p, u32 n) { (void)p; (void)n; }
#include "cheat_scan.h"
u32 out[2];
void __attribute__((section(".text.a"))) entry(void) { out[0] = cheat_scan(); out[1] = cheat_scan_icons; }
