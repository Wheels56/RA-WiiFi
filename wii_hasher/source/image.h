/* A Wii disc image, wherever it is: files (.iso, .wbfs in pieces), a game in a
 * WBFS partition, or the disc in the drive. Plain C, also built on a PC (test/). */
#ifndef IMAGE_H
#define IMAGE_H
#include <stdint.h>

/* reads n bytes at off; 0 = fine */
typedef int (*read_fn)(void *h, uint64_t off, void *buf, uint32_t n);
typedef void (*close_fn)(void *h);

#define IMAGE_PIECES 10
typedef struct image {
	void *h[IMAGE_PIECES];   /* what read and close get, one per piece */
	int nf;
	read_fn read;
	close_fn close;          /* may be 0 */
	uint64_t split;          /* size of each piece, 0 = only one */
	int wbfs;
	uint32_t sec_s;          /* log2 of the WBFS block size */
	uint16_t *wlba;
	uint32_t nblk;
	struct image *lend;      /* 0, or where UPD_LO..UPD_HI is read instead (rebuild.c) */
} image;

/* the part of the disc that holds the start of the update partition */
#define UPD_LO 0x50000u
#define UPD_HI 0x2020000u

/* the pieces, read and split are filled in: read the WBFS block table of game
 * number `slot` (always 0 in a file). 0 = fine */
int image_open_wbfs(image *d, uint32_t slot);
int image_read(image *d, uint64_t off, void *buf, uint32_t n);
void image_close(image *d);

/* RetroAchievements' hash: 0 fine, -1 can't read, -2 decrypted image, -3 no partitions */
int image_ra_hash(image *d, char out[33], void (*progress)(int));
#endif
