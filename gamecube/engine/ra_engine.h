/*
 * ra_engine.h: what Nintendont's kernel and the RA-WiiFi engine agree on.
 * SPDX-License-Identifier: GPL-2.0-only
 *
 * The engine (rcheevos + HTTPS) is a program of its own in MEM2, linked at
 * RA_ENG_BASE. The loader unpacks it there next to the kernel; the kernel
 * checks it, clears its .bss and calls it through this table. It never calls
 * IOS itself: everything it needs from the console is in ra_eng_host.
 */
#ifndef RA_ENGINE_H
#define RA_ENGINE_H

#define RA_ENG_BASE    0x12800000u     /* free in Nintendont: above the disc drive's buffers (0x12000000-0x127FFFFF), */
#define RA_ENG_END     0x12E80000u     /* below DI_READ_BUFFER. Triforce games use 0x12A80000 and up: no engine for them */
#define RA_ENG_CODE    0x00050000u     /* code, data and .bss */
#define RA_ENG_RING    (RA_ENG_BASE + RA_ENG_CODE)   /* recorded frames, kernel -> engine */
#define RA_ENG_RING_SZ 0x00030000u
#define RA_ENG_WORK    (RA_ENG_RING + RA_ENG_RING_SZ)   /* the engine's own: buffers, then its heap */
#define RA_ENG_MAGIC   0x52414547u     /* "RAEG" */
#define RA_ENG_ABI     2u
#define RA_ENG_WATCH   6144u           /* most bytes watched (the kernel's RA_MAX_WATCH) */

typedef struct {
	unsigned int (*ticks)(void);                           /* 1.898 MHz */
	void (*sleep_ms)(int ms);
	/* network thread only; < 0 = failed */
	int  (*resolve)(const char *name, unsigned int *ip);
	int  (*connect)(unsigned int ip, unsigned int port);
	int  (*recv)(int s, void *buf, unsigned int len, unsigned int timeout_ms);
	int  (*send)(int s, const void *buf, unsigned int len);
	void (*close)(int s);
	void (*unlocked)(unsigned int id, unsigned int points); /* check thread */
	const char *user, *token, *hash;                       /* hash: 32 hex digits */
	unsigned int days;                                     /* a date the certificates are checked against, at least */
	const unsigned char *ca;                               /* the app's list of authorities (may be 0) */
	unsigned int ca_len;
	char game_id[8];
} ra_eng_host;

enum { RA_ENG_LOADING, RA_ENG_LOADED, RA_ENG_NOTHING, RA_ENG_TROUBLE };   /* state(); TROUBLE: it keeps trying */
enum { RA_ENG_OK, RA_ENG_GREW, RA_ENG_NEW_LIST };                         /* record(): is there another list? */

typedef struct {
	unsigned int magic, abi, file_size, crc;   /* crc: CRC-32 of the file with this field 0 */
	unsigned int bss_start, bss_end;
	int  (*init)(const ra_eng_host *host);     /* 0 = ready */
	/* check thread */
	int  (*idle)(void);                        /* while no frames come; returns the state */
	int  (*start)(void);                       /* the achievements are loaded: makes the first list */
	int  (*follow)(void *area);                /* then: the pointers' plan into a raf_area (ra_follow.h) */
	int  (*record)(const unsigned char *rec, unsigned int len);
	/* The addresses to watch. A list only ever grows; another "seq" is another list. May be
	 * called in the middle of anything else here, by a thread that can't be interrupted by it. */
	const unsigned int *(*list)(unsigned int *count, unsigned int *seq);
	int  (*busy)(void);                        /* requests still on their way to the site */
	/* network thread */
	int  (*net_step)(void);                    /* one request; 0 = there was none */
	unsigned int (*report)(char *buf, unsigned int cap);   /* text; its length */
} ra_eng;

#endif
