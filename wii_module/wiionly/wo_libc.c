/* wo_libc.c: the C library pieces rcheevos needs that cios-lib's libc.c lacks
 * (Wii module only; the PC test uses the real C runtime). */
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "wo_heap.h"

/* ---- heap: rcheevos' allocations go to the MLOAD-area heap ---- */
void *malloc(size_t n) { return wo_malloc(n); }
void *calloc(size_t n, size_t m) { return wo_calloc(n, m); }
void *realloc(void *p, size_t n) { return wo_realloc(p, n); }
void free(void *p) { wo_free(p); }
char *strdup(const char *s) { return wo_strdup(s); }

void *memmove(void *d, const void *s, size_t n)
{
	unsigned char *dp = d;
	const unsigned char *sp = s;
	if (dp == sp || !n) return d;
	if (dp < sp || dp >= sp + n) {
		while (n--) *dp++ = *sp++;
	} else {
		dp += n; sp += n;
		while (n--) *--dp = *--sp;
	}
	return d;
}

/* ---- character classes, newlib's layout (index c + 1) ---- */
const char _ctype_[1 + 256] = {
#include "ctype_table.inc"
};

static int lower(int c) { return (c >= 'A' && c <= 'Z') ? c + 32 : c; }

int strcasecmp(const char *a, const char *b)
{
	int d;
	for (;; a++, b++) {
		d = lower((unsigned char)*a) - lower((unsigned char)*b);
		if (d || !*a) return d;
	}
}

int strncasecmp(const char *a, const char *b, size_t n)
{
	int d;
	for (; n; n--, a++, b++) {
		d = lower((unsigned char)*a) - lower((unsigned char)*b);
		if (d || !*a) return d;
	}
	return 0;
}

char *strstr(const char *h, const char *n)
{
	size_t ln = strlen(n);
	if (!ln) return (char *)h;
	for (; *h; h++)
		if (*h == *n && !strncmp(h, n, ln))
			return (char *)h;
	return 0;
}

char *strrchr(const char *s, int c)
{
	const char *r = 0;
	for (;; s++) {
		if (*s == (char)c) r = s;
		if (!*s) return (char *)r;
	}
}

unsigned long strtoul(const char *s, char **end, int base)
{
	unsigned long v = 0;
	int any = 0;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '+') s++;
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) { s += 2; base = 16; }
	else if (base == 0) base = (s[0] == '0') ? 8 : 10;
	for (;; s++) {
		int d;
		if (*s >= '0' && *s <= '9') d = *s - '0';
		else if (*s >= 'a' && *s <= 'z') d = *s - 'a' + 10;
		else if (*s >= 'A' && *s <= 'Z') d = *s - 'A' + 10;
		else break;
		if (d >= base) break;
		v = v * (unsigned long)base + (unsigned long)d;
		any = 1;
	}
	if (end) *end = (char *)s;
	(void)any;
	return v;
}

long strtol(const char *s, char **end, int base)
{
	int neg = 0;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '-') { neg = 1; s++; }
	return neg ? -(long)strtoul(s, end, base) : (long)strtoul(s, end, base);
}

int atoi(const char *s) { return (int)strtol(s, 0, 10); }

/* ---- time: the module keeps the wall clock (server Date header + uptime) ---- */
extern uint32_t wo_unix_time(void);
extern uint32_t wo_uptime_ms(void);
time_t time(time_t *t) { time_t v = (time_t)wo_unix_time(); if (t) *t = v; return v; }
clock_t clock(void) { return (clock_t)wo_uptime_ms(); }
/* rcheevos' profiling clock: microseconds from the 1.898 MHz hardware timer
 * (x 34529 / 65536 = / 1.898; wraps every 37 minutes, fine for differences) */
extern uint32_t vi_read_hw_timer(void);
int64_t esp_timer_get_time(void) { return (int64_t)(((uint64_t)vi_read_hw_timer() * 34529u) >> 16); }

/* ---- fmod (value.c's float modulus): x - trunc(x / y) * y ---- */
double wo_trunc(double v);
double fmod(double x, double y)
{
	if (y == 0.0) return 0.0;
	return x - wo_trunc(x / y) * y;
}

/* ---- vsnprintf: the conversions rcheevos uses ---- */
typedef struct { char *buf; size_t cap, len; } out_t;

static void emit(out_t *o, char c)
{
	if (o->len + 1 < o->cap) o->buf[o->len] = c;
	o->len++;
}

static void emit_pad(out_t *o, const char *s, size_t n, int width, int left, char pad, int neg)
{
	int fill = width - (int)n - neg;
	if (neg && pad == '0') emit(o, '-');
	if (!left) while (fill-- > 0) emit(o, pad);
	if (neg && pad != '0') emit(o, '-');
	while (n--) emit(o, *s++);
	if (left) while (fill-- > 0) emit(o, ' ');
}

