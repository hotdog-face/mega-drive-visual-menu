/* md-video: vectors, ROM header, start-up and interrupt handlers.
 * Startup code adapted from md-menu (SGDK-style TMSS + VDP/Z80 init). */
.text
	.org	0x0000

	dc.l	0,RST
	dc.l	INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,HBL,INT,VBL,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT,INT
	dc.l	INT,INT,INT,INT,INT,INT,INT

	/* The encoder rewrites console name, titles, ROM end and checksum. */
	.ascii	"SEGA MEGA DRIVE "				    /* Console Name (16) */
	.ascii	"(C)MDV  2026.DEC"				    /* Copyright (16) */
	.ascii	"MD VIDEO                                        "  /* Domestic Name (48) */
	.ascii	"MD VIDEO                                        "  /* Overseas Name (48) */
	.ascii	"GM 00000000-00"				    /* Serial Number (14) */
	dc.w	0						    /* checksum */
	.ascii	"J               "				    /* I/O Support (16) */
	dc.l	0x00000000					    /* ROM start */
	dc.l	0x003FFFFF					    /* ROM end */
	dc.l	0x00FF0000					    /* RAM start */
	dc.l	0x00FFFFFF					    /* RAM end */
	.ascii	"            "					    /* no save RAM */
	.ascii	"            "					    /* modem */
	.ascii	"md-video full motion video player       "	    /* Memo (40) */
	.ascii	"JUE             "				    /* Country Support (16) */
.org 0x200
RST:
	tst.l	0xa10008
	bne	SkipJoyDetect
	tst.w	0xa1000c
SkipJoyDetect:
	bne	SkipSetup
	lea	Table,%a5
	movem.w (%a5)+,%d5-%d7
	movem.l (%a5)+,%a0-%a4
	move.b	-0x10ff(%a1),%d0
	andi.b	#0x0f,%d0
	beq	WrongVersion
	move.l	#0x53454741,0x2f00(%a1)		/* TMSS: 'SEGA' */
WrongVersion:
	move.w	(%a4),%d0
	moveq	#0x00,%d0
	movea.l %d0,%a6
	move	%a6,%usp
	moveq	#0x17,%d1
FillLoop:
	move.b	(%a5)+,%d5
	move.w	%d5,(%a4)
	add.w	%d7,%d5
	dbra	%d1,FillLoop
	move.l	(%a5)+,(%a4)
	move.w	%d0,(%a3)
	move.w	%d7,(%a1)
	move.w	%d7,(%a2)
L0250:
	btst	%d0,(%a1)
	bne	L0250
	moveq	#0x25,%d2
Filla:
	move.b	(%a5)+,(%a0)+
	dbra	%d2,Filla
	move.w	%d0,(%a2)
	move.w	%d0,(%a1)
	move.w	%d7,(%a2)
L0262:
	move.l	%d0,-(%a6)
	dbra	%d6,L0262
	move.l	(%a5)+,(%a4)
	move.l	(%a5)+,(%a4)
	moveq	#0x1f,%d3
Filc0:
	move.l	%d0,(%a3)
	dbra	%d3,Filc0
	move.l	(%a5)+,(%a4)
	moveq	#0x13,%d4
Fillc1:
	move.l	%d0,(%a3)
	dbra	%d4,Fillc1
	moveq	#0x03,%d5
Fillc2:
	move.b	(%a5)+,0x0011(%a3)
	dbra	%d5,Fillc2
	move.w	%d0,(%a2)
	movem.l (%a6),%d0-%d7/%a0-%a6
SkipSetup:
	bra	Continue
Table:
	dc.w	0x8000, 0x3fff, 0x0100, 0x00a0, 0x0000, 0x00a1, 0x1100, 0x00a1
	dc.w	0x1200, 0x00c0, 0x0000, 0x00c0, 0x0004, 0x0414, 0x302c, 0x0754
	dc.w	0x0000, 0x0000, 0x0000, 0x812b, 0x0001, 0x0100, 0x00ff, 0xff00
	dc.w	0x0080, 0x4000, 0x0080, 0xaf01, 0xd91f, 0x1127, 0x0021, 0x2600
	dc.w	0xf977, 0xedb0, 0xdde1, 0xfde1, 0xed47, 0xed4f, 0xd1e1, 0xf108
	dc.w	0xd9c1, 0xd1e1, 0xf1f9, 0xf3ed, 0x5636, 0xe9e9, 0x8104, 0x8f01
	dc.w	0xc000, 0x0000, 0x4000, 0x0010, 0x9fbf, 0xdfff

Continue:
	move.w	#0x2700,%sr
	tst.w	0x00C00004
	move.w	#0,%a7
	lea	0xff0000,%a0
	move.w	#16383,%d0
	moveq	#0,%d1
clrram:
	move.l	%d1,(%a0)+
	dbra	%d0,clrram
	jmp	main

/* ------------------------------------------------------------ interrupts */
.set vdp_cnt, 0xC00004

/* Vertical blank: count ticks (59.92 per second on NTSC). */
VBL:
	addq.l	#1,ticks
	move.b	#1,vbl_flag
	rte

/* Horizontal interrupt every 8 lines: switches the display on just above the
 * picture and off just below it, so the letterbox lines become extra DMA time.
 * hint_on / hint_off hold the V counter of the HINT line that does it; the V
 * counter is compared (not a HINT count) so a late or lost HINT can't
 * desynchronise it. The window is 8 lines (until the next HINT). */
HBL:
	move.l	%d0,-(%sp)
	move.w	0xC00008,%d0
	lsr.w	#8,%d0
	sub.w	hint_on,%d0
	cmp.w	#8,%d0
	bcs.s	1f
	add.w	hint_on,%d0
	sub.w	hint_off,%d0
	cmp.w	#8,%d0
	bcs.s	2f
	move.l	(%sp)+,%d0
	rte
1:	move.w	reg1_on,vdp_cnt
	move.l	(%sp)+,%d0
	rte
2:	move.w	reg1_off,vdp_cnt
	move.b	#1,blank_flag
	move.l	(%sp)+,%d0
	rte

INT:
	rte

/* Z80 PCM driver (tools/z80asm.py src/z80drv.asm) */
	.align 2
.global z80drv
z80drv:
	.incbin "../build/z80drv.bin"
.global z80drv_end
z80drv_end:
	.align 2
