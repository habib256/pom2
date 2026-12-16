;
; screens_iic.s — the //c's half of screens.s: the contents page in sections
; (M Chat Mauve, P composite, N NTSC, G timing, F bench, R results), the key
; dispatch (a section letter jumps to its first screen; Q quits), the status
; lines, the text page set-up that puts the Chat Mauve adapter back in
; colour, the reel's keys, header rows and automatic advance, and the text
; screens' dispatch. Everything else (header, help, strings, digits) is
; screens.s's, shared with the //e.
;

engine_start:
        jsr bench_defaults
        jmp show                ; M1 first: nothing has clocked the adapter yet

bench_defaults:                 ; also after a Ctrl-Reset (resume)
        lda #$51                ; bench: TEXT on at hpos 11, off at 18, line 64, 8 lines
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
        sta st_run
        sta dnum
        sta grp
        sta inlist
        sta st_auto
        lda #$FF
        sta last_cur
        rts

; ── key dispatch ────────────────────────────────────────────────────────────
dispatch:
        lda lastkey
        cmp #'Q'
        bne :+
        jmp quit
:       lda inlist
        bne @nav
        lda xfl
        and #X_SPECIAL
        beq @b
        jsr special_key
        bcc @nav
        jmp show
@b:     lda pflags
        and #8
        beq @r
        jsr bench_key
        bcc @nav
        jmp show
@r:     lda xfl
        and #X_REEL
        beq @nav
        jsr reel_key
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
        cmp #'Z' + 1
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
        jmp (key_fn,x)
@other: jmp k_other
key_tab: .byte ' ', $15, $08, $1B, $0D
KEY_N = * - key_tab
key_fn:  .addr k_next, k_next, k_prev, k_esc, k_ret

; ── showing a screen ────────────────────────────────────────────────────────
show:   stz inlist
        ldx st_cur
        cpx last_cur
        beq @same
        stz reel_case           ; another screen: the reel starts again at case 1
        stz reel_run
        stz reel_same
        stz st_auto
        cpx #0
        beq @same
        stz m1_valid            ; M1 no longer shows the power-on latch
@same:  stx last_cur
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        ldy #D_FLAGS
        lda (desc),y
        sta pflags
        ldy #D_XFLAGS
        lda (desc),y
        sta xfl
        and #X_SPECIAL
        beq @k
        ldy #D_SPECIAL
        lda (desc),y
        asl a
        tax
        jmp (spc_tab,x)
@k:     lda xfl
        and #X_REEL
        beq @draw
        lda reel_same
        bne @hdr
@draw:  jsr clear_pages
        jsr pic_fetch           ; aux -> POOL
        jsr draw_list
        lda xfl
        and #X_REEL
        beq @hdr
        jsr reel_page2
@hdr:   jsr draw_header
        jsr compile
        jmp run_kernel
spc_tab: .addr spc_restore, spc_results, spc_serial, spc_counter

; The picture lives in aux memory (calib_iic.cfg): copy its pages to POOL
; (free until compile) and draw from there.
pic_fetch:
        ldy #D_PIC
        lda (desc),y
        sta zsrc
        iny
        lda (desc),y
        sta zsrc+1
        ldy #D_PICLEN+1
        lda (desc),y
        tax
        inx                     ; pages = high byte + 1
        lda #<POOL
        sta zdst
        sta cp
        lda #>POOL
        sta zdst+1
        sta cp+1
        lda #$03                ; read aux
        sta XC+1
        lda #$04                ; write main
        sta XC+4
@p:     phx
        ldy #$FF
        jsr XC
        inc zsrc+1
        inc zdst+1
        plx
        dex
        bne @p
        rts

; ── the //c's two picture commands (patterns_iic.py COPY, RAMP) ─────────────
c_iic:  cmp #9
        beq c_copy
        cmp #10
        bne :+
        jmp c_ramp
