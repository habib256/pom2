;
; kernel.s — the beam kernel: the line-routine compiler (emit_pad,
; emit_access, compile_kind), the frame program, the preroll, the fixed
; VBL routines (key poll, per-frame hooks) and the kernel's entry and exit.
;
; ── the code generator ──────────────────────────────────────────────────────
emit:   sty emit_y
        ldy #0
        sta (em),y
        inc em
        bne :+
        inc em+1
:       ldy emit_y
        rts

; padl/padh cycles of code that does nothing (0 or >= 2). Loops of
; LDX #k / DEX / BNE (5k+1 cycles; X ends at 0), never across a page.
emit_pad:
@big:   lda padh                ; p >= 1281: a full loop of 1276 cycles
        cmp #>1281
        bcc @mid
        bne @dobig
        lda padl
        cmp #<1281
        bcc @mid
@dobig: jsr pagefix
        lda #255
        jsr emit_loop
        sec
        lda padl
        sbc #<1276
        sta padl
        lda padh
        sbc #>1276
        sta padh
        jmp @big
@mid:   lda padh
        bne @loop
        lda padl
        cmp #12
        bcc @small
@loop:  jsr pagefix
        lda padh
        bne @ok
        lda padl
        cmp #12
        bcc @small
@ok:    sec                     ; q = p - 1; k = q / 5, rem = q mod 5
        lda padl
        sbc #1
        sta t0
        lda padh
        sbc #0
        sta t1
        ldx #0
@div:   lda t1
        bne @sub
        lda t0
        cmp #5
        bcc @dd
@sub:   sec
        lda t0
        sbc #5
        sta t0
        lda t1
        sbc #0
        sta t1
        inx
        jmp @div
@dd:    lda t0                  ; a remainder of 1 cannot be padded
        cmp #1
        bne @k
        dex
        lda #6
        sta t0
@k:     txa
        jsr emit_loop
        lda t0
        sta padl
        lda #0
        sta padh
@small: lda padl
        beq @done
        cmp #3
        bne @nop
        lda #$24                ; BIT zp, 3 cycles
        jsr emit
        lda #hk_rs
        jsr emit
        jmp @done
@nop:   lda #$EA                ; NOP, 2 cycles
        jsr emit
        dec padl
        dec padl
        jmp @small
@done:  rts

pagefix:                        ; keep the DEX/BNE pair inside one page
        lda em
        clc
        adc #2
        cmp #$FD
        bcc @ok
        lda #$EA
        jsr emit
        sec
        lda padl
        sbc #2
        sta padl
        lda padh
        sbc #0
        sta padh
        jmp pagefix
@ok:    rts

emit_loop:                      ; LDX #A / DEX / BNE *-1
        pha
        lda #$A2
        jsr emit
        pla
        jsr emit
        lda #$CA
        jsr emit
        lda #$D0
        jsr emit
        lda #$FD
        jmp emit

; One access to $C0(t2), the access on the instruction's last cycle: X = 4
; (LDA abs for $C05x, STA abs for $C00x) or 5 (LDA (zp),Y / STA abs,X).
emit_access:
        cpx #5
        beq @five
        lda t2
        cmp #$50
        lda #$AD                ; LDA abs
        bcs :+
        lda #$8D                ; STA abs
:       jsr emit
        lda rec_op
        beq @norec
        ldx estn
        cpx #8
        bcs @norec
        lda em
        sta estop_lo,x
        lda em+1
        sta estop_hi,x
        inc estn
@norec: lda t2
        jsr emit
        lda #$C0
        jmp emit
@five:  lda t2
        cmp #$50
        bcc @w5
        lda #$B1                ; LDA (zp),Y — Y is 0 in the kernel
        jsr emit
        lda t2
        and #$1F
        asl a
        clc
        adc #ptab
        jmp emit
@w5:    lda #$9D                ; STA abs,X — X is 0 in the kernel
        jsr emit
        lda t2
        jsr emit
        lda #$C0
        jmp emit

; Compile the kind at (p1) into a routine at (em); p1 moves past it.
; Kind data: n | $80 if body-relative, then n pairs (cycle, switch).
compile_kind:
        ldy #0
        lda (p1),y
        sta t3
        and #$7F
        sta t4
        lda #0
        sta pos
        lda #1
        sta t5