/* unsigned 64-bit to text, without 64-bit division */
static size_t utoa64(char *t, unsigned long long v, unsigned base, int upper)
{
	const char *dg = upper ? "0123456789ABCDEF" : "0123456789abcdef";
	char r[24];
	size_t n = 0, i;
	uint32_t hi = (uint32_t)(v >> 32), lo = (uint32_t)v;
	do {
		/* (hi:lo) / base, remainder in rem: long division by 16-bit halves */
		uint32_t rem, h1, h2, l1, l2;
		h1 = hi >> 16; h2 = hi & 0xFFFF; l1 = lo >> 16; l2 = lo & 0xFFFF;
		rem = h1 % base; h1 /= base;
		h2 |= rem << 16; rem = h2 % base; h2 /= base;
		l1 |= rem << 16; rem = l1 % base; l1 /= base;
		l2 |= rem << 16; rem = l2 % base; l2 /= base;
		hi = (h1 << 16) | h2; lo = (l1 << 16) | l2;
		r[n++] = dg[rem];
	} while (hi || lo);
	for (i = 0; i < n; i++) t[i] = r[n - 1 - i];
	return n;
}

unsigned long long wo_d2ull_round(double v, int prec, unsigned long long *scale);

int vsnprintf(char *buf, size_t cap, const char *fmt, va_list ap)
{
	out_t o;
	char t[48];
	o.buf = buf; o.cap = cap; o.len = 0;
	for (; *fmt; fmt++) {
		int left = 0, width = 0, prec = -1, lng = 0;
		char pad = ' ';
		if (*fmt != '%') { emit(&o, *fmt); continue; }
		fmt++;
		for (;; fmt++) {
			if (*fmt == '-') left = 1;
			else if (*fmt == '0') pad = '0';
			else if (*fmt == '+' || *fmt == ' ' || *fmt == '#') ;
			else break;
		}
		if (*fmt == '*') { width = va_arg(ap, int); fmt++; }
		else while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
		if (*fmt == '.') {
			fmt++; prec = 0;
			if (*fmt == '*') { prec = va_arg(ap, int); fmt++; }
			else while (*fmt >= '0' && *fmt <= '9') prec = prec * 10 + (*fmt++ - '0');
		}
		for (;; fmt++) {
			if (*fmt == 'l') lng++;
			else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') lng = (sizeof(size_t) > 4) ? 2 : 1;
			else if (*fmt == 'h') ;
			else break;
		}
		if (left) pad = ' ';
		switch (*fmt) {
		case 'd': case 'i': {
			long long v = lng >= 2 ? va_arg(ap, long long) : (long long)(lng ? va_arg(ap, long) : va_arg(ap, int));
			int neg = v < 0;
			size_t n = utoa64(t, neg ? (unsigned long long)-v : (unsigned long long)v, 10, 0);
			emit_pad(&o, t, n, width, left, pad, neg);
			break;
		}
		case 'u': case 'x': case 'X': {
			unsigned long long v = lng >= 2 ? va_arg(ap, unsigned long long)
			                     : (unsigned long long)(lng ? va_arg(ap, unsigned long) : va_arg(ap, unsigned int));
			size_t n = utoa64(t, v, *fmt == 'u' ? 10 : 16, *fmt == 'X');
			emit_pad(&o, t, n, width, left, pad, 0);
			break;
		}
		case 'p': {
			size_t n;
			t[0] = '0'; t[1] = 'x';
			n = 2 + utoa64(t + 2, (unsigned long long)(uintptr_t)va_arg(ap, void *), 16, 0);
			emit_pad(&o, t, n, width, left, ' ', 0);
			break;
		}
		case 'c':
			t[0] = (char)va_arg(ap, int);
			emit_pad(&o, t, 1, width, left, ' ', 0);
			break;
		case 's': {
			const char *s = va_arg(ap, const char *);
			size_t n = 0;
			if (!s) s = "(null)";
			while (s[n] && (prec < 0 || (int)n < prec)) n++;
			emit_pad(&o, s, n, width, left, ' ', 0);
			break;
		}
		case 'f': case 'F': {
			double v = va_arg(ap, double);
			int neg = v < 0.0;
			unsigned long long scale, n;
			size_t k;
			if (prec < 0) prec = 6;
			if (prec > 9) prec = 9;
			n = wo_d2ull_round(neg ? -v : v, prec, &scale);
			k = utoa64(t, n / scale, 10, 0);       /* scale <= 10^9: 32-bit fits for the fraction */
			if (prec) {
				uint32_t frac = (uint32_t)(n - (n / scale) * scale), d = (uint32_t)scale / 10;
				t[k++] = '.';
				while (d) { t[k++] = (char)('0' + (frac / d) % 10); d /= 10; }
			}
			emit_pad(&o, t, k, width, left, pad, neg && n);
			break;
		}
		case '%':
			emit(&o, '%');
			break;
		default:
			emit(&o, '%');
			if (*fmt) emit(&o, *fmt); else fmt--;
			break;
		}
	}
	if (cap) buf[o.len < cap ? o.len : cap - 1] = 0;
	return (int)o.len;
}

int snprintf(char *buf, size_t cap, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vsnprintf(buf, cap, fmt, ap);
	va_end(ap);
	return r;
}

int sprintf(char *buf, const char *fmt, ...)
{
	va_list ap;
	int r;
	va_start(ap, fmt);
	r = vsnprintf(buf, 0x7FFFFFFF, fmt, ap);
	va_end(ap);
	return r;
}

/* ---- GCC's atomic add (rc_client's dirty-eval counters): ARMv5 has no atomic
 * instructions, and only the frame thread runs rcheevos' frame, so a plain add ---- */
unsigned int __atomic_fetch_add_4(volatile void *p, unsigned int v, int order)
{
	volatile unsigned int *q = (volatile unsigned int *)p;
	unsigned int old = *q;
	(void)order;
	*q = old + v;
	return old;
}
