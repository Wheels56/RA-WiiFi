/* wo_inflate.c: gzip decompression of an HTTPS reply as it arrives, for the
 * Wii's slow Wi-Fi (RA's server sends Mario Kart Wii's 4.4 MB of game data as
 * 134 KB of gzip). Bytes are pulled from a read callback and the output goes to
 * a sink in 32 KB pieces, through a 32 KB window the caller provides.
 *
 * Altered from puff.c 2.3 (zlib contrib), which carries this notice:
 *
 *  Copyright (C) 2002-2013 Mark Adler, all rights reserved
 *  version 2.3, 21 Jan 2013
 *
 *  This software is provided 'as-is', without any express or implied
 *  warranty.  In no event will the author be held liable for any damages
 *  arising from the use of this software.
 *
 *  Permission is granted to anyone to use this software for any purpose,
 *  including commercial applications, and to alter it and redistribute it
 *  freely, subject to the following restrictions:
 *
 *  1. The origin of this software must not be misrepresented; you must not
 *     claim that you wrote the original software. If you use this software
 *     in a product, an acknowledgment in the product documentation would be
 *     appreciated but is not required.
 *  2. Altered source versions must be plainly marked as such, and must not be
 *     misrepresented as being the original software.
 *  3. This notice may not be removed or altered from any source distribution.
 *
 *  Mark Adler    madler@alumni.caltech.edu
 *
 * Changes from puff.c: input is pulled through a callback instead of one
 * buffer (no setjmp: running out of input sets an error that every loop
 * checks); output goes through a 32 KB ring window to a sink; the fixed code
 * tables are built on the stack; a gzip header is parsed first. */
#include "wo_inflate.h"

#define MAXBITS 15
#define MAXLCODES 286
#define MAXDCODES 30
#define MAXCODES (MAXLCODES + MAXDCODES)
#define FIXLCODES 288
#define WMASK (WO_INFLATE_WINDOW - 1u)

typedef struct {
	unsigned char *win;          /* WO_INFLATE_WINDOW bytes */
	uint32_t total, flushed;     /* bytes produced, bytes handed to the sink */
	const unsigned char *in;
	size_t inlen, incnt;
	unsigned char *inbuf;
	size_t incap;
	wo_inflate_read rd;
	void *rctx;
	wo_inflate_sink sink;
	void *sctx;
	int bitbuf, bitcnt;
	int err;                     /* 2 input ended, 1 sink stopped */
} state;

struct huffman {
	short *count;
	short *symbol;
};

static int getbyte(state *s)
{
	if (s->incnt == s->inlen) {
		int r;
		if (s->err)
			return -1;
		r = s->rd(s->rctx, s->inbuf, s->incap);
		if (r <= 0) {
			s->err = 2;
			return -1;
		}
		s->in = s->inbuf;
		s->inlen = (size_t)r;
		s->incnt = 0;
	}
	return s->in[s->incnt++];
}

static void flush(state *s)
{
	/* in pieces of at most 1 KB, the size the sink got before compression (TLS records) */
	while (s->flushed != s->total && !s->err) {
		uint32_t n = s->total - s->flushed;
		if (n > 1024u)
			n = 1024u;
		if (s->sink(s->sctx, (const char *)s->win + (s->flushed & WMASK), n))
			s->err = 1;
		s->flushed += n;
	}
	s->flushed = s->total;
}

static void put(state *s, unsigned c)
{
	s->win[s->total & WMASK] = (unsigned char)c;
	if (!(++s->total & WMASK))
		flush(s);               /* the window is full: always a whole, contiguous window */
}

static int bits(state *s, int need)
{
	long val = s->bitbuf;
	while (s->bitcnt < need) {
		int c = getbyte(s);
		if (c < 0)
			return 0;           /* (s->err is set; callers check it) */
		val |= (long)c << s->bitcnt;
		s->bitcnt += 8;
	}
	s->bitbuf = (int)(val >> need);
	s->bitcnt -= need;
	return (int)(val & ((1L << need) - 1));
}

static int stored(state *s)
{
	unsigned len, i;
	int c0, c1, c2, c3;
	s->bitbuf = 0;
	s->bitcnt = 0;
	c0 = getbyte(s); c1 = getbyte(s); c2 = getbyte(s); c3 = getbyte(s);
	if (s->err)
		return 2;
	len = (unsigned)c0 | ((unsigned)c1 << 8);
	if ((unsigned)c2 != (~len & 0xff) || (unsigned)c3 != ((~len >> 8) & 0xff))
		return -2;
	for (i = 0; i < len; i++) {
		int c = getbyte(s);
		if (c < 0)
			return 2;
		put(s, (unsigned)c);
	}
	return 0;
}

