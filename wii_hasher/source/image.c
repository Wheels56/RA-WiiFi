/* Reading a Wii disc image (see image.h) and its RetroAchievements hash. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "image.h"
#include "md5.h"

static int raw_read(image *d, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	while (n) {
		uint64_t i = d->split ? off / d->split : 0;
		uint64_t o = d->split ? off % d->split : off;
		uint32_t k = n;
		if (d->split && o + k > d->split) k = (uint32_t)(d->split - o);
		if (i >= (uint64_t)d->nf) return -1;
		if (d->read(d->h[i], o, b, k)) return -1;
		b += k; off += k; n -= k;
	}
	return 0;
}

int image_read(image *d, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	if (d->lend && off < UPD_HI && off + n > UPD_LO) {
		image *own = d->lend;
		uint32_t before = off < UPD_LO ? (uint32_t)(UPD_LO - off) : 0, in = n - before;
		int r = 0;
		if (off + n > UPD_HI) in = (uint32_t)(UPD_HI - off) - before;
		d->lend = 0;
		if (before) r = image_read(d, off, b, before);
		if (!r) r = image_read(own, off + before, b + before, in);
		if (!r && before + in < n) r = image_read(d, off + before + in, b + before + in, n - before - in);
		d->lend = own;
		return r;
	}
	if (!d->wbfs) return raw_read(d, off, buf, n);
	while (n) {
		uint64_t bs = 1ull << d->sec_s;
		uint32_t blk = (uint32_t)(off >> d->sec_s), o = (uint32_t)(off & (bs - 1));
		uint32_t k = n, w;
		if (o + k > bs) k = (uint32_t)(bs - o);
		w = blk < d->nblk ? d->wlba[blk] : 0;
		if (w) { if (raw_read(d, ((uint64_t)w << d->sec_s) + o, b, k)) return -1; }
		else memset(b, 0, k);
		b += k; off += k; n -= k;
	}
	return 0;
}

void image_close(image *d)
{
	int i;
	if (d->close) for (i = 0; i < d->nf; i++) d->close(d->h[i]);
	free(d->wlba);
	memset(d, 0, sizeof *d);
}

int image_open_wbfs(image *d, uint32_t slot)
{
	uint8_t h[12], *t;
	uint32_t hs, info, i;
	d->wbfs = 1;
	if (raw_read(d, 0, h, 12) || memcmp(h, "WBFS", 4)) return -1;
	d->sec_s = h[9];
	if (d->sec_s < 15 || d->sec_s > 30 || h[8] < 9 || h[8] > 15) return -1;
	hs = 1u << h[8];
	d->nblk = (143432u * 2u) >> (d->sec_s - 15);
	info = (0x100 + d->nblk * 2 + hs - 1) & ~(hs - 1);       /* each game's header + table */
	d->wlba = malloc(d->nblk * 2);
	if (!d->wlba) return -1;
	if (raw_read(d, hs + (uint64_t)slot * info + 0x100, d->wlba, d->nblk * 2)) return -1;
	t = (uint8_t *)d->wlba;
	for (i = 0; i < d->nblk; i++) d->wlba[i] = (uint16_t)(t[i * 2] << 8 | t[i * 2 + 1]);
	return 0;
}

static uint32_t be32(const uint8_t *b) { return (uint32_t)b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3]; }

/* rcheevos rc_hash_wii_disc, encrypted discs. As there, each partition's data
 * clusters are read at its data offset from the start of the disc (not from
 * the partition): RA's hashes depend on that. */
int image_ra_hash(image *d, char out[33], void (*progress)(int))
{
	static uint8_t buf[0x7C00] __attribute__((aligned(32)));
	uint8_t q[32], dg[16];
	uint32_t parts[64][2], np = 0, j, i, n;
	md5_state_t m;
	if (image_read(d, 0x61, q, 1)) return -1;
	if (q[0] != 0) return -2;                      /* decrypted image: not handled */
	md5_init(&m);
	if (image_read(d, 0, buf, 0x80)) return -1;
	md5_append(&m, buf, 0x80);
	if (image_read(d, 0x4E000, q, 4)) return -1;
	md5_append(&m, q, 4);
	if (image_read(d, 0x40000, q, 32)) return -1;
	for (j = 0; j < 8; j += 2) {
		uint32_t cnt = be32(q + j * 4);
		uint64_t tab = (uint64_t)be32(q + j * 4 + 4) << 2;
		for (i = 0; i < cnt && np < 64; i++, np++) {
			uint8_t e[8];
			if (image_read(d, tab + i * 8, e, 8)) return -1;
			parts[np][0] = be32(e); parts[np][1] = be32(e + 4);
		}
	}
	if (!np) return -3;
	for (j = 0; j < np; j++) {
		uint64_t po = (uint64_t)parts[j][0] << 2, doff, dsize;
		uint32_t tsz;
		uint8_t e[8];
		if (parts[j][1] == 1) continue;           /* update partition */
		if (image_read(d, po + 0x2A4, e, 8)) return -1;
		tsz = be32(e);
		if (tsz > 0x7C00) tsz = 0x7C00;
		if (image_read(d, po + ((uint64_t)be32(e + 4) << 2), buf, tsz)) return -1;
		md5_append(&m, buf, tsz);
		if (image_read(d, po + 0x2B8, e, 8)) return -1;
		doff = (uint64_t)be32(e) << 2;
		dsize = (uint64_t)be32(e + 4) << 2;
		n = dsize / 0x8000 > 1024 ? 1024 : (uint32_t)(dsize / 0x8000);
		for (i = 0; i < n; i++) {
			if (image_read(d, doff + (uint64_t)i * 0x8000 + 0x400, buf, 0x7C00)) return -1;
			md5_append(&m, buf, 0x7C00);
			if ((i & 63) == 0) progress(i * 100 / n);
		}
	}
	md5_finish(&m, dg);
	for (i = 0; i < 16; i++) sprintf(out + i * 2, "%02x", dg[i]);
	return 0;
}
