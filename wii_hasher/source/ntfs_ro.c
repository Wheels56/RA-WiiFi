/* A small read-only NTFS reader (see ntfs_ro.h). */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "ntfs_ro.h"

#define A_LIST  0x20u
#define A_DATA  0x80u
#define A_ROOT  0x90u
#define A_ALLOC 0xA0u
#define REF(x) ((x) & 0xFFFFFFFFFFFFull)

static uint32_t l16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t l32(const uint8_t *p) { return l16(p) | l16(p + 2) << 16; }
static uint64_t l64(const uint8_t *p) { return l32(p) | (uint64_t)l32(p + 4) << 32; }

static void runs_free(ntfs_runs *r) { free(r->r); memset(r, 0, sizeof *r); }

static int runs_add(ntfs_runs *r, uint64_t vcn, uint64_t lcn, uint64_t len)
{
	if (r->n == r->cap) {
		uint32_t c = r->cap ? r->cap * 2 : 16;
		ntfs_run *p = realloc(r->r, c * sizeof *p);
		if (!p) return -1;
		r->r = p; r->cap = c;
	}
	r->r[r->n].vcn = vcn; r->r[r->n].lcn = lcn; r->r[r->n].len = len;
	r->n++;
	return 0;
}

/* bytes of a file from its runs */
static int runs_read(ntfs_vol *v, const ntfs_runs *r, uint64_t off, void *buf, uint32_t n)
{
	uint8_t *b = buf;
	if (off > r->size || n > r->size - off) return -1;
	while (n) {
		uint64_t vcn = off / v->cluster, o, left;
		uint32_t lo = 0, hi = r->n, k = n;
		if (off >= r->valid) { memset(b, 0, n); return 0; }   /* never written: zeros */
		if (k > r->valid - off) k = (uint32_t)(r->valid - off);
		while (lo < hi) {                          /* the last run that starts at or before vcn */
			uint32_t m = (lo + hi) / 2;
			if (r->r[m].vcn <= vcn) lo = m + 1; else hi = m;
		}
		if (!lo) return -1;
		lo--;
		if (vcn - r->r[lo].vcn >= r->r[lo].len) return -1;
		o = off - r->r[lo].vcn * v->cluster;
		left = r->r[lo].len * v->cluster - o;
		if (k > left) k = (uint32_t)left;
		if (r->r[lo].lcn == NTFS_HOLE) memset(b, 0, k);
		else if (v->read(v->dev, v->base + r->r[lo].lcn * v->cluster + o, b, k)) return -1;
		b += k; off += k; n -= k;
	}
	return 0;
}

/* put back the last two bytes of each sector (NTFS swaps them for a check value) */
static int fixup(uint8_t *b, uint32_t size, const char *magic)
{
	uint32_t o = l16(b + 4), n = l16(b + 6), i;
	if (memcmp(b, magic, 4) || n < 2 || o + n * 2 > size || (n - 1) * 512u > size) return -1;
	for (i = 1; i < n; i++) {
		uint8_t *e = b + i * 512u - 2;
		if (memcmp(e, b + o, 2)) return -1;        /* half-written */
		memcpy(e, b + o + i * 2, 2);
	}
	return 0;
}

static int read_rec(ntfs_vol *v, uint64_t ref, uint8_t *b)
{
	if (runs_read(v, &v->mft, REF(ref) * v->rec, b, v->rec)) return -1;
	return fixup(b, v->rec, "FILE");
}

/* the next attribute in a record (at = 0: the first), 0 at the end or if it's damaged */
static uint8_t *next_attr(uint8_t *rec, uint32_t size, uint8_t *at)
{
	uint32_t o = at ? (uint32_t)(at - rec) + l32(at + 4) : l16(rec + 0x14);
	if (o + 24 > size || l32(rec + o) == 0xFFFFFFFFu) return 0;
	if (l32(rec + o + 4) < 24 || l32(rec + o + 4) > size - o) return 0;
	return rec + o;
}

static int attr_is(const uint8_t *a, uint32_t type, int i30)
{
	static const uint8_t n[8] = { '$', 0, 'I', 0, '3', 0, '0', 0 };
	uint32_t no = l16(a + 10);
	if (l32(a) != type) return 0;
	if (!i30) return a[9] == 0;
	return a[9] == 4 && no + 8 <= l32(a + 4) && !memcmp(a + no, n, 8);
}

