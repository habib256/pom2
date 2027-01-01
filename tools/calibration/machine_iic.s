;
; machine_iic.s — the Apple //c side of the calibration engine (the //e's is
; machine_iie.s). The same three promises:
;
;   * `start` ends in `jmp engine_start` with fcyc, lines, st_std, st_cpu,
;     st_aux, st_enh set, or in halt_msg;
;   * after `ldx #0 / ldy #0 / jmp SYNC1`, the generated code reaches
;     `jmp PRE` so that PRE's first instruction starts at line 192 hpos 4,
;     X = Y = 0;
;   * nothing else in the engine knows how the lock was made.
;
; On a //c, $C019 is VBLINT: a LATCH, set at the start of vertical blanking
; when the VBL interrupt is enabled ($C05B with IOUDIS off), kept through
; reads, cleared by any access to $C070 or a read of $C07E ([B] Apple IIc
; Technical Note #9, which corrects the Technical Reference 2nd ed.; [B] TRM
; 2nd ed. p. 190 table: EnVBL $C05B, DisVBL $C05A, RstVBL $C070). The lock
; is French Touch's ([A] DIX loader.a TIMERS_SYNC, tuned on a real //c PAL):
; each pass clears the latch mid-frame and reads it one cycle earlier than
; the last, until a read lands just before the edge. In POM2 the first read
; that sees the latch set is at line 191 hpos 64 ([A] arekkusu42's BEAMPOS on
; a //c, docs/dev/display-beam-racing.md § Beam racing: replaying mid-frame soft switches and RAM writes; pinned ft_loader_sync), so the exit read is at
; hpos 63 and PRE starts at line 192 hpos 4, as on the //e.
;
; What this file also does once, before the first screen (docs/
; calibration_disk_iic.md § Hazards): it reads the power-on RAM and the
; language card state before anything is written, finds the ROM version,
; takes the CRC-32 of both ROM banks (the only two $C028 accesses of the
; disk, from RAM, interrupts off), copies the pattern data into the language
; card (bank 2) and reads it from there, slows a //c Plus's accelerator, and
; points the Ctrl-Reset vector at `resume`. It never touches AN3 or 80COL:
; the first screen (M1) shows the Chat Mauve adapter's latch as power-on
; left it.

        .setcpu "65C02"

        .import __LCDATA_LOAD__, __LCDATA_RUN__, __LCDATA_SIZE__
        .import __AUXPIC_LOAD__, __AUXPIC_RUN__, __AUXPIC_SIZE__

; ── //c zero page (free in engine.inc's map) ────────────────────────────────
st_auto   = $59         ; reel: automatic advance on
reel_case = $5A
reel_run  = $5B
reel_fc   = $5C         ; frames left in this run (hook 4)
reel_same = $5D         ; re-run of the same case: no redraw
last_cur  = $5E
tcur      = $5F         ; 2: cycles emitted so far in a timed list
crc       = $61         ; 4
xfl       = $65         ; the shown pattern's D_XFLAGS
kval      = $66         ; the key latch's low 7 bits at the results page
c16       = $67         ; 2
romv      = $69         ; $FBBF
isplus    = $6A         ; 1 on a //c Plus
q0        = $6B         ; 2
q1        = $6D         ; 2
q2        = $6F
q3        = $70
q4        = $71
q5        = $72
q6        = $73         ; 2
q8        = $75         ; 2
q10       = $77         ; 4
; the stage-0 page classifier runs in zero page (RAMRD does not move zero page)
CLS       = $C0
cl_sig    = $F4         ; 4
cl_mix    = $F8
; after the boot: XC, a 256-byte block copy that may read and write aux memory
; (copy_xc), and its two pointers
XC        = $C9
zsrc      = $F9         ; 2
zdst      = $FB         ; 2

; ════════════════════════════════════════════════════════════════════════════
start:  sei
        cld
        ldx #$FF
        txs
        stz ser_done            ; BSS2 is not cleared: power-on garbage
        lda $C011               ; [stage 0] RDLCBNK2, RDLCRAM — before any $C08x
        sta s0_lc
        lda $C012
        sta s0_lc+1
        jsr stage0              ; power-on RAM, warm-boot mark (writes nothing first)
        jsr init_tables
        ldx $2B                 ; the loader leaves slot*16 here
        lda $C088,x             ; drive motor off (a read: no write path)
        lda $FBB3
        sta id_b3
        cmp #$06
        beq :+
        LDAX msg_not2c
        jmp halt_plain
:       lda $FBC0
        sta id_c0
        beq :+
        LDAX msg_note
        jmp halt_plain
:       lda $FBBF
        sta id_bf
        sta romv
        ldx #0
        cmp #$05
        bne :+
        inx
:       stx isplus
        lda #0
        .byte $1A               ; INC A on a 65C02; a 2-cycle NOP on a 6502
        bne :+
        LDAX msg_nmos
        jmp halt_plain
:       lda #1
        sta st_cpu
        sta st_enh
        jsr cpu_probe
        jsr aux_copy            ; the pictures to aux $6000 (after stage 0 read it)
        jsr lc_copy             ; the rest of the data to the language card; ROM read
        jsr rom_crc             ; the staging area is free: the CRC table goes there
        lda $C080               ; from here on the data is read in LC RAM (bank 2)
        lda isplus
        beq :+
        jsr plus_slow_measured
:       jsr detect_aux
        jsr vbl_arm
        jsr measure_iic
        bcc @meas
        jsr vbl_disarm
        LDAX msg_novbl
        jmp halt_plain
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
        ldx st_std
        lda verify_l,x
        sta p1
        lda verify_h,x
        sta p1+1
        LDAX verify_done
        jsr gen_list_pre        ; PRE = the verify reads, then JMP verify_done
        ldx #0
        ldy #0
        jmp SYNC1
verify_done:
        jsr vbl_disarm
        ldx #5
:       lda resbuf,x
        sta vr,x
        dex
        bpl :-
        lda vr                  ; E+F-1: still before the edge
        bmi frame_bad
        lda vr+1                ; E+2F: on it — the frame is F cycles exactly
        bpl frame_bad
        jsr save_state
        jsr install_xc
        lda #<resume            ; Ctrl-Reset comes back here ([B] //c TRM: the
        sta $03F2               ; ROM honours $03F2/3 when $03F4 = $03F3 EOR $A5)
        lda #>resume
        sta $03F3
        eor #$A5
        sta $03F4
        jmp engine_start
