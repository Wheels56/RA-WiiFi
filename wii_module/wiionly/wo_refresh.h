/* wo_refresh.h: runs our code file (frame counter, icons) for games that don't
 * hand over a new picture every frame.
 *
 * USB Loader GX's hook runs the code at the end of VISetNextFrameBuffer(). A
 * game with a single picture buffer (Call of Duty: Modern Warfare - Reflex)
 * calls that once, at start-up: it then copies each finished frame into the
 * same buffer, just after a screen refresh starts. An icon has to be drawn
 * after that copy and before the TV's beam gets to the corner.
 *
 * So a small routine goes in front of the game's video interrupt handler, in
 * the system's handler table (same address in every game). At each refresh it
 * asks the video chip for one more interrupt, 3/4 of the picture on, with one of
 * its spare "display interrupts"; that one runs the loader's code handler, so
 * the counter still goes up once a refresh. The beam gets to the icon about 2 ms
 * later: as late as is safe, because a copy that comes after us would wipe the
 * icon for one refresh.
 *
 * Only for games whose own hook has hardly ever run. If the counter then goes
 * up too fast, the game's own hook runs as well: ours is taken out for good.
 *
 * Needs RF_RD(a), RF_WR(a, v) (words of game memory), RF_FRESH(a) (drop our
 * cached copy of the line) and RF_FLUSH(a) (write the line back). */
#ifndef WO_REFRESH_H
#define WO_REFRESH_H

#define RF_TABLE    0x000030A0u      /* handler table 0x80003040, entry 24: video */
#define RF_CODE     0x00001500u      /* between two exception vectors: unused */
#define RF_HANDLER  0x000018A8u      /* the loader's code handler */
#define RF_FEW      60u              /* own-hook runs that still mean "not every frame" */

/* test/refresh/stub.S, assembled:
 * - our interrupt pending? switch it off, remember it
 * - start of a refresh (either of the two)? ask for ours: the line that refresh
 *   was set for + 3/4 of the picture's height. Not from the beam position
 *   register (0xCC00202C): on a real Wii it still showed the line of our last
 *   interrupt here, not the current one, so refreshes were skipped (Dolphin
 *   shows the current line). The line number runs through two refreshes: they
 *   start at lines 1 and 263 in 480i, 1 and 526 in 480p.
 * - any interrupt of the game's? call its handler
 * - ours? run the code handler, with floating point on: it uses it right after
 *   switching it on, without the isync a real processor needs, and a fault in
 *   here overwrites the paused program's saved state (it froze) */
