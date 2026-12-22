/* Memory layout shared by the PC test and the Wii module: MLOAD's 512 KB
 * module area (0x13700000-0x13780000, test C) holds the TLS state, the
 * response buffer, the rcheevos heap and, at the very top (furthest from
 * where MLOAD would load a module), the two thread stacks. */
#ifndef WO_LAYOUT_H
#define WO_LAYOUT_H
#define WO_AREA_BASE   0x13700000u
#define WO_AREA_SIZE   0x80000u
#define WO_TLS_SIZE    0x6000u      /* >= ra_https_ctx_size() (checked at start) */
#define WO_RESP_SIZE   0x14000u     /* 80 KB: replies other than game data (unlock lists...) */
#define WO_RESP_MAX    0x2C000u     /* 176 KB: the most filtered game data it takes (on the heap, grown as it arrives) */
#define WO_GZWIN_SIZE  0x8000u      /* 32 KB: gzip window for compressed replies (wo_inflate.c) */
#define WO_GZWIN_OFF   (WO_TLS_SIZE + WO_RESP_SIZE)
#define WO_REPORT_OFF  (WO_GZWIN_OFF + WO_GZWIN_SIZE)
#define WO_REPORT_SIZE 0xC00u       /* 3 KB: the module's text report (kept out of its own small memory) */
#define WO_BOUNCE_OFF  (WO_REPORT_OFF + WO_REPORT_SIZE)
#define WO_BOUNCE_SIZE 0x800u       /* 2 KB: socket transfer buffer (32-byte aligned) */
#define WO_PROF_OFF    (WO_BOUNCE_OFF + WO_BOUNCE_SIZE)
#define WO_PROF_SIZE   0x8000u      /* 32 KB: profiler samples (8192 saved PCs of the check thread) */
#define WO_HEAP_OFF    (WO_PROF_OFF + WO_PROF_SIZE)
#define WO_FRAME_STACK 0x3000u
#define WO_NET_STACK   0x3000u
#define WO_STACKS_SIZE (WO_FRAME_STACK + WO_NET_STACK)
#define WO_HEAP_SIZE   (WO_AREA_SIZE - WO_HEAP_OFF - WO_STACKS_SIZE)
#define WO_STACKS_BASE (WO_AREA_BASE + WO_AREA_SIZE - WO_STACKS_SIZE)
#endif
