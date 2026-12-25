/* ra_https.c: HTTPS POSTs to retroachievements.org with BearSSL, trimmed to
 * what that server needs (TLS 1.2, ECDHE-ECDSA with ChaCha20-Poly1305, chain
 * checked against GTS Root R4, and the list from ra_https_set_anchors). Grown from feas/ra_tls.c: HTTP/1.0 so a reply
 * is never chunked, the body streamed to a callback as it arrives (the game
 * data is filtered on the way in and never held whole), and the server's
 * Date header returned so the caller learns the real time. */

#include <stdlib.h>
#include <string.h>
#include "bearssl.h"
#include "ra_https.h"
#include "wo_inflate.h"

#include "../feas/ta_gts_r4.h"

#define RA_EC_PRIME  br_ec_prime_i31
#define RA_ECDSA     br_ecdsa_i31_vrfy_asn1

/* Key exchange curves: like br_ec_all_m31 minus its 7 KB P-256 special case.
 * X25519 (what the server picks) uses the fast c25519 code; P-256/384/521 the
 * generic code that's here anyway for the certificate signatures. */
static const unsigned char *ec_generator(int curve, size_t *len)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.generator(curve, len) : br_ec_prime_i31.generator(curve, len);
}
static const unsigned char *ec_order(int curve, size_t *len)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.order(curve, len) : br_ec_prime_i31.order(curve, len);
}
static size_t ec_xoff(int curve, size_t *len)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.xoff(curve, len) : br_ec_prime_i31.xoff(curve, len);
}
static uint32_t ec_mul(unsigned char *G, size_t Glen, const unsigned char *kb, size_t kblen, int curve)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.mul(G, Glen, kb, kblen, curve)
	                                 : br_ec_prime_i31.mul(G, Glen, kb, kblen, curve);
}
static size_t ec_mulgen(unsigned char *R, const unsigned char *x, size_t xlen, int curve)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.mulgen(R, x, xlen, curve)
	                                 : br_ec_prime_i31.mulgen(R, x, xlen, curve);
}
static uint32_t ec_muladd(unsigned char *A, const unsigned char *B, size_t len, const unsigned char *x,
                          size_t xlen, const unsigned char *y, size_t ylen, int curve)
{
	return curve == BR_EC_curve25519 ? br_ec_c25519_m31.muladd(A, B, len, x, xlen, y, ylen, curve)
	                                 : br_ec_prime_i31.muladd(A, B, len, x, xlen, y, ylen, curve);
}
static const br_ec_impl ra_ec = {
	(uint32_t)0x23800000,              /* P-256, P-384, P-521, X25519 */
	&ec_generator, &ec_order, &ec_xoff, &ec_mul, &ec_mulgen, &ec_muladd
};
#define RA_EC_ALL    ra_ec

#ifdef RA_HTTPS_KEEP
#define RA_CONNECTION "\r\nConnection: keep-alive\r\n"
#else
#define RA_CONNECTION "\r\nConnection: close\r\n"
#endif

typedef struct {
	br_ssl_client_context  cc;
	br_x509_minimal_context xc;
	br_sslio_context        ioc;
	unsigned char           iobuf[BR_SSL_BUFSIZE_MONO];
	/* last good session, offered again next time: a resumed handshake skips
	 * the key exchange and certificate check (about a second of ARM time) */
	br_ssl_session_parameters saved;
	uint32_t                saved_ok;
#ifdef RA_HTTPS_KEEP
	uint32_t                open;      /* the connection of the last request is still good */
#endif
} tls_ctx;

static const uint16_t suites[] = {
	BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
};

/* who may sign the server's certificate: GTS Root R4, or that and the saved list */
static const br_x509_trust_anchor *g_tas = TAs;
static uint32_t g_ntas = 1;

