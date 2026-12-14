/* PC unit test of the module-only helpers: wo_libc.c's formatting and string
 * functions against the C runtime, wo_libgcc.c's 64-bit helpers against
 * native 64-bit math, and wo_float.c's printf helper. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <time.h>
#include <math.h>
#define malloc t_malloc
#define calloc t_calloc
#define realloc t_realloc
#define free t_free
#define strdup t_strdup
#define memmove t_memmove
#define _ctype_ t_ctype
#define strcasecmp t_strcasecmp
#define strncasecmp t_strncasecmp
#define strstr t_strstr
#define strrchr t_strrchr
#define strtoul t_strtoul
#define strtol t_strtol
#define atoi t_atoi
#define time t_time
#define clock t_clock
#define fmod t_fmod
#define vsnprintf t_vsnprintf
#define snprintf t_snprintf
#define sprintf t_sprintf
#define esp_timer_get_time t_esp
#include "../wo_libc.c"
#undef malloc
#undef free
#undef snprintf
#undef strtoul
#undef strcasecmp
#undef strstr
#undef fmod

uint32_t wo_unix_time(void) { return 0; }
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) { return ((uint64_t)(n / d) << 32) | (n % d); }   /* libgcc_be.c on the Wii */
uint32_t wo_uptime_ms(void) { return 0; }
uint64_t __aeabi_llsl(uint64_t a, int n);
uint64_t __aeabi_llsr(uint64_t a, int n);
int64_t __aeabi_lasr(int64_t a, int n);
int __aeabi_lcmp(int64_t a, int64_t b);
int __aeabi_ulcmp(uint64_t a, uint64_t b);
void wo_uldivmod_c(uint64_t n, uint64_t d, uint64_t *q, uint64_t *r);
void wo_ldivmod_c(int64_t n, int64_t d, int64_t *q, int64_t *r);

static uint64_t rnd64(void)
{
	uint64_t v = 0; int i;
	for (i = 0; i < 4; i++) v = (v << 16) ^ (uint64_t)(rand() & 0xFFFF);
	switch (rand() % 4) { case 0: v >>= rand() % 64; break; case 1: v &= 0xFFFFFFFFu; break; default: break; }
	return v;
}

static int fails, checks;
#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (fails++ < 25) { printf(__VA_ARGS__); printf("\n"); } } } while (0)

static void fmt_case(const char *f, ...)
{
	char a[256], b[256];
	va_list ap, ap2;
	int ra, rb;
	va_start(ap, f); va_copy(ap2, ap);
	ra = t_vsnprintf(a, sizeof a, f, ap);
	rb = vsnprintf(b, sizeof b, f, ap2);
	va_end(ap); va_end(ap2);
	CHECK(ra == rb && !strcmp(a, b), "format '%s': mine '%s' (%d), crt '%s' (%d)", f, a, ra, b, rb);
}

