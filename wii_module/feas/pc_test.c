/* PC check of ra_tls.c: the same TLS code the Wii test module runs. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <stdio.h>
#include <time.h>
#include "ra_tls.h"

static int s_read(void *ctx, unsigned char *b, size_t n)
{ int r = recv(*(SOCKET *)ctx, (char *)b, (int)n, 0); return r > 0 ? r : -1; }
static int s_write(void *ctx, const unsigned char *b, size_t n)
{ int r = send(*(SOCKET *)ctx, (const char *)b, (int)n, 0); return r > 0 ? r : -1; }

int main(int argc, char **argv)
{
	WSADATA w; struct addrinfo h = {0}, *ai; SOCKET s; unsigned char seed[32];
	static char out[2048]; ra_tls_stats st; ra_io io; time_t now = time(NULL); int r;
	WSAStartup(MAKEWORD(2, 2), &w);
	h.ai_family = AF_INET; h.ai_socktype = SOCK_STREAM;
	if (getaddrinfo("retroachievements.org", "443", &h, &ai)) { puts("dns failed"); return 1; }
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (connect(s, ai->ai_addr, (int)ai->ai_addrlen)) { puts("connect failed"); return 1; }
	BCryptGenRandom(NULL, seed, sizeof seed, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
	io.read = s_read; io.write = s_write; io.ctx = &s;
	r = ra_tls_post(&io, "retroachievements.org", "/dorequest.php",
	                "r=gameid&m=239aff994ae430e60f42a37e1e941f13", seed, sizeof seed,
	                (uint32_t)(now / 86400 + 719528 + (argc > 1 ? 4000 : 0)), (uint32_t)(now % 86400), out, sizeof out, &st);
	printf("result %d stage %u br_err %d bytes %u tls_ram %u\n---\n%s\n", r, st.stage, st.br_err, st.bytes,
	       ra_tls_ram_bytes(), out);
	return r > 0 ? 0 : 1;
}
