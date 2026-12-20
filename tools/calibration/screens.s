;
; screens.s — what the volunteer sees and types: the contents page, the
; pattern header (number, labels, help overlay), key dispatch, text output.
;
; (The //c build has its own engine_start, dispatch, letters, show, contents,
; status lines, video_text and titles: screens_iic.s.)
.ifndef IIC
engine_start:
        ; bench defaults: TEXT on at hpos 11, off at 18, line 64, 8 lines
        lda #$51
        sta st_s1
        lda #11
        sta st_h1
        lda #$50
        sta st_s2
        lda #18
        sta st_h2
        lda #64
        sta st_l
        lda #8
        sta st_n
        lda #1
        sta st_p
        lda #0
        sta st_fld
        sta st_cur
        sta st_help
        sta st_gen
        sta dnum
        sta grp
        jsr lab_init            ; group G's lab (band_iie.s)
        jmp start_page

; ── key dispatch ────────────────────────────────────────────────────────────
; SPACE / right arrow next, left arrow previous, ESC the contents page,
; RETURN the help overlay, a letter its group's first pattern, then digits
; within the group ("B", "1", "4" = B14; "B", "1" = B1 already).
dispatch:
.ifndef IIC
        jsr g_dispatch          ; group G, the start page, the quick test
.endif
        lda inlist
        bne @nav
        ldy #D_FLAGS
        lda (desc),y
        and #8
        beq @nav
        jsr bench_key
        bcc @nav
        jmp show
@nav:   lda lastkey
        ldx #0
@k:     cmp key_tab,x
        beq @hit
        inx
        cpx #KEY_N
        bcc @k
        cmp #'A'
        bcc :+
        cmp #'A' + 7
        bcs @other
        jmp k_letter
:       cmp #'0'
        bcc @other
        cmp #'9' + 1
        bcs @other
        jmp k_digit
@hit:   txa
        asl a
        tax
        lda key_fn+1,x
        pha
        lda key_fn,x
        pha
        rts
@other: jmp k_other
key_tab: .byte ' ', $15, $08, $1B, $0D
KEY_N = * - key_tab
key_fn:  .addr k_next-1, k_next-1, k_prev-1, k_esc-1, k_ret-1

k_next: lda inlist
        bne k_show
        ldx st_cur
        inx
        cpx #PATTERN_COUNT
        bcc :+
        ldx #0
:       stx st_cur
        jmp k_newgrp
k_prev: lda inlist
        bne k_show
        ldx st_cur
        bne :+
        ldx #PATTERN_COUNT
:       dex
        stx st_cur
k_newgrp:
        jsr find_group
        lda #0
        sta dnum
k_show: jmp show
k_esc:  lda inlist
        bne k_show
        jmp contents
k_ret:  lda st_help
        eor #1
        sta st_help
        lda inlist
        beq k_show
        jmp contents
k_other:
        lda inlist
        beq k_show
        jmp contents

k_letter:
        sec
        sbc #'A'
        tax
        lda group_letters,x
        beq k_other
        stx grp
        lda group_start,x
        sta st_cur
        lda #1                  ; "B" then "1" stays B1, "B" "1" "4" = B14
        sta dnum
        jmp show_wait
.endif
k_digit:
        sec
        sbc #'0'
        sta t0
        lda dnum
        cmp #1
        beq @first
        cmp #10                 ; dnum = 10 or 20: a first digit was typed
        bcc @one
        clc
        adc t0
        ldx grp
        cmp group_count,x
        beq @go
        bcc @go
@one:   lda t0                  ; a digit alone
        beq k_other
        ldx grp
        cmp group_count,x
        beq @go
        bcs k_other
@go:    sta t1
        ldx grp
        lda group_start,x
        clc
        adc t1
        sec
        sbc #1
        sta st_cur
        lda t1                  ; may a second digit follow?
        cmp #10
        bcs @none
        asl a                   ; t1 * 10
        sta t2
        asl a
        asl a
        adc t2
        ldx grp
        cmp group_count,x
        beq :+
        bcs @none
:       sta dnum
        jmp show_wait
@none:  lda #0
        sta dnum
        jmp show
@first: lda t0                  ; right after the letter: the digit is the number
        jmp @one

; After a letter, or a digit a second one may follow, wait about 0.7 s for
; the next key before drawing: typed at a normal pace, "B" "1" "4" would
; otherwise have its "1" overwritten by the "4" in the keyboard latch while
; B1 was being drawn (it landed on B4). A key in time goes to dispatch as
; any; none, the screen is drawn.
show_wait:
        lda #0
        sta t0                  ; 256 x 256 passes of 11 cycles
        tay