:       jmp draw_list
; COPY pg, src, y0, y1, x0, x1 (pg 5: both halves of 80-column text)
c_copy: jsr fetch
        sta t6
        jsr fetch
        sta t3
        jsr fetch
        sta t4
        jsr fetch
        sta t5
        jsr fetch
        sta q4                  ; x0
        jsr fetch
        sec
        sbc q4
        sta q5                  ; bytes
        lda t6
        cmp #5
        bne @one
        lda #3
        jsr @pg
        lda #4
        jsr @pg
        jmp draw_list
@one:   jsr @pg
        jmp draw_list
@pg:    sta pg
        ldx #$02
        ldy #$04
        cmp #2
        beq @aux
        cmp #4
        beq @aux
        cmp #6
        bne @set
@aux:   ldx #$03
        ldy #$05
@set:   stx XC+1
        sty XC+4
        lda t3
        sta y0v
        jsr rowptr
        lda p0
        clc
        adc q4
        sta zsrc
        lda p0+1
        adc #0
        sta zsrc+1
        lda t4
        sta t2
@r:     lda t2
        cmp t5
        bcs @d
        sta y0v
        jsr rowptr
        lda p0
        clc
        adc q4
        sta zdst
        lda p0+1
        adc #0
        sta zdst+1
        ldy q5
        dey
        jsr XC
        inc t2
        bra @r
@d:     rts
; RAMP pg, col, row, n, start, step, stride
c_ramp: jsr fetch
        sta pg
        jsr fetch
        sta t3
        jsr fetch
        sta y0v
        jsr fetch
        sta t4
        jsr fetch
        sta t5
        jsr fetch
        sta t6
        jsr fetch
        sta q4
        jsr rowptr
        jsr aux_on
        ldy t3
@l:     lda t4
        beq @d
        cpy #40
        bcs @d
        lda t5
        sta (p0),y
        clc
        adc t6
        sta t5
        tya
        clc
        adc q4
        tay
        dec t4
        bra @l
@d:     jsr aux_off
        jmp draw_list

contents:
        lda #1
        sta inlist
        jsr video_text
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
        ldx #0                  ; section headings
@h:     cpx #GROUP_N
        bcs @e0
        stx cnt
        txa
        asl a
        tay
        lda head_s,y
        sta p0
        lda head_s+1,y
        sta p0+1
        lda head_y,x
        tay
        lda head_x,x
        tax
        jsr tprint
        ldx cnt
        inx
        bra @h
@e0:    stz cnt
@e:     ldx cnt
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        lda #4
        jsr get_str             ; "M12 SHORT"
        lda p2
        sta p0
        lda p2+1
        sta p0+1
        ldx cnt
        lda cont_y,x
        tay
        lda cont_x,x
        tax
        lda cnt
        cmp st_cur
        bne @nrm
        lda #1
        sta t7
        jsr tprint_inv
        bra @n
@nrm:   jsr tprint
@n:     inc cnt
        lda cnt
        cmp #PATTERN_COUNT
        bcc @e
        ldx st_cur
        lda pattab_lo,x
        sta desc
        lda pattab_hi,x
        sta desc+1
        jmp wait_key

; The text pages: first the Chat Mauve adapter back to COL140 — two AN3
; rising edges with 80COL on ([B] US 4,631,692 FIG. 1: data = 80COL, clock =
; AN3), the hazard the disk must not leave behind (the latch survives a
; reboot: [A] AppleWin #633) — then 40-column text. DHIRES ends off (AN3
; high), so the ROM's $C05F at a Ctrl-Reset is not an edge.
video_text:
        sta $C00D               ; 80COL on: the latch's data line
        lda $C05E
        lda $C05F               ; edge 1
        lda $C05E
        lda $C05F               ; edge 2: COL140
        lda $C051               ; TEXT
        lda $C054               ; PAGE2 off
        lda $C052               ; MIXED off
        sta $C00C               ; 80COL off
        sta $C000               ; 80STORE off
        sta $C00E               ; ALTCHAR off
        stz m1_valid
        rts

; ── status lines ────────────────────────────────────────────────────────────
status_line:                    ; row 2 of a screen's header
        jsr sb_reset
        lda xfl
        and #X_POWERON
        beq @r
        lda boot_warm
        bne @warm
        lda m1_valid
        beq @chg
        LDAX s_cold
        bra @s