frame_bad:
        jsr vbl_disarm
        LDAX msg_frame
        jmp halt_plain
verify_l: .byte <verify_0, <verify_1
verify_h: .byte >verify_0, >verify_1

; Ctrl-Reset: the ROM gave back the ROM and reset the IOU/MMU; the //c Plus's
; reset made its accelerator fast again. Zero page may hold the Monitor's
; values: everything the engine needs comes back from the saved copy.
resume: sei
        cld
        ldx #$FF
        txs
        lda $C080               ; the pattern data: LC RAM bank 2, read only
        jsr init_tables
        jsr install_xc
        jsr restore_state
        jsr vbl_disarm
        lda isplus
        beq :+
        jsr plus_slow
:       stz m1_valid
        jsr bench_defaults
        jmp contents

save_state:
        ldx #7
:       lda st_std,x            ; st_std st_o st_aux st_cpu (zp $12-$15)
        sta saved,x
        dex
        bpl :-
        lda lines
        sta saved+8
        lda lines+1
        sta saved+9
        lda fcyc
        sta saved+10
        lda fcyc+1
        sta saved+11
        lda romv
        sta saved+12
        lda isplus
        sta saved+13
        lda st_enh
        sta saved+14
        rts
restore_state:
        ldx #7
:       lda saved,x
        sta st_std,x
        dex
        bpl :-
        lda saved+8
        sta lines
        lda saved+9
        sta lines+1
        lda saved+10
        sta fcyc
        lda saved+11
        sta fcyc+1
        lda saved+12
        sta romv
        lda saved+13
        sta isplus
        lda saved+14
        sta st_enh
        rts

; Unexpected IRQ, NMI or BRK (the language card holds the vectors once the
; data is there): say so and stop. Interrupts are off for the whole disk.
brk_trap:
        sei
        cld
        ldx #$FF
        txs
        lda $C080
        LDAX msg_brk
        jmp halt_plain

