/* wo_peek.h: read one value of game memory the way rc_client_peek builds it
 * (byte 0 lowest), with one load where alignment allows. The Wii's memory is
 * big-endian, so an aligned load is byte-swapped. `p` is where address `a`'s
 * bytes are (the address itself on the Wii; a test buffer on the PC). */
#ifndef WO_PEEK_H
#define WO_PEEK_H
#include <stdint.h>

static inline uint32_t wo_peek_be(uintptr_t p, uint32_t n)
{
	const volatile uint8_t *b = (const volatile uint8_t *)p;
	uint32_t v;
	switch (n) {
	case 1:
		return b[0];
	case 2:
		if (!(p & 1u)) {
			v = *(const volatile uint16_t *)p;          /* big-endian: b0 << 8 | b1 */
			return ((v >> 8) | (v << 8)) & 0xFFFFu;
		}
		return b[0] | ((uint32_t)b[1] << 8);
	case 3:
		return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16);
	case 4:
		if (!(p & 3u)) {
			v = *(const volatile uint32_t *)p;          /* big-endian: b0 b1 b2 b3 */
			v = ((v & 0xFF00FF00u) >> 8) | ((v & 0x00FF00FFu) << 8);
			return (v >> 16) | (v << 16);
		}
		return b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
	default:
		return 0;
	}
}
#endif
