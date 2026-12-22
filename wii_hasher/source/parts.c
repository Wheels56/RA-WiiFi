/* Finding a drive's partitions: MBR, extended and GPT tables, or no table at
 * all (see parts.h). The type is read from the partition itself, not the table. */
#include <string.h>
#include "parts.h"

static uint32_t l32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

static int kind_at(read_fn read, void *dev, uint64_t at)
{
	uint8_t b[512], e[2];
	if (read(dev, at, b, 512)) return 0;
	if (!memcmp(b, "WBFS", 4)) return PART_WBFS;
	if (!memcmp(b + 3, "NTFS    ", 8)) return PART_NTFS;
	if (!memcmp(b + 3, "EXFAT   ", 8)) return PART_EXFAT;
	if (b[510] == 0x55 && b[511] == 0xAA && (!memcmp(b + 82, "FAT32", 5) || !memcmp(b + 54, "FAT1", 4))) return PART_FAT;
	if (!read(dev, at + 1080, e, 2) && e[0] == 0x53 && e[1] == 0xEF) return PART_EXT;
	return 0;
}

typedef struct { read_fn read; void *dev; part *out; int n, max; } found;
static void add(found *f, uint64_t at)
{
	int k, i;
	for (i = 0; i < f->n; i++) if (f->out[i].start == at) return;
	if (f->n < f->max && (k = kind_at(f->read, f->dev, at))) { f->out[f->n].kind = k; f->out[f->n++].start = at; }
}

int parts_find(read_fn read, void *dev, uint32_t sector, part *out, int max)
{
	found f = { read, dev, out, 0, max };
	uint8_t b[512], g[512];
	int i, j;
	add(&f, 0);                                         /* a drive without a partition table */
	if (f.n || read(dev, 0, b, 512) || b[510] != 0x55 || b[511] != 0xAA) return f.n;
	for (i = 0; i < 4; i++) {
		const uint8_t *e = b + 446 + i * 16;
		uint32_t type = e[4], lba = l32(e + 8);
		if (type == 0xEE) {                             /* GPT */
			uint32_t n, size;
			uint64_t tab;
			if (read(dev, sector, g, 512) || memcmp(g, "EFI PART", 8)) continue;
			tab = (l32(g + 72) | (uint64_t)l32(g + 76) << 32) * sector;
			n = l32(g + 80); size = l32(g + 84);
			if (size < 128 || size > 4096) continue;
			for (j = 0; j < (int)n && j < 128; j++) {
				uint8_t p[48];
				static const uint8_t none[16];
				if (read(dev, tab + (uint64_t)j * size, p, 48)) break;
				if (memcmp(p, none, 16)) add(&f, (l32(p + 32) | (uint64_t)l32(p + 36) << 32) * sector);
			}
		} else if (type == 5 || type == 0xF || type == 0x85) {   /* extended: a chain of tables */
			uint32_t next = 0;
			for (j = 0; j < 32; j++) {
				if (read(dev, ((uint64_t)lba + next) * sector, g, 512) || g[510] != 0x55 || g[511] != 0xAA) break;
				if (l32(g + 446 + 8)) add(&f, ((uint64_t)lba + next + l32(g + 446 + 8)) * sector);
				next = l32(g + 462 + 8);
				if (!g[462 + 4] || !next) break;
			}
		} else if (type && lba) {
			add(&f, (uint64_t)lba * sector);
		}
	}
	return f.n;
}

int parts_wbfs_slots(read_fn read, void *dev, uint8_t used[], int max)
{
	uint8_t h[12];
	int n;
	if (read(dev, 0, h, 12) || memcmp(h, "WBFS", 4) || h[8] < 9 || h[8] > 15) return -1;
	n = (1 << h[8]) - 12;
	if (n > max) n = max;
	return read(dev, 12, used, (uint32_t)n) ? -1 : n;
}