@w:     lda KBD                 ; 4
        bmi @k                  ; 2
        dey                     ; 2
        bne @w                  ; 3
        dec t0
        bne @w
        jmp show
@k:     jmp on_key

find_group:                     ; grp = the group st_cur is in
        ldx #0
@g:     lda group_letters+1,x
        beq @done
        lda group_start+1,x
        cmp st_cur
        beq :+
        bcs @done
:       inx
        jmp @g
@done:  stx grp
        rts

; ════════════════════════════════════════════════════════════════════════════
;  Screens
; ════════════════════════════════════════════════════════════════════════════
.ifndef IIC
show:   lda #0
        sta inlist
        ldx st_cur
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        ldy #D_FLAGS
        lda (desc),y
        sta pflags
        and #1
        beq @ok
        lda st_aux
        bne @ok
        jmp show_noaux
@ok:    jsr clear_pages
        ldy #D_PIC
        lda (desc),y
        sta cp
        iny
        lda (desc),y
        sta cp+1
        jsr draw_list
        jsr draw_header
        jsr compile
        jmp run_kernel

.endif

show_noaux:
        jsr video_text
        jsr cls_text
        jsr id_to_sbuf
        ldx #2
        ldy #2
        jsr tprint_sbuf
        LDAX msg_noaux
        jsr print_lines
        jmp wait_key

.ifndef IIC
contents:
        lda #1
        sta inlist
        lda st_cur              ; group G: its own page (band_iie.s)
        cmp #G_FIRST
        bcc :+
        jmp contents2
:       jsr video_text
        jsr cls_text
        lda #<msg_title
        sta p0
        lda #>msg_title
        sta p0+1
        ldx #0
        ldy #0
        jsr tprint
        jsr machine_line
        ldx #0
        ldy #1
        jsr tprint_sbuf
        lda #0
        sta cnt
@e:     ldx cnt
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        lda #4
        jsr get_str             ; p2 = the contents entry (12 characters)
        lda p2
        sta p0
        lda p2+1
        sta p0+1
        lda cnt                 ; column = (i / 22) * 13, row = 2 + i mod 22
        ldx #0
        ldy #0
@d:     cmp #22
        bcc @r
        sbc #22
        pha
        txa
        clc
        adc #13
        tax
        pla
        jmp @d
@r:     clc
        adc #2
        tay
        lda cnt
        cmp st_cur
        bne :+
        lda #1
        sta t7                  ; inverse
        jsr tprint_inv
        jmp @n
:       jsr tprint
@n:     inc cnt
        lda cnt
        cmp #G_FIRST            ; page 1: groups A-F
        bcc @e
        ldx st_cur
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        jmp wait_key

.endif

; ── header ──────────────────────────────────────────────────────────────────
; Big pattern number at byte 5, line 2 (3x5 font, a pixel = 7 dots x 6
; lines); three rows of the small font (a pixel = 2 dots x 2 lines) at byte
; 17, lines 1, 12 and 23: title / parameters / machine, or with the help
; overlay: what to do / two lines of instruction.
draw_header:
        jsr id_to_sbuf
        ldx #0
@cp:    lda sbuf,x
        sta idbuf,x
        inx
        cpx #4
        bne @cp
.ifndef IIC
        bit pflags              ; a band screen in the lab or the quick test
        bvc dh_rows             ; makes its own rows (band_iie.s)
        jsr band_head
        bcs dh_draw
dh_rows:
.endif
        ; row 0
        lda st_help
        bne @h0
        lda pflags
        and #8
        beq :+
        jsr bench_row0
        jmp @r0
:
.ifdef IIC
        lda xfl                 ; the //c reel: the case's own title
        and #X_REEL
        beq :+
        jsr reel_row0
        jmp @r0
:
.endif
        lda #0
        jsr get_str
        jsr sbuf_from_p2
        jmp @r0
@h0:    jsr kind_line
@r0:    ldx #0
        jsr save_row
        ; row 1
        lda st_help
        bne @h1
        lda pflags
        and #8
        beq :+
        jsr bench_row1
        jmp @r1
:
.ifdef IIC
        lda xfl
        and #X_REEL
        beq :+
        jsr reel_row1
        jmp @r1
:
.endif
        lda #1
        jsr get_str
        jsr sbuf_from_p2
        jmp @r1
@h1:    lda #2
        jsr get_str
        jsr sbuf_from_p2
