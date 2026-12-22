/* The partitions on a drive that can hold games. Plain C, also built on a PC (test/). */
#ifndef PARTS_H
#define PARTS_H
#include "image.h"
enum { PART_FAT = 1, PART_NTFS, PART_WBFS, PART_EXFAT, PART_EXT };
typedef struct { int kind; uint64_t start; } part;      /* start in bytes */
int parts_find(read_fn read, void *dev, uint32_t sector, part *out, int max);   /* how many */
int parts_wbfs_slots(read_fn read, void *part_dev, uint8_t used[], int max);    /* how many slots, -1 error */
#endif
