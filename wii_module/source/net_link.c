/*
 * net_link.c — RA console link over Wi-Fi (RAMOD built with NET=1).
 *
 * Drop-in replacement for usb_link.c: the same five functions (ra_usb_init,
 * ra_usb_xfer, ra_usb_post, ra_usb_reap, ra_usb_posted), so main.c runs the
 * RA protocol unchanged, including the pipelined snapshot path. Instead of a
 * USB cable to an ESP32, the other end is the RA-WiiFi PC app over TCP, which
 * answers every request exactly as the ESP32's USB link does (ra_usb_link.cpp
 * in wii-ra-adapter): one reply per request, in order, byte for byte.
 *
 * Wire: every message both ways is a frame = u16 big-endian length + bytes.
 *   Wii -> PC, first frame after connecting: "WRA1" + 6-byte game ID +
 *     version + disc version (the hello), then the game's RetroAchievements
 *     hash (32 characters) if the hasher app has it. The PC app loads the
 *     game's achievements and answers with one frame: "RDY1" (ready; "RDY2" +
 *     stream id + last record + its read plan's size and CRC when it takes frame batches), "NON1" (nothing
 *     for this game: stay connected, but there is nothing to do) or
 *     "ERR1"+text (it then closes). ra_usb_init returns 0 only after "RDY".
 *   then: one frame per RA request, one frame per RA reply.
 *
 * Threads: a network thread brings Wi-Fi up (same order as libogc's
 * net_init: NCD link status, KD start-up, socket
 * start-up, wait for an address), listens on TCP port RA_NET_TCP_PORT and
 * answers "WIIRA?" discovery broadcasts on UDP RA_NET_UDP_PORT. The RA
 * thread does its own sends and receives on the accepted socket, through its
 * own /dev/net/ip/top handle (IPC calls on one handle from two threads are
 * avoided).
 *
 * Implements the usb_link.c contract by odelot (wii-ra-adapter / d2x-cios fork). GPLv3.
 */

#include <string.h>

#include "ios.h"
#include "ipc.h"
#include "syscalls.h"
#include "types.h"

#include "ra_build.h"
#include "swi_mload.h"
#include "vi.h"
#include "usb_link.h"
#include "extras.h"

#if RA_LINK_NET

#define RA_NET_TCP_PORT  47831
#define RA_NET_UDP_PORT  47830
#define NET_VERSION      4   /* 2: can stream frame batches (the app answers "RDY2"); 3: sends the hash;
                              * 4: follows a read plan (ra_plan.h) */
#define RA_USB_EIDLE     (-305)   /* reap with nothing posted (as usb_link.c) */

#define ALIGNED32 __attribute__((aligned(32)))

/* Socket ioctls (libogc network_wii.c, Dolphin IOS/Network/IP/Top.cpp). */
enum {
	SO_ACCEPT = 1, SO_BIND = 2, SO_CLOSE = 3, SO_SETSOCKOPT = 9,
	SO_LISTEN = 10, SO_POLL = 11, SOV_RECVFROM = 12, SOV_SENDTO = 13,
	SO_SOCKET = 15, SO_GETHOSTID = 16, SO_STARTUP = 0x1F,
};
#define AF_INET      2
#define SOCK_STREAM  1
#define SOCK_DGRAM   2
#define SOL_SOCKET   0xFFFF
#define SO_REUSEADDR 0x0004
#define POLL_IN      0x0003
#define POLL_ERR     0x0020
#define POLL_HUP     0x0040
#define POLL_NVAL    0x0080
#define E_AGAIN      (-6)     /* IOS EAGAIN/EWOULDBLOCK */
#define IPPROTO_TCP      6
#define TCP_NODELAY      1
#define WII_TCP_NODELAY  0x2001   /* the Wii stack's own number */
/* Shortest wait for a reply. The module's 50 ms suits the USB cable; Wi-Fi
 * replies are often later, and every timeout costs a retry or a frame. */
#define NET_MIN_TIMEOUT_MS  250

typedef struct {
	s32 socket;
	u32 events;
	u32 revents;
} pollsd;

