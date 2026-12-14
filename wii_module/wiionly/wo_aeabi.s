/* __aeabi_uldivmod / __aeabi_ldivmod: quotient in r0:r1, remainder in r2:r3,
 * which C can't return directly. Thumb, like the C helpers they call. */
	.syntax unified
	.thumb

	.macro DIVSTUB name, helper
	.global \name
	.type \name, %function
	.thumb_func
\name:
	push	{r4, r5, r6, lr}	@ 16 bytes
	sub	sp, sp, #32		@ [sp]=&q [sp+4]=&r, q at sp+8, r at sp+16 (8-byte aligned)
	add	r4, sp, #8
	str	r4, [sp]
	add	r5, sp, #16
	str	r5, [sp, #4]
	bl	\helper
	ldmia	r4!, {r0, r1, r2, r3}	@ q then r, each high word first
	add	sp, sp, #32
	pop	{r4, r5, r6, pc}
	.size \name, . - \name
	.endm

	DIVSTUB __aeabi_uldivmod, wo_uldivmod_c
	DIVSTUB __aeabi_ldivmod, wo_ldivmod_c