/* add a non-resident attribute's runs */
static int add_runs(ntfs_runs *r, const uint8_t *a)
{
	uint32_t alen = l32(a + 4), o;
	uint64_t vcn, lcn = 0;
	if (alen < 0x40) return -1;
	vcn = l64(a + 0x10); o = l16(a + 0x20);
	if (vcn == 0) {
		if (l16(a + 12) & 0x40FFu) return -1;      /* compressed or encrypted */
		r->size = l64(a + 0x30); r->valid = l64(a + 0x38);
	}
	while (o < alen && a[o]) {
		uint32_t nl = a[o] & 15u, no = a[o] >> 4, i;
		uint64_t len = 0, d = 0;
		o++;
		if (!nl || nl > 8 || no > 8 || o + nl + no > alen) return -1;
		for (i = 0; i < nl; i++) len |= (uint64_t)a[o + i] << (8 * i);
		o += nl;
		for (i = 0; i < no; i++) d |= (uint64_t)a[o + i] << (8 * i);
		if (no && no < 8 && (a[o + no - 1] & 0x80)) d |= ~0ull << (8 * no);   /* signed */
		o += no;
		lcn += d;
		if (runs_add(r, vcn, no ? lcn : NTFS_HOLE, len)) return -1;
		vcn += len;
	}
	return 0;
}

static int by_vcn(const void *a, const void *b)
{
	uint64_t x = ((const ntfs_run *)a)->vcn, y = ((const ntfs_run *)b)->vcn;
	return x < y ? -1 : x > y;
}

/* Collect one attribute of a file. Its runs go to r, or (kept inside the
 * record) its bytes to *small. 0 fine, 1 the file hasn't got it, -1 error */
static int get_attr(ntfs_vol *v, uint64_t ref, uint32_t type, int i30, ntfs_runs *r, uint8_t **small)
{
	uint8_t *a, *list = 0;
	uint32_t ln = 0, o;
	int found = 0, ret = -1;
	memset(r, 0, sizeof *r);
	*small = 0;
	if (read_rec(v, ref, v->buf)) return -1;
	for (a = next_attr(v->buf, v->rec, 0); a; a = next_attr(v->buf, v->rec, a)) {
		if (l32(a) == A_LIST && !list) {               /* a file described in several records */
			if (a[8]) {
				ntfs_runs lr;
				memset(&lr, 0, sizeof lr);
				if (add_runs(&lr, a) || lr.size > 0x100000 || !(list = malloc((size_t)lr.size + 1)) ||
				    runs_read(v, &lr, 0, list, (uint32_t)lr.size)) { runs_free(&lr); goto out; }
				ln = (uint32_t)lr.size;
				runs_free(&lr);
			} else {
				ln = l32(a + 16); o = l16(a + 20);
				if (o + ln > l32(a + 4) || !(list = malloc(ln + 1))) goto out;
				memcpy(list, a + o, ln);
			}
		}
		if (!attr_is(a, type, i30)) continue;
		found = 1;
		if (a[8]) { if (add_runs(r, a)) goto out; }
		else {
			uint32_t n = l32(a + 16);
			o = l16(a + 20);
			if (*small || o + n > l32(a + 4) || !(*small = malloc(n + 1))) goto out;
			memcpy(*small, a + o, n);
			r->size = r->valid = n;
		}
	}
	for (o = 0; list && o + 26 <= ln; o += l16(list + o + 4)) {    /* the parts in other records */
		uint64_t part = REF(l64(list + o + 16));
		uint32_t p, seen = 0;
		if (l16(list + o + 4) < 26) goto out;
		if (l32(list + o) != type || part == REF(ref)) continue;
		for (p = 0; p < o; p += l16(list + p + 4))             /* each record once */
			if (l32(list + p) == type && REF(l64(list + p + 16)) == part) seen = 1;
		if (seen) continue;
		if (read_rec(v, part, v->buf2)) goto out;
		for (a = next_attr(v->buf2, v->rec, 0); a; a = next_attr(v->buf2, v->rec, a)) {
			if (!attr_is(a, type, i30)) continue;
			found = 1;
			if (a[8]) { if (add_runs(r, a)) goto out; }
			else {
				uint32_t n = l32(a + 16), q = l16(a + 20);
				if (*small || q + n > l32(a + 4) || !(*small = malloc(n + 1))) goto out;
				memcpy(*small, a + q, n);
				r->size = r->valid = n;
			}
		}
	}
	if (r->n) qsort(r->r, r->n, sizeof *r->r, by_vcn);
	ret = found ? 0 : 1;
out:
	free(list);
	if (ret) { runs_free(r); free(*small); *small = 0; }
	return ret;
}

