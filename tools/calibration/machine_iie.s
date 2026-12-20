;
; machine_iie.s — the Apple //e side of the calibration engine: identify the
; machine, measure the frame on $C019, generate the beam lock. Another
; machine (a //c, whose $C019 is a latched VBLINT) supplies its own file
; with the same three promises:
;
;   * `start` (the load address' JMP) ends in `jmp engine_start` with fcyc,
;     lines, st_std, st_cpu, st_aux, st_enh set, or in halt_msg;
;   * after `ldx #0 / ldy #0 / jmp SYNC1`, the generated code reaches
;     `jmp PRE` so that PRE's first instruction starts at line 192 hpos 4,
;     X = Y = 0 (gen_sync);
;   * nothing else in the engine knows how the lock was made.
;
start:  sei
        cld
        ldx #$FF
        txs
        ldx $2B                 ; the loader leaves slot*16 here
        lda $C088,x             ; drive motor off (no page crossing: $C0x8)
        jsr init_tables         ; first: the messages below print through them
        jsr video_text
        jsr cls_text
        lda $FBB3
        cmp #$06
        beq @iie
        LDAX msg_ii
        jmp halt_msg
@iie:   lda $FBC0
        bne @notc
        LDAX msg_iic
        jmp halt_msg
@notc:  ldx #0
        cmp #$E0
        bne :+
        inx
:       stx st_enh
        sec
        jsr $FE1F               ; an RTS on a //e; clears C on a IIgs
        bcs @notgs
        LDAX msg_gs
        jmp halt_msg
@notgs: jsr lc_copy             ; no ROM call from here on
        lda #0
        .byte $1A               ; INC A on a 65C02; a 2-cycle NOP on an NMOS 6502
        sta st_cpu
        jsr detect_aux
        jsr measure
        bcc @meas
        LDAX msg_novbl
        jmp halt_msg
@meas:  lda mcount
        cmp #228
        bcc @ntsc
        cmp #251
        bcs frame_bad
        lda #0
        sta st_std
        LDAX 20280
        sta fcyc
        stx fcyc+1
        LDAX 312
        jmp @std
@ntsc:  cmp #190
        bcc frame_bad
        cmp #216
        bcs frame_bad
        lda #1
        sta st_std
        LDAX 17030
        sta fcyc
        stx fcyc+1
        LDAX 262
@std:   sta lines
        stx lines+1
        jsr gen_sync
        jsr gen_verify
        ldx #0
        ldy #0
        jmp SYNC1
verify_done:
        lda vr1
        bpl frame_bad
        lda vr2
        bmi frame_bad
        jsr q_clear
        jmp engine_start
frame_bad: LDAX msg_frame
        jmp halt_msg

; ── the language card ───────────────────────────────────────────────────────
; LCCODE (band_iie.s) is loaded at $4000 (HGR page 2, not drawn yet) and runs
; at $D000: copied once, then the card is left reading RAM bank 2, writes
; off. Nothing after this calls the ROM (a RESET gives the ROM back: the
; //e's MMU resets the card).
        .import __LCCODE_LOAD__, __LCCODE_RUN__, __LCCODE_SIZE__
lc_copy:
        lda $C083
        lda $C083               ; bank 2: read RAM, write RAM (two reads)
        lda #<__LCCODE_LOAD__
        sta p0
        lda #>__LCCODE_LOAD__
        sta p0+1
        lda #<__LCCODE_RUN__
        sta p1
        lda #>__LCCODE_RUN__
        sta p1+1
        ldx #>(__LCCODE_SIZE__ + 255)
        ldy #0
@c:     lda (p0),y
        sta (p1),y
        iny
        bne @c
        inc p0+1
        inc p1+1
        dex
        bne @c
        lda $C080               ; read RAM bank 2, no write
        rts

; ── machine detection ───────────────────────────────────────────────────────
; 64K or not. Every card in the AUX connector reads back what is written
; anywhere in it: [B] Sather, Understanding the Apple IIe p. 5-38 (OCR): the
; 1K card answers EN80' on any address and repeats every $400. So the test
; uses two addresses $400 apart, as [B] Apple's Misc. Technical Note #2
; ($800 / $C00), twice, with other values: with no card the CPU reads what the
; video scanner last fetched (Sather p. 5-39). The five bytes read are kept
; and shown when the answer is no (sb_auxread): 64K = A5 5A C3 3C 00, the 1K
; card = 5A 5A 3C 3C 00. The fifth is main $0C00, which must stay 0.
detect_aux:
        ldx #auxrd_end - auxrd_src - 1
@c:     lda auxrd_src,x
        sta auxrd,x
        dex
        bpl @c
        lda #0
        sta aux_retry
        jsr @probe
        lda st_aux
        bne @done
        ; One bad read used to disable all double-mode screens until
        ; reboot. Keep the first evidence, require two complete passes
        ; to recover, and never retry a write that leaked into main.
        lda aux_rd+4
        bne @done
        ldx #4
@keep:  lda aux_rd,x
        sta aux_first,x
        dex
        bpl @keep
        jsr @probe
        lda st_aux
        beq @restore
        jsr @probe
        lda st_aux
        sta aux_retry
@restore:
        ldx #4
@copy:  lda aux_first,x
        sta aux_rd,x
        dex
        bpl @copy
@done:  rts
@probe: lda #0
        sta st_aux
        sta $0C00
        lda #$A5
        ldx #$5A
        jsr @pair
        stx aux_rd
        sta aux_rd+1
        lda #$C3
        ldx #$3C
        jsr @pair
        stx aux_rd+2
        sta aux_rd+3
        lda $0C00
        sta aux_rd+4
        ldx #4
@v:     lda aux_rd,x
        cmp aux_want,x
        bne @no
        dex
        bpl @v
        inc st_aux
@no:    rts
@pair:  sta $C005               ; RAMWRT on: A to aux $0C00, then X to aux $0800
        sta $0C00
        stx $0800
        sta $C004
        lda #$0C
        sta auxrd+5
        jsr auxrd
        tax                     ; X = aux $0C00
        lda #$08
        sta auxrd+5
        jmp auxrd               ; A = aux $0800
aux_want: .byte $A5, $5A, $C3, $3C, 0
auxrd_src:                      ; runs in zero page: RAMRD leaves it alone
        sta $C003               ; RAMRD on
        lda $0C00               ; (its high byte is set by detect_aux)
        sta $C002               ; RAMRD off (A is kept)
        rts
auxrd_end:

; Frame length, roughly: 85 cycles a loop, from one VBL start to the next.
; PAL 20280/85 = 238.6, NTSC 17030/85 = 200.4. C set = no VBL edge or too
; many loops (an accelerator).
measure:
        ldx #0
        ldy #0
        lda #8
        sta t0
@m0:    lda RDVBL               ; wait for the display part, with a time-out
        bmi @m1
        dey
        bne @m0
        dex
        bne @m0
        dec t0
        bne @m0
        sec
        rts
@m1:    lda RDVBL               ; wait for VBL, with a time-out
        bpl @go
        dey
        bne @m1
        dex
        bne @m1
        dec t0
        bne @m1
        sec
        rts
@go:    ldx #0
        jmp mloop
        .align 256
mloop:
@mA:    inx                     ; 2
        beq @over               ; 2
        PADC 74
        lda RDVBL               ; 4
        BRS bpl, @mA            ; 3 = 85
@mB:    inx
        beq @over
        PADC 74
        lda RDVBL
        BRS bmi, @mB
        stx mcount
        clc
        rts
@over:  sec
        rts

; SYNC1: wait for the display, then for VBL (the read at A, 0-6 cycles past
; the edge E: line 191 hpos 64), then F-10 + JMP so the next read is at A+F-1.
; SYNC2: F-8 + the read + BPL taken: each read one cycle earlier in the frame
; than the last, until it lands at E-1 and sees the display. Then the BPL
; falls through and JMP PRE starts PRE at E+5 (line 192 hpos 4).
gen_sync:
        lda #<SYNC2
        sta em
        lda #>SYNC2
        sta em+1
        lda fcyc
        sec
        sbc #8
        sta padl
        lda fcyc+1
        sbc #0
        sta padh
        jsr emit_pad
        lda em                  ; rd
        sta tmp
        lda em+1
        sta tmp+1
        lda #$AD                ; LDA $C019
        jsr emit
        lda #<RDVBL
        jsr emit
        lda #>RDVBL
        jsr emit
        lda #$10                ; BPL SYNC2
        jsr emit
        lda em
        clc
        adc #1
        eor #$FF                ; offset = SYNC2 - (em + 1)
        clc
        adc #1
        jsr emit
        lda #$4C                ; JMP PRE
        jsr emit
        lda #<PRE
        jsr emit
        lda #>PRE
        jsr emit
        lda #<SYNC1
        sta em
        lda #>SYNC1
        sta em+1
        ldx #0
@cp:    lda sync1_head,x
        jsr emit
        inx
        cpx #10
        bne @cp
        lda fcyc
        sec
        sbc #10
        sta padl
        lda fcyc+1
        sbc #0
        sta padh
        jsr emit_pad
        lda #$4C                ; JMP rd
        jsr emit
        lda tmp
        jsr emit
        lda tmp+1
        jmp emit
sync1_head:
        .byte $AD, <RDVBL, >RDVBL, $10, $FB     ; w: LDA $C019 / BPL w
        .byte $AD, <RDVBL, >RDVBL, $30, $FB     ; c: LDA $C019 / BMI c

; PRE at boot: two reads that prove the frame is exactly F cycles: at E+F-1
; (still the display: vr1 bit 7 set) and at E+2F (VBL: vr2 bit 7 clear).
gen_verify:
        lda #<PRE
        sta em
        lda #>PRE
        sta em+1
        lda fcyc
        sec
        sbc #9
        sta padl
        lda fcyc+1
        sbc #0
        sta padh
        jsr emit_pad
        ldx #0
        jsr @rd
        lda fcyc
        sec
        sbc #6
        sta padl
        lda fcyc+1
        sbc #0
        sta padh
        jsr emit_pad
        ldx #1
        jsr @rd
        lda #$4C
        jsr emit
        lda #<verify_done
        jsr emit
        lda #>verify_done
        jmp emit
@rd:    lda #$AD
        jsr emit
        lda #<RDVBL
        jsr emit
        lda #>RDVBL
        jsr emit
        lda #$85                ; STA zp
        jsr emit
        txa
        clc
        adc #vr1
        jmp emit

msg_ii:
        STR "THIS DISK NEEDS AN APPLE //E."
        STR "THIS IS AN APPLE ][ OR ][+."
        STR ""
        STR "NOTHING WAS WRITTEN TO THE DISK."
        STR "YOU MAY SWITCH THE COMPUTER OFF."
        .byte 0
msg_iic:
        STR "THIS DISK NEEDS AN APPLE //E."
        STR "THIS IS AN APPLE //C: IT HAS ITS OWN"
        STR "DISK, THE //C CALIBRATION DISK"
        STR "(ITS VERTICAL BLANKING DIFFERS)."
        STR ""
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_gs:
        STR "THIS DISK NEEDS AN APPLE //E."
        STR "THIS IS AN APPLE IIGS: NOT SUPPORTED."
        STR ""
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_novbl:
        STR "NO VERTICAL BLANKING SEEN AT $C019."
        STR "IS THIS A REAL APPLE //E?"
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_frame:
        STR "THE FRAME IS NEITHER 20280 (PAL) NOR"
        STR "17030 (NTSC) CYCLES LONG."
        STR "IS AN ACCELERATOR ON? SWITCH IT OFF."
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