static const u32 rf_code[] = {
#ifdef WO_PEEK
	/* test builds: also logs each interrupt at 0x1200 (31 x time, line) */
	0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x3CA0CC00u, 0xA0C52038u, 0xA0E52030u,
	0xA1052034u, 0x70C08000u, 0x90010008u, 0x4182000Cu, 0x38000000u, 0xB0052038u,
	0x3D20C000u, 0x61291200u, 0x814900F8u, 0x554B1838u, 0x7D6B4A14u, 0x394A0001u,
	0x280A001Fu, 0x41800008u, 0x39400000u, 0x914900F8u, 0x7C0C42E6u, 0x900B0000u,
	0x54EC8000u, 0x510C7842u, 0x50CC7084u, 0xA005202Cu, 0x500C815Eu, 0x3D40D00Au,
	0xA00A95A6u, 0x500C043Eu, 0x918B0004u, 0x70E08000u, 0x40820010u, 0x7D074378u,
	0x70E08000u, 0x4182002Cu, 0x54E7057Eu, 0xA0052000u, 0x5400E5BEu, 0x1C000003u,
	0x5400F0BEu, 0x7CE70214u, 0x60E71000u, 0x38000001u, 0xB005203Au, 0xB0E52038u,
	0xA0052030u, 0xA0E52034u, 0x7C003B78u, 0xA0E5203Cu, 0x7C003B78u, 0x70008000u,
	0x41820014u, 0x3D800000u, 0x618C0000u, 0x7D8903A6u, 0x4E800421u, 0x80010008u,
	0x2C000000u, 0x41820028u, 0x7CC000A6u, 0x90C1000Cu, 0x60C62000u, 0x7CC00124u,
	0x4C00012Cu, 0x4800029Du, 0x80C1000Cu, 0x7CC00124u, 0x4C00012Cu, 0x80010024u,
	0x7C0803A6u, 0x38210020u, 0x4E800020u,
#define RF_ORIG 55u
#else
	0x9421FFE0u, 0x7C0802A6u, 0x90010024u, 0x3CA0CC00u, 0xA0C52038u, 0xA0E52030u,
	0xA1052034u, 0x70C08000u, 0x90010008u, 0x4182000Cu, 0x38000000u, 0xB0052038u,
	0x70E08000u, 0x40820010u, 0x7D074378u, 0x70E08000u, 0x4182002Cu, 0x54E7057Eu,
	0xA0052000u, 0x5400E5BEu, 0x1C000003u, 0x5400F0BEu, 0x7CE70214u, 0x60E71000u,
	0x38000001u, 0xB005203Au, 0xB0E52038u, 0xA0052030u, 0xA0E52034u, 0x7C003B78u,
	0xA0E5203Cu, 0x7C003B78u, 0x70008000u, 0x41820014u, 0x3D800000u, 0x618C0000u,
	0x7D8903A6u, 0x4E800421u, 0x80010008u, 0x2C000000u, 0x41820028u, 0x7CC000A6u,
	0x90C1000Cu, 0x60C62000u, 0x7CC00124u, 0x4C00012Cu, 0x480002F1u, 0x80C1000Cu,
	0x7CC00124u, 0x4C00012Cu, 0x80010024u, 0x7C0803A6u, 0x38210020u, 0x4E800020u,
#define RF_ORIG 34u                      /* words that hold the game's handler */
#endif
};
#define RF_WORDS ((u32)(sizeof rf_code / sizeof rf_code[0]))

enum { RF_WAIT, RF_IN, RF_OUT };
static struct { u32 state, orig, since, count, puts; } rf;

/* still: how long the counter has stood still (ms); runs: how often the game's
 * own hook has run; ready: our code file is there, and no other codes */
static void rf_step(u32 now, u32 still, u32 count, u32 runs, u32 ready)
{
	u32 i, t;
	if (!ready || rf.state == RF_OUT)
		return;
	if (rf.state == RF_IN && still < 1000u) {
		if (now - rf.since < 2000u)
			return;
		t = count - rf.count;                /* in 2 s: 100 or 120 */
		i = now - rf.since;
		rf.since = now;
		rf.count = count;
		if (i > 2200u || t <= 140u)
			return;
		RF_FRESH(RF_TABLE);
		if (RF_RD(RF_TABLE) == (0x80000000u | RF_CODE)) {
			RF_WR(RF_TABLE, rf.orig);
			RF_FLUSH(RF_TABLE);
		}
		rf.state = RF_OUT;
		return;
	}
	if (still < 5000u || now - rf.since < 5000u || (rf.state == RF_WAIT && runs > RF_FEW))
		return;
	rf.since = now;
	rf.count = count;
	RF_FRESH(RF_TABLE);
	RF_FRESH(RF_HANDLER & ~31u);
	t = RF_RD(RF_TABLE);
	/* (also ours already: the game's processor hasn't read it again yet) */
	if (RF_RD(RF_HANDLER) != 0x9421FF58u || (t & 3u) || t < 0x80004000u || t >= 0x81800000u)
		return;
	rf.orig = t;
	for (i = 0; i < RF_WORDS; i++)
		RF_WR(RF_CODE + 4u * i, rf_code[i] | (i == RF_ORIG ? t >> 16 : i == RF_ORIG + 1u ? t & 0xFFFFu : 0));
	for (i = 0; i < 4u * RF_WORDS; i += 32u)
		RF_FLUSH(RF_CODE + i);
#ifdef WO_PEEK
	RF_FRESH(0x12E0u);
	RF_WR(0x12F8u, 0);
	RF_FLUSH(0x12E0u);
#endif
	RF_WR(RF_TABLE, 0x80000000u | RF_CODE);
	RF_FLUSH(RF_TABLE);
	rf.state = RF_IN;
	rf.puts++;
}
#endif