void ra_sleep(s32 time_ms);   /* main.c */

/* ---- state shared by the two threads ------------------------------------- */
static volatile s32 g_client = -1;   /* accepted socket (net thread sets it) */
static volatile u32 g_client_gen;    /* bumped on every new connection */
static volatile u32 g_ip;
static volatile u8  g_net_up;
static volatile u8  g_link_ok;       /* RA thread: the app answered hello and the link works */
static volatile u32 g_top_gen;       /* bumped when the net thread restarts Wi-Fi */
static u8  g_thread_started;
static u8  g_game_id[8];
/* What the app said in its last "ready" (RA thread). */
static u32 g_hello_gen, g_peer_stream, g_peer_id, g_peer_last, g_peer_plan, g_peer_plan_crc;

/* The app's read plan: its number of nodes (0 = it has none for this game) and its CRC. */
u32 ra_net_plan(u32 *crc)
{
	*crc = g_peer_plan_crc;
	return g_peer_plan;
}

u32 ra_net_peer(u32 *stream, u32 *id, u32 *last)
{
	*stream = g_peer_stream;
	*id = g_peer_id;
	*last = g_peer_last;
	return g_hello_gen;
}

/* ---- network thread: Wi-Fi bring-up, listener, discovery ----------------- */
static s32 n_top = -1;
static u32 n_params[16] ALIGNED32;
static u8  n_addr[32] ALIGNED32;
static pollsd n_poll[4] ALIGNED32;
static u8  n_io[128] ALIGNED32;
static u8  n_kd[32] ALIGNED32;
static u8  n_ncd[32] ALIGNED32;
static u8  n_stack[0x800] ALIGNED32;

static const char kd_path[]  ALIGNED32 = "/dev/net/kd/request";
static const char ncd_path[] ALIGNED32 = "/dev/net/ncd/manage";
static const char top_path[] ALIGNED32 = "/dev/net/ip/top";

/* Buffers the network service fills are written by this same ARM CPU: write
 * back and discard BEFORE the call, never after (see the IOS cache rules). */
static void out_ready(void *p, u32 len)
{
	os_sync_after_write(p, len);
	os_sync_before_read(p, len);
}

static s32 ioctl_on(s32 fd, s32 req, void *in, u32 inlen, void *out, u32 outlen)
{
	if (in) os_sync_after_write(in, inlen);
	if (out) out_ready(out, outlen);
	return os_ioctl(fd, req, in, inlen, out, outlen);
}

static void make_addr(u8 *a, u32 ip, u16 port)
{
	memset(a, 0, 28);
	a[0] = 8;
	a[1] = AF_INET;
	a[2] = (u8)(port >> 8);
	a[3] = (u8)port;
	a[4] = (u8)(ip >> 24);
	a[5] = (u8)(ip >> 16);
	a[6] = (u8)(ip >> 8);
	a[7] = (u8)ip;
}

static s32 so_socket(u32 type)
{
	n_params[0] = AF_INET;
	n_params[1] = type;
	n_params[2] = 0;
	return ioctl_on(n_top, SO_SOCKET, n_params, 12, 0, 0);
}

static s32 so_close_on(s32 fd, u32 *params, s32 s)
{
	params[0] = (u32)s;
	return ioctl_on(fd, SO_CLOSE, params, 4, 0, 0);
}

static s32 so_setsockopt(s32 s, u32 level, u32 opt, u32 val)
{
	memset(n_params, 0, 40);
	n_params[0] = (u32)s;
	n_params[1] = level;
	n_params[2] = opt;
	n_params[3] = 4;
	n_params[4] = val;
	return ioctl_on(n_top, SO_SETSOCKOPT, n_params, 40, 0, 0);
}

static s32 so_bind(s32 s, u16 port)
{
	memset(n_params, 0, 36);
	n_params[0] = (u32)s;
	n_params[1] = 1;
	make_addr((u8 *)&n_params[2], 0, port);
	return ioctl_on(n_top, SO_BIND, n_params, 36, 0, 0);
}

