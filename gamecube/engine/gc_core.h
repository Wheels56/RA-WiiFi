/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GC_CORE_H
#define GC_CORE_H
#include "rc_client.h"
int gc_core_phase(void);            /* wo_core.c's: 4 = loaded, 6 = nothing for this version */
int gc_core_busy(void);
rc_client_t *gc_core_client(void);
#endif
