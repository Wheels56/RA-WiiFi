SECTIONS { . = 0x10000000; .text : { *(.first) *(.text*) *(.rodata*) } .data : { *(.data*) *(.bss*) *(COMMON) } fresh = 0x10008000; flush = 0x10008100; }
