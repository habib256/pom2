;
; draw.s — tables, page clearing, the picture command interpreter, the
; marks and the two HGR fonts.
;
; ── tables ──────────────────────────────────────────────────────────────────
init_tables:
        ldx #0                  ; HGR page 1 line addresses
@h:     txa                     ; hi = $20 | (y&7)<<2 | ((y>>3)&7)>>1
        and #7
        asl a
        asl a
        sta t0
        txa
        lsr a
        lsr a
        lsr a
        and #7
        sta t1
        lsr a
        ora t0
        ora #$20
        sta hhi,x
        lda t1                  ; lo = ((y>>3)&1)<<7 + 40*(y>>6)
        and #1
        beq :+
        lda #$80
:       sta t0
        txa
        rol a
        rol a
        rol a
        and #3
        tay
        lda t0
        clc
        adc mul40,y
        sta hlo,x
        inx
        cpx #192
        bne @h
        ldx #0                  ; text rows
@t:     txa
        and #7
        lsr a
        ora #$04
        sta thi,x
        txa
        and #1
        beq :+
        lda #$80
:       sta t0
        txa
        lsr a
        lsr a
        lsr a
        tay
        lda t0
        clc
        adc mul40,y
        sta tlo,x
        inx
        cpx #24
        bne @t
        ldx #0                  ; pointers for LDA (zp),Y: $C000+sw
@p:     txa
        lsr a
        cmp #16
        bcc :+
        adc #$40 - 1            ; C set: + $40 ($10 -> $50)
:       sta ptab,x
        lda #$C0
        sta ptab+1,x
        inx
        inx
        cpx #64
        bne @p
        rts
mul40:  .byte 0, 40, 80, 120

fillpages:                      ; A = first page, X = pages, Y = value
        sta p0+1
        stx t0
        sty t1
        lda #0
        sta p0
@pg:    lda t1
        ldy #0
@b:     sta (p0),y
        iny
        bne @b
        inc p0+1
        dec t0
        bne @pg
        rts

clear_pages:
        lda #$20
        ldx #$40
        ldy #$00
        jsr fillpages
        jsr cls_text
        lda st_aux
        beq @d
        sta $C005               ; RAMWRT on: the same, in aux
        lda #$20
.ifndef IIC
        ldx #$20
.else
        ldx #$40                ; the //c: aux HGR page 2 too (the reel's page 2)
.endif
        ldy #$00
        jsr fillpages
        lda #$04
        ldx #4
        ldy #$A0
        jsr fillpages
        sta $C004
@d:     rts

; ── picture command lists (patterns.py: FILL SEQ HSTR BSTR TSTR HMARKS
;    TMARKS CALL) ──────────────────────────────────────────────────────────────
fetch:  ldy #0                   ; the next command byte; Z and N follow it
        lda (cp),y
        inc cp
        bne :+
        inc cp+1
:       cmp #0
        rts

draw_list:
@n:     jsr fetch
        bne :+
        rts
:
.ifdef IIC
        cmp #9                  ; 9 COPY, 10 RAMP: screens_iic.s
        bcc :+
        jmp c_iic
:
.endif
        cmp #1
        bne :+
        jmp c_fill
:       cmp #2
        bne :+
        jmp c_seq
:       cmp #3
        bne :+
        jmp c_hstr
:       cmp #4
        bne :+
        jmp c_bstr
:       cmp #5
        bne :+
        jmp c_tstr
:       cmp #6
        bne :+
        jmp c_hmarks
:       cmp #7
        bne :+
        jmp c_tmarks
:       cmp #8
        bne @n
        jsr fetch               ; CALL lo hi
        pha
        jsr fetch
        tax
        lda cp+1
        pha
        lda cp
        pha
        stx cp+1
        pla
        tay
        pla
        sta t7
        pla
        sta cp
        tya
        pha
        lda t7
        pha
        jsr draw_list
        pla
        sta cp+1
        pla
        sta cp
        jmp @n