@r1:    ldx #1
        jsr save_row
        ; row 2
        lda st_help
        bne @h2
        lda pflags
        and #8
        beq :+
        jsr bench_row2
        jmp @r2
:       jsr status_line
        jmp @r2
@h2:    lda #3
        jsr get_str
        jsr sbuf_from_p2
@r2:    ldx #2
        jsr save_row
dh_draw:
        lda #0
        sta pg
        jsr header_page
        lda pflags
        and #2
        beq :+
        lda #1
        sta pg
        jsr header_page
:       lda pflags
        and #4
        beq :+
        jsr header_text
:
.ifndef IIC
        bit pflags              ; a band screen: the rows under the picture
        bvc :+
        jmp band_tail
:
.endif
        rts

save_row:                       ; sbuf -> rowbuf + 24*X
        lda row_off,x
        tay
        ldx #0
@c:     lda sbuf,x
        sta rowbuf,y
        iny
        inx
        cpx #24
        bne @c
        rts
row_off: .byte 0, 24, 48

header_page:
        lda #<idbuf
        sta p2
        lda #>idbuf
        sta p2+1
        lda #5
        sta hx
        lda #2
        sta hy
        jsr bstr
        ldx #0
@r:     stx cnt
        lda row_off,x
        clc
        adc #<rowbuf
        sta p2
        lda #>rowbuf
        adc #0
        sta p2+1
        lda #17
        sta hx
        lda row_y,x
        sta hy
        jsr hstr
        ldx cnt
        inx
        cpx #3
        bne @r
        rts
row_y:  .byte 1, 12, 23

header_text:                    ; the same three rows on text page 1, col 5
        ldx #0
@r:     stx cnt
        lda row_off,x
        clc
        adc #<rowbuf
        sta p0
        lda #>rowbuf
        adc #0
        sta p0+1
        ldx #5
        ldy cnt
        jsr tprint
        ldx cnt
        inx
        cpx #3
        bne @r
        lda #<idbuf             ; and the number at col 1 of row 0... the
        sta p0                  ; margin marks own cols 0-3: put it at col 36
        lda #>idbuf
        sta p0+1
        ldx #36
        ldy #0
        jmp tprint

kind_line:                      ; PHOTO 1/25 S MANUAL ... per the standard
        ldy #D_FLAGS
        lda (desc),y
        lsr a
        lsr a
        lsr a
        lsr a
        and #3
        asl a
        ora st_std
        tax
        lda kind_lo,x
        sta p2
        lda kind_hi,x
        sta p2+1
        jmp sbuf_from_p2
kind_lo: .byte <kl_pp, <kl_pn, <kl_fp, <kl_fn, <kl_l, <kl_l
kind_hi: .byte >kl_pp, >kl_pn, >kl_fp, >kl_fn, >kl_l, >kl_l
kl_pp:  STR "PHOTO 1/25 S MANUAL"
kl_pn:  STR "PHOTO 1/30 S MANUAL"
kl_fp:  STR "FILM 50 FPS OR MORE"
kl_fn:  STR "FILM 60 FPS OR MORE"
kl_l:   STR "LOOK AND NOTE"

.ifndef IIC
status_line:                    ; PAL 20280 65C02 AUX
        jsr sb_reset
        jsr sb_std
        lda #' '
        jsr sb_char
        ldx st_cpu
        lda cpu_lo,x
        sta p2
        lda cpu_hi,x
        sta p2+1
        jsr sb_str
        lda st_aux
        beq :+
        lda #<s_aux
        sta p2
        lda #>s_aux
        sta p2+1
        jsr sb_str
:       rts
.endif
sb_std: ldx st_std
        lda std_lo,x
        sta p2
        lda std_hi,x
        sta p2+1
        jmp sb_str
std_lo: .byte <s_pal, <s_ntsc
std_hi: .byte >s_pal, >s_ntsc
cpu_lo: .byte <s_nmos, <s_cmos
cpu_hi: .byte >s_nmos, >s_cmos
s_pal:  STR "PAL 20280"
s_ntsc: STR "NTSC 17030"
s_nmos: STR "NMOS"
s_cmos: STR "65C02"
s_aux:  STR " AUX"

.ifndef IIC
machine_line:                   ; //E ENH 65C02 AUX. FRAME 20280: PAL
        jsr sb_reset
        lda #<s_iie
        sta p2
        lda #>s_iie
        sta p2+1
        jsr sb_str
        lda st_enh
        beq :+
        lda #<s_enh
        sta p2
        lda #>s_enh
        sta p2+1
        jsr sb_str
