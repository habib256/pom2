; Assemble with cl65 -t none --start-addr 0x6000 -o window.bin window.s
; Slot 7 Rev C, slot 2 SSC. Four 16-byte samples in main RAM at $6100.
.setcpu "6502"
.segment "CODE"
.proc sample
    php
    sei
    .macro capture first, second, destination
        .local loop
        lda $cfff
        lda first
        lda second
        ldx #15
    loop:
        lda $cc00,x
        sta destination,x
        dex
        bpl loop
    .endmacro
    capture $c700, $c700, $6100
    capture $c200, $c200, $6110
    capture $c700, $c200, $6120
    capture $c200, $c700, $6130
    lda $cfff
    plp
    rts
.endproc
