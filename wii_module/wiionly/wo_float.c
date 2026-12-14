/* wo_float.c: the ARM run-time ABI's floating-point helpers (__aeabi_*),
 * mapped to Berkeley SoftFloat 3e. The toolchain's own versions exist only
 * little-endian; these are compiled big-endian with the rest of the module.
 * Floats travel as raw bits in r0, doubles in r0:r1 (high word first in
 * big-endian), so each wrapper just reinterprets its arguments. */
#include <stdint.h>
#include "softfloat.h"

typedef union { float f; uint32_t u; } fu;
typedef union { double d; uint64_t u; } du;

static float32_t F(float x) { fu v; float32_t r; v.f = x; r.v = v.u; return r; }
static float64_t D(double x) { du v; float64_t r; v.d = x; r.v = v.u; return r; }
static float RF(float32_t x) { fu v; v.u = x.v; return v.f; }
static double RD(float64_t x) { du v; v.u = x.v; return v.d; }

float __aeabi_fadd(float a, float b) { return RF(f32_add(F(a), F(b))); }
float __aeabi_fsub(float a, float b) { return RF(f32_sub(F(a), F(b))); }
float __aeabi_frsub(float a, float b) { return RF(f32_sub(F(b), F(a))); }
float __aeabi_fmul(float a, float b) { return RF(f32_mul(F(a), F(b))); }
float __aeabi_fdiv(float a, float b) { return RF(f32_div(F(a), F(b))); }
int __aeabi_fcmpeq(float a, float b) { return f32_eq(F(a), F(b)); }
int __aeabi_fcmplt(float a, float b) { return f32_lt(F(a), F(b)); }
int __aeabi_fcmple(float a, float b) { return f32_le(F(a), F(b)); }
int __aeabi_fcmpgt(float a, float b) { return f32_lt(F(b), F(a)); }
int __aeabi_fcmpge(float a, float b) { return f32_le(F(b), F(a)); }
int __aeabi_fcmpun(float a, float b) { return !f32_eq(F(a), F(a)) || !f32_eq(F(b), F(b)); }
int __aeabi_f2iz(float a) { return (int)f32_to_i32_r_minMag(F(a), false); }
unsigned __aeabi_f2uiz(float a) { return (unsigned)f32_to_ui32_r_minMag(F(a), false); }
long long __aeabi_f2lz(float a) { return (long long)f32_to_i64_r_minMag(F(a), false); }
unsigned long long __aeabi_f2ulz(float a) { return (unsigned long long)f32_to_ui64_r_minMag(F(a), false); }
float __aeabi_i2f(int a) { return RF(i32_to_f32((int32_t)a)); }
float __aeabi_ui2f(unsigned a) { return RF(ui32_to_f32((uint32_t)a)); }
float __aeabi_l2f(long long a) { return RF(i64_to_f32((int64_t)a)); }
float __aeabi_ul2f(unsigned long long a) { return RF(ui64_to_f32((uint64_t)a)); }
double __aeabi_f2d(float a) { return RD(f32_to_f64(F(a))); }

double __aeabi_dadd(double a, double b) { return RD(f64_add(D(a), D(b))); }
double __aeabi_dsub(double a, double b) { return RD(f64_sub(D(a), D(b))); }
double __aeabi_drsub(double a, double b) { return RD(f64_sub(D(b), D(a))); }
double __aeabi_dmul(double a, double b) { return RD(f64_mul(D(a), D(b))); }
double __aeabi_ddiv(double a, double b) { return RD(f64_div(D(a), D(b))); }
int __aeabi_dcmpeq(double a, double b) { return f64_eq(D(a), D(b)); }
int __aeabi_dcmplt(double a, double b) { return f64_lt(D(a), D(b)); }
int __aeabi_dcmple(double a, double b) { return f64_le(D(a), D(b)); }
int __aeabi_dcmpgt(double a, double b) { return f64_lt(D(b), D(a)); }
int __aeabi_dcmpge(double a, double b) { return f64_le(D(b), D(a)); }
int __aeabi_dcmpun(double a, double b) { return !f64_eq(D(a), D(a)) || !f64_eq(D(b), D(b)); }
int __aeabi_d2iz(double a) { return (int)f64_to_i32_r_minMag(D(a), false); }
unsigned __aeabi_d2uiz(double a) { return (unsigned)f64_to_ui32_r_minMag(D(a), false); }
long long __aeabi_d2lz(double a) { return (long long)f64_to_i64_r_minMag(D(a), false); }
unsigned long long __aeabi_d2ulz(double a) { return (unsigned long long)f64_to_ui64_r_minMag(D(a), false); }
double __aeabi_i2d(int a) { return RD(i32_to_f64((int32_t)a)); }
double __aeabi_ui2d(unsigned a) { return RD(ui32_to_f64((uint32_t)a)); }
double __aeabi_l2d(long long a) { return RD(i64_to_f64((int64_t)a)); }
double __aeabi_ul2d(unsigned long long a) { return RD(ui64_to_f64((uint64_t)a)); }
float __aeabi_d2f(double a) { return RF(f64_to_f32(D(a))); }

/* for wo_libc.c */
double wo_trunc(double v) { return RD(f64_roundToInt(D(v), softfloat_round_minMag, false)); }

/* round(v * 10^prec) as an integer, and 10^prec, for printf's %.Nf */
unsigned long long wo_d2ull_round(double v, int prec, unsigned long long *scale)
{
	float64_t x = D(v), s = ui32_to_f64(1);
	uint64_t sc = 1;
	int i;
	for (i = 0; i < prec; i++) { s = f64_mul(s, ui32_to_f64(10)); sc *= 10u; }
	*scale = sc;
	x = f64_mul(x, s);
	if (!f64_lt(x, ui64_to_f64(0xFFFFFFFFFFFFF000ull))) return 0xFFFFFFFFFFFFF000ull;
	return f64_to_ui64(x, softfloat_round_near_even, false);
}