int main(void)
{
	int i;
	char small[8];
	srand(1234);
	/* formats rcheevos uses, over many values */
	for (i = 0; i < 20000; i++) {
		uint32_t u = (uint32_t)rnd64();
		int32_t d = (int32_t)rnd64();
		uint64_t ul = rnd64();
		double x = (rand() % 2 ? -1.0 : 1.0) * (double)(rnd64() % 100000000ull) / pow(10.0, rand() % 8);
		fmt_case("%u", u); fmt_case("%d", d); fmt_case("%x", u); fmt_case("%02x", u & 0xFF);
		fmt_case("%06X", u & 0xFFFFFF); fmt_case("%06d", d % 1000000); fmt_case("%03u", u % 2000); fmt_case("%02u", u % 100);
		fmt_case("%lu", (unsigned long)u); fmt_case("%lx", (unsigned long)u); fmt_case("%zu", (size_t)u);
		fmt_case("%llu", (unsigned long long)ul); fmt_case("%lld", (long long)ul);
		fmt_case("%.1f", x); fmt_case("%.2f", x); fmt_case("%0.2f", x); fmt_case("%.3f", x);
		fmt_case("%.4f", x); fmt_case("%.5f", x); fmt_case("%.6f", x);
		fmt_case("r=awardachievement&u=%s&t=%s&a=%u&h=%d&v=%s", "user", "tok", u, d & 1, "abcdef");
	}
	fmt_case("%s|%-6s|%6s|%.3s|%c|%%|%5d|%-5d|", "abc", "ab", "ab", "abcdef", 'x', 42, 42);
	fmt_case("%s", "");
	fmt_case("%.2f", 0.005); fmt_case("%.2f", 0.015); fmt_case("%.1f", 99.95); fmt_case("%.2f", -0.001);
	/* truncation: return value is the full length, buffer always terminated */
	CHECK(t_snprintf(small, sizeof small, "%s", "0123456789") == 10 && !strcmp(small, "0123456"), "truncation: '%s'", small);
	/* strings and numbers */
	CHECK(t_strtoul("12345", NULL, 10) == 12345, "strtoul 10");
	CHECK(t_strtoul("0x1F", NULL, 0) == 31, "strtoul 0x");
	CHECK(t_strtoul("ff", NULL, 16) == 255, "strtoul 16");
	CHECK(t_strtol("-42", NULL, 10) == -42, "strtol");
	CHECK(t_atoi("  77abc") == 77, "atoi");
	{ char *e; t_strtoul("123xyz", &e, 10); CHECK(!strcmp(e, "xyz"), "strtoul end"); }
	CHECK(t_strcasecmp("Hello", "hELLO") == 0 && t_strcasecmp("a", "b") < 0, "strcasecmp");
	CHECK(t_strncasecmp("HelloX", "hELLOy", 5) == 0, "strncasecmp");
	CHECK(t_strstr("r=achievementsets&u=x", "achievementsets") != NULL && t_strstr("abc", "abd") == NULL, "strstr");
	{ const char *s = "a/b/c"; CHECK(t_strrchr(s, '/') == s + 3, "strrchr"); }
	for (i = 0; i < 256; i++) {
		CHECK(!!(t_ctype[i + 1] & 04) == !!(i >= '0' && i <= '9'), "isdigit %d", i);
		CHECK(!!(t_ctype[i + 1] & 010) == !!(i == ' ' || (i >= 9 && i <= 13)), "isspace %d", i);
	}
	{ char m[16] = "abcdefghij"; t_memmove(m + 2, m, 5); CHECK(!memcmp(m, "ababcdehij", 10), "memmove up"); }
	{ char m[16] = "abcdefghij"; t_memmove(m, m + 2, 5); CHECK(!memcmp(m, "cdefgfghij", 10), "memmove down"); }
	CHECK(fabs(t_fmod(7.5, 2.0) - fmod(7.5, 2.0)) < 1e-12 && fabs(t_fmod(-7.5, 2.0) - fmod(-7.5, 2.0)) < 1e-12, "fmod");
	/* 64-bit helpers */
	for (i = 0; i < 200000; i++) {
		uint64_t a = rnd64(), b = rnd64();
		int n = rand() % 70;
		uint64_t q, r;
		int64_t sq, sr;
		CHECK(__aeabi_llsl(a, n) == (n >= 64 ? 0 : a << n), "llsl %llx %d", (unsigned long long)a, n);
		CHECK(__aeabi_llsr(a, n) == (n >= 64 ? 0 : a >> n), "llsr %llx %d", (unsigned long long)a, n);
		CHECK(__aeabi_lasr((int64_t)a, n) == (n >= 64 ? ((int64_t)a < 0 ? -1 : 0) : ((int64_t)a >> n)), "lasr %llx %d", (unsigned long long)a, n);
		CHECK(__aeabi_ulcmp(a, b) == (a < b ? -1 : a > b), "ulcmp");
		CHECK(__aeabi_lcmp((int64_t)a, (int64_t)b) == ((int64_t)a < (int64_t)b ? -1 : (int64_t)a > (int64_t)b), "lcmp");
		if (b) {
			wo_uldivmod_c(a, b, &q, &r);
			CHECK(q == a / b && r == a % b, "uldivmod %llu / %llu", (unsigned long long)a, (unsigned long long)b);
			wo_ldivmod_c((int64_t)a, (int64_t)b, &sq, &sr);
			if (!((int64_t)a == INT64_MIN && (int64_t)b == -1))
				CHECK(sq == (int64_t)a / (int64_t)b && sr == (int64_t)a % (int64_t)b, "ldivmod");
		}
	}
	printf("%d checks, %d failures\n", checks, fails);
	return fails != 0;
}