static s32 so_listen(s32 s, u32 backlog)
{
	n_params[0] = (u32)s;
	n_params[1] = backlog;
	return ioctl_on(n_top, SO_LISTEN, n_params, 8, 0, 0);
}

static s32 so_accept(s32 s)
{
	n_params[0] = (u32)s;
	memset(n_addr, 0, 8);
	n_addr[0] = 8;
	return ioctl_on(n_top, SO_ACCEPT, n_params, 4, n_addr, 8);
}

static s32 so_poll_on(s32 fd, u32 *params, pollsd *fds, u32 n, u32 timeout_ms)
{
	params[0] = 0;
	params[1] = timeout_ms;
	return ioctl_on(fd, SO_POLL, params, 8, fds, n * sizeof(pollsd));
}

static s32 so_recv_on(s32 fd, u32 *params, s32 s, u8 *buf, u32 len, u8 *from)
{
	ioctlv v[3];
	params[0] = (u32)s;
	params[1] = 0;
	v[0].data = params;
	v[0].len = 8;
	v[1].data = buf;
	v[1].len = len;
	v[2].data = from;
	v[2].len = from ? 8 : 0;
	if (from) {
		memset(from, 0, 8);
		from[0] = 8;
		out_ready(from, 8);
	}
	os_sync_after_write(params, 8);
	out_ready(buf, len);
	return os_ioctlv(fd, SOV_RECVFROM, 1, 2, v);
}

static s32 so_send_on(s32 fd, u32 *params, s32 s, const u8 *buf, u32 len, const u8 *to)
{
	ioctlv v[2];
	memset(params, 0, 40);
	params[0] = (u32)s;
	params[2] = to ? 1 : 0;
	if (to) memcpy(&params[3], to, 8);
	v[0].data = (void *)buf;
	v[0].len = len;
	v[1].data = params;
	v[1].len = 40;
	os_sync_after_write((void *)buf, len);
	os_sync_after_write(params, 40);
	return os_ioctlv(fd, SOV_SENDTO, 2, 0, v);
}

