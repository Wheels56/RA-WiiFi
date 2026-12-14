#ifndef RA_TLS_H
#define RA_TLS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	int (*read)(void *ctx, unsigned char *buf, size_t len);         /* >0 bytes, -1 error/closed */
	int (*write)(void *ctx, const unsigned char *buf, size_t len);  /* >0 bytes, -1 error */
	void *ctx;
} ra_io;

typedef struct {
	uint32_t stage;    /* 1 setup, 2 handshake+request, 3 reading, 4 got an answer */
	int32_t  br_err;   /* BearSSL error (0 = none; 31 = closed normally is not an error here) */
	uint32_t bytes;    /* reply bytes received (headers + body) */
} ra_tls_stats;

/* days: days since 1 Jan year 0 (BearSSL's count); secs: seconds into that day (UTC). */
int ra_tls_post(const ra_io *io, const char *host, const char *path, const char *body,
                const unsigned char *seed, size_t seed_len, uint32_t days, uint32_t secs,
                char *out, size_t out_cap, ra_tls_stats *st);

uint32_t ra_tls_ram_bytes(void);

#endif
