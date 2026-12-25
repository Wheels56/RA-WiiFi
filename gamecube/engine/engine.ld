OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(ra_engine_table)
MEMORY { mem (rwx) : ORIGIN = 0x12800000, LENGTH = 0x50000 }
SECTIONS
{
	.head : { KEEP(*(.head)) } > mem
	.text : { *(.text*) *(.gnu.linkonce.t.*) *(.glue_7*) *(.v4_bx) *(.vfp11_veneer) *(.rodata*) *(.gnu.linkonce.r.*) . = ALIGN(4); } > mem
	.data : { *(.data*) *(.gnu.linkonce.d.*) . = ALIGN(32); } > mem
	.bss (NOLOAD) : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(32); __bss_end = .; } > mem
	/DISCARD/ : { *(.ARM.exidx*) *(.ARM.extab*) }
}
