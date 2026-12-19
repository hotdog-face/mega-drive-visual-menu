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

	.ascii	"SEGA SSF        "				    /* Console Name (16) 1 or nothing=ROM, 2=ROM+DATAFILE, 3=RAM*/
	.ascii	"VMENU 2026.DEC  "				    /* Copyright Information (16) */
        .ascii	"VISUAL MENU                                     "  /* Domestic Name (48) */
        .ascii	"VISUAL MENU                                     "  /* Overseas Name (48) */
        .ascii	"GM 00000000-00"				    /* Serial Number (2, 14) */
        dc.b	0x0000						    /* not used */
        .ascii	"JD              "				    /* I/O Support (16) */
        dc.l	0x00000000 					    /* OS build date (4) */
        dc.l	0x00000000 					    /* OS dist date (4) */
        dc.l	0x00FF0000					    /* Start of Backup RAM (4) */
        dc.l	0x00FFFFFF					    /* End of Backup RAM (4) */
        .ascii	"B                       "                          
        .ascii	"Visual menu for Mega EverDrive Pro      "	    /* Memo (40) */
        .ascii	"W               "				    /* Country Support (16) */
.org 0x200
RST:
    tst.l 0xa10008
    bne SkipJoyDetect
    tst.w 0xa1000c
SkipJoyDetect:
	bne	SkipSetup
	lea	Table,%a5
	movem.w (%a5)+,%d5-%d7
	movem.l (%a5)+,%a0-%a4
* Check Version Number
	move.b	-0x10ff(%a1),%d0
	andi.b	#0x0f,%d0
	beq	WrongVersion
* Sega Security Code (SEGA)
	move.l	#0x53454741,0x2f00(%a1)
WrongVersion:
	move.w	(%a4),%d0
	moveq	#0x00,%d0
	movea.l %d0,%a6
	move	%a6,%usp

* Set VDP registers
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
* Put initial values into a00000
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
* Put initial values into c00000
	moveq	#0x1f,%d3
Filc0:
	move.l	%d0,(%a3)
	dbra	%d3,Filc0
	move.l	(%a5)+,(%a4)
* Put initial values into c00000
	moveq	#0x13,%d4
Fillc1:
	move.l	%d0,(%a3)
	dbra	%d4,Fillc1
* Put initial values into c00011
	moveq	#0x03,%d5
Fillc2:
	move.b	(%a5)+,0x0011(%a3)
	dbra	%d5,Fillc2
	move.w	%d0,(%a2)
	movem.l (%a6),%d0-%d7/%a0-%a6
	*move	#0x2700,%sr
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
	tst.w	 0x00C00004

* set stack pointer
	move.w	 #0,%a7

* user mode
	move.w	#0x2300,%sr

* was this start the exit combo? (IgmStub copied itself to 0xFF0000)
        moveq   #0, %d7
        move.l  IgmStub, %d0
        cmp.l   0xFF0000, %d0
        bne.s   1f
        move.l  IgmStub+4, %d0
        cmp.l   0xFF0004, %d0
        bne.s   1f
        moveq   #1, %d7
1:
* clear Genesis RAM
	lea	0xff0000, %a0
	move.w	#16383, %d0
        move.l  #0, %d1
clrram:
        move.l	%d1,(%a0)+
	dbra	%d0, clrram
        move.b  %d7, boot_combo
        jmp main



*------------------------------------------------
*
*	interrupt functions
*
*------------------------------------------------
.set vdp_dat, 0xC00000
.set vdp_cnt, 0xC00004
* Only MEASURE builds (main.c) turn the line interrupt on: once a frame, it
* counts real frames so slow menu frames can be measured.
HBL:
    addq.w  #1, m_ticks
    rte

* The menu never enables the vblank interrupt, so this only runs as the
* in-game hook: with SYS_CTRL_SST_ON in the game's mapper block, the cart
* maps menu memory in when the menu combo (ss_key_menu) is held and the
* game's next vblank lands here. We leave the game the way Krikzz's
* ed_exit_game does: zero the 128-byte mapper config (ADDR_FCI_CFG+0x80),
* then halt with a reboot request so the cart maps the menu back in and we
* restart through its reset vector. That runs from work RAM, because menu
* memory goes away while the cart reconfigures. Save RAM is kept; the menu's
* start-up write-back files it.
VBL:
    move.w  #0x2700, %sr
    lea     IgmStub, %a0
    lea     0xFF0000, %a1
    move.w  #(IgmStubEnd - IgmStub) / 2 - 1, %d0
1:  move.w  (%a0)+, (%a1)+
    dbra    %d0, 1b
    jmp     0xFF0000

IgmStub:
    move.w  #0x8104, 0xC00004       /* blank the game's picture right away */
    lea     0xA130D1, %a0           /* FIFODATA */
    move.b  #0x2B, (%a0)            /* '+' */
    move.b  #0xD4, (%a0)
    move.b  #0x1B, (%a0)            /* CMD_MEM_SET */
    move.b  #0xE4, (%a0)
    move.b  #0x01, (%a0)            /* addr 0x01800080 */
    move.b  #0x80, (%a0)
    move.b  #0x00, (%a0)
    move.b  #0x80, (%a0)
    move.b  #0x00, (%a0)            /* len 0x80 */
    move.b  #0x00, (%a0)
    move.b  #0x00, (%a0)
    move.b  #0x80, (%a0)
    move.b  #0x00, (%a0)            /* value */
    move.w  #0x12, 0xA130D4         /* SYSSTAT = CMD_OK | REBOOT */
    move.b  #0x00, (%a0)            /* exec */
2:  move.w  0xA130D4, %d0
    andi.w  #0xFFF8, %d0
    cmpi.w  #0x55A8, %d0            /* key, strobe set */
    bne     2b
    move.w  0xA130D4, %d0
    move.w  %d0, %d1
    andi.w  #0xFFF8, %d1
    cmpi.w  #0x55A0, %d1            /* key, strobe clear on the next read */
    bne     2b
    andi.w  #0x02, %d0              /* CMD_OK still pending? */
    bne     2b
    move.l  0, %sp
    move.l  4, %a0
    jmp     (%a0)
IgmStubEnd:

INT:
    move.l #0xc0000000, vdp_cnt
    move.w #0xF0F, vdp_dat
    rte

;******************************************************************************* clean vdp

.global font_base
font_base:
.incbin "font.bin"