uint32_t ra_https_set_anchors(const unsigned char *b, size_t len, void *mem)
{
	br_x509_trust_anchor *ta = (br_x509_trust_anchor *)mem;
	size_t o = 6;
	uint32_t i, n;
	if (len < 6 || memcmp(b, "RACA\1", 5) || !(n = b[5]) || n >= RA_MAX_ANCHORS) return 0;
	memset(ta, 0, RA_ANCHORS_SIZE);
	ta[0] = TAs[0];
	for (i = 1; i <= n; i++) {
		size_t dn, q;
		if (len - o < 3) return 0;
		dn = b[o + 1]; q = b[o + 2];
		if (len - o - 3 < dn + q) return 0;
		ta[i].dn.data = (unsigned char *)b + o + 3;
		ta[i].dn.len = dn;
		ta[i].flags = BR_X509_TA_CA;
		ta[i].pkey.key_type = BR_KEYTYPE_EC;
		ta[i].pkey.key.ec.curve = b[o];
		ta[i].pkey.key.ec.q = (unsigned char *)b + o + 3 + dn;
		ta[i].pkey.key.ec.qlen = q;
		o += 3 + dn + q;
	}
	if (o != len) return 0;
	g_tas = ta;
	g_ntas = n + 1;
	return g_ntas;
}

uint32_t ra_https_ctx_size(void)
{
	return (uint32_t)sizeof(tls_ctx);
}

uint32_t ra_days_from_civil(int y, unsigned m, unsigned d)
{
	/* H. Hinnant's days_from_civil, shifted from 1970-01-01 to 0000-01-01 */
	int era;
	unsigned yoe, doy, doe;
	y -= m <= 2;
	era = (y >= 0 ? y : y - 399) / 400;
	yoe = (unsigned)(y - era * 400);
	doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
	doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
	return (uint32_t)(era * 146097 + (int)doe - 719468 + 719528);
}

static size_t slen(const char *s)
{
	size_t n = 0;
	while (s[n]) n++;
	return n;
}

static int write_str(br_sslio_context *ioc, const char *s)
{
	return br_sslio_write_all(ioc, s, slen(s));
}

static int write_num(br_sslio_context *ioc, unsigned long v)
{
	char t[12];
	int n = 0;
	char out[12];
	int o = 0;
	do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
	while (n) out[o++] = t[--n];
	return br_sslio_write_all(ioc, out, (size_t)o);
}

static int lower(int c)
{
	return (c >= 'A' && c <= 'Z') ? c + 32 : c;
}

/* case-insensitive prefix match */
static int starts(const char *line, const char *key)
{
	while (*key) {
		if (lower((unsigned char)*line) != lower((unsigned char)*key))
			return 0;
		line++; key++;
	}
	return 1;
}

/* case-insensitive substring match */
static int contains(const char *line, const char *key)
{
	for (; *line; line++)
		if (starts(line, key))
			return 1;
	return 0;
}

static unsigned num(const char **p)
{
	unsigned v = 0;
	while (**p == ' ') (*p)++;
	while (**p >= '0' && **p <= '9') v = v * 10 + (unsigned)(*(*p)++ - '0');
	return v;
}

/* "Date: Sat, 12 Dec 2026 15:04:05 GMT" */
static void parse_date(const char *v, ra_https_result *res)
{
	static const char mon[] = "janfebmaraprmayjunjulaugsepoctnovdec";
	unsigned d, y, hh, mm, ss, m = 0, i;
	while (*v && *v != ',') v++;
	if (*v != ',') return;
	v++;
	d = num(&v);
	while (*v == ' ') v++;
	for (i = 0; i < 12; i++)
		if (lower(v[0]) == mon[i * 3] && lower(v[1]) == mon[i * 3 + 1] && lower(v[2]) == mon[i * 3 + 2])
			m = i + 1;
	if (!m) return;
	v += 3;
	y = num(&v);
	hh = num(&v); if (*v == ':') v++;
	mm = num(&v); if (*v == ':') v++;
	ss = num(&v);
	if (y < 2000 || d < 1 || d > 31 || hh > 23 || mm > 59 || ss > 60) return;
	res->date_days = ra_days_from_civil((int)y, m, d);
	res->date_secs = hh * 3600u + mm * 60u + ss;
}

static unsigned char *g_gz_window;
void ra_https_set_gzip_window(unsigned char *window) { g_gz_window = window; }

