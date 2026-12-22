/* C0 code entry: clears the code's own lines from the instruction cache once
 * (the loader only flushes the data cache), saves every register, calls C. */
	.section .entry,"ax"
	.globl _start
_start:
	stwu 1,-0xA0(1)
	stmw 2,0x10(1)
	mflr 0
	stw 0,0xA4(1)
	mfcr 0
	stw 0,0x0C(1)
	mfctr 0
	stw 0,0x08(1)
	mfxer 0
	stw 0,0x90(1)
	bl 1f
1:	mflr 31
	lis 3,0xC000              /* the frame counter the cIOS module reads */
	lwz 4,0x2FF8(3)
	addi 4,4,1
	stw 4,0x2FF8(3)
	addi 3,31,(started-1b)
	lwz 0,0(3)
	cmpwi 0,0
	bne 3f
	li 0,1
	stw 0,0(3)
	li 4,(popup_frame_end-1b)
	addi 4,4,31
	srwi 4,4,5
	addi 4,4,1
	mtctr 4
	mr 3,31
2:	icbi 0,3
	addi 3,3,32
	bdnz 2b
	sync
	isync
3:	addi 3,31,(state-1b)
	bl popup_frame
	lwz 0,0x90(1)
	mtxer 0
	lwz 0,0x08(1)
	mtctr 0
	lwz 0,0x0C(1)
	mtcr 0
	lwz 0,0xA4(1)
	mtlr 0
	lmw 2,0x10(1)
	addi 1,1,0xA0
	blr
/* register restore helpers gcc -Os calls (from r18 up is enough) */
	.globl _restgpr_18_x
_restgpr_18_x: lwz 18,-56(11)
	.globl _restgpr_19_x
_restgpr_19_x: lwz 19,-52(11)
	.globl _restgpr_20_x
_restgpr_20_x: lwz 20,-48(11)
	.globl _restgpr_21_x
_restgpr_21_x: lwz 21,-44(11)
	.globl _restgpr_22_x
_restgpr_22_x: lwz 22,-40(11)
	.globl _restgpr_23_x
_restgpr_23_x: lwz 23,-36(11)
	.globl _restgpr_24_x
_restgpr_24_x: lwz 24,-32(11)
	.globl _restgpr_25_x
_restgpr_25_x: lwz 25,-28(11)
	.globl _restgpr_26_x
_restgpr_26_x: lwz 26,-24(11)
	.globl _restgpr_27_x
_restgpr_27_x: lwz 27,-20(11)
	.globl _restgpr_28_x
_restgpr_28_x: lwz 28,-16(11)
	.globl _restgpr_29_x
_restgpr_29_x: lwz 29,-12(11)
	.globl _restgpr_30_x
_restgpr_30_x: lwz 30,-8(11)
	.globl _restgpr_31_x
_restgpr_31_x: lwz 31,-4(11)
	lwz 0,4(11)
	mtlr 0
	mr 1,11
	blr
	.section .tail,"a"
	.globl popup_frame_end
popup_frame_end:
	/* The loader puts this code at 0x800022B8 (code list at 0x800022A8), so
	 * offset 8 past a multiple of 32 is the start of a cache line (link.ld). */
	.globl state
state:	.ascii "RAWiiPop"
	.space 8                  /* command, padding */
	.incbin "icons/icons.bin", 0, 16      /* completes the cache line */
started: .space 28                /* this processor's own */
	.space 140                /* the chime's */
/* the chime: k = 2 r cos(w) * 16384, start height, r^2 * 32768, first and last packet */
	.macro note k, amp, r2, from, to
	.hword \k, \amp, \r2
	.byte \from, \to
	.endm
	note 14971, 13570, 32713, 0, 18       /* 1046.5 Hz, and an octave up */
	note -19031, 4343, 32648, 0, 18
	note 6186, 14983, 32713, 12, 30       /* 1318.5 Hz, and an octave up */
	note -30373, 1982, 32648, 12, 30
	note -2329, 15219, 32713, 25, 43      /* 1568 Hz */
	note -19050, 12409, 32713, 38, 143    /* 2093 Hz */
	.incbin "icons/icons.bin", 16         /* last: its length varies */