@acc:   lda t4
        beq @tail
        ldy t5
        lda (p1),y
        sta t6                  ; cycle
        iny
        lda (p1),y
        sta t2                  ; switch
        iny
        sty t5
        lda t3
        bmi @rel
        lda t6                  ; body cycle = c - o - 6
        sec
        sbc o_
        sec
        sbc #6
        sta t6
@rel:   lda t6
        sec
        sbc pos                 ; gap to the access cycle
        cmp #3
        beq @g3
        cmp #4
        beq @g4
        sec
        sbc #3
        sta padl
        lda #0
        sta padh
        jsr emit_pad
@g3:    ldx #4
        bne @em
@g4:    ldx #5
@em:    jsr emit_access
        lda t6
        clc
        adc #1
        sta pos
        dec t4
        jmp @acc
@tail:  lda #53
        sec
        sbc pos
        sta padl
        lda #0
        sta padh
        jsr emit_pad
        lda #$60                ; RTS
        jsr emit
        lda t5                  ; p1 += 1 + 2n
        clc
        adc p1
        sta p1
        bcc :+
        inc p1+1
:       rts

; ── compile the current pattern ─────────────────────────────────────────────
compile:
.ifndef IIC
        bit pflags              ; a band screen (group G): band_iie.s
        bvc :+
        jsr band_prepare
        jmp @kinds
:
.endif
        lda pflags
        and #8
        beq @fixed
        jsr bench_prepare
        jmp @kinds
@fixed: ldy #D_O
        lda (desc),y
        sta o_
        ldy #D_NK
        lda (desc),y
        sta nkind
        ldy #D_KINDS
        lda (desc),y
        sta p1
        iny
        lda (desc),y
        sta p1+1
        jsr expand_runs
@kinds: lda o_
        sta st_o
        ldy #D_VF
        lda (desc),y
        sta vfirst
        ldy #D_VL
        lda (desc),y
        sta vlast
        ldy #D_HOOK
        lda (desc),y
        sta hook
        tax
        lda hook_base,x
        sta hkbase
        lda hook_count,x
        sta hkn
        lda #<POOL
        sta em
        lda #>POOL
        sta em+1
        lda #0
        sta estn
        sta kidx
@k:     lda kidx
        cmp nkind
        bcs @kd
        tax
        lda em
        sta kaddr_lo,x
        lda em+1
        sta kaddr_hi,x
        lda #0
        cpx vfirst
        bne :+
        lda #1
:       sta rec_op
        jsr compile_kind
        inc kidx
        jmp @k
@kd:    lda #0
        sta rec_op
        jsr build_program
        jmp gen_preroll

expand_runs:
        ldy #D_RUNS
        lda (desc),y
        sta p2
        iny
        lda (desc),y
        sta p2+1
        ldx #0
        ldy #0
@r:     cpx #192
        bcs @done
        lda (p2),y
        sta t0
        iny
        lda (p2),y
        iny
@f:     sta linekind,x
        inx
        dec t0
        bne @f
        jmp @r
@done:  rts

build_program:
        lda #<PROG
        sta em
        lda #>PROG
        sta em+1
        lda #200
        sta ln
        lda #0
        sta ln+1
@l:     jsr line_routine
        lda #$20                ; JSR
        jsr emit
        lda t0
        jsr emit
        lda t1
        jsr emit
        inc ln
        bne :+
        inc ln+1
:       lda ln
        cmp lines
        bne @nw
        lda ln+1
        cmp lines+1
        bne @nw
        lda #0
        sta ln
        sta ln+1
@nw:    lda ln+1
        bne @l
        lda ln
        cmp #200
        bne @l
        lda #$4C                ; JMP PROG
        jsr emit
        lda #<PROG
        jsr emit
        lda #>PROG
        jmp emit

line_routine:                   ; line ln -> routine address in t0/t1
        lda ln+1
        bne @vbl
        lda ln
        cmp #192
        bcs @vbl
        tax
        lda linekind,x
        cmp #$FF
        beq @plain
@kind:  tax
        lda kaddr_lo,x
        sta t0
        lda kaddr_hi,x
        sta t1
        rts
@vbl:   lda ln+1
        bne @last
        lda ln
        cmp #192
        bne :+
        lda vfirst
        jmp @kind
