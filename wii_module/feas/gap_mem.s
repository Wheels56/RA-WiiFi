/* One more module segment at 0x13C40000 (512 KB), declared the way d2x MLOAD
 * declares its module area: 1 byte of data in the file, the rest zero-filled
 * by the IOS loader, so the loader maps the whole region to this module. */
	.section ".gapmem", "aw", %progbits
	.global gap_mem
gap_mem:
	.byte 0

	.section ".gapbss", "aw", %nobits
	.space 0x7FFFF
