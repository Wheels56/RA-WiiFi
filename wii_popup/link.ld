SECTIONS { . = 0; .text : { *(.entry) *(.text*) *(.rodata*) . = ALIGN(. - 8, 32) + 8; *(.tail) } /DISCARD/ : { *(.comment) *(.eh_frame) *(.gnu*) *(.note*) } }
tick_at = chime_tick - state; send_hook_at = send_hook - state; control_hook_at = control_hook - state;
