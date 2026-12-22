/* wo_inflate.h: streaming gzip decompression (see wo_inflate.c) */
#ifndef WO_INFLATE_H
#define WO_INFLATE_H
#include <stddef.h>
#include <stdint.h>

#define WO_INFLATE_WINDOW 32768u

typedef int (*wo_inflate_read)(void *ctx, unsigned char *buf, size_t len);   /* >0 bytes, <=0 end */
typedef int (*wo_inflate_sink)(void *ctx, const char *data, size_t n);        /* nonzero = stop */

#define WO_INFLATE_OK       0
#define WO_INFLATE_STOPPED  1    /* the sink asked to stop */
#define WO_INFLATE_CUT      2    /* the input ended before the stream did */
#define WO_INFLATE_BAD     -1    /* not gzip, or corrupt */

/* Decompress one gzip stream: `pre` bytes first (already read), then more from
 * rd() into inbuf. window: WO_INFLATE_WINDOW bytes of scratch. */
int wo_gunzip(unsigned char *window, const unsigned char *pre, size_t pre_len,
              unsigned char *inbuf, size_t inbuf_len, wo_inflate_read rd, void *rctx,
              wo_inflate_sink sink, void *sctx);
#endif