:       lda #' '
        jsr sb_char
        jsr status_line_tail
        rts
status_line_tail:
        ldx st_cpu
        lda cpu_lo,x
        sta p2
        lda cpu_hi,x
        sta p2+1
        jsr sb_str
        lda st_aux
        bne :+
        lda #<s_noaux
        sta p2
        lda #>s_noaux
        sta p2+1
        jsr sb_str
        jmp @f
:       lda #<s_aux
        sta p2
        lda #>s_aux
        sta p2+1
        jsr sb_str
@f:     lda #<s_frame
        sta p2
        lda #>s_frame
        sta p2+1
        jsr sb_str
        jmp sb_std
aux_line:                       ; " AUX 5A5A3C3C00" alone
        jsr sb_reset
aux_read:                       ; append " AUX 5A5A3C3C00"
        lda #<s_auxrd
        sta p2
        lda #>s_auxrd
        sta p2+1
        jsr sb_str
sb_auxread:                     ; append "A55AC33C00": what detect_aux read
        ldx #0
@b:     stx t4
        lda aux_rd,x
        lsr a
        lsr a
        lsr a
        lsr a
        jsr sb_hex1
        ldx t4
        lda aux_rd,x
        and #$0F
        jsr sb_hex1
        ldx t4
        inx
        cpx #5
        bne @b
        lda aux_retry
        beq :+
        lda #<s_retry
        sta p2
        lda #>s_retry
        sta p2+1
        jmp sb_str
:       rts
s_retry: STR " RETRY OK"
s_auxrd: STR " AUX "
s_iie:  STR "//E"
s_enh:  STR " ENH"
s_noaux: STR " NO AUX"
s_frame: STR ". FRAME = "

.endif

bench_row0:                     ; S1 C051 H1 11
        jsr sb_reset
        lda #'S'
        jsr sb_char
        lda #'1'
        jsr sb_char
        ldx #0
        jsr sb_mark
        lda st_s1
        jsr sb_sw
        lda #' '
        jsr sb_char
        lda #'H'
        jsr sb_char
        lda #'1'
        jsr sb_char
        ldx #1
        jsr sb_mark
        lda st_h1
        jmp sb_dec2
bench_row1:
        jsr sb_reset
        lda #'S'
        jsr sb_char
        lda #'2'
        jsr sb_char
        ldx #2
        jsr sb_mark
        lda st_s2
        jsr sb_sw
        lda #' '
        jsr sb_char
        lda #'H'
        jsr sb_char
        lda #'2'
        jsr sb_char
        ldx #3
        jsr sb_mark
        lda st_h2
        jmp sb_dec2
bench_row2:                     ; L 064 N 008 P 01 PAL
        jsr sb_reset
        lda #'L'
        jsr sb_char
        ldx #4
        jsr sb_mark
        lda st_l
        jsr sb_dec3
        lda #' '
        jsr sb_char
        lda #'N'
        jsr sb_char
        ldx #5
        jsr sb_mark
        lda st_n
        jsr sb_dec3
        lda #' '
        jsr sb_char
        lda #'P'
        jsr sb_char
        ldx #6
        jsr sb_mark
        lda st_p
        jsr sb_dec2
        lda #' '
        jsr sb_char
        ldx st_std
        lda std_lo,x
        sta p2
        lda std_hi,x
        sta p2+1
        ldy #0                  ; "PAL" / "NTSC": the first word only
        lda (p2),y
        lda st_std
        bne :+
        lda #'P'
        jsr sb_char
        lda #'A'
        jsr sb_char
        lda #'L'
        jmp sb_char
:       lda #'N'
        jsr sb_char
        lda #'T'
        jsr sb_char
        lda #'S'
        jsr sb_char
        lda #'C'
        jmp sb_char
sb_mark:                        ; '>' before the field being edited
        lda #' '
        cpx st_fld
        bne :+
        lda #'>'
:       jmp sb_char
sb_sw:  pha                     ; C0xx
        lda #'C'
        jsr sb_char
        lda #'0'
        jsr sb_char
        pla
        pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr sb_hex1
        pla
        and #$0F
sb_hex1:
        cmp #10
        bcc :+
        adc #6
:       adc #'0'
        jmp sb_char

; ── string builder: sbuf = len, chars (24 max) ──────────────────────────────
sb_reset:
        lda #0
        sta sbuf
        rts
