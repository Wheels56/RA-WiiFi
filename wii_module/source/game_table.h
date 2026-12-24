/* game_table.h: the game ID -> hash table the hasher app saves (both RA-WiiFi modules).
 * Include after the IOS headers and swi_mload.h. Everything here is for one thread only. */
#ifndef GAME_TABLE_H
#define GAME_TABLE_H

/* ---- the game table the hasher app saves on NAND ----
 * /shared2/rawifi.txt: lines "ID VV hash" (VV = disc version, hex). Read in
 * small pieces so the module needs no big buffer. */
static const char nand_path[] ALIGNED32 = "/shared2/rawifi.txt";
static char  g_nand_hash[33];
static s32   g_nand_state;      /* 1 found, 0 not in the file, <0 open/read error */
static u32   g_nand_lines, g_disc_ver;
static const char *g_hash_from = "none";

static int hexv(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* one line: "RLGE64 01 239aff994ae430e60f42a37e1e941f13" */
static int nand_line(const char *l, u32 n, const u8 *id, u32 ver)
{
	u32 i, v;
	if (n < 6 + 1 + 2 + 1 + 32) return 0;
	g_nand_lines++;
	if (memcmp(l, id, 6) || l[6] != ' ' || l[9] != ' ') return 0;
	if (hexv(l[7]) < 0 || hexv(l[8]) < 0) return 0;
	v = (u32)(hexv(l[7]) * 16 + hexv(l[8]));
	if (v != ver) return 0;
	for (i = 0; i < 32; i++) {
		if (hexv(l[10 + i]) < 0) return 0;
		g_nand_hash[i] = l[10 + i] >= 'A' && l[10 + i] <= 'F' ? l[10 + i] + 32 : l[10 + i];
	}
	g_nand_hash[32] = 0;
	return 1;
}

/* Open one of the hasher's files on the Wii's own NAND. With "full" NAND
 * emulation (USB games can have it) d2x sends "/..." to the USB drive, where these
 * files aren't; "#..." is its name for the real NAND, for threads with that right.
 * Another cIOS has no such name: then the plain path. */
static s32 open_nand(const char *path)
{
	static char real[32] ALIGNED32;
	s32 fd;
	u32 i;
	Swi_MLoad(36, (u32)os_get_thread_id(), 1, 0);      /* TID_RIGHTS_FORCE_REAL_NAND */
	for (i = 0; path[i] && i < sizeof real - 1; i++) real[i] = path[i];
	real[i] = 0;
	real[0] = '#';
	fd = os_open(real, 1);
	return fd >= 0 ? fd : os_open(path, 1);
}

static char g_nand_buf[512] ALIGNED32;      /* for reading NAND files (frame thread only) */

static s32 nand_lookup(const u8 *id, u32 ver)
{
	char *const buf = g_nand_buf;
	static char line[64];
	u32 ll = 0, i;
	s32 fd, n, found = 0;
	fd = open_nand(nand_path);
	if (fd < 0) return fd;
	while (!found && (n = os_read(fd, buf, sizeof g_nand_buf)) > 0) {
		for (i = 0; i < (u32)n && !found; i++) {
			if (buf[i] == '\n') { found = nand_line(line, ll, id, ver); ll = 0; }
			else if (ll < sizeof line - 1) line[ll++] = buf[i];
		}
	}
	if (!found && ll) found = nand_line(line, ll, id, ver);
	os_close(fd);
	return found;
}

#endif
