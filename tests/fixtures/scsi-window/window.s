; Assemble with cl65 -t none --start-addr 0x6000 -o window.bin window.s
; Slot 7 Rev C, slot 2 SSC. Six 16-byte samples in main RAM at $6100.
.setcpu "6502"
.segment "CODE"
.proc sample
    php
    sei
    lda #0
    sta $c0fa       ; select Rev C EPROM bank 0 for repeatable signatures
    .macro capture first, second, destination, release
        .local loop
        lda $cfff
        lda first
        .if release
            lda $cfff
        .endif
        lda second
        ldx #15
    loop:
        lda $cc00,x
        sta destination,x
        dex
        bpl loop
    .endmacro
    capture $c700, $c700, $6100, 0
    capture $c200, $c200, $6110, 0
    capture $c700, $c200, $6120, 0
    capture $c200, $c700, $6130, 0
    capture $c700, $c200, $6140, 1
    capture $c200, $c700, $6150, 1
    lda $cfff
    plp
    rts
.endproc
