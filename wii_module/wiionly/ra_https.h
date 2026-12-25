#ifndef RA_HTTPS_H
#define RA_HTTPS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
	int (*read)(void *ctx, unsigned char *buf, size_t len);         /* >0 bytes, -1 error/closed */
	int (*write)(void *ctx, const unsigned char *buf, size_t len);  /* >0 bytes, -1 error */
	void *ctx;
} ra_io;

/* Body bytes as they arrive; return 0 to go on, nonzero to stop (e.g. full). */
typedef int (*ra_sink)(void *ctx, const char *data, size_t n);

typedef struct {
	uint32_t stage;       /* 1 setup, 2 handshake+request, 3 headers, 4 body, 5 done */
	int32_t  br_err;      /* BearSSL error (0 none) */
	int32_t  status;      /* HTTP status (0 = none received) */
	uint32_t body_bytes;  /* body bytes received (before any filtering by the sink) */
	uint32_t date_days;   /* server Date header, BearSSL day count (0 = none) */
	uint32_t date_secs;
	uint32_t resumed;     /* 1 = the previous TLS session was reused */
	uint32_t gzip;        /* 1 = the reply came gzip-compressed (body_bytes counts it compressed) */
#ifdef RA_HTTPS_KEEP
	uint32_t reused;      /* 1 = sent over the connection that was still open */
	uint32_t open;        /* 1 = the connection may stay open for the next request */
#endif
} ra_https_result;

/* A 32 KB scratch window (WO_INFLATE_WINDOW) to ask for gzip-compressed replies
 * and decompress them as they arrive; NULL (the default) = plain replies. */
void ra_https_set_gzip_window(unsigned char *window);

/* TLS state, about 23 KB: let the caller place it (static on the PC, MLOAD's
 * area on the Wii). Zero it once at start: it keeps the last session between
 * requests, to resume it. */
uint32_t ra_https_ctx_size(void);

/* More certificate authorities to trust besides the built-in one: a list as in
 * ca_list.h. list and mem (RA_ANCHORS_SIZE bytes, 8-byte aligned) must stay.
 * Returns how many are trusted now, 0 = bad list, nothing changed. */
#define RA_MAX_ANCHORS  24
#define RA_ANCHORS_SIZE (RA_MAX_ANCHORS * 8 * sizeof(void *))
uint32_t ra_https_set_anchors(const unsigned char *list, size_t len, void *mem);

/* One HTTPS POST (HTTP/1.0, so the reply is never chunked). days/secs: today
 * for the certificate check (BearSSL day count = days since 1 Jan year 0).
 * Returns 0 when a complete reply was read, negative on failure. */
int ra_https_post(void *ctx, const ra_io *io, const char *host, const char *path,
                  const char *user_agent, const char *content_type, const char *body,
                  const unsigned char *seed, size_t seed_len, uint32_t days, uint32_t secs,
                  ra_sink sink, void *sink_ctx, ra_https_result *res);

#ifdef RA_HTTPS_KEEP
/* The site doesn't resume TLS sessions by their ID, but keeps a connection open between
 * requests (4 minutes idle worked, 7 didn't). After a post with res.open set, the next post
 * goes over the same connection, without a handshake: io must still lead to the same socket.
 * Closed it? Say so here first. */
int  ra_https_is_open(void *ctx);
void ra_https_forget(void *ctx);
#endif

/* days since 1 Jan year 0 for a civil date (proleptic Gregorian) */
uint32_t ra_days_from_civil(int y, unsigned m, unsigned d);

#endif
