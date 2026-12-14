/* ra_tls.c: one HTTPS POST to retroachievements.org with BearSSL, trimmed to
 * what that server needs: TLS 1.2, ECDHE-ECDSA with ChaCha20-Poly1305, the
 * certificate chain checked against GTS Root R4 (ECDSA P-384). The same file
 * builds into the PC test (pc_test.c) and the Wii feasibility module (feas.c).
 *
 * The caller supplies the socket I/O, 32+ bytes of seed entropy and today's
 * date (BearSSL checks certificate dates and has no clock of its own). */

#include "bearssl.h"
#include "ra_tls.h"

#include "ta_gts_r4.h"

/* Math: the 31-bit BearSSL code (32x32->64 multiplies; build_feas.py compiles
 * it in ARM mode, where the Starlet has UMULL). x25519 or P-256 for the key
 * exchange, whichever the server picks; P-256/P-384 for the signatures. */
#define RA_EC_ALL    br_ec_all_m31
#define RA_EC_PRIME  br_ec_prime_i31
#define RA_ECDSA     br_ecdsa_i31_vrfy_asn1

static br_ssl_client_context  cc;
static br_x509_minimal_context xc;
static br_sslio_context        ioc;
static unsigned char           iobuf[BR_SSL_BUFSIZE_MONO];

static const uint16_t suites[] = {
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
};

static size_t cat(char *d, size_t o, size_t cap, const char *s)
{
	while (*s && o + 1 < cap)
		d[o++] = *s++;
	d[o] = 0;
	return o;
}

static size_t cat_num(char *d, size_t o, size_t cap, unsigned long v)
{
	char t[12];
	int n = 0;
	do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n && o + 1 < cap)
		d[o++] = t[--n];
	d[o] = 0;
	return o;
}

static unsigned long slen(const char *s)
{
	unsigned long n = 0;
	while (s[n]) n++;
	return n;
}

int ra_tls_post(const ra_io *io, const char *host, const char *path, const char *body,
                const unsigned char *seed, size_t seed_len, uint32_t days, uint32_t secs,
                char *out, size_t out_cap, ra_tls_stats *st)
{
	static char req[512];
	size_t o = 0, got = 0;
	int r;

	st->stage = 1;
	st->br_err = 0;
	st->bytes = 0;

	br_ssl_client_zero(&cc);
	br_ssl_engine_set_versions(&cc.eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(&cc.eng, suites, sizeof suites / sizeof suites[0]);
	br_ssl_engine_set_hash(&cc.eng, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_hash(&cc.eng, br_sha384_ID, &br_sha384_vtable);
	br_ssl_engine_set_prf_sha256(&cc.eng, &br_tls12_sha256_prf);
	br_ssl_engine_set_ec(&cc.eng, &RA_EC_ALL);
	br_ssl_engine_set_ecdsa(&cc.eng, &RA_ECDSA);
	br_ssl_engine_set_chacha20(&cc.eng, &br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(&cc.eng, &br_poly1305_ctmul_run);
	br_ssl_engine_set_chapol(&cc.eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);

	br_x509_minimal_init(&xc, &br_sha256_vtable, TAs, 1);
	br_x509_minimal_set_hash(&xc, br_sha256_ID, &br_sha256_vtable);
	br_x509_minimal_set_hash(&xc, br_sha384_ID, &br_sha384_vtable);
	br_x509_minimal_set_ecdsa(&xc, &RA_EC_PRIME, &RA_ECDSA);
	br_x509_minimal_set_time(&xc, days, secs);
	br_ssl_engine_set_x509(&cc.eng, &xc.vtable);

	br_ssl_engine_set_buffer(&cc.eng, iobuf, sizeof iobuf, 0);
	br_ssl_engine_inject_entropy(&cc.eng, seed, seed_len);
	if (!br_ssl_client_reset(&cc, host, 0)) {
		st->br_err = br_ssl_engine_last_error(&cc.eng);
		return -1;
	}
	br_sslio_init(&ioc, &cc.eng, io->read, io->ctx, io->write, io->ctx);

	o = cat(req, o, sizeof req, "POST ");
	o = cat(req, o, sizeof req, path);
	o = cat(req, o, sizeof req, " HTTP/1.1\r\nHost: ");
	o = cat(req, o, sizeof req, host);
	o = cat(req, o, sizeof req, "\r\nUser-Agent: RA-WiiFi/0.1-feasibility\r\n"
	                            "Content-Type: application/x-www-form-urlencoded\r\n"
	                            "Connection: close\r\nContent-Length: ");
	o = cat_num(req, o, sizeof req, slen(body));
	o = cat(req, o, sizeof req, "\r\n\r\n");
	o = cat(req, o, sizeof req, body);

	st->stage = 2;   /* handshake + request */
	if (br_sslio_write_all(&ioc, req, o) < 0 || br_sslio_flush(&ioc) < 0) {
		st->br_err = br_ssl_engine_last_error(&cc.eng);
		return -2;
	}
	st->stage = 3;   /* reading the reply */
	while (got + 1 < out_cap) {
		r = br_sslio_read(&ioc, out + got, out_cap - 1 - got);
		if (r < 0)
			break;
		got += (size_t)r;
	}
	out[got] = 0;
	st->bytes = (uint32_t)got;
	st->br_err = br_ssl_engine_last_error(&cc.eng);
	if (got == 0)
		return -3;
	st->stage = 4;   /* got an answer */
	br_sslio_close(&ioc);
	return (int)got;
}

uint32_t ra_tls_ram_bytes(void)
{
	return (uint32_t)(sizeof cc + sizeof xc + sizeof ioc + sizeof iobuf);
}