typedef struct { br_sslio_context *ioc; ra_https_result *res; } gz_src;
static int gz_read(void *ctx, unsigned char *b, size_t n)
{
	gz_src *g = (gz_src *)ctx;
	int r = br_sslio_read(g->ioc, b, n);
	if (r > 0)
		g->res->body_bytes += (uint32_t)r;
	return r;
}

static int gz_eof(void *ctx, unsigned char *b, size_t n) { (void)ctx; (void)b; (void)n; return 0; }

#define GZ_STEP 0x8000u
#define GZ_MAX  0x80000u   /* 512 KB compressed (Mario Kart Wii's 4.4 MB: 134 KB) */

static int post_once(void *ctx, const ra_io *io, const char *host, const char *path,
                     const char *user_agent, const char *content_type, const char *body,
                     const unsigned char *seed, size_t seed_len, uint32_t days, uint32_t secs,
                     ra_sink sink, void *sink_ctx, ra_https_result *res)
{
	tls_ctx *t = (tls_ctx *)ctx;
	static char line[256];
	static unsigned char buf[1024];
	size_t ll = 0;
	int r, in_body = 0, stopped = 0, first = 1, gz = 0, gz_ret = -9;
	long content_length = -1;
#ifdef RA_HTTPS_KEEP
	int server_closes = 0;
#endif

	res->stage = 1;
	res->br_err = 0;
	res->status = 0;
	res->body_bytes = 0;
	res->date_days = res->date_secs = 0;
	res->resumed = 0;
	res->gzip = 0;

#ifdef RA_HTTPS_KEEP
	res->open = 0;
	res->reused = t->open;
	t->open = 0;
	if (res->reused)
		goto connected;
#endif
	br_ssl_client_zero(&t->cc);
	br_ssl_engine_set_versions(&t->cc.eng, BR_TLS12, BR_TLS12);
	br_ssl_engine_set_suites(&t->cc.eng, suites, sizeof suites / sizeof suites[0]);
	br_ssl_engine_set_hash(&t->cc.eng, br_sha256_ID, &br_sha256_vtable);
	br_ssl_engine_set_hash(&t->cc.eng, br_sha384_ID, &br_sha384_vtable);
	br_ssl_engine_set_prf_sha256(&t->cc.eng, &br_tls12_sha256_prf);
	br_ssl_engine_set_ec(&t->cc.eng, &RA_EC_ALL);
	br_ssl_engine_set_ecdsa(&t->cc.eng, &RA_ECDSA);
	br_ssl_engine_set_chacha20(&t->cc.eng, &br_chacha20_ct_run);
	br_ssl_engine_set_poly1305(&t->cc.eng, &br_poly1305_ctmul_run);
	br_ssl_engine_set_chapol(&t->cc.eng, &br_sslrec_in_chapol_vtable, &br_sslrec_out_chapol_vtable);

	br_x509_minimal_init(&t->xc, &br_sha256_vtable, g_tas, g_ntas);
	br_x509_minimal_set_hash(&t->xc, br_sha256_ID, &br_sha256_vtable);
	br_x509_minimal_set_hash(&t->xc, br_sha384_ID, &br_sha384_vtable);
	br_x509_minimal_set_ecdsa(&t->xc, &RA_EC_PRIME, &RA_ECDSA);
	br_x509_minimal_set_time(&t->xc, days, secs);
	br_ssl_engine_set_x509(&t->cc.eng, &t->xc.vtable);

	br_ssl_engine_set_buffer(&t->cc.eng, t->iobuf, sizeof t->iobuf, 0);
	br_ssl_engine_inject_entropy(&t->cc.eng, seed, seed_len);
	if (t->saved_ok)
		br_ssl_engine_set_session_parameters(&t->cc.eng, &t->saved);
	if (!br_ssl_client_reset(&t->cc, host, t->saved_ok ? 1 : 0)) {
		res->br_err = br_ssl_engine_last_error(&t->cc.eng);
		return -1;
	}
	br_sslio_init(&t->ioc, &t->cc.eng, io->read, io->ctx, io->write, io->ctx);

#ifdef RA_HTTPS_KEEP
connected:
#endif
	res->stage = 2;
#ifdef RA_HTTPS_GET                      /* (the hasher app: body NULL = GET, for pictures) */
	if (!body) {
		if (write_str(&t->ioc, "GET ") < 0 || write_str(&t->ioc, path) < 0 ||
		    write_str(&t->ioc, " HTTP/1.0\r\nHost: ") < 0 || write_str(&t->ioc, host) < 0 ||
		    write_str(&t->ioc, "\r\nUser-Agent: ") < 0 || write_str(&t->ioc, user_agent) < 0 ||
		    write_str(&t->ioc, "\r\nConnection: close\r\n\r\n") < 0 || br_sslio_flush(&t->ioc) < 0) {
			res->br_err = br_ssl_engine_last_error(&t->cc.eng);
			return -2;
		}
	} else
#endif
	if (write_str(&t->ioc, "POST ") < 0 || write_str(&t->ioc, path) < 0 ||
	    write_str(&t->ioc, " HTTP/1.0\r\nHost: ") < 0 || write_str(&t->ioc, host) < 0 ||
	    write_str(&t->ioc, "\r\nUser-Agent: ") < 0 || write_str(&t->ioc, user_agent) < 0 ||
	    write_str(&t->ioc, "\r\nContent-Type: ") < 0 || write_str(&t->ioc, content_type) < 0 ||
	    (g_gz_window && write_str(&t->ioc, "\r\nAccept-Encoding: gzip") < 0) ||
	    write_str(&t->ioc, RA_CONNECTION "Content-Length: ") < 0 ||
	    write_num(&t->ioc, (unsigned long)slen(body)) < 0 || write_str(&t->ioc, "\r\n\r\n") < 0 ||
	    write_str(&t->ioc, body) < 0 || br_sslio_flush(&t->ioc) < 0) {
		res->br_err = br_ssl_engine_last_error(&t->cc.eng);
		return -2;
	}

	res->stage = 3;
	for (;;) {
		size_t i = 0;
		r = br_sslio_read(&t->ioc, buf, sizeof buf);
		if (r <= 0)
			break;
		if (!in_body) {
			for (; i < (size_t)r; i++) {
				char c = (char)buf[i];
				if (c == '\r')
					continue;
				if (c != '\n') {
					if (ll + 1 < sizeof line) line[ll++] = c;
					continue;
				}
				line[ll] = 0;
				if (first) {             /* "HTTP/1.1 200 OK" */
					const char *p = line;
					while (*p && *p != ' ') p++;
					res->status = (int32_t)num(&p);
					first = 0;
				} else if (!ll) {
					in_body = 1;
					res->stage = 4;
					i++;
					break;
				} else if (starts(line, "date:")) {
					parse_date(line + 5, res);
				} else if (starts(line, "content-encoding:")) {
					gz = g_gz_window && contains(line + 17, "gzip");
#ifdef RA_HTTPS_KEEP
				} else if (starts(line, "connection:")) {
					server_closes = contains(line + 11, "close");
#endif
				} else if (starts(line, "content-length:")) {
					const char *p = line + 15;
					content_length = (long)num(&p);
				}
				ll = 0;
			}
		}
		if (in_body && gz) {
			/* the rest of the reply is one gzip stream. Take all of it first and close
			 * the connection, then decompress into the sink: processing a big reply
			 * takes the ARM far longer than receiving it, and a connection left idle
			 * that long gets dropped. (Not enough memory: decompress as it arrives.) */
			size_t zl = (size_t)r - i, zc = GZ_STEP;
			unsigned char *z = (unsigned char *)malloc(zc);
			res->gzip = 1;
			if (z) {
				memcpy(z, buf + i, zl);
				while (content_length < 0 || (long)zl < content_length) {
					if (zl == zc) {
						unsigned char *nz = zc < GZ_MAX ? (unsigned char *)realloc(z, zc + GZ_STEP) : 0;
						if (!nz) {
							free(z);
							res->body_bytes = (uint32_t)zl;
							res->br_err = br_ssl_engine_last_error(&t->cc.eng);
							return -7;         /* too big for memory */
						}
						z = nz;
						zc += GZ_STEP;
					}
					r = br_sslio_read(&t->ioc, z + zl, zc - zl);
					if (r <= 0)
						break;
					zl += (size_t)r;
				}
				res->body_bytes = (uint32_t)zl;
				res->stage = 6;            /* (all received; decompressing) */
				gz_ret = wo_gunzip(g_gz_window, z, zl, buf, sizeof buf, gz_eof, 0, sink, sink_ctx);
				free(z);
				break;
			}
		}
		if (in_body && gz) {
			/* streaming: decompress straight into the sink */
			gz_src g;
			g.ioc = &t->ioc;
			g.res = res;
			res->gzip = 1;
			res->body_bytes += (uint32_t)((size_t)r - i);
			gz_ret = wo_gunzip(g_gz_window, buf + i, (size_t)r - i, buf, sizeof buf, gz_read, &g, sink, sink_ctx);
			break;
		}
		if (in_body && i < (size_t)r && !stopped) {
			res->body_bytes += (uint32_t)((size_t)r - i);
			if (sink(sink_ctx, (const char *)buf + i, (size_t)r - i))
				stopped = 1;
		}
#ifdef RA_HTTPS_KEEP
		if (in_body && content_length >= 0 && (long)res->body_bytes >= content_length)
			break;                         /* all of it: the server won't close */
#endif
	}
	res->br_err = br_ssl_engine_last_error(&t->cc.eng);
	if (!in_body)
		return -3;
	if (gz) {
		if (gz_ret == WO_INFLATE_STOPPED)
			return -4;
		if (gz_ret != WO_INFLATE_OK)
			return gz_ret == WO_INFLATE_CUT ? -5 : -6;   /* cut off / not valid gzip */
		/* complete: the stream's last block arrived (no need for a length or close_notify) */
	}
	else if (stopped)
		return -4;
	else if (content_length >= 0 && (long)res->body_bytes < content_length)
		return -5;                     /* cut off */
	else if (content_length < 0 && res->br_err != BR_ERR_OK)
		return -5;                     /* no length given, and the connection ended without TLS's
		                                * close_notify (e.g. 31, an I/O error): cut off too */
	res->stage = 5;
#ifdef RA_HTTPS_KEEP
	t->open = res->open = !server_closes && !stopped && content_length >= 0 && (long)res->body_bytes == content_length &&
	                      res->br_err == BR_ERR_OK && (br_ssl_engine_current_state(&t->cc.eng) & BR_SSL_SENDAPP) != 0;
#endif
	{
		br_ssl_session_parameters now;
		br_ssl_engine_get_session_parameters(&t->cc.eng, &now);
		res->resumed = t->saved_ok && now.session_id_len && now.session_id_len == t->saved.session_id_len &&
		               !memcmp(now.session_id, t->saved.session_id, now.session_id_len);
		t->saved = now;
		t->saved_ok = now.session_id_len != 0;   /* no ID from the server: nothing to resume */
	}
	return 0;
}

#ifdef RA_HTTPS_KEEP
int  ra_https_is_open(void *ctx) { return (int)((tls_ctx *)ctx)->open; }
void ra_https_forget(void *ctx)  { ((tls_ctx *)ctx)->open = 0; }
#endif

int ra_https_post(void *ctx, const ra_io *io, const char *host, const char *path,
                  const char *user_agent, const char *content_type, const char *body,
                  const unsigned char *seed, size_t seed_len, uint32_t days, uint32_t secs,
                  ra_sink sink, void *sink_ctx, ra_https_result *res)
{
	int r = post_once(ctx, io, host, path, user_agent, content_type, body, seed, seed_len, days, secs,
	                  sink, sink_ctx, res);
	if (r != 0)
		((tls_ctx *)ctx)->saved_ok = 0;   /* after any failure, start the next one afresh */
	return r;
}
