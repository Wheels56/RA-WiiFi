SECTIONS { . = 0; .text : { *(.entry) *(.text*) *(.rodata*) *(.tail) } /DISCARD/ : { *(.comment) *(.eh_frame) *(.gnu*) *(.note*) } }