; A message with no AN3 / 80COL access (before the first screen, or on a
; machine that is not a //c): TEXT, page 1, no MIXED, 80STORE and ALTCHAR off.
halt_plain:
        pha
        txa
        pha
        jsr text_plain
        jsr cls_text
        pla
        tax
        pla
        jmp halt_msg
text_plain:
        lda $C051
        lda $C054
        lda $C052
        sta $C000
        sta $C00E
        rts

; ── VBLINT ──────────────────────────────────────────────────────────────────
; [A] French Touch sysconst.a / loader.a: IOUDIS off to reach the IOU's VBL
; mask, then IOUDIS on again ($C05E/$C05F are DHIRES only with IOUDIS on).
vbl_arm:
        sta $C079               ; IOUDIS off
        sta $C05B               ; EnVBL
        sta $C078               ; IOUDIS on
        lda $C070               ; clear VBLINT
        rts
vbl_disarm:
        sta $C079
        sta $C05A               ; DisVBL
        sta $C078
        lda $C070
        rts

; Wait for a VBLINT edge with a time-out (C set: none in ~1 s).
vbl_wait:
        ldx #0
        ldy #0
        lda #8
        sta t0
@w:     lda RDVBL
        bmi @ok
        dey
        bne @w
        dex
        bne @w
        dec t0
        bne @w
        sec
        rts
@ok:    clc
        rts

; Frame length, roughly: 85-cycle loops from one VBLINT edge to the next.
measure_iic:
        lda $C070
        jsr vbl_wait
        bcc :+
        rts
:       lda $C070
        ldx #0
        jmp mloop_c
        .align 256
mloop_c:
@m:     inx                     ; 2
        beq @over               ; 2
        PADC 74
        lda RDVBL               ; 4
        BRS bpl, @m             ; 3 = 85
        stx mcount
        clc
        rts
@over:  sec
        rts

; SYNC1: arm VBLINT, clear it, wait for it (the read at A, 0-6 cycles past
; the edge E), then F-14 cycles with a clear in the middle and JMP rd: the
; next read is at A+F-1. SYNC2: F-12 cycles with a clear 10000 cycles in,
; the read, BMI back (3): each read one cycle earlier than the last, until
; it lands at E-1 and sees the latch clear. Then BMI falls through and JMP
; PRE starts PRE at E+5 = line 192 hpos 4.
gen_sync:
        lda #<SYNC2
        sta em
        lda #>SYNC2
        sta em+1
        LDAX 10000
        sta padl
        stx padh
        jsr emit_pad
        LDAX $C070
        jsr emit_lda
        lda fcyc
        sec
        sbc #<10012
        sta padl
        lda fcyc+1
        sbc #>10012
        sta padh
        jsr emit_pad
        lda em                  ; rd
        sta tmp
        lda em+1
        sta tmp+1
        LDAX RDVBL
        jsr emit_lda
        lda #$30                ; BMI SYNC2
        jsr emit
        lda em
        clc
        adc #1
        eor #$FF                ; offset = SYNC2 - (em + 1), SYNC2 page-aligned
        clc
        adc #1
        jsr emit
        .assert <SYNC2 = 0, error, "SYNC2 must be page-aligned"
        lda #$4C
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
        cpx #SYNC1_HEAD_N
        bne @cp
        LDAX 10000
        sta padl
        stx padh
        jsr emit_pad
        LDAX $C070
        jsr emit_lda
        lda fcyc
        sec
        sbc #<10014
        sta padl
        lda fcyc+1
        sbc #>10014
        sta padh
        jsr emit_pad
        lda #$4C                ; JMP rd
        jsr emit
        lda tmp
        jsr emit
        lda tmp+1
        jmp emit
sync1_head:
        .byte $8D, $79, $C0     ; STA $C079   IOUDIS off
        .byte $8D, $5B, $C0     ; STA $C05B   EnVBL
        .byte $8D, $78, $C0     ; STA $C078   IOUDIS on
        .byte $AD, $70, $C0     ; LDA $C070   clear
        .byte $AD, <RDVBL, >RDVBL, $10, $FB     ; w: LDA $C019 / BPL w
SYNC1_HEAD_N = * - sync1_head

emit_lda:                       ; LDA abs (A/X = address)
        pha
        lda #$AD
        jsr emit
        pla
        jsr emit
        txa
        jmp emit

; ── timed lists (patterns_iic.py timed_list) ────────────────────────────────
; (p1) = n, then n rows (T lo, T hi, opcode, addr lo, addr hi, dst), then
; T_end lo/hi. For each row: pad to T - 3, the 4-cycle access (its bus cycle
; is T, counted from PRE's first cycle), then STA resbuf+dst when dst is not
; $FF. Ends padded to T_end. tcur = the cycles already emitted.
gen_timed:
        ldy #0
        lda (p1),y
        sta q2                  ; rows left
        inc p1
        bne @row
        inc p1+1
@row:   lda q2
        beq @end
        ldy #0                  ; pad = T - 3 - tcur
        lda (p1),y
        sec
        sbc #3
        sta padl
        iny
        lda (p1),y
        sbc #0
        sta padh
        lda padl
        sec
        sbc tcur
        sta padl
        lda padh
        sbc tcur+1
        sta padh
        jsr emit_pad
        ldy #2
        lda (p1),y
        jsr emit
        iny
        lda (p1),y
        jsr emit
        iny
        lda (p1),y
        jsr emit
        ldy #0                  ; tcur = T + 1
        lda (p1),y
        clc
        adc #1
        sta tcur
        iny
        lda (p1),y
        adc #0
        sta tcur+1
        ldy #5
        lda (p1),y
        cmp #$FF
        beq @nx
        clc
        adc #<resbuf
        pha
        lda #$8D                ; STA resbuf+dst
        jsr emit
        pla
        jsr emit
        lda #>resbuf
        adc #0
        jsr emit
        lda tcur
        clc
        adc #4
        sta tcur
        bcc @nx
        inc tcur+1
@nx:    lda p1
        clc
        adc #6
        sta p1
        bcc :+
        inc p1+1
:       dec q2
        jmp @row
@end:   ldy #0                  ; pad = T_end - tcur
        lda (p1),y
        sec
        sbc tcur
        sta padl
        iny
        lda (p1),y
        sbc tcur+1
        sta padh
        jmp emit_pad

; PRE = the list at (p1), then JMP A/X (verify and the results page's probes:
; no disarm prefix, VBLINT must stay armed for them).
gen_list_pre:
        sta q6
        stx q6+1
        lda #<PRE
        sta em
        lda #>PRE
        sta em+1
        stz tcur
        stz tcur+1
        jsr gen_timed
        lda #$4C
        jsr emit
        lda q6
        jsr emit
        lda q6+1
        jmp emit

; Each pattern's PRE (kernel.s compile ends here): disarm VBLINT (16 cycles),
; then the reel's one-shot case or a plain wait, so that the JSR of line 200
; starts at hpos o of line 200 (513 + o cycles in all, as on the //e).
gen_preroll:
        lda #<PRE
        sta em
        lda #>PRE
        sta em+1
        ldx #0
@d:     lda disarm_code,x
        jsr emit
        inx
        cpx #12
        bne @d
        lda #16
        sta tcur
        stz tcur+1
        lda xfl
        and #X_REEL
        beq @plain
        jsr gen_reel
        jmp @jmp
@plain: lda o_                  ; 513 + o - 16, o signed
        sta padl
        ldx #0
        cmp #$80
        bcc :+
        dex
:       stx padh
        clc
        lda padl
        adc #<497
        sta padl
        lda padh
        adc #>497
        sta padh
        jsr emit_pad
@jmp:   lda #$4C
        jsr emit
        lda #<PROG
        jsr emit
        lda #>PROG
        jmp emit
disarm_code:
        .byte $8D, $79, $C0, $8D, $5A, $C0, $8D, $78, $C0, $AD, $70, $C0

; The reel case's one-shot (patterns_iic.py reel_case): n entries (f | L.8
; << 1, L, h, switch); each access at T = f * F + ((L - 192) mod lines) * 65
; + h - 4 cycles after PRE's first cycle; then padded to 513 + o + K * F,
; the first such that is reachable (pads are 0 or >= 2 cycles).
gen_reel:
        ldx reel_case
        lda reel_lo,x
        sta p1
        lda reel_hi,x
        sta p1+1
        ldy #6
        lda (p1),y
        sta q2                  ; entries
        lda p1
        clc
        adc #7
        sta p1
        bcc @e
        inc p1+1
@e:     lda q2
        bne :+
        jmp @end
:       ldy #1                  ; q6 = L
        lda (p1),y
        sta q6
        ldy #0
        lda (p1),y
        lsr a
        and #1
        sta q6+1
        lda q6                  ; d = L - 192, or L + lines - 192
        sec
        sbc #192
        sta q8
        lda q6+1
        sbc #0
        sta q8+1
        bcs :+
        lda q8
        clc
        adc lines
        sta q8
        lda q8+1
        adc lines+1
        sta q8+1
:       lda q8                  ; q10 = d * 65 = d * 64 + d
        sta q10
        lda q8+1
        sta q10+1
        ldx #6
:       asl q10
        rol q10+1
        dex
        bne :-
        lda q10
        clc
        adc q8
        sta q10
        lda q10+1
        adc q8+1
        sta q10+1
        ldy #2                  ; + h - 4
        lda (p1),y
        sec
        sbc #4
        clc
        adc q10
        sta q10
        bcc :+
        inc q10+1
:       ldy #0                  ; + F when f = 1
        lda (p1),y
        and #1
        beq :+
        lda q10
        clc
        adc fcyc
        sta q10
        lda q10+1
        adc fcyc+1
        sta q10+1
:       lda q10                 ; pad = T - 3 - tcur
        sec
        sbc #3
        sta padl
        lda q10+1
        sbc #0
        sta padh
        lda padl
        sec
        sbc tcur
        sta padl
        lda padh
        sbc tcur+1
        sta padh
        jsr emit_pad
        ldy #3
        lda (p1),y
        cmp #$50
        lda #$AD                ; LDA abs for $C05x
        bcs :+
        lda #$8D                ; STA abs for $C00x
:       jsr emit
        lda (p1),y
        jsr emit
        lda #$C0
        jsr emit
        lda q10                 ; tcur = T + 1
        clc
        adc #1
        sta tcur
        lda q10+1
        adc #0
        sta tcur+1
        lda p1
        clc
        adc #4
        sta p1
        bcc :+
        inc p1+1
:       dec q2
        jmp @e
@end:   lda o_                  ; T_end = 513 + o, then + F until reachable
        sta q10
        ldx #0
        cmp #$80
        bcc :+
        dex
:       stx q10+1
        lda q10
        clc
        adc #<513
        sta q10
        lda q10+1
        adc #>513
        sta q10+1
@k:     lda q10                 ; pad = T_end - tcur: 0 or >= 2
        sec
        sbc tcur
        sta padl
        lda q10+1
        sbc tcur+1
        sta padh
        bcc @more
        bne @ok
        lda padl
        cmp #1
        bne @ok
@more:  lda q10
        clc
        adc fcyc
        sta q10
        lda q10+1
        adc fcyc+1
        sta q10+1
        jmp @k
@ok:    jmp emit_pad

; ── stage 0: the RAM as power-on left it ────────────────────────────────────
; Main: the language card's RAM, bank 2 and the upper 8 KB ($D000-$FFFF, 48
; pages, read with $C080: no write) — the rest of main RAM below $C000 has
; been through the firmware and the loader (which uses $0900-$0BFF too).
; Aux: $0C00-$BFFF, before the pictures are copied there. A page's class is
; its first four bytes when the whole page repeats them, else MIX. Summary
; per range: the first page's class, how many pages share it, how many MIX.
stage0: ldx #cls_end - cls_src - 1
@c:     lda cls_src,x
        sta CLS,x
        dex
        bpl @c
        lda #$02                ; main: the first STA is RAMRD OFF
        sta CLS+1
        lda $C080               ; read LC RAM bank 2 (a read: no write enable)
        lda #$D0
        ldx #$00                ; to $FF (the page counter wraps)
        jsr cls_range
        lda $C082               ; the ROM again
        ldx #5
:       lda q10,x               ; (class 4, same, mix) -> s0m
        sta s0m,x
        dex
        bpl :-
        lda #$03                ; aux: RAMRD ON
        sta CLS+1
        lda #$0C
        ldx #$C0
        jsr cls_range
        ldx #5
:       lda q10,x
        sta s0a,x
        dex
        bpl :-
        ; the warm-boot mark: aux $0B00 = "P2C" $A5 if this disk ran since power-on
        lda #$0B
        jsr cls_page
        ldx #3
        lda #1
        sta boot_warm
:       lda cl_sig,x
        cmp warm_mark,x
        beq @eq
        stz boot_warm
@eq:    dex
        bpl :-
        sta $C005               ; RAMWRT on: write the mark in aux
        ldx #3
:       lda warm_mark,x
        sta $0B00,x
        dex
        bpl :-
        sta $C004
        lda boot_warm
        eor #1
        sta m1_valid
        rts
warm_mark: .byte "P2C", $A5

; A = first page, X = end page. q10..q10+3 = the first page's class, q10+4
; = pages of that class, q10+5 = MIX pages.
cls_range:
        sta q4
        stx q5
        stz q10+4
        stz q10+5
        lda q4
        jsr cls_page
        ldx #3
:       lda cl_sig,x
        sta q10,x
        dex
        bpl :-
@p:     lda q4
        cmp q5
        beq @d
        jsr cls_page
        lda cl_mix
        beq :+
        inc q10+5
        bra @n
:       ldx #3
@s:     lda cl_sig,x
        cmp q10,x
        bne @n
        dex
        bpl @s
        inc q10+4
@n:     inc q4
        bra @p
@d:     rts
cls_page:
        sta CLS + (cls_l1 - cls_src) + 2
        sta CLS + (cls_l2 - cls_src) + 2
        jmp CLS

cls_src:                        ; copied to CLS: RAMRD may be on while it runs
        sta $C003               ; RAMRD on ($C002 for main pages)
        ldx #0
cls_l1: lda $FF00,x
        sta cl_sig,x
        inx
        cpx #4
        bne cls_l1
        ldx #0
        ldy #0
cls_l2: lda $FF00,x
        cmp cl_sig,y
        bne @mix
        iny
        tya
        and #3
        tay
        inx
        bne cls_l2
        lda #0
        beq @end
@mix:   lda #1
@end:   sta cl_mix
        sta $C002               ; RAMRD off
        rts
cls_end:
        .assert CLS + cls_end - cls_src <= cl_sig, error, "classifier overlaps cl_sig"

; ── auxiliary memory (every //c has it; checked as on the //e) ──────────────
detect_aux:
        ldx #auxrd_end - auxrd_src - 1
@c:     lda auxrd_src,x
        sta auxrd,x
        dex
        bpl @c
        lda #0
        sta st_aux
        sta $0C00
        sta $C005               ; RAMWRT on: $0C00 below is aux
        lda #$A5
        sta $0C00
        sta $C004
        jsr auxrd
        cmp #$A5
        bne @no
        lda $0C00
        bne @no
        sta $C005
        lda #$5A
        sta $0C00
        sta $C004
        jsr auxrd
        cmp #$5A
        bne @no
        lda $0C00
        bne @no
        inc st_aux
@no:    rts
auxrd_src:                      ; runs in zero page: RAMRD leaves it alone
        sta $C003
        lda $0C00
        sta $C002
        rts
auxrd_end:

; ── CPU ─────────────────────────────────────────────────────────────────────
cpu_probe:
        sed                     ; $99 + 1 in decimal: Z set on a 65C02 (valid
        clc                     ; decimal flags), clear on an NMOS 6502
        lda #$99
        adc #$01
        php
        cld
        pla
        and #$02
        lsr a
        sta cpu_dz
        lda #$FF
        sta $EA
        .byte $07, $EA          ; RMB0 $EA on a Rockwell / WDC 65C02; two NOPs otherwise
        lda $EA
        and #1
        eor #1
        sta cpu_rmb             ; 1 = the bit instructions exist
        rts

; ── CRC-32 of the ROM banks ─────────────────────────────────────────────────
; IEEE 802.3 CRC-32 (reflected, $EDB88320, init and final $FFFFFFFF) of the
; bytes the CPU reads at $C100-$FFFF; on the //c Plus $CC00-$CFFF are left
; out (the MIG's window in bank 1, [D] MAME). Table at POOL ($0C00-$0FFF),
; overwritten later by the compiled kernels. Bank 1: one LDA $C028 there and
; one back — the only $C02x accesses on the disk — from RAM, interrupts off
; ([B] //c TRM: $C028 toggles ROMBANK; from ROM the CPU would land in the
; other bank). ROM 255 has 16 KB: one bank.
CRCT = POOL
rom_crc:
        ldx #0                  ; the table
@t:     stx q0
        lda #0
        sta q10+1
        sta q10+2
        sta q10+3
        txa
        sta q10
        ldy #8
@b:     lsr q10+3
        ror q10+2
        ror q10+1
        ror q10
        bcc @n
        lda q10
        eor #$20
        sta q10
        lda q10+1
        eor #$83
        sta q10+1
        lda q10+2
        eor #$B8
        sta q10+2
        lda q10+3
        eor #$ED
        sta q10+3
@n:     dey
        bne @b
        ldx q0
        lda q10
        sta CRCT,x
        lda q10+1
        sta CRCT+$100,x
        lda q10+2
        sta CRCT+$200,x
        lda q10+3
        sta CRCT+$300,x
        inx
        bne @t
        jsr crc_bank
        ldx #3
:       lda crc,x
        sta crc0,x
        dex
        bpl :-
        stz crc1_ok
        lda romv
        cmp #$FF
        beq @one
        lda $C028               ; ROMBANK: bank 1
        jsr crc_bank
        lda $C028               ; bank 0 again
        ldx #3
:       lda crc,x
        sta crc1,x
        dex
        bpl :-
        lda #1
        sta crc1_ok
@one:   rts
crc_bank:
        lda #$FF
        sta crc
        sta crc+1
        sta crc+2
        sta crc+3
        stz q1
        lda #$C1
        sta q1+1
@pg:    lda isplus
        beq @go
        lda q1+1
        cmp #$CC
        bcc @go
        cmp #$D0
        bcc @skip
@go:    ldy #0
@by:    lda (q1),y
        eor crc
        tax
        lda crc+1
        eor CRCT,x
        sta crc
        lda crc+2
        eor CRCT+$100,x
        sta crc+1
        lda crc+3
        eor CRCT+$200,x
        sta crc+2
        lda CRCT+$300,x
        sta crc+3
        iny
        bne @by
@skip:  inc q1+1
        bne @pg
        ldx #3
:       lda crc,x
        eor #$FF
        sta crc,x
        dex
        bpl :-
        rts

; ── the language card: the pattern data lives there ─────────────────────────
lc_copy:
        lda $C083
        lda $C083               ; LC bank 2: read RAM, write RAM (two reads)
        lda #<__LCDATA_LOAD__
        sta q0
        lda #>__LCDATA_LOAD__
        sta q0+1
        lda #<__LCDATA_RUN__
        sta q1
        lda #>__LCDATA_RUN__
        sta q1+1
        LDAX __LCDATA_SIZE__
        sta q6
        stx q6+1
        ldy #0
@c:     lda q6
        ora q6+1
        beq @v
        lda (q0),y
        sta (q1),y
        inc q0
        bne :+
        inc q0+1
:       inc q1
        bne :+
        inc q1+1
:       lda q6
        bne :+
        dec q6+1
:       dec q6
        jmp @c
@v:     ldx #4                  ; NMI, RESET (never read from here), IRQ/BRK
:       lda #<brk_trap
        sta $FFFA,x
        lda #>brk_trap
        sta $FFFB,x
        dex
        dex
        bpl :-
        lda $C082               ; read ROM again (the CRC), RAM write protected
        rts

; The pictures: staging (main) -> aux $6000-$BFFF, RAMWRT on (reads stay main).
aux_copy:
        lda #<__AUXPIC_LOAD__
        sta q0
        lda #>__AUXPIC_LOAD__
        sta q0+1
        lda #<__AUXPIC_RUN__
        sta q1
        lda #>__AUXPIC_RUN__
        sta q1+1
        LDAX __AUXPIC_SIZE__
        sta q6
        stx q6+1
        sta $C005
        ldy #0
@c:     lda q6
        ora q6+1
        beq @d
        lda (q0),y
        sta (q1),y
        inc q0
        bne :+
        inc q0+1
:       inc q1
        bne :+
        inc q1+1
:       lda q6
        bne :+
        dec q6+1
:       dec q6
        jmp @c
@d:     sta $C004
        rts

install_xc:
        ldx #xc_end - xc_src - 1
:       lda xc_src,x
        sta XC,x
        dex
        bpl :-
        rts
; XC: Y+1 bytes (Y = $FF: 256) from (zsrc) to (zdst); XC+1 = $02 / $03 reads
; main / aux, XC+4 = $04 / $05 writes main / aux. Runs in zero page.
xc_src: sta $C002
        sta $C004
xc_l:   lda (zsrc),y
        sta (zdst),y
        dey
        cpy #$FF
        bne xc_l
        sta $C002
        sta $C004
        rts
xc_end:
        .assert XC + xc_end - xc_src <= zsrc, error, "XC overlaps its pointers"

; ── //c Plus: the CGGA (a Zip Chip) ─────────────────────────────────────────
; [D] MAME apple2e.cpp header @ 2eba6f46: unlock = $5A four times to $C05A,
; then any other value = normal speed, $A5 = lock (POM2's ZipChip.h, from the
; ZIP CHIP manual). Measured: loops per frame before and after, and $C041
; (the VBL mask) at each step (D-02).
plus_slow_measured:
        jsr vbl_arm
        jsr spd_count
        lda c16
        sta plus_spd
        lda c16+1
        sta plus_spd+1
        lda $C041
        sta plus_41
        lda #$5A
        sta $C05A
        sta $C05A
        sta $C05A
        sta $C05A
        lda $C041
        sta plus_41+1
        lda #$08
        sta $C05A
        lda $C041
        sta plus_41+2
        lda #$A5
        sta $C05A
        lda $C041
        sta plus_41+3
        jsr spd_count
        lda c16
        sta plus_spd+2
        lda c16+1
        sta plus_spd+3
        jmp vbl_disarm
plus_slow:                      ; the same, unmeasured (after a Ctrl-Reset)
        lda #$5A
        sta $C05A
        sta $C05A
        sta $C05A
        sta $C05A
        lda #$08
        sta $C05A
        lda #$A5
        sta $C05A
        rts
plus_fast:                      ; back to the speed it had at boot, locked
        lda #$5A
        sta $C05A
        sta $C05A
        sta $C05A
        sta $C05A
        sta $C05B               ; enable acceleration
        lda #$A5
        sta $C05A
        rts
spd_count:                      ; c16 = loops of 13-ish cycles over one frame
        lda $C070
        jsr vbl_wait
        lda $C070
        stz c16
        stz c16+1
@l:     lda RDVBL
        bmi @d
        inc c16
        bne @l
        inc c16+1
        bne @l
@d:     rts

msg_not2c:
        STR "THIS DISK NEEDS AN APPLE //C."
        STR "THIS IS AN APPLE ][ OR ][+."
        STR ""
        STR "NOTHING WAS WRITTEN TO THE DISK."
        STR "YOU MAY SWITCH THE COMPUTER OFF."
        .byte 0
msg_note:
        STR "THIS DISK NEEDS AN APPLE //C."
        STR "THIS IS AN APPLE //E OR A IIGS."
        STR "A //E: USE THE //E CALIBRATION DISK."
        STR "A IIGS: NEITHER DISK SUPPORTS IT."
        STR ""
        STR "NOTHING WAS WRITTEN TO THE DISK."
        STR "YOU MAY SWITCH THE COMPUTER OFF."
        .byte 0
msg_nmos:
        STR "AN APPLE //C WITH AN NMOS 6502?"
        STR "THIS DISK EXPECTS A 65C02."
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_novbl:
        STR "NO VBL INTERRUPT LATCH SEEN AT $C019."
        STR "IS THIS A REAL APPLE //C?"
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_frame:
        STR "THE FRAME IS NEITHER 20280 (PAL) NOR"
        STR "17030 (NTSC) CYCLES LONG."
        STR "IS AN ACCELERATOR ON? SWITCH IT OFF."
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
msg_brk:
        STR "UNEXPECTED BRK OR INTERRUPT."
        STR "PLEASE NOTE THE LAST SCREEN SHOWN."
        STR "NOTHING WAS WRITTEN TO THE DISK."
        .byte 0
