OUTPUT_FORMAT("elf32-bigarm")
OUTPUT_ARCH(arm)
ENTRY(_start)
MEMORY { mem (rwx) : ORIGIN = 0x20000000, LENGTH = 0x400000 }
SECTIONS {
	.init : { KEEP(*(.init)) } > mem
	.text : { *(.text*) *(.glue_7) *(.glue_7t) *(.rodata*) . = ALIGN(4); } > mem
	.data : { *(.data*) . = ALIGN(4); } > mem
	.bss : { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > mem
	__stack_top = ORIGIN(mem) + LENGTH(mem);
}