; rowptr: p0 = the start of line y0v (HGR) or row y0v (text) of page pg.
; (The //c build has a page 6: aux HGR page 2.)
rowptr: ldx y0v
        lda pg
.ifdef IIC
        cmp #6
        beq @h2
.endif
        cmp #3
        bcs @t
        lda hlo,x
        sta p0
        lda hhi,x
        ldy pg
        cpy #1
        bne :+
        clc
        adc #$20
:       sta p0+1
        rts
@t:     lda tlo,x
        sta p0
        lda thi,x
        sta p0+1
        rts
.ifdef IIC
@h2:    lda hlo,x
        sta p0
        lda hhi,x
        clc
        adc #$20
        sta p0+1
        rts
.endif

aux_on: lda pg
        cmp #2
        beq :+
        cmp #4
.ifdef IIC
        beq :+
        cmp #6
.endif
        bne @n
:       sta $C005
@n:     rts
aux_off:
        sta $C004
        rts

args6:  jsr fetch
        sta pg
        jsr fetch
        sta y0v
        jsr fetch
        sta y1v
        jsr fetch
        sta x0v
        jsr fetch
        sta x1v
        rts

c_fill: jsr args6
        jsr fetch
        sta bev
        jsr fetch
        sta bov
        jsr aux_on
@row:   lda y0v
        cmp y1v
        bcs @end
        jsr rowptr
        ldy x0v
@col:   cpy x1v
        bcs @nr
        tya
        and #1
        bne @odd
        lda bev
        jmp @st
@odd:   lda bov
@st:    sta (p0),y
        iny
        jmp @col
@nr:    inc y0v
        jmp @row
@end:   jsr aux_off
        jmp draw_list

c_seq:  jsr args6
        jsr fetch
        sta seqn
        lda cp                  ; p2 = the sequence
        sta p2
        lda cp+1
        sta p2+1
        lda seqn
        clc
        adc cp
        sta cp
        bcc :+
        inc cp+1
:       jsr aux_on
@row:   lda y0v
        cmp y1v
        bcs @end
        jsr rowptr
        lda x0v                 ; seqm = x0 mod n
@m:     cmp seqn
        bcc :+
        sbc seqn
        jmp @m
:       sta seqm
        lda x0v
        sta hx
@col:   lda hx
        cmp x1v
        bcs @nr
        ldy seqm
        lda (p2),y
        ldy hx
        sta (p0),y
        inc hx
        inc seqm
        lda seqm
        cmp seqn
        bcc @col
        lda #0
        sta seqm
        jmp @col
@nr:    inc y0v
        jmp @row
@end:   jsr aux_off
        jmp draw_list

c_hstr: jsr fetch
        sta pg
        jsr fetch
        sta hx
        jsr fetch
        sta hy
        lda cp
        sta p2
        lda cp+1
        sta p2+1
        jsr aux_on              ; page 2 = aux HGR (a DHGR label)
        jsr hstr_pg
        jsr aux_off
        jmp skip_str
c_bstr: jsr fetch
        sta pg
        jsr fetch
        sta hx
        jsr fetch
        sta hy
        lda cp
        sta p2
        lda cp+1
        sta p2+1
        jsr bstr_pg
skip_str:                       ; cp past the len-prefixed string at cp
        ldy #0
        lda (cp),y
        sec
        adc cp
        sta cp
        bcc :+
        inc cp+1
:       jmp draw_list

c_tstr: jsr fetch
        sta t6                  ; the command's page (tput_pg owns pg)
        jsr fetch
        sta hx
        jsr fetch
        sta hy
        jsr fetch
        sta cnt
        lda #0
        sta t3
@c:     lda t3
        cmp cnt
        bcs @d
        jsr fetch
        sta ch_
        lda hx
        clc
        adc t3
        sta t4                  ; column (80-column units when page 5)
        lda t6
        cmp #5
        bne @w
        lda t4                  ; 80 columns: even = aux, odd = main
        lsr a
        sta t4
        lda #3
        bcs :+
        lda #4
:       jsr tput_pg
        jmp @nx
@w:     lda t6
        jsr tput_pg
@nx:    inc t3
        jmp @c
@d:     jmp draw_list

; tput_pg: A = page (3 main / 4 aux), byte ch_ at column t4, row hy.
tput_pg:
        sta pg
        lda hy
        sta y0v
        jsr rowptr
        jsr aux_on
        ldy t4
        cpy #40
        bcs :+
        lda ch_
        sta (p0),y
:       jmp aux_off

c_hmarks:
        jsr fetch
        sta pg
        jsr fetch
        sta y0v
        sta hmk_y0
        jsr fetch
        sta y1v
        sta hmk_y1
        jsr fetch
        sta t3                  ; numbers?
        jsr aux_on
@l:     lda y0v
        cmp y1v
        bcs @end
        cmp #192
        bcs @end
        and #7
        bne @nx
        jsr rowptr
        lda #$7F
        ldy #0
        sta (p0),y
        ldy #39
        sta (p0),y
@nx:    inc y0v
        jmp @l
@end:   jsr aux_off
        lda t3                  ; numbers every 16 lines, bytes 1-3, lines
        beq @d                  ; t4+2..t4+11, when they fit inside [y0, y1)
        lda hmk_y0
        clc
        adc #15
        and #$F0                ; the first multiple of 16 >= y0
        sta t4
@nl:    lda t4                  ; only a number that fits: t4 + 12 <= y1
        clc
        adc #12
        bcs @d
        cmp hmk_y1
        beq :+
        bcs @d
:       jsr num3_at
        lda t4
        clc
        adc #16
        sta t4
        bcs @d
        jmp @nl
@d:     jmp draw_list


num3_at:                        ; the 3 digits of t4 at byte 1, line t4+2, page pg
        jsr num3_digits
        lda #3
        sta numbuf
        lda #<numbuf
        sta p2
        lda #>numbuf
        sta p2+1
        lda #1
        sta hx
        lda t4
        clc
        adc #2
        sta hy
        jmp hstr_pg
num3_digits:                    ; numbuf+1..3 = t4 in decimal
        lda t4
        ldx #'0'
@h:     cmp #100
        bcc :+
        sbc #100
        inx
        bne @h
:       stx numbuf+1
        ldx #'0'
@t:     cmp #10
        bcc :+
        sbc #10
        inx
        bne @t
:       stx numbuf+2
        ora #'0'
        sta numbuf+3
        rts

c_tmarks:
        jsr fetch
        sta t2                  ; page
        jsr fetch
        sta t3                  ; r0
        jsr fetch
        sta t5                  ; r1
        jsr fetch
        sta t6                  ; style
@r:     lda t3
        cmp t5
        bcc :+
        jmp draw_list
:       sta hy
        lda t6
        cmp #1
        bne :+
        jmp @lores
:       cmp #2
        bne :+
        jmp @t80
:       lda #$AD                ; '-' at cols 0 and 39
        sta ch_
        lda #0
        sta t4
        lda t2
        jsr tput_pg
        lda #39
        sta t4
        lda t2
        jsr tput_pg
        lda t3
        and #1
        beq :+
        jmp @nx
:       jsr row_digits
        ldx #0
@dg:    lda numbuf+1,x
        ora #$80
        sta ch_
        inx
        stx t4
        lda t2
        jsr tput_pg
        ldx t4
        cpx #3
        bne @dg
        jmp @nx
@lores: lda #$0F                ; a white block (top half) at cols 0 and 39
        sta ch_
        lda #0
        sta t4
        lda t2
        jsr tput_pg
        lda #39
        sta t4
        lda t2
        jsr tput_pg
        jmp @nx
@t80:   lda #$AD                ; 80 columns: '-' at 0 (aux) and 79 (main)
        sta ch_
        lda #0
        sta t4
        lda #4
        jsr tput_pg
        lda #39
        sta t4
        lda #3
        jsr tput_pg
        lda t3
        and #1
        bne @nx
        jsr row_digits          ; digits at 80-col 1, 2, 3: main 0, aux 1, main 1
        lda numbuf+1
        ora #$80
        sta ch_
        lda #0
        sta t4
        lda #3
        jsr tput_pg
        lda numbuf+2
        ora #$80
        sta ch_
        lda #1
        sta t4
        lda #4
        jsr tput_pg
        lda numbuf+3
        ora #$80
        sta ch_
        lda #1
        sta t4
        lda #3
        jsr tput_pg
@nx:    inc t3
        jmp @r
@d:     jmp draw_list

row_digits:                     ; numbuf+1..3 = 8 * t3 in decimal
        lda t3
        asl a
        asl a
        asl a
        ldx #'0'
@h:     cmp #100
        bcc :+
        sbc #100
        inx
        bne @h
:       stx numbuf+1
        ldx #'0'
@t:     cmp #10
        bcc :+
        sbc #10
        inx
        bne @t
:       stx numbuf+2
        ora #'0'
        sta numbuf+3
        rts

; ── HGR text: the small font (pixel = 2 dots x 2 lines, a char = one byte
;    x 10 lines) and the big one (pixel = 7 dots x 6 lines) ──────────────────
hstr:   lda pg
hstr_pg:                        ; (p2) len-prefixed at byte hx, line hy, page pg
        ldy #0
        lda (p2),y
        sta t5
        lda #1
        sta t6
@c:     lda t6
        cmp t5
        beq :+
        bcs @d
:       ldy t6
        lda (p2),y
        jsr hchar
        inc hx
        inc t6
        jmp @c
@d:     rts

glyph:                          ; A = char -> tmp = font35 + 5 * index
        sec
        sbc #$20
        and #$3F
        sta tmp
        asl a
        asl a
        clc
        adc tmp
        sta tmp
        lda #0
        adc #0
        sta tmp+1
        lda tmp
        clc
        adc #<font35
        sta tmp
        lda tmp+1
        adc #>font35
        sta tmp+1
        rts

hchar:  jsr glyph
        lda hx
        cmp #40
        bcs @d
        lda #0
        sta t1                  ; glyph row
@r:     ldy t1
        lda (tmp),y
        tax
        lda exp8,x
        sta t2
        lda t1
        asl a
        clc
        adc hy
        sta y0v
        jsr hput
        inc y0v
        jsr hput
        inc t1
        lda t1
        cmp #5
        bne @r
@d:     rts
hput:   lda y0v                 ; t2 at byte hx of line y0v, page pg
        cmp #192
        bcs :+
        jsr rowptr
        ldy hx
        lda t2
        sta (p0),y
:       rts
exp8:   .byte $00, $30, $0C, $3C, $03, $33, $0F, $3F

bstr:   lda pg
bstr_pg:
        ldy #0
        lda (p2),y
        sta t5
        lda #1
        sta t6
@c:     lda t6
        cmp t5
        beq :+
        bcs @d
:       ldy t6
        lda (p2),y
        jsr bchar
        lda hx
        clc
        adc #4
        sta hx
        inc t6
        jmp @c
@d:     rts

bchar:  jsr glyph
        lda #0
        sta t1
@r:     ldy t1
        lda (tmp),y
        sta t3                  ; bits, bit 2 = left
        lda #0
        sta t4                  ; pixel column
@px:    lda t3
        and #4
        beq :+
        lda #$7F
:       sta t2
        lda t1                  ; 6 lines from hy + 6*row
        asl a
        clc
        adc t1
        asl a
        clc
        adc hy
        sta y0v
        lda hx
        pha
        clc
        adc t4
        sta hx
        ldx #6
@ln:    txa
        pha
        jsr hput
        inc y0v
        pla
        tax
        dex
        bne @ln
        pla
        sta hx
        asl t3
        inc t4
        lda t4
        cmp #3
        bne @px
        inc t1
        lda t1
        cmp #5
        bne @r
        rts