@warm:  LDAX s_warm
        bra @s
@chg:   LDAX s_chg
@s:     sta p2
        stx p2+1
        jmp sb_str
@r:     lda xfl
        and #X_REEL
        beq @n
        LDAX s_case
        sta p2
        stx p2+1
        jsr sb_str
        lda reel_case
        inc a
        jsr sb_dec2
        LDAX s_of24
        sta p2
        stx p2+1
        jsr sb_str
        lda reel_run
        inc a
        ora #'0'
        jsr sb_char
        LDAX s_of3
        sta p2
        stx p2+1
        jsr sb_str
        lda st_auto
        beq :+
        LDAX s_auto
        sta p2
        stx p2+1
        jsr sb_str
:       rts
@n:     jsr sb_std
        LDAX s_rom
        sta p2
        stx p2+1
        jsr sb_str
        jmp sb_romv
s_cold: STR "COLD BOOT: VALID"
s_warm: STR "WARM BOOT: NOT VALID"
s_chg:  STR "LATCH ALREADY CHANGED"
s_case: STR "CASE "
s_of24: STR "/24 RUN "
s_of3:  STR "/3"
s_auto: STR " AUTO"
s_rom:  STR " ROM "

sb_romv:                        ; 255, 0, 3, 4, 5
        lda romv
        cmp #$FF
        bne :+
        lda #'2'
        jsr sb_char
        lda #'5'
        jsr sb_char
        lda #'5'
        jmp sb_char
:       jmp sb_dec2x
sb_dec2x:                       ; A < 100 without a leading zero
        cmp #10
        bcs :+
        ora #'0'
        jmp sb_char
:       jmp sb_dec2

machine_line:                   ; //C ROM 4 PAL 20280 COLD BOOT
        jsr sb_reset
        LDAX s_iic
        sta p2
        stx p2+1
        jsr sb_str
        lda isplus
        beq :+
        lda #'+'
        jsr sb_char
:       LDAX s_rom
        sta p2
        stx p2+1
        jsr sb_str
        jsr sb_romv
        lda #' '
        jsr sb_char
        jsr sb_std
        LDAX s_cboot
        ldy boot_warm
        beq :+
        LDAX s_wboot
:       sta p2
        stx p2+1
        jmp sb_str
s_iic:   STR "//C"
s_cboot: STR " COLD BOOT"
s_wboot: STR " WARM BOOT"

; ── the reel (M19): 24 one-shot cases, step by step or automatic ────────────
reel_rec:                       ; q1 = this case's record
        ldx reel_case
        lda reel_lo,x
        sta q1
        lda reel_hi,x
        sta q1+1
        rts
reel_row0:
        jsr reel_rec
        ldy #2
        bra reel_str
reel_row1:
        jsr reel_rec
        ldy #4
reel_str:
        lda (q1),y
        sta p2
        iny
        lda (q1),y
        sta p2+1
        jsr sbuf_from_p2
:       lda sbuf                ; pad to 22: the next case overwrites it all
        cmp #22
        bcs :+
        lda #' '
        jsr sb_char
        bra :-
:       rts
reel_page2:                     ; the bit-7 cases show page 2 at clock time
        jsr reel_rec
        lda (q1)
        beq @n
        cmp #1
        bne :+
        LDAX pic_p2_b7clr
        bra @d
:       LDAX pic_p2_b7set
@d:     sta cp
        stx cp+1
        jmp draw_list
@n:     rts

reel_key:                       ; C set = handled
        lda lastkey
        cmp #$09                ; TAB: automatic on / off
        bne @sp
        lda st_auto
        eor #1
        sta st_auto
        bra @run
@sp:    cmp #' '
        beq @nx
        cmp #$15
        bne @pv
@nx:    lda reel_case
        cmp #REEL_COUNT - 1
        bcs @no                 ; past the last case: the next screen
        inc reel_case
        bra @run
@pv:    cmp #$08
        bne @no
        lda reel_case
        beq @no
        dec reel_case
@run:   stz reel_run
        stz reel_same
        sec
        rts
