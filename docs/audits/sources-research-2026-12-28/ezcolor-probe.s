; POM2 Apple II Emulator
; Copyright (C) 2026 VERHILLE Arnaud
; SPDX-License-Identifier: GPL-3.0-or-later
;
; Plain NMOS 6502. E-Z Color in slot 3, 1 MHz, interrupts off at the VDP.
; Load at $2000 and call with JSR. Clobbers A/X/Y, VDP registers and
; scratch VRAM. See decisions.md for the two controls in each group.
.setcpu "6502"
data = $C0B0
ctrl = $C0B1
out  = $0300
.code
entry:
        php
        sei
        cld
        lda #0
        sta out+12
        bit ctrl
        jsr blank
        lda #0
        sta ctrl
        lda #$80
        sta ctrl              ; R0: Graphics I
        lda #$20
        sta ctrl
        lda #$85
        sta ctrl              ; R5: sprite table at $1000
        lda #1
        sta ctrl
        lda #$86
        sta ctrl              ; R6: sprite patterns at $0800
        ldx #0
pair:   jsr blank
        lda #0
        sta ctrl
        lda #$48
        sta ctrl
        jsr delay
        lda masks,x
        sta data
        jsr delay
        ldy #7
        lda #0
clear:  sta data
        jsr delay
        dey
        bne clear
        lda #0
        sta ctrl
        lda #$50
        sta ctrl
        jsr delay
        lda first,x
        jsr sprite
        lda second,x
        jsr sprite
        lda #$D0
        sta data
        jsr delay
        bit ctrl              ; acknowledge sticky bits while blanked
        lda #$C0
        sta ctrl
        lda #$81
        sta ctrl              ; display on, no VDP interrupts
        ldy #0
        lda #40
        sec
wait:   dey
        bne wait
        sbc #1
        bne wait              ; over 50,000 cycles, no status polling
        lda ctrl
        and #$20
        sta out,x
        inx
        cpx #4
        bne pair
        jsr blank
        ldx #0
latch:  bit ctrl
        lda #$40
        sta ctrl
        lda #$60
        sta ctrl
        lda #0
        sta data              ; clear $2040
        jsr delay
        lda #$60
        sta ctrl
        lda #$40
        sta ctrl
        lda #0
        sta data              ; clear $0060
        jsr delay
        lda #$10
        sta ctrl              ; first control byte
        cpx #0
        beq suffix
        cpx #2
        beq rd
        bcs wr
        bit ctrl              ; status-read control
        jmp suffix
rd:     bit data
        jmp suffix
wr:     lda #$33
        sta data
suffix: jsr delay
        lda #$40
        sta ctrl
        lda #$60
        sta ctrl
        lda #$A5
        sta data              ; reset pair -> $2040, retained -> $0060
        jsr delay
        bit ctrl
        lda #$40
        sta ctrl
        lda #$20
        sta ctrl
        jsr delay
        lda data
        sta out+4,x
        jsr delay
        lda #$60
        sta ctrl
        lda #0
        sta ctrl
        jsr delay
        lda data
        sta out+8,x
        jsr delay
        inx
        cpx #4
        beq done
        jmp latch
done:
        lda #$5A
        sta out+12
        plp
        rts
blank:  lda #$80
        sta ctrl
        lda #$81
        sta ctrl
delay:  nop
        nop
        nop
        nop
        rts
sprite: pha
        lda #63
        sta data
        jsr delay
        pla
        sta data
        jsr delay
        lda #0
        sta data
        jsr delay
        lda colors,x
        sta data
        jmp delay
; Distinct pixels, same pixel, x = -1 (early clock), x = 256.
first:  .byte 40,40,31,255
second: .byte 41,40,31,255
masks:  .byte $80,$80,$80,$40
colors: .byte 15,15,$8F,15