:       cmp #199
        bne :+
        lda #<tail50
        sta t0
        lda #>tail50
        sta t1
        rts
:       cmp #200
        bne :+
        lda #<keypoll
        sta t0
        lda #>keypoll
        sta t1
        rts
:       cmp #201
        bcc @last
        sec
        sbc #201
        cmp hkn
        bcs @last
        clc
        adc hkbase
        tax
        lda hookr_lo,x
        sta t0
        lda hookr_hi,x
        sta t1
        rts
@last:  lda vlast
        cmp #$FF
        beq @plain
        lda ln
        clc
        adc #1
        sta t0
        lda ln+1
        adc #0
        cmp lines+1
        bne @plain
        lda t0
        cmp lines
        bne @plain
        lda vlast
        jmp @kind
@plain: lda #<plain53
        sta t0
        lda #>plain53
        sta t1
        rts

; PRE: wait 513 + o cycles, then JMP PROG — entered at line 192 hpos 4, it
; puts the JSR of line 200 at hpos o of line 200. (The //c build's PRE also
; disarms the VBL interrupt and runs the reel's one-shot: machine_iic.s.)
.ifndef IIC
gen_preroll:
        lda #<PRE
        sta em
        lda #>PRE
        sta em+1
        lda o_
        sta padl
        ldx #0
        cmp #$80
        bcc :+
        dex
:       stx padh
        clc
        lda padl
        adc #<513
        sta padl
        lda padh
        adc #>513
        sta padh
        jsr emit_pad
        lda #$4C
        jsr emit
        lda #<PROG
        jsr emit
        lda #>PROG
        jmp emit
.endif

; ── running a pattern ───────────────────────────────────────────────────────
run_kernel:
        jsr hook_init
        ldx vfirst              ; the base state, once, untimed
        lda kaddr_lo,x
        sta @j+1
        lda kaddr_hi,x
        sta @j+2
@j:     jsr $FFFF
        lda #1
        sta st_run
        inc st_gen
        ldx #0
        ldy #0
        jmp SYNC1

hook_init:
        lda hook
        cmp #1
        beq @op
        cmp #2
        beq @op
        cmp #3
        beq @bar
.ifdef IIC
        cmp #4
        bne :+
        jmp reel_hook_init
:
.endif
        rts
@op:    lda #100
        sta hk_cnt
        sta hk_period
        ldy #D_HK
        lda (desc),y
        sta hk_k
        ldy #D_HOP
        lda (desc),y
        tax
        lda estop_lo,x
        sta hk_op
        lda estop_hi,x
        sta hk_op+1
        rts
@bar:   lda kaddr_lo
        sta hk_p1
        lda kaddr_hi
        sta hk_p1+1
        lda kaddr_lo+1
        sta hk_p2
        lda kaddr_hi+1
        sta hk_p2+1
        sec                     ; the JSR operand of line 40:
        lda lines               ; PROG + 3*(lines - 160) + 1
        sbc #160
        sta tmp
        lda lines+1
        sbc #0
        sta tmp+1
        lda tmp
        asl a
        sta t0
        lda tmp+1
        rol a
        sta t1
        lda t0
        clc
        adc tmp
        sta t0
        lda t1
        adc tmp+1
        sta t1
        lda t0
        clc
        adc #<(PROG + 1)
        sta hk_rs
        sta hk_lv
        lda t1
        adc #>(PROG + 1)
        sta hk_rs+1
        sta hk_lv+1
        lda hk_lv               ; line 48 = 8 lines further
        clc
        adc #24
        sta hk_en
        lda hk_lv+1
        adc #0
        sta hk_en+1
        lda #76
        sta hk_lvc
        lda #72
        sta hk_enc
        rts

on_key: ldx #$FF
        txs
        cld
        lda #0
        sta st_run
        lda KBD
        sta KBDSTRB
        and #$7F
        cmp #$61
        bcc :+
        cmp #$7B
        bcs :+
        and #$DF
:       sta lastkey
        jmp dispatch

wait_key:
        lda KBD
        bpl wait_key
        jmp on_key

; ── the fixed kernel routines (timed: one page, branches checked) ────────────
        .align 256
keypoll:
        lda KBD                 ; 4
        bmi kp_hit              ; 2 (taken only to leave)
        PADC 47
        rts
kp_hit: jmp on_key

plain53:
        PADC 53
        rts

tail50: PADC 50
        rts

; 1 TEXT frame(s) out of 100: the TEXT access at line 192 reads ON while
; hk_cnt <= hk_k. 53 cycles.
hk_tf:  dec hk_cnt              ; 5
        BRS bne, @nz            ; 2 | 3
        lda hk_period           ; 3   10
        sta hk_cnt              ; 3   13
        jmp @j                  ; 3   16
@nz:    nop                     ;     10
        nop                     ;     12
        nop                     ;     14
        nop                     ;     16
@j:     lda hk_k                ; 3   19
        cmp hk_cnt              ; 3   22: C = (k >= cnt)
        lda #$50                ; 2   24
        adc #0                  ; 2   26: $51 = TEXT on
        sta (hk_op),y           ; 6   32
        PADC 21                 ;     53
        rts

; PAGE2 every other frame: flip the PAGE access at line 192.
hk_pa:  lda (hk_op),y           ; 5
        eor #1                  ; 2
        sta (hk_op),y           ; 6   13
        PADC 40
        rts

; The moving bar: lines (lv, lv+1) back to page 1, (en, en+1) to page 2,
; through the JSR operands of the frame program; then both move 2 lines on.
hk_mb1: lda hk_p1               ; 3
        sta (hk_lv),y           ; 6   9
        ldy #3                  ; 2   11
        sta (hk_lv),y           ; 6   17
        ldy #1                  ; 2   19
        lda hk_p1+1             ; 3   22
        sta (hk_lv),y           ; 6   28
        ldy #4                  ; 2   30
        sta (hk_lv),y           ; 6   36
        ldy #0                  ; 2   38
        PADC 15
        rts
hk_mb2: lda hk_p2
        sta (hk_en),y
        ldy #3
        sta (hk_en),y
        ldy #1
        lda hk_p2+1
        sta (hk_en),y
        ldy #4
        sta (hk_en),y
        ldy #0
        PADC 15
        rts
hk_mb3: dec hk_lvc              ; 5
        BRS bne, @nz            ; 2 | 3
        lda #76                 ; 2   9
        sta hk_lvc              ; 3   12
        lda hk_rs               ; 3   15
        sta hk_lv               ; 3   18
        lda hk_rs+1             ; 3   21
        sta hk_lv+1             ; 3   24
        nop                     ; 2   26
        jmp @done               ; 3   29
@nz:    clc                     ;     10
        lda hk_lv               ;     13
        adc #6                  ;     15
        sta hk_lv               ;     18
        lda hk_lv+1             ;     21
        adc #0                  ;     23
        sta hk_lv+1             ;     26
        bit hk_rs               ;     29
@done:  PADC 24
        rts
hk_mb4: dec hk_enc
        BRS bne, @nz
        lda #76
        sta hk_enc
        lda hk_rs
        sta hk_en
        lda hk_rs+1
        sta hk_en+1
        nop
        jmp @done
@nz:    clc
        lda hk_en
        adc #6
        sta hk_en
        lda hk_en+1
        adc #0
        sta hk_en+1
        bit hk_rs
@done:  PADC 24
        rts

.ifndef IIC
; hook 4: the lab's film (band_iie.s, hk_film)
hook_base:  .byte 0, 0, 1, 2, 6
hook_count: .byte 0, 1, 1, 4, 1
hookr_lo:   .byte <hk_tf, <hk_pa, <hk_mb1, <hk_mb2, <hk_mb3, <hk_mb4, <hk_film
hookr_hi:   .byte >hk_tf, >hk_pa, >hk_mb1, >hk_mb2, >hk_mb3, >hk_mb4, >hk_film
.else
; hook 4: the //c reel's automatic advance (screens_iic.s, hk_reel)
hook_base:  .byte 0, 0, 1, 2, 6
hook_count: .byte 0, 1, 1, 4, 1
hookr_lo:   .byte <hk_tf, <hk_pa, <hk_mb1, <hk_mb2, <hk_mb3, <hk_mb4, <hk_reel
hookr_hi:   .byte >hk_tf, >hk_pa, >hk_mb1, >hk_mb2, >hk_mb3, >hk_mb4, >hk_reel
.endif

