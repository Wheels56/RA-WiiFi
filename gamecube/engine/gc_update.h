/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef GC_UPDATE_H
#define GC_UPDATE_H
#include <stdint.h>
#include "gc_mem.h"
int  gu_make(rc_client_t *client);    /* once the game is loaded; 0 = no memory or something it can't follow */
void gu_byte(const gc_page *p, uint32_t a);          /* this byte became known or changed */
int  gu_prepare(void);                /* the values for the next frame; 0 = bytes were missing (gu_need), nothing changed */
int  gu_client_update(void);          /* called by rc_client_do_frame */
void gu_current(void (*need)(uint32_t a, uint32_t n));
void gu_unlink_all(void);
void gu_link_all(void);
uint32_t gu_values(void);
void gu_need(uint32_t a, uint32_t n); /* gc_engine.c: put these on the list */
int  gu_follow(void *area);            /* the pointers' plan (ra_follow.h) */
extern uint32_t gu_followed, gu_not_followed;
extern uint32_t gu_touched, gu_moved, gu_aborts;
#ifdef GC_CHECK
void gu_verify(void); void gu_verify_marks(void);
extern uint32_t gu_wrong, gu_wrong_at, gu_compared, gu_mark_wrong;
#endif
#endif
