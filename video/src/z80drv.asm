; md-video PCM driver for the Z80.
;
; Plays 8-bit unsigned PCM through the YM2612 DAC, one sample per YM2612
; Timer A overflow (53267 Hz / K; the 68000 sets TAHI/TALO before releasing
; reset). The timer runs off the same crystal as the VDP, so the audio stays
; locked to the picture.
;
; The 68000 queues chunks (68K address + length, both even) of PCM in ROM.
; The Z80 copies them through its bank window (0x8000-0xFFFF, bank register
; 0x6000) into a 256-byte ring in its RAM and plays from the ring. While the
; 68000 sets DMAFLAG (VDP DMA from ROM in progress) the Z80 keeps playing from
; the ring and stays off the 68K bus, so DMA can't stall the audio.
;
; Timing (13.3 kHz = 269 Z80 cycles per sample): sample + 2-byte refill is
; about 240 cycles, so the timer is always serviced before it fires again.
;
; Registers:  IX = ring read pointer (IXL wraps in the page)
;             DE = ring write pointer, HL = source in the bank window,
;             BC = bytes left in the current chunk

RING     equ 0x1000            ; 256-byte ring (page aligned)
DMAFLAG  equ 0x1100            ; 68K: 1 while VDP DMA uses the 68K bus
QWR      equ 0x1101            ; 68K: queue write index (0..15)
QRD      equ 0x1102            ; Z80: queue read index
CMD      equ 0x1103            ; 68K: 1 = flush ring + queue, Z80 clears it
CHUNKS   equ 0x1104            ; Z80: chunks started (8-bit, wraps)
TAHI     equ 0x1106            ; 68K: YM reg 0x24 value (timer A high 8 bits)
TALO     equ 0x1107            ; 68K: YM reg 0x25 value (timer A low 2 bits)
QUEUE    equ 0x1110            ; 16 entries x 8 bytes:
                               ;  +0 bank bits 15..22, +1 bank bit 23,
                               ;  +2/+3 length, +4/+5 window address (0x8000..)

YMA0     equ 0x4000
YMD0     equ 0x4001
YMA1     equ 0x4002
YMD1     equ 0x4003
BANKREG  equ 0x6000
PSG      equ 0x7F11

        org 0
        di
        im 1
        ld sp,0x1FF0
        jp init

        org 0x38
        ret                    ; interrupts stay disabled

        org 0x40
init:
        ld a,0x9F               ; silence the PSG
        ld (PSG),a
        ld a,0xBF
        ld (PSG),a
        ld a,0xDF
        ld (PSG),a
        ld a,0xFF
        ld (PSG),a
        ld c,0                  ; key off all FM channels
        call keyoff
        ld c,1
        call keyoff
        ld c,2
        call keyoff
        ld c,4
        call keyoff
        ld c,5
        call keyoff
        ld c,6
        call keyoff
        ld a,0x2A               ; DAC idles at the centre value
        ld b,0x80
        call ymw0
        ld a,0x2B               ; DAC on (replaces FM channel 6)
        ld b,0x80
        call ymw0
        ld a,0xB6               ; channel 6 to both speakers
        ld b,0xC0
        call ymw1
        ld a,(TAHI)
        ld b,a
        ld a,0x24
        call ymw0
        ld a,(TALO)
        ld b,a
        ld a,0x25
        call ymw0
        ld a,0x27               ; load + enable + reset timer A
        ld b,0x15
        call ymw0
        call silence
        jp poll

keyoff:
        ld a,0x28
        ld b,c
ymw0:                           ; YM part I: reg A = B (init only)
        push af
w0:     ld a,(YMA0)
        rlca
        jr c,w0
        pop af
        ld (YMA0),a
        nop
        nop
        ld a,b
        ld (YMD0),a
        ret

ymw1:                           ; YM part II: reg A = B
        push af
w1:     ld a,(YMA0)
        rlca
        jr c,w1
        pop af
        ld (YMA1),a
        nop
        nop
        ld a,b
        ld (YMD1),a
        ret

silence:                        ; ring = centre value, empty queue
        ld hl,RING
        ld b,0
s1:     ld (hl),0x80
        inc l
        djnz s1
        ld ix,RING
        ld de,RING+0x80         ; half a ring of silence ahead of the reader
        ld bc,0
        ld hl,0x8000
        ld a,(QWR)
        ld (QRD),a
        ret

; ---------------------------------------------------------------- main loop
poll:
        ld a,(YMA0)             ; wait for timer A
        rrca
        jr nc,poll
        ld a,0x27               ; clear the flag, keep the timer running
        ld (YMA0),a
        ld a,0x15
        ld (YMD0),a
        ld a,0x2A               ; play the next sample
        ld (YMA0),a
        ld a,(ix+0)
        ld (YMD0),a
        inc ixl
refill:
        ld a,(DMAFLAG)          ; 68K bus busy with DMA?
        or a
        jr nz,idle
        ld a,ixl                ; room for 2 more bytes?
        sub e
        dec a
        and 0xFE
        jr z,idle
        ld a,b                  ; current chunk done?
        or c
        jr z,nextchunk
        ldi                     ; 2 bytes ROM -> ring
        ldi
        ld d,RING >> 8
        jp poll

idle:
        ld a,(CMD)
        or a
        jr z,poll
        call silence
        xor a
        ld (CMD),a
        jp poll

tick_sub:                       ; same as the top of poll, as a subroutine
        ld a,0x27
        ld (YMA0),a
        ld a,0x15
        ld (YMD0),a
        ld a,0x2A
        ld (YMA0),a
        ld a,(ix+0)
        ld (YMD0),a
        inc ixl
        ret

nextchunk:                      ; BC = 0 here
        ld a,(QWR)
        ld b,a
        ld a,(QRD)
        cp b
        ld b,0
        jr z,starve
        ld c,a
        inc a
        and 15
        ld (QRD),a
        ld a,c
        add a,a
        add a,a
        add a,a
        add a,QUEUE & 0xFF
        ld l,a
        ld h,QUEUE >> 8
        ld a,(hl)               ; 9 bank bits, low bit first
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        ld a,(YMA0)             ; don't let a timer tick slip by
        rrca
        call c,tick_sub
        ld a,(hl)
        rrca
        rrca
        rrca
        rrca
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        rrca
        ld (BANKREG),a
        inc l
        ld a,(hl)
        ld (BANKREG),a          ; bit 23
        inc l
        ld c,(hl)               ; length
        inc l
        ld b,(hl)
        inc l
        ld a,(hl)               ; window address
        inc l
        ld h,(hl)
        ld l,a
        ld a,(CHUNKS)
        inc a
        ld (CHUNKS),a
        jp poll

starve:                         ; nothing queued: feed silence so the
        ld a,0x80               ; reader never overtakes the writer
        ld (de),a
        inc e
        ld (de),a
        inc e
        jp poll
