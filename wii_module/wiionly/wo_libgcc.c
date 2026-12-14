/* wo_libgcc.c: the 64-bit integer helpers of the ARM run-time ABI that
 * ../source/libgcc_be.c doesn't have (the toolchain's libgcc is little-endian
 * only). Written with 32-bit halves so they never call themselves. */
#include <stdint.h>

#if defined(__ARMEB__) || defined(__BIG_ENDIAN__)
typedef union { uint64_t u; struct { uint32_t hi, lo; } w; } u64w;   /* big-endian: high word first */
#else
typedef union { uint64_t u; struct { uint32_t lo, hi; } w; } u64w;   /* (PC unit test) */
#endif

uint64_t __aeabi_llsl(uint64_t a, int n)
{
	u64w v, r;
	v.u = a;
	if (n <= 0) return a;
	if (n >= 64) return 0;
	if (n >= 32) { r.w.hi = v.w.lo << (n - 32); r.w.lo = 0; }
	else { r.w.hi = (v.w.hi << n) | (v.w.lo >> (32 - n)); r.w.lo = v.w.lo << n; }
	return r.u;
}

uint64_t __aeabi_llsr(uint64_t a, int n)
{
	u64w v, r;
	v.u = a;
	if (n <= 0) return a;
	if (n >= 64) return 0;
	if (n >= 32) { r.w.lo = v.w.hi >> (n - 32); r.w.hi = 0; }
	else { r.w.lo = (v.w.lo >> n) | (v.w.hi << (32 - n)); r.w.hi = v.w.hi >> n; }
	return r.u;
}

int64_t __aeabi_lasr(int64_t a, int n)
{
	u64w v, r;
	uint32_t sign;
	v.u = (uint64_t)a;
	sign = (v.w.hi & 0x80000000u) ? 0xFFFFFFFFu : 0;
	if (n <= 0) return a;
	if (n >= 64) { r.w.hi = r.w.lo = sign; return (int64_t)r.u; }
	if (n >= 32) { r.w.lo = (uint32_t)((int32_t)v.w.hi >> (n - 32)); r.w.hi = sign; }
	else { r.w.lo = (v.w.lo >> n) | (v.w.hi << (32 - n)); r.w.hi = (uint32_t)((int32_t)v.w.hi >> n); }
	return (int64_t)r.u;
}

/* compared by halves, so the compiler can't turn them back into calls to themselves */
int __aeabi_ulcmp(uint64_t a, uint64_t b)
{
	u64w x, y;
	x.u = a; y.u = b;
	if (x.w.hi != y.w.hi) return x.w.hi < y.w.hi ? -1 : 1;
	if (x.w.lo != y.w.lo) return x.w.lo < y.w.lo ? -1 : 1;
	return 0;
}

int __aeabi_lcmp(int64_t a, int64_t b)
{
	u64w x, y;
	x.u = (uint64_t)a; y.u = (uint64_t)b;
	if (x.w.hi != y.w.hi) return (int32_t)x.w.hi < (int32_t)y.w.hi ? -1 : 1;
	if (x.w.lo != y.w.lo) return x.w.lo < y.w.lo ? -1 : 1;
	return 0;
}

/* shift-subtract division on 32-bit halves; called by the asm stubs in wo_aeabi.s */
void wo_uldivmod_c(uint64_t n, uint64_t d, uint64_t *q, uint64_t *r)
{
	u64w N, D, Q, R;
	int i;
	N.u = n; D.u = d;
	Q.w.hi = Q.w.lo = 0; R.w.hi = R.w.lo = 0;
	if (!D.w.hi && !D.w.lo) { *q = 0; *r = 0; return; }
	for (i = 63; i >= 0; i--) {
		uint32_t bit = i >= 32 ? (N.w.hi >> (i - 32)) & 1u : (N.w.lo >> i) & 1u;
		/* R = (R << 1) | bit */
		R.w.hi = (R.w.hi << 1) | (R.w.lo >> 31);
		R.w.lo = (R.w.lo << 1) | bit;
		/* if R >= D: R -= D, set quotient bit */
		if (R.w.hi > D.w.hi || (R.w.hi == D.w.hi && R.w.lo >= D.w.lo)) {
			uint32_t borrow = R.w.lo < D.w.lo;
			R.w.lo -= D.w.lo;
			R.w.hi -= D.w.hi + borrow;
			if (i >= 32) Q.w.hi |= 1u << (i - 32); else Q.w.lo |= 1u << i;
		}
	}
	*q = Q.u;
	*r = R.u;
}

void wo_ldivmod_c(int64_t n, int64_t d, int64_t *q, int64_t *r)
{
	int nn = n < 0, nd = d < 0;
	uint64_t un = nn ? (uint64_t)0 - (uint64_t)n : (uint64_t)n;
	uint64_t ud = nd ? (uint64_t)0 - (uint64_t)d : (uint64_t)d;
	uint64_t uq, ur;
	wo_uldivmod_c(un, ud, &uq, &ur);
	*q = (nn != nd) ? (int64_t)((uint64_t)0 - uq) : (int64_t)uq;
	*r = nn ? (int64_t)((uint64_t)0 - ur) : (int64_t)ur;
}

/* signed 32-bit divide with remainder: quotient in r0 (the high word in big-endian) */
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d);
uint64_t __aeabi_idivmod(int32_t n, int32_t d)
{
	uint64_t qr = __aeabi_uidivmod(n < 0 ? (uint32_t)-n : (uint32_t)n, d < 0 ? (uint32_t)-d : (uint32_t)d);
	int32_t q = (int32_t)(uint32_t)(qr >> 32), r = (int32_t)(uint32_t)qr;
	if ((n < 0) != (d < 0)) q = -q;
	if (n < 0) r = -r;
	return ((uint64_t)(uint32_t)q << 32) | (uint32_t)r;
}
