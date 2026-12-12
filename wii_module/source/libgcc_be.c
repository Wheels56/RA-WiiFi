/*
 * libgcc_be.c — the few compiler helpers this module needs, in C.
 *
 * The Arm GNU toolchain used to build it ships its runtime library (libgcc)
 * little-endian only; the Wii's Starlet runs big-endian, so the linker can't
 * use it. devkitARM (upstream's toolchain) has a big-endian libgcc; these
 * stand in for it: integer division (shift-subtract) and 64-bit multiply. (Switch tables
 * are turned off in build.py, so the case-table helpers aren't needed.)
 */
typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;

static u32 udiv(u32 n, u32 d, u32 *rem)
{
	u32 q = 0, r = 0;
	int i;
	if (d == 0) {
		if (rem) *rem = 0;
		return 0;
	}
	for (i = 31; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1u);
		if (r >= d) {
			r -= d;
			q |= 1u << i;
		}
	}
	if (rem) *rem = r;
	return q;
}

u32 __aeabi_uidiv(u32 n, u32 d) { return udiv(n, d, 0); }

s32 __aeabi_idiv(s32 n, s32 d)
{
	int neg = (n < 0) ^ (d < 0);
	u32 q = udiv(n < 0 ? (u32)-n : (u32)n, d < 0 ? (u32)-d : (u32)d, 0);
	return neg ? -(s32)q : (s32)q;
}

/* Quotient in r0, remainder in r1. Big-endian AAPCS returns a 64-bit value
 * with its high word in r0, so the quotient goes in the high half. */
u64 __aeabi_uidivmod(u32 n, u32 d)
{
	u32 r, q = udiv(n, d, &r);
	return ((u64)q << 32) | r;
}

u64 __aeabi_lmul(u64 a, u64 b)
{
	u32 al = (u32)a, ah = (u32)(a >> 32), bl = (u32)b, bh = (u32)(b >> 32);
	u32 a0 = al & 0xFFFF, a1 = al >> 16, b0 = bl & 0xFFFF, b1 = bl >> 16;
	u32 p00 = a0 * b0, p01 = a0 * b1, p10 = a1 * b0, p11 = a1 * b1;
	u32 mid = (p00 >> 16) + (p01 & 0xFFFF) + (p10 & 0xFFFF);
	u32 lo = (p00 & 0xFFFF) | (mid << 16);
	u32 hi = p11 + (p01 >> 16) + (p10 >> 16) + (mid >> 16) + al * bh + ah * bl;
	return ((u64)hi << 32) | lo;
}
