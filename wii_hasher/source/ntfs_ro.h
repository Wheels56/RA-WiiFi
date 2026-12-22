/* A small NTFS reader, for games on NTFS drives. It can't write: there is no
 * code here that changes a drive. Plain C, also built on a PC (test/). */
#ifndef NTFS_RO_H
#define NTFS_RO_H
#include <stdint.h>
#include "image.h"

typedef struct { uint64_t vcn, lcn, len; } ntfs_run;      /* lcn NTFS_HOLE = reads as zeros */
#define NTFS_HOLE (~0ull)
typedef struct { ntfs_run *r; uint32_t n, cap; uint64_t size, valid; } ntfs_runs;

typedef struct {
	read_fn read; void *dev; uint64_t base;               /* the drive, and the partition's first byte */
	uint32_t cluster, rec, sector;
	ntfs_runs mft;
	uint8_t *buf, *buf2;                                  /* one record each */
} ntfs_vol;

typedef struct { ntfs_vol *v; ntfs_runs d; uint8_t *small; } ntfs_file;

int ntfs_mount(ntfs_vol *v, read_fn read, void *dev, uint64_t base);   /* 0 = fine */
void ntfs_unmount(ntfs_vol *v);

/* path like "/wbfs/Game [ID]/ID.wbfs" (capitals don't matter for A-Z) */
int ntfs_open(ntfs_vol *v, const char *path, ntfs_file *f);            /* 0 = fine */
int ntfs_read(ntfs_file *f, uint64_t off, void *buf, uint32_t n);      /* 0 = fine */
void ntfs_close(ntfs_file *f);
static inline uint64_t ntfs_size(const ntfs_file *f) { return f->d.size; }

/* calls each(ctx, name, is_dir) for everything in the folder; 0 = fine */
typedef void (*ntfs_each)(void *ctx, const char *name, int is_dir);
int ntfs_list(ntfs_vol *v, const char *path, ntfs_each each, void *ctx);
#endif