static int decode(state *s, const struct huffman *h)
{
	int len, code, first, count, index, bitbuf, left;
	short *next;
	bitbuf = s->bitbuf;
	left = s->bitcnt;
	code = first = index = 0;
	len = 1;
	next = h->count + 1;
	for (;;) {
		while (left--) {
			code |= bitbuf & 1;
			bitbuf >>= 1;
			count = *next++;
			if (code - count < first) {
				s->bitbuf = bitbuf;
				s->bitcnt = (s->bitcnt - len) & 7;
				return h->symbol[index + (code - first)];
			}
			index += count;
			first += count;
			first <<= 1;
			code <<= 1;
			len++;
		}
		left = (MAXBITS + 1) - len;
		if (left == 0)
			break;
		bitbuf = getbyte(s);
		if (bitbuf < 0)
			return -20;         /* input ended */
		if (left > 8)
			left = 8;
	}
	return -10;
}

static int construct(struct huffman *h, const short *length, int n)
{
	int symbol, len, left;
	short offs[MAXBITS + 1];
	for (len = 0; len <= MAXBITS; len++)
		h->count[len] = 0;
	for (symbol = 0; symbol < n; symbol++)
		(h->count[length[symbol]])++;
	if (h->count[0] == n)
		return 0;
	left = 1;
	for (len = 1; len <= MAXBITS; len++) {
		left <<= 1;
		left -= h->count[len];
		if (left < 0)
			return left;
	}
	offs[1] = 0;
	for (len = 1; len < MAXBITS; len++)
		offs[len + 1] = offs[len] + h->count[len];
	for (symbol = 0; symbol < n; symbol++)
		if (length[symbol] != 0)
			h->symbol[offs[length[symbol]]++] = symbol;
	return left;
}

static int codes(state *s, const struct huffman *lencode, const struct huffman *distcode)
{
	int symbol, len;
	unsigned dist;
	static const short lens[29] = {
		3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
		35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
	static const short lext[29] = {
		0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2,
		3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
	static const short dists[30] = {
		1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
		257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145,
		8193, 12289, 16385, 24577};
	static const short dext[30] = {
		0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6,
		7, 7, 8, 8, 9, 9, 10, 10, 11, 11,
		12, 12, 13, 13};
	do {
		symbol = decode(s, lencode);
		if (symbol < 0)
			return symbol;
		if (symbol < 256) {
			put(s, (unsigned)symbol);
		}
		else if (symbol > 256) {
			symbol -= 257;
			if (symbol >= 29)
				return -10;
			len = lens[symbol] + bits(s, lext[symbol]);
			symbol = decode(s, distcode);
			if (symbol < 0)
				return symbol;
			dist = (unsigned)(dists[symbol] + bits(s, dext[symbol]));
			if (s->err)
				return -20;
			if (dist > s->total)
				return -11;
			while (len--)
				put(s, s->win[(s->total - dist) & WMASK]);
		}
		if (s->err)
			return -20;         /* input ended, or the sink stopped */
	} while (symbol != 256);
	return 0;
}

static int fixed(state *s)
{
	int symbol;
	short lengths[FIXLCODES];
	short lencnt[MAXBITS + 1], lensym[FIXLCODES];
	short distcnt[MAXBITS + 1], distsym[MAXDCODES];
	struct huffman lencode, distcode;
	lencode.count = lencnt;
	lencode.symbol = lensym;
	distcode.count = distcnt;
	distcode.symbol = distsym;
	for (symbol = 0; symbol < 144; symbol++)
		lengths[symbol] = 8;
	for (; symbol < 256; symbol++)
		lengths[symbol] = 9;
	for (; symbol < 280; symbol++)
		lengths[symbol] = 7;
	for (; symbol < FIXLCODES; symbol++)
		lengths[symbol] = 8;
	construct(&lencode, lengths, FIXLCODES);
	for (symbol = 0; symbol < MAXDCODES; symbol++)
		lengths[symbol] = 5;
	construct(&distcode, lengths, MAXDCODES);
	return codes(s, &lencode, &distcode);
}

static int dynamic(state *s)
{
	int nlen, ndist, ncode, index, err;
	short lengths[MAXCODES];
	short lencnt[MAXBITS + 1], lensym[MAXLCODES];
	short distcnt[MAXBITS + 1], distsym[MAXDCODES];
	struct huffman lencode, distcode;
	static const short order[19] =
		{16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
	lencode.count = lencnt;
	lencode.symbol = lensym;
	distcode.count = distcnt;
	distcode.symbol = distsym;
	nlen = bits(s, 5) + 257;
	ndist = bits(s, 5) + 1;
	ncode = bits(s, 4) + 4;
	if (s->err)
		return -20;
	if (nlen > MAXLCODES || ndist > MAXDCODES)
		return -3;
	for (index = 0; index < ncode; index++)
		lengths[order[index]] = (short)bits(s, 3);
	for (; index < 19; index++)
		lengths[order[index]] = 0;
	if (s->err)
		return -20;
	err = construct(&lencode, lengths, 19);
	if (err != 0)
		return -4;
	index = 0;
	while (index < nlen + ndist) {
		int symbol, len;
		symbol = decode(s, &lencode);
		if (symbol < 0)
			return symbol;
		if (symbol < 16)
			lengths[index++] = (short)symbol;
		else {
			len = 0;
			if (symbol == 16) {
				if (index == 0)
					return -5;
				len = lengths[index - 1];
				symbol = 3 + bits(s, 2);
			}
			else if (symbol == 17)
				symbol = 3 + bits(s, 3);
			else
				symbol = 11 + bits(s, 7);
			if (s->err)
				return -20;
			if (index + symbol > nlen + ndist)
				return -6;
			while (symbol--)
				lengths[index++] = (short)len;
		}
	}
	if (lengths[256] == 0)
		return -9;
	err = construct(&lencode, lengths, nlen);
	if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1]))
		return -7;
	err = construct(&distcode, lengths + nlen, ndist);
	if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1]))
		return -8;
	return codes(s, &lencode, &distcode);
}