int ntfs_mount(ntfs_vol *v, read_fn read, void *dev, uint64_t base)
{
	uint8_t b[512], *a, *none;
	uint32_t spc;
	ntfs_runs m;
	int8_t c;
	memset(v, 0, sizeof *v);
	v->read = read; v->dev = dev; v->base = base;
	if (read(dev, base, b, 512) || memcmp(b + 3, "NTFS    ", 8)) return -1;
	v->sector = l16(b + 11);
	spc = b[13] > 0x80 ? 1u << ((256 - b[13]) & 31) : b[13];
	v->cluster = v->sector * spc;
	if (v->sector < 512 || v->sector > 4096 || !v->cluster || v->cluster > 0x200000) return -1;
	c = (int8_t)b[0x40];
	v->rec = c < 0 ? 1u << (-c & 31) : (uint32_t)c * v->cluster;
	if (v->rec < 512 || v->rec > 0x10000) return -1;
	v->buf = malloc(v->rec); v->buf2 = malloc(v->rec);
	if (!v->buf || !v->buf2) goto bad;
	/* the first record describes the file table itself */
	if (read(dev, base + l64(b + 0x30) * v->cluster, v->buf, v->rec) || fixup(v->buf, v->rec, "FILE")) goto bad;
	for (a = next_attr(v->buf, v->rec, 0); a; a = next_attr(v->buf, v->rec, a))
		if (attr_is(a, A_DATA, 0) && a[8] && add_runs(&v->mft, a)) goto bad;
	if (!v->mft.n) goto bad;
	if (get_attr(v, 0, A_DATA, 0, &m, &none)) goto bad;   /* again, with any parts kept elsewhere */
	free(none);
	runs_free(&v->mft);
	v->mft = m;
	return 0;
bad:
	ntfs_unmount(v);
	return -1;
}

void ntfs_unmount(ntfs_vol *v)
{
	runs_free(&v->mft);
	free(v->buf); free(v->buf2);
	memset(v, 0, sizeof *v);
}

/* ---- folders ---- */
typedef int (*entry_fn)(void *ctx, uint64_t ref, const char *name, int is_dir);   /* 1 = stop */

static void utf8(char *out, const uint8_t *p, uint32_t n)
{
	uint32_t i;
	for (i = 0; i < n; i++) {
		uint32_t c = l16(p + i * 2);
		if (c >= 0xD800 && c < 0xDC00 && i + 1 < n) { c = 0x10000 + ((c - 0xD800) << 10) + (l16(p + ++i * 2) - 0xDC00); }
		if (c < 0x80) *out++ = (char)c;
		else if (c < 0x800) { *out++ = (char)(0xC0 | c >> 6); *out++ = (char)(0x80 | (c & 63)); }
		else if (c < 0x10000) { *out++ = (char)(0xE0 | c >> 12); *out++ = (char)(0x80 | (c >> 6 & 63)); *out++ = (char)(0x80 | (c & 63)); }
		else { *out++ = (char)(0xF0 | (c >> 18 & 7)); *out++ = (char)(0x80 | (c >> 12 & 63)); *out++ = (char)(0x80 | (c >> 6 & 63)); *out++ = (char)(0x80 | (c & 63)); }
	}
	*out = 0;
}

typedef struct { ntfs_vol *v; ntfs_runs alloc; uint32_t block, unit; entry_fn fn; void *ctx; uint32_t left; } walk;