sb_char:
        ldx sbuf
        cpx #39
        bcs :+
        sta sbuf+1,x
        inc sbuf
:       rts
sb_str: ldy #0                  ; append the len-prefixed string at (p2)
        lda (p2),y
        sta t5
@c:     lda t5
        beq @d
        iny
        lda (p2),y
        sty t6
        jsr sb_char
        ldy t6
        dec t5
        jmp @c
@d:     rts
sbuf_from_p2:
        jsr sb_reset
        jmp sb_str
sb_dec3:                        ; A as 3 digits
        ldx #'0'
@h:     cmp #100
        bcc @t
        sbc #100
        inx
        bne @h
@t:     pha
        txa
        jsr sb_char
        pla
sb_dec2:                        ; A (< 100) as 2 digits
        ldx #'0'
@t:     cmp #10
        bcc @o
        sbc #10
        inx
        bne @t
@o:     pha
        txa
        jsr sb_char
        pla
        ora #'0'
        jmp sb_char

id_to_sbuf:                     ; "B14"
        jsr sb_reset
        ldy #D_LETTER
        lda (desc),y
        jsr sb_char
        ldy #D_NUM
        lda (desc),y
        cmp #10
        bcc :+
        jmp sb_dec2
:       ora #'0'
        jmp sb_char

get_str:                        ; A = index -> p2 = that string of desc
        asl a                   ; (the descriptor points at 5 addresses:
        sta t0                  ;  title, parameters, help 1, help 2, entry)
        ldy #D_STR
        lda (desc),y
        sta tmp
        iny
        lda (desc),y
        sta tmp+1
        ldy t0
        lda (tmp),y
        sta p2
        iny
        lda (tmp),y
        sta p2+1
        rts

; ── text page output ────────────────────────────────────────────────────────
.ifndef IIC
video_text:
        lda $C051               ; TEXT
        lda $C054               ; PAGE2 off
        lda $C052               ; MIXED off
        lda $C05F               ; AN3 on (no double hi-res)
        sta $C00C               ; 80COL off
        sta $C000               ; 80STORE off
        sta $C00E               ; ALTCHAR off
        rts

.endif

cls_text:
        lda #$04
        ldx #4
        ldy #$A0
        jmp fillpages

; tprint: the len-prefixed string at (p0) at column X, row Y (normal).
tprint: lda #0
        sta t7
tprint_inv:
        stx hx
        sty hy
        lda tlo,y
        sta p1
        lda thi,y
        sta p1+1
        ldy #0
        lda (p0),y
        sta t5
        inc p0
        bne :+
        inc p0+1
:       ldx #0
@c:     cpx t5
        bcs @d
        txa
        tay
        lda (p0),y
        ldy t7
        beq @nrm
        and #$3F                ; inverse
        jmp @put
@nrm:   ora #$80
@put:   pha
        txa
        clc
        adc hx
        tay
        pla
        cpy #40
        bcs :+
        sta (p1),y
:       inx
        jmp @c
@d:     rts

tprint_sbuf:
        lda #<sbuf
        sta p0
        lda #>sbuf
        sta p0+1
        jmp tprint

print_lines:                    ; A/X = lines (len-prefixed, 0 ends), from row 4
        sta p0
        stx p0+1
        lda #4
        sta cnt
@l:     ldy #0
        lda (p0),y
        beq @d
        sta t6
        ldx #1
        ldy cnt
        lda p0
        pha
        lda p0+1
        pha
        jsr tprint
        pla
        sta p0+1
        pla
        sta p0
        lda t6                  ; p0 += len + 1
        sec
        adc p0
        sta p0
        bcc :+
        inc p0+1
:       inc cnt
        jmp @l
@d:     rts

halt_msg:                       ; a message, then nothing more — never a crash
        pha
        txa
        pha
        lda #<msg_halt
        sta p0
        lda #>msg_halt
        sta p0+1
        ldx #0
        ldy #0
        jsr tprint
        pla
        tax
        pla
        jsr print_lines
@h:     jmp @h

.ifndef IIC
msg_title: STR "POM2 CAL 2 - TYPE B3 TO SEE B3. TAB: G"
msg_halt:  STR "POM2 CALIBRATION 2"
.endif
msg_noaux:
        STR "THIS PATTERN NEEDS AUXILIARY MEMORY"
        STR "(AN EXTENDED 80-COLUMN CARD, 64K)."
        STR "NONE WAS FOUND."
        STR ""
        STR "SPACE: NEXT PATTERN. ESC: CONTENTS."
        .byte 0

