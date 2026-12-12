/* Force-included into every rcheevos file on the PC build: declarations the
 * wii-ra-adapter fork's rc_client.c uses but only its ESP32 build declares. */
#ifndef WIIRA_PC_H
#define WIIRA_PC_H
#include <stdint.h>
extern volatile uint32_t g_rc_u1_cursor;
extern volatile int g_rc_u1_active;
#endif
