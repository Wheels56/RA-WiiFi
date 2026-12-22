SECTIONS { . = 0; .text : { *(.entry) *(.text*) *(.rodata*) . = ALIGN(. - 8, 32) + 8; *(.tail) } /DISCARD/ : { *(.comment) *(.eh_frame) *(.gnu*) *(.note*) } }