@no:    clc
        rts

reel_hook_init:                 ; kernel.s hook_init, hook 4
        lda #100                ; 2 s a run
        ldx st_std
        beq :+
        lda #120
:       sta reel_fc
        rts

reel_tick:                      ; hook 4 fired: the run is over
        ldx #$FF
        txs
        cld
        stz st_run
        inc reel_run
        lda reel_run
        cmp #3
        bcs @next
        lda #1                  ; each case three times in a row
        sta reel_same
        jmp show
@next:  stz reel_run
        stz reel_same
        lda reel_case
        cmp #REEL_COUNT - 1
        bcc :+
        stz st_auto             ; the reel stops on its last case
        jmp show
:       inc reel_case
        jmp show

; Hook 4, line 201: 53 cycles; leaves the kernel when the run's frames are up.
        .align 64
hk_reel:
        lda st_auto             ; 3
        BRS beq, @off           ; 2 | 3
        dec reel_fc             ; 5     10
        BRS beq, @fire          ; 2 | 3 12
        PADC 41                 ;       53
        rts
@fire:  jmp reel_tick
@off:   PADC 47                 ; 6 + 47
        rts

; ── text screens (M20, R1-R3) ───────────────────────────────────────────────
special_key:                    ; C set = handled here
        ldy #D_SPECIAL
        lda (desc),y
        cmp #SPC_SERIAL
        bne @c
        lda lastkey
        cmp #'T'
        bne @no
        jsr serial_test
        sec
        rts
@c:     cmp #SPC_COUNTER
        bne @no
        lda lastkey
        cmp #'H'
        bne @no
        jmp counter_run
@no:    clc
        rts
SPC_SERIAL  = 2
SPC_COUNTER = 3

spc_restore:
        jsr text_page
        LDAX msg_restored
        jsr print_lines
        jmp wait_key

text_page:                      ; a text screen: COL140, cleared, its ID at the top
        jsr video_text
        jsr cls_text
        jsr id_to_sbuf
        lda #' '
        jsr sb_char
        lda #0
        jsr get_str
        jsr sb_str
        ldx #0
        ldy #0
        jmp tprint_sbuf

quit:   jsr video_text          ; the adapter in colour
        jsr vbl_disarm
        lda isplus
        beq :+
        jsr plus_fast           ; the //c Plus as it booted, locked
:       jsr cls_text
        LDAX msg_quit
        jmp halt_msg

msg_title: STR "POM2 //C CALIBRATION - TYPE M3 FOR M3"
msg_halt:  STR "POM2 //C CALIBRATION"
msg_restored:
        STR "THE CHAT MAUVE ADAPTER IS NOW IN ITS"
        STR "COLOUR MODE (COL140): TWO AN3 EDGES"
        STR "WITH 80COL ON. IT KEEPS ITS MODE UNTIL"
        STR "THE POWER GOES OFF, EVEN ACROSS A"
        STR "REBOOT. EVERY TEXT PAGE OF THIS DISK"
        STR "DOES THE SAME, SO DOES Q (QUIT)."
        STR ""
        STR "SPACE: NEXT SCREEN.  ESC: CONTENTS."
        .byte 0
msg_quit:
        STR "DONE. THE CHAT MAUVE ADAPTER IS IN"
        STR "COLOUR (COL140); A //C PLUS IS BACK"
        STR "AT ITS OWN SPEED; THE VBL INTERRUPT"
        STR "IS OFF. NOTHING WAS WRITTEN TO THE"
        STR "DISK. SWITCH OFF, OR CTRL-RESET TO"
        STR "COME BACK TO THE CONTENTS PAGE."
        .byte 0

; The key routines last: screens.s (included right after this file) branches
; to k_other from k_digit, shared with the //e.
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

k_letter:                       ; a section's first screen; then digits (k_digit)
        ldx #0
@s:     ldy group_letters,x
        beq k_other
        cmp group_letters,x
        beq @f
        inx
        bne @s
@f:     stx grp
        lda group_start,x
        sta st_cur
        lda #1
        sta dnum
        jmp show_wait           ; a digit may follow (screens.s)

