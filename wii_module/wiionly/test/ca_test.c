/* Does ra_https.c accept the certificates of real sites, with and without ca_list.h?
 * Linux: gcc ca_test.c ../ra_https.c ../wo_inflate.c <BearSSL>. ca_test HOST...
 * Each host gets one small HTTPS request per setup. BearSSL error 62 = not trusted,
 * 56 = wrong host name. */
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "ra_https.h"
#include "ca_list.h"
static int rd(void *c, unsigned char *b, size_t n) { long r = recv(*(int *)c, b, n, 0); return r > 0 ? (int)r : -1; }
static int wr(void *c, const unsigned char *b, size_t n) { long r = send(*(int *)c, b, n, 0); return r > 0 ? (int)r : -1; }
static int sink(void *c, const char *d, size_t n) { (void)c; (void)d; (void)n; return 0; }
static void go(const char *ip_of, const char *name)
{
	struct addrinfo h = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *ai;
	struct timeval tv = { 15, 0 };
	void *tls = calloc(1, ra_https_ctx_size());
	unsigned char seed[32]; ra_https_result res; ra_io io; time_t now = time(0);
	FILE *f = fopen("/dev/urandom", "rb"); int s;
	if (fread(seed, 1, 32, f) != 32) exit(1);
	fclose(f); memset(&res, 0, sizeof res);
	if (getaddrinfo(ip_of, "443", &h, &ai)) { printf(" (no address)"); return; }
	s = socket(AF_INET, SOCK_STREAM, 0); setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
	if (connect(s, ai->ai_addr, ai->ai_addrlen)) { printf(" (no connection)"); return; }
	io.read = rd; io.write = wr; io.ctx = &s;
	ra_https_post(tls, &io, name, "/", "ca-test/1.0", "text/plain", "", seed, 32, (unsigned)(now / 86400 + 719528), (unsigned)(now % 86400), sink, 0, &res);
	close(s); free(tls); freeaddrinfo(ai);
	if (res.status > 0) printf(" trusted (HTTP %d)", res.status); else printf(" refused (error %d)", res.br_err);
}
int main(int n, char **a)
{
	static long long mem[RA_ANCHORS_SIZE / 8]; static unsigned char bad[sizeof ca_list + 1];
	int i; unsigned k, ok = 0;
	for (i = 1; i < n; i++) { printf("%-28.28s built-in only:", a[i]); go(a[i], a[i]); printf("\n"); }
	for (k = 0; k < sizeof ca_list; k++) ok += ra_https_set_anchors(ca_list, k, mem) != 0;            /* cut short anywhere */
	memcpy(bad, ca_list, sizeof ca_list); ok += ra_https_set_anchors(bad, sizeof bad, mem) != 0;       /* a byte too many */
	bad[5] = 200; ok += ra_https_set_anchors(bad, sizeof ca_list, mem) != 0;
	printf("broken lists accepted: %u\nfull list: %u trusted\n", ok, ra_https_set_anchors(ca_list, sizeof ca_list, mem));
	for (i = 1; i < n; i++) { printf("%-28.28s with the list:", a[i]); go(a[i], a[i]); printf("\n"); }
	printf("wrong name (must be refused, error 56):"); go(a[2], a[1]); printf("\n");   /* a[2] must be a server without a[1]'s certificate */
	return 0;
}
