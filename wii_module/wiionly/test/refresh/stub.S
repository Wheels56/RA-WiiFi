	.text
_start:
	stwu 1,-0x20(1)
	mflr 0
	stw 0,0x24(1)
	lis 5,0xCC00
	lhz 6,0x2038(5)
	lhz 7,0x2030(5)
	lhz 8,0x2034(5)
	andi. 0,6,0x8000
	stw 0,8(1)
	beq 1f
	li 0,0
	sth 0,0x2038(5)
1:
	.ifdef LOG
	lis 9,0xC000
	ori 9,9,0x1200
	lwz 10,0xF8(9)
	slwi 11,10,3
	add 11,11,9
	addi 10,10,1
	cmplwi 10,31
	blt 7f
	li 10,0
7:	stw 10,0xF8(9)
	mftb 0
	stw 0,0(11)
	rlwinm 12,7,16,0,0
	rlwimi 12,8,15,1,1
	rlwimi 12,6,14,2,2
	lhz 0,0x202C(5)
	rlwimi 12,0,16,5,15
	lis 10,0xD00A
	lhz 0,-27226(10)
	rlwimi 12,0,0,16,31
	stw 12,4(11)
	.endif
	andi. 0,7,0x8000
	bne 5f
	mr 7,8
	andi. 0,7,0x8000
	beq 3f
5:	clrlwi 7,7,21
	lhz 0,0x2000(5)
	rlwinm 0,0,28,22,31
	mulli 0,0,3
	srwi 0,0,2
	add 7,7,0
	ori 7,7,0x1000
	li 0,1
	sth 0,0x203A(5)
	sth 7,0x2038(5)
3:	lhz 0,0x2030(5)
	lhz 7,0x2034(5)
	or 0,0,7
	lhz 7,0x203C(5)
	or 0,0,7
	andi. 0,0,0x8000
	beq 2f
orig:	lis 12,0
	ori 12,12,0
	mtctr 12
	bctrl
2:	lwz 0,8(1)
	cmpwi 0,0
	beq 4f
	mfmsr 6
	stw 6,12(1)
	ori 6,6,0x2000
	mtmsr 6
	isync
	bl _start+0x3A8
	lwz 6,12(1)
	mtmsr 6
	isync
4:	lwz 0,0x24(1)
	mtlr 0
	addi 1,1,0x20
	blr
