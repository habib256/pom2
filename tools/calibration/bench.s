;
; bench.s — F1, the free bench: two switches, their hpos, first line,
; number of lines, period; edited live, rebuilt into kind 0 at each change.
;
; ── the free bench ──────────────────────────────────────────────────────────
; Keys: up/down choose the field, + = add 1, - subtract 1, > . add 8, < ,
; subtract 8. C clear = not a bench key.
bench_key:
        lda lastkey
        cmp #$0B                ; up
        bne :+
        ldx st_fld
        dex
        bpl @sf
        ldx #6
@sf:    stx st_fld
        sec
        rts
:       cmp #$0A                ; down
        bne :+
        ldx st_fld
        inx
        cpx #7
        bcc @sf
        ldx #0
        beq @sf
:       ldx #1
        cmp #'+'
        beq @step
        cmp #'='
        beq @step
        ldx #8
        cmp #'>'
        beq @step
        cmp #'.'
        beq @step
        ldx #$FF
        cmp #'-'
        beq @step
        cmp #'_'
        beq @step
        ldx #$F8
        cmp #'<'
        beq @step
        cmp #','
        beq @step
        clc
        rts
@step:  stx t3                  ; signed step
        lda st_fld
        asl a
        tax
        lda bench_fn+1,x
        pha
        lda bench_fn,x
        pha
        rts                     ; to the field's routine (RTS trick, not timed)
bench_fn:
        .addr bf_s1-1, bf_h1-1, bf_s2-1, bf_h2-1, bf_l-1, bf_n-1, bf_p-1

bf_s1:  ldx st_s1
        jsr sw_step
        sta st_s1
        sec
        rts
bf_s2:  ldx st_s2
        jsr sw_step
        sta st_s2
        sec
        rts
sw_step:                        ; X = switch -> A = switch t3 steps on
        ldy #0
@f:     txa
        cmp sw_list,y
        beq @found
        iny
        cpy #SW_COUNT
        bcc @f
        ldy #0
@found: tya
        clc
        adc t3
        bpl :+
        clc
        adc #SW_COUNT
        bmi :+                  ; (never: |step| <= 8 < 14)
:       cmp #SW_COUNT
        bcc :+
        sec
        sbc #SW_COUNT
:       tay
        lda sw_list,y
        rts
.ifndef IIC
sw_list: .byte $50, $51, $52, $53, $54, $55, $56, $57, $5E, $5F, $0C, $0D, $0E, $0F
.else
; the //c: 80STORE too ($C000/$C001, writes); $C05E/$C05F are DHIRES with
; IOUDIS on, which the disk keeps on
sw_list: .byte $50, $51, $52, $53, $54, $55, $56, $57, $5E, $5F, $0C, $0D, $0E, $0F, $00, $01
.endif
SW_COUNT = * - sw_list

bf_h1:  lda st_h1
        jsr h_add
        sta st_h1
        jsr span_ok
        bcc bf_h1x
        lda t3                  ; not a valid pair: go on by 1 the same way
        bmi :+
        lda #1
        .byte $2C
:       lda #$FF
        sta t3
        jmp bf_h1
bf_h1x: sec
        rts
bf_h2:  lda st_h2
        jsr h_add
        sta st_h2
        jsr span_ok
        bcc bf_h2x
        lda t3
        bmi :+
        lda #1
        .byte $2C
:       lda #$FF
        sta t3
        jmp bf_h2
bf_h2x: sec
        rts
h_add:  clc                     ; A + t3, modulo 65
        adc t3
        ldx t3
        bmi @neg
        cmp #65
        bcc @ok
        sbc #65
@ok:    rts
@neg:   cmp #65
        bcc @ok
        adc #64                 ; C set: + 65
        rts
span_ok:                        ; C clear when 4 <= span <= 48
        jsr span
        cmp #4
        bcc @bad
        cmp #49
        bcs @bad
        clc
        rts
@bad:   sec
        rts
span:   lda st_h2               ; (h2 - h1) mod 65, in 1..65
        sec
        sbc st_h1
        beq :+
        bcs @ok
:       clc
        adc #65
@ok:    rts

bf_l:   lda st_l
        clc
        adc t3
        ldx t3
        bmi @n
        cmp #192
        bcc @s
        sbc #192
        jmp @s
@n:     cmp #192
        bcc @s
        adc #191                ; C set: + 192
@s:     sta st_l
        sec
        rts
bf_n:   lda st_n
        clc
        adc t3
        ldx t3
        bmi @n
        cmp #193
        bcc @c
        sbc #192
        jmp @s
@n:     cmp #193
        bcc @c
        adc #191
        jmp @s
@c:     cmp #0
        bne @s
        lda #192
@s:     sta st_n
        sec
        rts
bf_p:   lda st_p
        clc
        adc t3
        and #63
        bne :+
        lda #64
        ldx t3
        bmi :+
        lda #1
:       sta st_p
        sec
        rts

; The bench's kinds: kind 0 = the two accesses, kind 1 = the base state
; (body-relative, from the descriptor); lines L, L+P, ... < L+N get kind 0.
bench_prepare:
        jsr span
        sta t0
        lda st_h1
        sec
        sbc #9
        ldx t0
        cpx #48                 ; second access at body 51: one cycle later
        bne :+
        sbc #1
:       sta o_
        lda #2
        sta fkbuf
        lda st_h1
        sta fkbuf+1
        lda st_s1
        sta fkbuf+2
        lda st_h1
        clc
        adc t0
        sta fkbuf+3
        lda st_s2
        sta fkbuf+4
        ldy #D_KINDS            ; copy kind 1 after it
        lda (desc),y
        sta p2
        iny
        lda (desc),y
        sta p2+1
        ldy #0
        lda (p2),y              ; skip kind 0 (n = 2 -> 5 bytes)
        and #$7F
        asl a
        clc
        adc #1
        tay
        ldx #5
        lda (p2),y
        and #$7F
        asl a
        sta t1
        inc t1                  ; bytes of kind 1
@cp:    lda (p2),y
        sta fkbuf,x
        iny
        inx
        dec t1
        bne @cp
        lda #<fkbuf
        sta p1
        lda #>fkbuf
        sta p1+1
        lda #2
        sta nkind
        ldx #0
        lda #$FF
@cl:    sta linekind,x
        inx
        cpx #192
        bne @cl
        lda st_l
        sta t0
        lda st_n
        sta t1
@sel:   ldx t0
        lda #0
        sta linekind,x
        lda t1                  ; n -= p
        sec
        sbc st_p
        bcc @done
        beq @done
        sta t1
        lda t0
        clc
        adc st_p
        bcs @done
        cmp #192
        bcs @done
        sta t0
        jmp @sel
@done:  rts