static s32 be32s(const u8 *p)
{
	return (s32)(((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | p[3]);
}

/* libogc net_init order: NCD link status wakes the wireless interface with
 * the console's saved settings (needed after a HOME Menu Reset), then KD
 * start-up, socket start-up, then wait for an address. */
/* The network thread's own sleep. main.c's ra_sleep builds its timer queue in
 * one static buffer, which is only safe for one thread: two threads sleeping at
 * once would create kernel queues on the same memory and corrupt IOS. */
static void n_sleep(s32 time_ms)
{
	static u32 q_buf[4] ALIGNED32;
	s32 q = os_message_queue_create(q_buf, 4);
	s32 t;
	u32 msg = 0;
	if (q < 0)
		return;
	t = os_create_timer(time_ms * 1000, 0, q, 0x778);
	if (t >= 0) {
		while (msg != 0x778)
			os_message_queue_receive(q, &msg, 0);
		os_destroy_timer(t);
	}
	os_message_queue_destroy(q);
}

static int net_startup(void)
{
	s32 fd = -1, r, i;
	ioctlv v[1];

	for (i = 0; i < 75; i++) {           /* up to 15 s for NCD to register */
		fd = os_open(ncd_path, 0);
		if (fd >= 0 || fd != -6) break;
		n_sleep(200);
	}
	if (fd >= 0) {
		v[0].data = n_ncd;
		v[0].len = sizeof(n_ncd);
		out_ready(n_ncd, sizeof(n_ncd));
		(void)os_ioctlv(fd, 7, 0, 1, v);  /* GETLINKSTATUS */
		os_close(fd);
		n_sleep(2000);                   /* interface comes up in the background */
	}

	fd = os_open(kd_path, 0);
	if (fd >= 0) {
		for (i = 0; i < 50; i++) {        /* one start-up; retry only "busy" (-29) */
			out_ready(n_kd, 32);
			r = os_ioctl(fd, 6, 0, 0, n_kd, 32);
			if (r == 0 && be32s(n_kd) == -29) {
				n_sleep(100);
				continue;
			}
			break;
		}
		os_close(fd);
	}

	for (i = 0; i < 50 && n_top < 0; i++) {
		n_top = os_open(top_path, 0);
		if (n_top < 0) n_sleep(200);
	}
	if (n_top < 0)
		return 0;
	(void)ioctl_on(n_top, SO_STARTUP, 0, 0, 0, 0);
	for (i = 0; i < 60; i++) {            /* up to 30 s */
		u32 ip = (u32)ioctl_on(n_top, SO_GETHOSTID, 0, 0, 0, 0);
		if (ip && ip != 0xFFFFFFFFu) {
			g_ip = ip;
			return 1;
		}
		n_sleep(500);
	}
	return 0;
}

static s32 make_listener(s32 *usock)
{
	s32 l = so_socket(SOCK_STREAM), u;
	if (l < 0) return l;
	(void)so_setsockopt(l, SOL_SOCKET, SO_REUSEADDR, 1);
	if (so_bind(l, RA_NET_TCP_PORT) < 0 || so_listen(l, 1) < 0) {
		so_close_on(n_top, n_params, l);
		return -1;
	}
	u = so_socket(SOCK_DGRAM);
	if (u >= 0 && so_bind(u, RA_NET_UDP_PORT) < 0) {
		so_close_on(n_top, n_params, u);
		u = -1;
	}
	*usock = u;
	return l;
}

/* "WIIRA?" -> "WIIRA!" v ip[4] tcpport[2] gameid[6] */
static int handle_discovery(s32 udp)
{
	static u8 from[8] ALIGNED32;
	static u8 reply[32] ALIGNED32;
	u32 ip = g_ip;
	s32 n = so_recv_on(n_top, n_params, udp, n_io, 64, from);
	if (n < 6 || memcmp(n_io, "WIIRA?", 6) != 0)
		return 0;
	memcpy(reply, "WIIRA!", 6);
	reply[6] = NET_VERSION;
	reply[7] = (u8)(ip >> 24);
	reply[8] = (u8)(ip >> 16);
	reply[9] = (u8)(ip >> 8);
	reply[10] = (u8)ip;
	reply[11] = (u8)(RA_NET_TCP_PORT >> 8);
	reply[12] = (u8)RA_NET_TCP_PORT;
	memcpy(reply + 13, g_game_id, 6);
	(void)so_send_on(n_top, n_params, udp, reply, 19, from);
	return 1;
}

/* Milliseconds since the first call, from the Hollywood timer (~1.9 MHz). */
static u32 n_clock_ms(void)
{
	static u32 last, acc, ms;
	u32 t = vi_read_hw_timer();
	if (!last)
		last = t;
	acc += t - last;
	last = t;
	ms += acc / 1898u;
	acc %= 1898u;
	return ms;
}

static u32 net_thread(void *arg)
{
	s32 lsock = -1, usock = -1, c, r, nfd;
	u32 now, last_conn = 0, last_search = 0, wedged = 0, accept_fails = 0;
	(void)arg;

	while (!net_startup())
		n_sleep(3000);
	g_net_up = 1;
	Swi_LedOn();   /* one long flash = Wi-Fi up, waiting for the PC app */
	n_sleep(1000);
	Swi_LedOff();
	last_conn = n_clock_ms();

	for (;;) {
		if (lsock < 0) {
			lsock = make_listener(&usock);
			if (lsock < 0) {
				n_sleep(1000);
				continue;
			}
		}
		n_poll[0].socket = lsock;
		n_poll[0].events = POLL_IN;
		n_poll[0].revents = 0;
		nfd = 1;
		if (usock >= 0) {
			n_poll[1].socket = usock;
			n_poll[1].events = POLL_IN;
			n_poll[1].revents = 0;
			nfd = 2;
		}
		r = so_poll_on(n_top, n_params, n_poll, nfd, 1000);
		now = n_clock_ms();
		if (g_link_ok) {
			last_conn = now;
			wedged = 0;
		}
		if (r < 0) {
			n_sleep(500);
			continue;
		}
		if (nfd == 2 && (n_poll[1].revents & POLL_IN) && handle_discovery(usock))
			last_search = now;
		if (n_poll[0].revents & (POLL_ERR | POLL_HUP | POLL_NVAL))
			goto rebuild;
		if (n_poll[0].revents & POLL_IN) {
			c = so_accept(lsock);
			if (c >= 0) {
				accept_fails = 0;
				last_conn = now;
				/* Send small frames at once: without this the stack holds each
				 * frame's second piece until the PC acknowledges the first,
				 * which Windows delays by up to 200 ms. */
				if (so_setsockopt(c, IPPROTO_TCP, TCP_NODELAY, 1) < 0)
					(void)so_setsockopt(c, IPPROTO_TCP, WII_TCP_NODELAY, 1);
				/* The newest app connection wins. The RA thread closes the one it
				 * was using when it adopts this one (closing it here could hit a
				 * socket number that was already closed and handed out again). */
				g_client = c;
				g_client_gen++;
			} else {
				n_sleep(100);   /* don't spin on a failing accept */
				if (++accept_fails >= 10)
					goto rebuild;
			}
		}
		/* The app can find the Wii (discovery answers) but no connection has
		 * worked for 15 s: after a Wi-Fi hiccup the TCP side can stay dead
		 * while UDP still works (seen in testing). Rebuild the sockets;
		 * if that keeps happening, restart Wi-Fi. */
		if (!g_link_ok && last_search && now - last_search < 5000u && now - last_conn >= 15000u) {
			last_conn = now;
			if (++wedged >= 3) {
				wedged = 0;
				so_close_on(n_top, n_params, lsock);
				if (usock >= 0) so_close_on(n_top, n_params, usock);
				lsock = usock = -1;
				g_net_up = 0;
				g_top_gen++;
				os_close(n_top);
				n_top = -1;
				n_sleep(1000);
				while (!net_startup())
					n_sleep(3000);
				g_net_up = 1;
				last_conn = n_clock_ms();
				continue;
			}
			goto rebuild;
		}
		continue;
rebuild:
		accept_fails = 0;
		so_close_on(n_top, n_params, lsock);
		if (usock >= 0) so_close_on(n_top, n_params, usock);
		lsock = usock = -1;
		n_sleep(500);
	}
	return 0;
}

/* ---- RA thread side: frames on the accepted socket ----------------------- */
static s32 r_top = -1;
static u32 r_params[16] ALIGNED32;
static pollsd r_poll[1] ALIGNED32;
#define RX_CAP 4352   /* the largest reply: a 4 KB chunk (4118 bytes) + its length */
static u8  r_rx[RX_CAP] ALIGNED32;                   /* receive accumulator */
static u32 r_rx_len;
static s32 r_sock = -1;      /* socket the RA thread is using */
static u32 r_gen;            /* g_client_gen it belongs to */
static u8  r_ready;          /* hello answered with RDY1 */
void ra_net_read_game_id(u8 *out);

/* Exchanges on the wire whose replies the RA thread still owes a read:
 * replies arrive in request order, so they are matched by counting. */
static u32 owed_drop;        /* timed-out blocking exchanges: drop their replies */
static u8  post_open;        /* a posted snapshot is waiting for its reply */
static u8  post_ready;
static s32 post_res;
static u8 *post_rx;
static u32 post_cap;

static void link_reset(void)
{
	if (r_sock >= 0 && r_top >= 0)
		so_close_on(r_top, r_params, r_sock);
	r_sock = -1;
	r_ready = 0;
	g_link_ok = 0;
	r_rx_len = 0;
	owed_drop = 0;
	if (post_open) {
		post_ready = 1;
		post_res = RA_USB_EDEAD;
	}
}

static s32 send_all(const u8 *buf, u32 len)
{
	u32 off = 0;
	s32 r, tries = 0;
	while (off < len) {
		u32 n = len - off;
		if (n > 1400) n = 1400;
		r = so_send_on(r_top, r_params, r_sock, buf + off, n, NULL);
		if (r > 0) {
			off += (u32)r;
			tries = 0;
			continue;
		}
		if (r == E_AGAIN && ++tries < 100) {
			ra_sleep(2);
			continue;
		}
		return RA_USB_EDEAD;
	}
	return 0;
}

/* A frame goes out as one send when it fits (length + data in one segment),
 * else as the first 1398 bytes with the length, then the rest. */
static u8 r_tx[1400] ALIGNED32;

static s32 send_frame(const void *data, u32 len)
{
	s32 r;
	u32 first;
	if (len > RA_USB_TX_MAX)
		return RA_USB_EBUF;
	first = len < sizeof(r_tx) - 2 ? len : sizeof(r_tx) - 2;
	r_tx[0] = (u8)(len >> 8);
	r_tx[1] = (u8)len;
	memcpy(r_tx + 2, data, first);
	r = send_all(r_tx, first + 2);
	if (r < 0 || first == len)
		return r;
	return send_all((const u8 *)data + first, len - first);
}

/* One complete frame at the head of the accumulator? Its length, else -1. */
static s32 frame_ready(void)
{
	u32 n;
	if (r_rx_len < 2) return -1;
	n = ((u32)r_rx[0] << 8) | r_rx[1];
	return (r_rx_len >= n + 2) ? (s32)n : -1;
}

static void frame_pop(u32 n)
{
	u32 total = n + 2;
	u32 i;
	for (i = 0; i + total < r_rx_len; i++)   /* no memmove in this libc */
		r_rx[i] = r_rx[i + total];
	r_rx_len -= total;
}

/* Read until a complete frame is buffered, at most timeout_ms (0 = only
 * what's already here). Returns its length, RA_USB_ETIMEOUT or EDEAD. */
static s32 recv_frame(u32 timeout_ms)
{
	s32 n, r;
	u32 waited = 0;
	for (;;) {
		n = frame_ready();
		if (n >= 0) return n;
		if (r_rx_len >= RX_CAP) return RA_USB_EDEAD;   /* corrupt stream */
		r_poll[0].socket = r_sock;
		r_poll[0].events = POLL_IN;
		r_poll[0].revents = 0;
		r = so_poll_on(r_top, r_params, r_poll, 1, timeout_ms > waited ? timeout_ms - waited : 0);
		if (r < 0) return RA_USB_EDEAD;
		if (r_poll[0].revents & (POLL_ERR | POLL_NVAL)) return RA_USB_EDEAD;
		if (!(r_poll[0].revents & (POLL_IN | POLL_HUP))) {
			if (waited >= timeout_ms) return RA_USB_ETIMEOUT;
			waited = timeout_ms;   /* the poll waited the rest */
			continue;
		}
		r = so_recv_on(r_top, r_params, r_sock, r_rx + r_rx_len, RX_CAP - r_rx_len, NULL);
		if (r <= 0) return RA_USB_EDEAD;   /* 0 = the app closed the connection */
		r_rx_len += (u32)r;
	}
}

/* Consume replies the RA thread owes before it may read a new one: the
 * posted snapshot's (kept for ra_usb_reap) and dropped late ones. */
static s32 settle(u32 timeout_ms)
{
	s32 n;
	while (post_open && !post_ready) {
		n = recv_frame(timeout_ms);
		if (n < 0) return n;
		if (owed_drop) {        /* an older exchange's late reply comes first */
			frame_pop((u32)n);
			owed_drop--;
			continue;
		}
		memset(post_rx, 0, post_cap);
		memcpy(post_rx, r_rx + 2, (u32)n < post_cap ? (u32)n : post_cap);
		frame_pop((u32)n);
		post_ready = 1;
		post_res = 0;
	}
	while (owed_drop) {
		n = recv_frame(timeout_ms);
		if (n < 0) return n;
		frame_pop((u32)n);
		owed_drop--;
	}
	return 0;
}

static s32 dead(s32 r)
{
	if (r == RA_USB_EDEAD)
		link_reset();
	return r;
}

/* The game ID at the start of MEM1 (physical 0). Read through an asm barrier:
 * GCC treats a load from address 0 as a null dereference and traps it. */
void ra_net_read_game_id(u8 *out)
{
	const volatile u8 *p;
	u32 i;
	__asm__ volatile("mov %0, #0" : "=r"(p));
	os_sync_before_read((void *)0, 32);
	for (i = 0; i < 6; i++)
		out[i] = p[i];
}

/* Say hello on the newest app connection and wait up to wait_ms for "ready"
 * (0 = as long as that connection lasts). 0: ready. */
static s32 hello_once(u32 wait_ms)
{
	static u8 hello[44];
	static u8 failed;            /* no loading dots again after a failed try: they'd flash */
	const char *hash = ra_extras_hash();
	s32 n;
	u32 waited = 0;

	link_reset();
	r_sock = g_client;
	r_gen = g_client_gen;
	ra_net_read_game_id(g_game_id);
	memcpy(hello, "WRA1", 4);
	memcpy(hello + 4, g_game_id, 6);
	hello[10] = NET_VERSION;
	hello[11] = (u8)ra_extras_disc_version();
	if (hash)
		memcpy(hello + 12, hash, 32);
	if (send_frame(hello, hash ? 44 : 12) < 0) {
		link_reset();
		return RA_USB_EDEAD;
	}
	if (!wait_ms && !failed)
		ra_extras_icon(EXTRA_ICON_LOADING);
	for (;;) {   /* the app may take a while: it logs in and downloads the set */
		ra_extras_step();
		n = recv_frame(200);
		if (n == RA_USB_ETIMEOUT) {
			waited += 200;
			if (g_client_gen != r_gen || (wait_ms && waited >= wait_ms))
				break;
			continue;
		}
		if (n < 0)
			break;
		if (n >= 4 && memcmp(r_rx + 2, "RDY", 3) == 0 && (r_rx[2 + 3] == '1' || r_rx[2 + 3] == '2')) {
			g_peer_stream = 0;
			g_peer_id = g_peer_last = g_peer_plan = g_peer_plan_crc = 0;
			if (n >= 12 && r_rx[2 + 3] == '2') {   /* "RDY2" + u32 stream id + u32 last record */
				g_peer_stream = 1;
				g_peer_id = be32s(r_rx + 2 + 4);
				g_peer_last = be32s(r_rx + 2 + 8);
				if (n >= 20) {                     /* + u32 nodes + u32 CRC of the read plan */
					g_peer_plan = be32s(r_rx + 2 + 12);
					g_peer_plan_crc = be32s(r_rx + 2 + 16);
				}
			}
			g_hello_gen++;
			frame_pop((u32)n);
			r_ready = 1;
			g_link_ok = 1;
			failed = 0;
			return 0;
		}
		if (n >= 4 && memcmp(r_rx + 2, "NON1", 4) == 0) {   /* no achievements for this game */
			frame_pop((u32)n);
			g_link_ok = 1;       /* (the connection is fine: nothing to repair) */
			ra_extras_icon(EXTRA_ICON_NONE);
			continue;
		}
		frame_pop((u32)n);
		break;   /* ERR1 or junk */
	}
	if (!wait_ms && !failed) {
		failed = 1;
		ra_extras_icon(EXTRA_ICON_NONE);
	}
	link_reset();
	return RA_USB_EDEAD;
}

/* Wait for the app and its "ready". Blocks until then: the caller would
 * otherwise blink the disc-slot LED on every failed round. */
static void top_check(void);

s32 ra_usb_init(void)
{
	if (r_ready && r_sock >= 0 && r_gen == g_client_gen)
		return 0;
#if RA_NET_DISABLED
	/* Test build: everything up to Wi-Fi, then stay idle for good. */
	for (;;)
		ra_sleep(60000);
#endif
	if (!g_thread_started) {
		s32 id;
		ra_net_read_game_id(g_game_id);
		id = os_thread_create(net_thread, NULL, n_stack + sizeof(n_stack), sizeof(n_stack),
		                      os_thread_get_priority(os_get_thread_id()), 0);
		if (id >= 0) os_thread_continue(id);
		g_thread_started = 1;
	}
	for (;;) {
		top_check();
		while (!g_net_up) {
			ra_extras_step();
			ra_sleep(200);
		}
		if (r_top < 0) {
			r_top = os_open(top_path, 0);
			if (r_top < 0) {
				ra_sleep(500);
				continue;
			}
		}
		while (g_client < 0 || g_client_gen == r_gen) {
			ra_extras_step();
			ra_sleep(100);
		}
		if (hello_once(0) == 0)
			return 0;
		ra_sleep(500);
	}
}

/* Mid-game: the app went away and a new connection came in. Greet it (it
 * already has the game loaded, or loads it now); the app then resends the
 * watchlist, as it does for any connection whose first snapshot it can't
 * match. Never blocks long when nobody new is there. */
static u32 r_top_gen;

/* After the net thread restarted Wi-Fi: drop our handle and connection. */
static void top_check(void)
{
	if (r_top_gen == g_top_gen)
		return;
	link_reset();
	if (r_top >= 0)
		os_close(r_top);
	r_top = -1;
	r_top_gen = g_top_gen;
}

static int relink(void)
{
	top_check();
	if (r_ready && r_sock >= 0 && r_gen == g_client_gen)
		return 1;
	if (g_client < 0 || g_client_gen == r_gen || !g_net_up)
		return 0;
	if (r_top < 0) {
		r_top = os_open(top_path, 0);
		if (r_top < 0)
			return 0;
	}
	return hello_once(15000) == 0;
}

void ra_usb_kick_ehci(void)
{
}

s32 ra_usb_xfer(const void *tx, u32 tx_len, void *rx, u32 rx_len, u32 skip, u32 timeout_ms)
{
	s32 r, n;
	u32 c;

	if (timeout_ms && timeout_ms < NET_MIN_TIMEOUT_MS)
		timeout_ms = NET_MIN_TIMEOUT_MS;
	if (!relink())
		return RA_USB_EDEAD;
	r = settle(timeout_ms);
	if (r < 0) {
		if (r == RA_USB_ETIMEOUT) return RA_USB_EBUSY;
		return dead(r);
	}
	r = send_frame(tx, tx_len);
	if (r < 0)
		return dead(r);
	n = recv_frame(timeout_ms);
	if (n == RA_USB_ETIMEOUT) {
		owed_drop++;           /* its reply comes later: drop it then */
		return RA_USB_ETIMEOUT;
	}
	if (n < 0)
		return dead(n);
	if (rx && rx_len) {
		memset(rx, 0, rx_len);
		if ((u32)n > skip) {
			c = (u32)n - skip;
			if (c > rx_len) c = rx_len;
			memcpy(rx, r_rx + 2 + skip, c);
		}
	}
	frame_pop((u32)n);
	return 0;
}

s32 ra_usb_post(void *tx, u32 tx_len, void *rx, u32 rx_cap)
{
	s32 r;

	if (!relink())
		return RA_USB_EDEAD;
	if (post_open)
		return RA_USB_EBUSY;
	r = settle(0);
	if (r == RA_USB_ETIMEOUT && owed_drop)
		return RA_USB_EBUSY;
	if (r < 0 && r != RA_USB_ETIMEOUT)
		return dead(r);
	r = send_frame(tx, tx_len);
	if (r < 0)
		return dead(r);
	post_rx = (u8 *)rx;
	post_cap = rx_cap;
	post_open = 1;
	post_ready = 0;
	return 0;
}

s32 ra_usb_reap(u32 timeout_ms)
{
	s32 r;

	if (timeout_ms && timeout_ms < NET_MIN_TIMEOUT_MS)
		timeout_ms = NET_MIN_TIMEOUT_MS;

	if (!post_open)
		return RA_USB_EIDLE;
	if (!post_ready) {
		r = settle(timeout_ms ? timeout_ms : 1);
		if (r == RA_USB_ETIMEOUT)
			return r;              /* still in flight */
		if (r < 0) {
			(void)dead(r);
			post_ready = 1;
			post_res = r;
		}
	}
	post_open = 0;
	post_ready = 0;
	return post_res;
}

u32 ra_usb_posted(void)
{
	return post_open;
}

#endif /* RA_LINK_NET */