/* one node of the folder's tree: h = its header (entries follow) */
static int walk_node(walk *w, const uint8_t *h, uint32_t avail, int depth)
{
	uint32_t o, end;
	int r;
	if (avail < 16) return -1;
	o = l32(h); end = l32(h + 4);
	if (end > avail) return -1;
	while (o + 16 <= end) {
		const uint8_t *e = h + o;
		uint32_t len = l16(e + 8), kl = l16(e + 10), fl = l16(e + 12);
		if (len < 16 || o + len > end) return -1;
		if (fl & 1) {                                  /* a branch below this entry */
			uint8_t *b;
			if (len < 24 || depth > 12 || !w->left) return -1;
			w->left--;
			if (!(b = malloc(w->block))) return -1;
			r = runs_read(w->v, &w->alloc, l64(e + len - 8) * w->unit, b, w->block) || fixup(b, w->block, "INDX")
				? -1 : walk_node(w, b + 24, w->block - 24, depth + 1);
			free(b);
			if (r) return r;
		}
		if (fl & 2) break;                             /* the end marker */
		if (kl >= 66 && 16 + kl <= len) {
			const uint8_t *k = e + 16;
			uint32_t n = k[64];
			char name[255 * 3 + 1];
			if (k[65] != 2 && 66 + n * 2 <= kl) {      /* (2 = the extra 8.3 name) */
				utf8(name, k + 66, n);
				if ((r = w->fn(w->ctx, l64(e), name, !!(l32(k + 56) & 0x10000000u)))) return r;
			}
		}
		o += len;
	}
	return 0;
}

static int walk_dir(ntfs_vol *v, uint64_t ref, entry_fn fn, void *ctx)
{
	walk w;
	ntfs_runs r;
	uint8_t *root, *none;
	int ret = -1;
	memset(&w, 0, sizeof w);
	if (get_attr(v, ref, A_ROOT, 1, &r, &root)) return -1;
	if (root && r.size >= 32) {
		w.v = v; w.fn = fn; w.ctx = ctx; w.left = 100000;
		w.block = l32(root + 8);
		w.unit = w.block >= v->cluster ? v->cluster : 512;
		none = 0;
		if (w.block >= 512 && w.block <= 0x10000 && get_attr(v, ref, A_ALLOC, 1, &w.alloc, &none) >= 0)
			ret = walk_node(&w, root + 16, (uint32_t)r.size - 16, 0);
		free(none);
		runs_free(&w.alloc);
	}
	free(root);
	runs_free(&r);
	return ret;
}

typedef struct { const char *want; size_t len; uint64_t ref; int is_dir; } finder;
static int find_one(void *ctx, uint64_t ref, const char *name, int is_dir)
{
	finder *f = ctx;
	if (strlen(name) != f->len || strncasecmp(name, f->want, f->len)) return 0;
	f->ref = ref; f->is_dir = is_dir;
	return 1;
}

static int lookup(ntfs_vol *v, const char *path, uint64_t *ref, int *is_dir)
{
	finder f;
	f.ref = 5; f.is_dir = 1;                               /* record 5 = the top folder */
	for (;;) {
		while (*path == '/') path++;
		if (!*path) break;
		if (!f.is_dir) return -1;
		f.want = path; f.len = strcspn(path, "/");
		if (walk_dir(v, f.ref, find_one, &f) != 1) return -1;
		path += f.len;
	}
	*ref = f.ref; *is_dir = f.is_dir;
	return 0;
}

typedef struct { ntfs_each each; void *ctx; } lister;
static int list_one(void *ctx, uint64_t ref, const char *name, int is_dir)
{
	lister *l = ctx;
	(void)ref;
	l->each(l->ctx, name, is_dir);
	return 0;
}

int ntfs_list(ntfs_vol *v, const char *path, ntfs_each each, void *ctx)
{
	lister l = { each, ctx };
	uint64_t ref;
	int dir;
	if (lookup(v, path, &ref, &dir) || !dir) return -1;
	return walk_dir(v, ref, list_one, &l);
}

int ntfs_open(ntfs_vol *v, const char *path, ntfs_file *f)
{
	uint64_t ref;
	int dir;
	memset(f, 0, sizeof *f);
	if (lookup(v, path, &ref, &dir) || dir || get_attr(v, ref, A_DATA, 0, &f->d, &f->small)) return -1;
	f->v = v;
	return 0;
}

int ntfs_read(ntfs_file *f, uint64_t off, void *buf, uint32_t n)
{
	if (!f->small) return runs_read(f->v, &f->d, off, buf, n);
	if (off > f->d.size || n > f->d.size - off) return -1;
	memcpy(buf, f->small + off, n);
	return 0;
}

void ntfs_close(ntfs_file *f)
{
	runs_free(&f->d);
	free(f->small);
	memset(f, 0, sizeof *f);
}