int wo_gunzip(unsigned char *window, const unsigned char *pre, size_t pre_len,
              unsigned char *inbuf, size_t inbuf_len, wo_inflate_read rd, void *rctx,
              wo_inflate_sink sink, void *sctx)
{
	state s;
	int last, type, err, flg, i;

	s.win = window;
	s.total = s.flushed = 0;
	s.in = pre;
	s.inlen = pre_len;
	s.incnt = 0;
	s.inbuf = inbuf;
	s.incap = inbuf_len;
	s.rd = rd;
	s.rctx = rctx;
	s.sink = sink;
	s.sctx = sctx;
	s.bitbuf = s.bitcnt = 0;
	s.err = 0;

	/* gzip header (RFC 1952): magic, method 8, flags, 6 more bytes, then the extras */
	if (getbyte(&s) != 0x1f || getbyte(&s) != 0x8b || getbyte(&s) != 8)
		return s.err ? WO_INFLATE_CUT : WO_INFLATE_BAD;
	flg = getbyte(&s);
	for (i = 0; i < 6; i++)
		getbyte(&s);
	if (flg > 0 && (flg & 4)) {                       /* FEXTRA */
		int n = getbyte(&s);
		n |= getbyte(&s) << 8;
		while (n-- > 0 && !s.err)
			getbyte(&s);
	}
	if (flg > 0 && (flg & 8))                         /* FNAME */
		while (getbyte(&s) > 0) {}
	if (flg > 0 && (flg & 16))                        /* FCOMMENT */
		while (getbyte(&s) > 0) {}
	if (flg > 0 && (flg & 2)) {                       /* FHCRC */
		getbyte(&s);
		getbyte(&s);
	}
	if (s.err || flg < 0)
		return WO_INFLATE_CUT;

	do {
		last = bits(&s, 1);
		type = bits(&s, 2);
		if (s.err)
			break;
		err = type == 0 ? stored(&s) : type == 1 ? fixed(&s) : type == 2 ? dynamic(&s) : -1;
		if (err != 0 && !s.err)
			return WO_INFLATE_BAD;
	} while (!last && !s.err);

	if (s.err == 1)
		return WO_INFLATE_STOPPED;
	if (s.err)
		return WO_INFLATE_CUT;                        /* the stream ended before its last block */
	flush(&s);
	return s.err == 1 ? WO_INFLATE_STOPPED : WO_INFLATE_OK;   /* (the CRC trailer isn't checked: TLS
	                                                           * already guarantees the bytes) */
}
