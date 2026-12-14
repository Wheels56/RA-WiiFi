/* Memory layout shared by the PC test and the Wii module: MLOAD's 512 KB
 * module area (0x13700000-0x13780000, test C) holds the TLS state, the
 * response buffer, the rcheevos heap and, at the very top (furthest from
 * where MLOAD would load a module), the two thread stacks. */
#ifndef WO_LAYOUT_H
#define WO_LAYOUT_H
#define WO_AREA_BASE   0x13700000u
#define WO_AREA_SIZE   0x80000u
#define WO_TLS_SIZE    0x6000u      /* >= ra_https_ctx_size() (checked at start) */
#define WO_RESP_SIZE   0x2C000u     /* 176 KB: the largest slimmed game data it takes */
#define WO_FRAME_STACK 0x3000u
#define WO_NET_STACK   0x3000u
#define WO_STACKS_SIZE (WO_FRAME_STACK + WO_NET_STACK)
#define WO_HEAP_SIZE   (WO_AREA_SIZE - WO_TLS_SIZE - WO_RESP_SIZE - WO_STACKS_SIZE)
#define WO_STACKS_BASE (WO_AREA_BASE + WO_AREA_SIZE - WO_STACKS_SIZE)
#endif
