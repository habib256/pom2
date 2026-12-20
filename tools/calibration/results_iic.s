;
; results_iic.s — the //c disk's three text screens of section R:
;
;   R1  the automatic results: one text page, a line per question, each line
;       ending in a check digit. Nothing is asked and nothing is written
;       outside RAM: identity, CPU, the boot's VBLINT reads, the floating bus
;       at six beam positions (the lock's own calibration), the low 7 bits of
;       eleven registers, the serial ports' status/command/control (reads
;       only, never a data register), the game port, the power-on RAM, the
;       ROM CRCs, and on a //c Plus its accelerator. docs/calibration_disk_iic.md
;       § Results reads every line.
;   R2  the serial clock, OPT-IN: only after "T" on a screen that says it
;       sends 4000 bytes out of the modem port; command and control are read
;       first and written back after.
;   R3  the one-hour frame counter, OPT-IN ("H"), ESC stops it.
;
; Check digit (the last column): the line's characters as ASCII codes, from
; the first through the last non-space, weighted 1, 2, ... 10, 1, 2 ...; the
; sum modulo 11, shown as 0-9 or X.

spc_results:
        jsr video_text          ; COL140; 80COL, PAGE2, MIXED, 80STORE off; DHIRES off
        stz edge_idx
        jmp edge_pass
edge_complete:
        jsr fb_fill
        lda $C050               ; graphics: the scanner fetches HGR page 1
        lda $C057
        lda KBD
        and #$7F
        sta kval                ; the key latch: the key that brought us here
        ldx st_std
        lda probe_l,x
        sta p1
        lda probe_h,x
        sta p1+1
        LDAX probe_done
        jsr gen_list_pre        ; PRE = 36 timed reads, then probe_done
        ldx #0
        ldy #0
        jmp SYNC1               ; arm VBLINT, lock
probe_done:
        jsr vbl_disarm
        jsr untimed_reads
        jsr text_page
        jsr res_lines
        jsr edge_line
        lda #17
        sta q3
        LDAX msg_res_foot
        sta p0
        stx p0+1
        ldx #1
        ldy #17
        jsr tprint
        LDAX msg_res_foot2
        sta p0
        stx p0+1
        ldx #1
        ldy #18
        jsr tprint
        LDAX msg_res_foot3
        sta p0
        stx p0+1
        ldx #1
        ldy #20
        jsr tprint
        jmp wait_key
probe_l: .byte <probe_0, <probe_1
probe_h: .byte >probe_0, >probe_1
msg_res_foot:  STR "LAST CHARACTER OF EACH LINE: A CHECK"
msg_res_foot2: STR "DIGIT (DOC: CALIBRATION_DISK_IIC.MD)."
msg_res_foot3: STR "SPACE: NEXT. ESC: CONTENTS. Q: QUIT."

; Each pass locks independently. PRE starts at E+5. Access at E+F+d,
; sample 100 lines after E+F. The trial is a store in both sweeps.
; First leave VBL armed and acknowledge it, then arm it from disabled.
edge_pass:
        ldx edge_idx
        lda #$5B
        ldy #$70
        cpx #7
        bcc :+
        lda #$5A
        ldy #$5B
:       sta edge_mask
        sty edge_sw
        lda fcyc
        sec
        sbc edge_sub,x
        sta edge_t
        lda fcyc+1
        sbc #0
        sta edge_t+1
        lda fcyc
        clc
        adc #<(6500-5)
        sta edge_rd
        lda fcyc+1
        adc #>(6500-5)
        sta edge_rd+1
        lda edge_rd
        clc
        adc #7                  ; LDA bus cycle + 1, STA result, 2 cycles pad
        sta edge_end
        lda edge_rd+1
        adc #0
        sta edge_end+1
        LDAX edge_list
        sta p1
        stx p1+1
        LDAX edge_done
        jsr gen_list_pre
        jmp SYNC1
edge_done:
        jsr vbl_disarm
        ldx edge_idx
        lda resbuf
        sta edge_bits,x
        inc edge_idx
        cpx #13
        bne edge_pass
        ; X=1: absolute reads touch graphics, indexed reads touch text.
        ; Two initial states distinguish both from no switch access.
        ; Skip all three on a 65816 in emulation mode: they are jumps.
        clc
        .byte $FB               ; XCE on 65816, NOP on 65C02
        sec
        .byte $FB               ; restore emulation, C=0 only on 65816
        bcs :+
        jmp edge_complete
:
        ldx #1
        .repeat 2, op
            .repeat 2, initial
                bit $C050+initial
                .byte $DC+op*$20, $50, $C0
                lda $C01A
                sta edge_bits+14+op*2+initial
            .endrepeat
        .endrepeat
        bit $C051
        ; Measure $5C against the same edge twice. From the final JMP
        ; to the sample: JMP (3), $5C (8 assumed), LDA bus offset (3).
        ; PRE starts at E+5, so end it at F-20 then F-19 for E'-1, E'.
        lda fcyc
        sec
        sbc #20
        sta nop_end
        lda fcyc+1
        sbc #0
        sta nop_end+1
nop_pass:
        LDAX nop_list
        sta p1
        stx p1+1
        LDAX nop_trial
        jsr gen_list_pre
        jmp SYNC1
nop_trial:
        .byte $5C,$15,$00
        lda $C019
        ldx edge_idx
        sta edge_bits+4,x       ; indices 14,15 -> slots 18,19
        jsr vbl_disarm
        inc nop_end
        bne :+
        inc nop_end+1
:       inc edge_idx
        lda edge_idx
        cmp #16
        bne nop_pass
        jmp edge_complete
nop_list:  .byte 1
           .word 10000
           .byte $AD,$70,$C0,$FF
nop_end:   .word 0
edge_idx:  .byte 0
edge_bits: .res 20, 0
edge_sub:  .byte 8,7,6,5,4,3,2, 8,7,6,5,4,3,2
edge_list: .byte 5
           .word 100
           .byte $8D,$79,$C0,$FF
           .word 200
           .byte $8D
edge_mask: .byte 0,$C0,$FF
           .word 300
           .byte $AD,$70,$C0,$FF
edge_t:    .word 0
           .byte $8D
edge_sw:   .byte 0,$C0,$FF
edge_rd:   .word 0
           .byte $AD,$19,$C0,0
edge_end:  .word 0

edge_line:
        jsr sb_reset
        LDAX edge_title
        jsr sb_cstr
        ldx #0
@bit:   phx
        cpx #7
        beq @space
        cpx #14
        bcc @digit
        bne :+
        lda edge_idx
        cmp #16
        beq :+
        LDAX edge_skip
        jsr sb_cstr
        plx
        jmp put_line
:       txa
        and #1
        bne @digit
        jsr sb_sp
        plx
        phx
        lda edge_ops-14,x
        jsr sb_hex2
        bra @digit
@space: jsr sb_sp
@digit: plx
        phx
        lda edge_bits,x
        asl a
        lda #0
        rol a
        jsr sb_digit
        plx
        inx
        cpx #20
        bne @bit
        jmp put_line
edge_title: STR "EDGE "
edge_skip:  STR " CPU SKIPPED"
edge_ops:   .byte $DC,0,$FC,0,$5C

; HGR page 1, line L, byte c = (L & 7) << 5 | (c & 31): a floating-bus byte
; names the line (mod 8) and the column (mod 32) it was fetched from.
fb_fill:
        ldx #0
@l:     lda hlo,x
        sta q0
        lda hhi,x
        sta q0+1
        txa
        and #7
        asl a
        asl a
        asl a
        asl a
        asl a
        sta q2
        ldy #0
@c:     tya
        and #31
        ora q2
        sta (q0),y
        iny
        cpy #40
        bne @c
        inx
        cpx #192
        bne @l
        rts

untimed_reads:
        lda #$FF
        sta ser_and
        sta ser_and+1
        stz ser_or
        stz ser_or+1
        ldy #16                 ; status of both ports, 16 times (reads only)
@s:     lda $C099
        tax
        ora ser_or
        sta ser_or
        txa
        and ser_and
        sta ser_and
        lda $C0A9
        tax
        ora ser_or+1
        sta ser_or+1
        txa
        and ser_and+1
        sta ser_and+1
        dey
        bne @s
        ldx #0                  ; status, command, control and their A2 mirrors
@r:     lda ser_addr,x
        sta @rd+1
@rd:    lda $C099
        sta ser_r,x
        inx
        cpx #12
        bne @r
        jsr pwait               ; the game port: PDL(0), PDL(1)
        ldx #0
        jsr pread
        sta pdl
        jsr pwait
        ldx #1
        jsr pread
        sta pdl+1
        ldx #4                  ; $C061 $C062 $C063 $C066 $C067, bit 7, 16 reads
@b:     lda btn_addr,x
        sta @br+1
        lda #$FF
        sta btn_and,x
        stz btn_or,x
        ldy #16
@br:    lda $C061
        and #$80
        pha
        ora btn_or,x
        sta btn_or,x
        pla
        ora #$7F
        and btn_and,x
        sta btn_and,x
        dey
        bne @br
        dex
        bpl @b
        lda #$FF                ; $C060 bit 7, 64 reads (D-01 on a //c Plus;
        sta c060_and            ; the 80/40 switch on a //c)
        stz c060_or
        ldy #64
@6:     lda $C060
        and #$80
        tax
        ora c060_or
        sta c060_or
        txa
        ora #$7F
        and c060_and
        sta c060_and
        dey
        bne @6
        rts
ser_addr: .byte $99, $9A, $9B, $9D, $9E, $9F, $A9, $AA, $AB, $AD, $AE, $AF
btn_addr: .byte $61, $62, $63, $66, $67

pwait:  ldx #4                  ; ~3.6 ms: the previous paddle timer has run out
        ldy #0
:       dey
        bne :-
        dex
        bne :-
        rts
pread:  lda $C070               ; X = 0 / 1: 11 cycles a count, 255 = no paddle
        ldy #0
@l:     lda $C064,x
        bpl @d
        iny
        bne @l
        dey
@d:     tya
        rts

; ── the lines ───────────────────────────────────────────────────────────────
res_lines:
        lda #2
        sta q3                  ; row
        ; 1. identity
        jsr sb_reset
        LDAX r_id
        jsr sb_cstr
        lda id_b3
        jsr sb_hex2
        jsr sb_sp
        lda id_c0
        jsr sb_hex2
        jsr sb_sp
        lda id_bf
        jsr sb_hex2
        LDAX s_rom
        jsr sb_cstr
        jsr sb_romv
        jsr sb_sp
        jsr sb_std
        LDAX r_cold
        ldy boot_warm
        beq :+
        LDAX r_warm
:       jsr sb_cstr
        jsr put_line
        ; 2. CPU
        jsr sb_reset
        LDAX r_cpu
        jsr sb_cstr
        lda cpu_dz
        jsr sb_digit
        LDAX r_rmb
        jsr sb_cstr
        lda cpu_rmb
        jsr sb_digit
        jsr put_line
        ; 3. the boot's VBLINT reads (verify_done)
        jsr sb_reset
        LDAX r_vbl
        jsr sb_cstr
        stz q4                  ; differences
        ldx #0
@v:     lda vr,x
        rol a
        lda #0
        rol a
        cmp verify_exp,x
        beq :+
        inc q4
:       pha
        phx
        jsr sb_sp
        plx
        pla
        phx
        jsr sb_digit
        plx
        inx
        cpx #6
        bne @v
        jsr sb_okdiff
        jsr put_line
        ; 4. the floating bus at six spots: column offset from POM2's prediction
        jsr sb_reset
        LDAX r_fbus
        jsr sb_cstr
        stz q4
        ldx #0
@f:     phx
        jsr sb_sp               ; (sb_char uses X)
        plx
        phx
        lda resbuf,x
        sta q5
        lda probe_exp,x
        sta q2
        lda q5
        cmp q2
        bne :+
        lda #'+'
        jsr sb_char
        lda #'0'
        jsr sb_char
        bra @fn
:       inc q4
        lda q5
        eor q2
        and #$E0
        bne @fq                 ; another line: not a column offset
        lda q5                  ; same line: the column offset, measured - predicted
        and #31
        sta q6
        lda q2
        and #31
        sta q6+1
        lda q6
        sec
        sbc q6+1
        bmi @fm
        cmp #10
        bcs @fq
        pha
        lda #'+'
        jsr sb_char
        pla
        ora #'0'
        jsr sb_char
        bra @fn
@fm:    eor #$FF
        inc a
        cmp #10
        bcs @fq
        pha
        lda #'-'
        jsr sb_char
        pla
        ora #'0'
        jsr sb_char
        bra @fn
@fq:    lda #'?'
        jsr sb_char
        jsr sb_char
@fn:    plx
        inx
        cpx #6
        bne @f
        jsr sb_okdiff
        jsr put_line
        ; 5, 6. low 7 bits
        ldx #0
        stx q8
        jsr low7_line
        ldx #6
        stx q8
        jsr low7_line
        ; 7, 8. serial ports
        ldx #0
        jsr ser_line
        ldx #1
        jsr ser_line
        ; 9. $C090/$C097/$C0A0/$C0A7: floating?
        jsr sb_reset
        LDAX r_sflt
        jsr sb_cstr
        ldx #0
@sf:    phx
        jsr sb_sp
        plx
        phx
        lda sflt_name,x
        jsr sb_hex2
        jsr sb_sp
        plx
        phx
        lda resbuf+6+11,x
        cmp probe_exp+6+11,x
        bne @sv
        lda resbuf+21+11,x
        cmp probe_exp+21+11,x
        bne @sv
        lda #'F'
        jsr sb_char
        bra @sn
@sv:    lda resbuf+6+11,x
        jsr sb_hex2
@sn:    plx
        inx
        cpx #4
        bne @sf
        jsr put_line
        ; 10. game port
        jsr sb_reset
        LDAX r_pdl
        jsr sb_cstr
        lda pdl
        jsr sb_dec8
        jsr sb_sp
        lda pdl+1
        jsr sb_dec8
        LDAX r_btn
        jsr sb_cstr
        ldx #0
@bt:    phx
        jsr sb_sp
        plx
        phx
        lda btn_or,x
        eor btn_and,x
        bmi @bx
        lda btn_or,x
        rol a
        lda #0
        rol a
        jsr sb_digit
        bra @bn
@bx:    lda #'X'
        jsr sb_char
@bn:    plx
        inx
        cpx #5
        bne @bt
        jsr put_line
        ; 11, 12. power-on RAM
        ldx #0
        jsr ram_line
        ldx #6
        jsr ram_line
        ; 13. LC state at power-on, ROM CRCs
        jsr sb_reset
        LDAX r_lc
        jsr sb_cstr
        lda s0_lc
        rol a
        lda #0
        rol a
        jsr sb_digit
        jsr sb_sp
        lda s0_lc+1
        rol a
        lda #0
        rol a
        jsr sb_digit
        LDAX r_crc
        jsr sb_cstr
        ldx #3
:       phx
        lda crc0,x
        jsr sb_hex2
        plx
        dex
        bpl :-
        LDAX r_crc1
        jsr sb_cstr
        lda crc1_ok
        bne :+
        LDAX r_none
        jsr sb_cstr
        bra @c1
:       ldx #3
:       phx
        lda crc1,x
        jsr sb_hex2
        plx
        dex
        bpl :-
@c1:    jsr put_line
        ; 14. //c Plus
        jsr sb_reset
        LDAX r_plus
        jsr sb_cstr
        lda isplus
        bne :+
        LDAX r_none
        jsr sb_cstr
        lda #' '
        jsr sb_char
        LDAX r_c060
        jsr sb_cstr
        jsr c060_val
        jmp put_line
:       jsr ratio10             ; speed before / after, x10
        pha
        jsr sb_dec8x10
        pla
        lda #'X'
        jsr sb_char
        LDAX r_c041
        jsr sb_cstr
        ldx #0
:       lda plus_41,x
        rol a
        lda #0
        rol a
        phx
        jsr sb_digit
        plx
        inx
        cpx #4
        bne :-
        jsr sb_sp
        LDAX r_c060
        jsr sb_cstr
        jsr c060_val
        jmp put_line

c060_val:
        lda c060_or
        eor c060_and
        bmi :+
        lda c060_or
        rol a
        lda #0
        rol a
        jmp sb_digit
:       lda #'X'
        jmp sb_char

; LOW7: q8 = the first of six registers (0) or five (6). A letter per
; register over the two passes: F floating bus, K key latch, 0 zero, ? else.
low7_line:
        jsr sb_reset
        LDAX r_low7
        jsr sb_cstr
        ldx q8
@r:     phx
        jsr sb_sp
        plx
        phx
        lda low7_name,x
        jsr sb_hex2
        plx
        phx
        lda resbuf+6,x
        and #$7F
        sta q5
        lda resbuf+21,x
        and #$7F
        sta q2
        lda probe_exp+6,x
        and #$7F
        sta q6
        lda probe_exp+21,x
        and #$7F
        sta q6+1
        lda q5
        cmp q6
        bne @nf
        lda q2
        cmp q6+1
        bne @nf
        lda #'F'
        bra @c
@nf:    lda q5
        cmp kval
        bne @nk
        lda q2
        cmp kval
        bne @nk
        lda #'K'
        bra @c
@nk:    lda q5
        ora q2
        bne @nq
        lda #'0'
        bra @c
@nq:    lda #'?'
@c:     jsr sb_char
        plx
        inx
        cpx #11
        beq @d
        txa
        sec
        sbc q8
        cmp #6
        bne @r
@d:     lda q8
        beq :+
        LDAX r_key
        jsr sb_cstr
        lda kval
        jsr sb_hex2
:       jmp put_line
low7_name: .byte $19, $41, $60, $61, $62, $63, $64, $65, $66, $67, $7E
sflt_name: .byte $90, $97, $A0, $A7

; SER1 / SER2: status OR/AND over 16 reads, command, control, and Y/N for
; the A2 mirror of status, command, control ($C0n9-B against $C0nD-F).
ser_line:
        stx q4
        jsr sb_reset
        LDAX r_ser
        jsr sb_cstr
        lda q4
        inc a
        ora #'0'
        jsr sb_char
        LDAX r_st
        jsr sb_cstr
        ldx q4
        lda ser_or,x
        jsr sb_hex2
        lda #'/'
        jsr sb_char
        ldx q4
        lda ser_and,x
        jsr sb_hex2
        LDAX r_cm
        jsr sb_cstr
        jsr ser_base
        lda ser_r+1,x
        jsr sb_hex2
        LDAX r_ct
        jsr sb_cstr
        jsr ser_base
        lda ser_r+2,x
        jsr sb_hex2
        LDAX r_mir
        jsr sb_cstr
        lda #0
        sta q5
@m:     jsr ser_base
        txa
        clc
        adc q5
        tax
        lda ser_r,x
        cmp ser_r+3,x
        beq :+
        lda #'N'
        bra @w
:       lda #'Y'
@w:     jsr sb_char
        inc q5
        lda q5
        cmp #3
        bne @m
        jmp put_line
ser_base:                       ; X = 6 * port
        lda q4
        beq :+
        ldx #6
        rts
:       ldx #0
        rts

; RAM MAIN / AUX: the first page's class (4 bytes), pages of it / pages, MIX.
ram_line:
        stx q4
        jsr sb_reset
        LDAX r_ram
        jsr sb_cstr
        LDAX r_main
        ldy q4
        beq :+
        LDAX r_aux
:       jsr sb_cstr
        ldx q4
        ldy #4
:       phx
        phy
        lda s0m,x
        jsr sb_hex2
        ply
        plx
        inx
        dey
        bne :-
        jsr sb_sp
        ldx q4
        lda s0m+4,x
        jsr sb_dec8
        lda #'/'
        jsr sb_char
        lda #48                 ; main: LC RAM $D000-$FFFF (bank 2), 48 pages
        ldy q4
        beq :+
        lda #$C0 - $0C          ; aux $0C-$BF: 180
:       jsr sb_dec8
        LDAX r_mix
        jsr sb_cstr
        ldx q4
        lda s0m+5,x
        jsr sb_dec8
        jmp put_line

; ── output helpers ──────────────────────────────────────────────────────────
put_line:                       ; sbuf at row q3, its check digit at column 39
        ldx #0
        ldy q3
        jsr tprint_sbuf
        jsr check_digit
        sta ch_
        lda #39
        sta t4
        lda q3
        sta hy
        lda #3
        jsr tput_pg
        inc q3
        rts
check_digit:                    ; A = the check digit of sbuf, screen code
        stz q5                  ; sum mod 11
        ldx #0
        lda #1
        sta q6                  ; weight
@c:     cpx sbuf
        bcs @d
        lda sbuf+1,x
        and #$7F
@m:     cmp #11                 ; code mod 11
        bcc :+
        sbc #11
        bra @m
:       sta q6+1
        ldy q6
@w:     lda q5
        clc
        adc q6+1
        cmp #11
        bcc :+
        sbc #11
:       sta q5
        dey
        bne @w
        lda q6
        inc a
        cmp #11
        bcc :+
        lda #1
:       sta q6
        inx
        bra @c
@d:     lda q5
        cmp #10
        bne :+
        lda #'X' | $80
        rts
:       ora #'0' | $80
        rts

sb_cstr:                        ; append the string at A/X
        sta p2
        stx p2+1
        jmp sb_str
sb_sp:  lda #' '
        jmp sb_char
sb_digit:
        ora #'0'
        jmp sb_char
sb_hex2:
        pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr sb_hex1
        pla
        and #$0F
        jmp sb_hex1
sb_okdiff:
        LDAX r_ok
        ldy q4
        beq :+
        LDAX r_diff
:       jmp sb_cstr
sb_dec8:                        ; A, no leading zeros
        cmp #100
        bcs :+
        jmp sb_dec2x
:       jmp sb_dec3
sb_dec8x10:                     ; A = tenths: "4.0"
        ldx #0
:       cmp #10
        bcc :+
        sbc #10
        inx
        bra :-
:       pha
        txa
        jsr sb_dec2x
        lda #'.'
        jsr sb_char
        pla
        jmp sb_digit

; A = 10 * plus_spd (before) / plus_spd+2 (after), at most 255.
ratio10:
        lda plus_spd            ; q6 = before * 10
        sta q6
        lda plus_spd+1
        sta q6+1
        asl q6
        rol q6+1
        lda q6
        ldx q6+1
        asl q6
        rol q6+1
        asl q6
        rol q6+1
        clc
        adc q6
        sta q6
        txa
        adc q6+1
        sta q6+1
        ldx #0                  ; subtract the after-count while it fits
@d:     lda q6
        sec
        sbc plus_spd+2
        tay
        lda q6+1
        sbc plus_spd+3
        bcc @e
        sta q6+1
        sty q6
        inx
        bne @d
        dex
@e:     txa
        rts

r_id:   STR "ID "
r_cold: STR " COLD"
r_warm: STR " WARM"
r_cpu:  STR "CPU 65C02 DECIMAL-Z "
r_rmb:  STR " RMB0 "
r_vbl:  STR "VBLINT"
r_fbus: STR "FBUS"
r_ok:   STR " OK"
r_diff: STR " DIFF"
r_low7: STR "LOW7"
r_key:  STR " KEY "
r_ser:  STR "SER"
r_st:   STR " ST "
r_cm:   STR " CM "
r_ct:   STR " CT "
r_mir:  STR " MIR "
r_sflt: STR "SERFLT"
r_pdl:  STR "PDL "
r_btn:  STR " BTN"
r_ram:  STR "RAM "
r_main: STR "MAIN LC "
r_aux:  STR "AUX "
r_mix:  STR " MIX "
r_lc:   STR "LC "
r_crc:  STR " CRC0 "
r_crc1: STR " CRC1 "
r_tmo:  STR "TIME-OUT: PORT 2 NEVER READY (10 S)"
r_none: STR "NONE"
r_plus: STR "PLUS "
r_c041: STR " C041 "
r_c060: STR "C060 "

; ════════════════════════════════════════════════════════════════════════════
;  R2 — the serial clock (G-10, G-11), opt-in
; ════════════════════════════════════════════════════════════════════════════
spc_serial:
        jsr text_page
        LDAX msg_serial
        jsr print_lines
        lda ser_done
        beq :+
        jsr ser_result
:       jmp wait_key

; 19200 baud 8N1 on port 2, $55 4000 times, TDRE polled; VBLINT counts the
; frames meanwhile and a 31-cycle loop the rest up to the next edge after
; the last TDRE: the time from that edge to the end is (frames + 1) * F -
; 31 * residue cycles. Port 2's command and control are restored.
serial_test:
        jsr cls_text
        LDAX msg_sending
        sta p0
        stx p0+1
        ldx #1
        ldy #10
        jsr tprint
        jsr vbl_arm
        jsr vbl_wait            ; an edge: time 0
        lda $C070
        lda $C0AA               ; command, control as they were
        sta ser_save
        lda $C0AB
        sta ser_save+1
        lda #$1F                ; control: 1 stop, 8 bits, internal clock, 19200
        sta $C0AB
        lda #$0B                ; command: no parity, no echo, TX IRQ off, RX IRQ off, DTR on
        sta $C0AA
        stz ser_fr
        stz ser_fr+1
        LDAX 4000
        sta c16
        stx c16+1
@byte:  jsr ser_poll
        bcs @tout
        lda #$55
        sta $C0A8
        lda c16
        bne :+
        dec c16+1
:       dec c16
        lda c16
        ora c16+1
        bne @byte
        jsr ser_poll            ; the last byte has left the holding register
        bcs @tout
        lda #1                  ; ser_done: 1 sent, 2 timed out
        bra @out
@tout:  lda #2
@out:   pha                     ; (the 31-cycle loop below leaves the stack alone)
        stz ser_res
        stz ser_res+1
@r:     lda RDVBL               ; 4
        bmi @rd                 ; 2
        clc                     ; 2
        lda ser_res             ; 4
        adc #1                  ; 2
        sta ser_res             ; 4
        lda ser_res+1           ; 4
        adc #0                  ; 2
        sta ser_res+1           ; 4
        jmp @r                  ; 3   = 31 cycles a pass (SER_LOOP)
@rd:    lda ser_save+1
        sta $C0AB
        lda ser_save
        sta $C0AA
        jsr vbl_disarm
        pla
        sta ser_done
        rts
SER_LOOP = 31

ser_poll:                       ; wait TDRE, counting VBLINT edges; C set = time-out
@p:     lda RDVBL
        bpl @n
        lda $C070
        inc ser_fr
        bne :+
        inc ser_fr+1
:       lda ser_fr+1            ; 512 frames = 10 s: give up
        cmp #2
        bcs @to
@n:     lda $C0A9
        and #$10
        beq @p
        clc
        rts
@to:    sec
        rts

ser_result:
        lda #16
        sta q3
        lda ser_done            ; timed out: say so, no figures
        cmp #2
        bne @ok
        jsr sb_reset
        LDAX r_tmo
        jsr sb_cstr
        jmp put_line
@ok:    jsr sb_reset
        LDAX r_tx
        jsr sb_cstr
        lda ser_fr+1
        ldx ser_fr
        jsr sb_dec16
        LDAX r_res
        jsr sb_cstr
        lda ser_res+1
        ldx ser_res
        jsr sb_dec16
        jsr put_line
        inc q3
        jsr sb_reset
        LDAX r_cyc
        jsr sb_cstr
        ; cycles = (frames + 1) * F - SER_LOOP * residue
        stz q10
        stz q10+1
        stz q10+2
        lda ser_fr
        sta q6
        lda ser_fr+1
        sta q6+1
        inc q6
        bne @m
        inc q6+1
@m:     lda q10
        clc
        adc fcyc
        sta q10
        lda q10+1
        adc fcyc+1
        sta q10+1
        lda q10+2
        adc #0
        sta q10+2
        lda q6
        bne :+
        dec q6+1
:       dec q6
        lda q6
        ora q6+1
        bne @m
        lda ser_res
        sta q6
        lda ser_res+1
        sta q6+1
@s:     lda q6
        ora q6+1
        beq @p
        lda q10
        sec
        sbc #SER_LOOP
        sta q10
        lda q10+1
        sbc #0
        sta q10+1
        lda q10+2
        sbc #0
        sta q10+2
        lda q6
        bne :+
        dec q6+1
:       dec q6
        bra @s
@p:     jsr sb_dec24
        jmp put_line
r_tx:   STR "TX 4000 FRAMES "
r_res:  STR " REST "
r_cyc:  STR "CYCLES "

sb_dec16:                       ; A = high, X = low
        stx q10
        sta q10+1
        stz q10+2
sb_dec24:                       ; q10..q10+2, no leading zeros
        stz q5                  ; a digit printed yet
        ldy #0
@d:     ldx #0
@s:     lda q10                 ; subtract pow10[y] while it fits
        sec
        sbc pow10_0,y
        sta q2
        lda q10+1
        sbc pow10_1,y
        sta q4
        lda q10+2
        sbc pow10_2,y
        bcc @o
        sta q10+2
        lda q4
        sta q10+1
        lda q2
        sta q10
        inx
        bra @s
@o:     txa
        bne @pr
        lda q5
        bne @pr
        cpy #7
        bne @nx
@pr:    txa
        ora #'0'
        phy
        jsr sb_char
        ply
        lda #1
        sta q5
@nx:    iny
        cpy #8
        bne @d
        rts
pow10_0: .byte <10000000, <1000000, <100000, <10000, <1000, <100, <10, <1
pow10_1: .byte >10000000 & $FF, >1000000 & $FF, >100000 & $FF, >10000, >1000, >100, 0, 0
pow10_2: .byte ^10000000, ^1000000, ^100000, 0, 0, 0, 0, 0

msg_serial:
        STR "OPT-IN. THIS TEST SENDS 4000 BYTES"
        STR "($55) OUT OF THE MODEM PORT (PORT 2)"
        STR "AT 19200 BAUD, 8 BITS, NO PARITY."
        STR "UNPLUG ANY CABLE FROM PORT 2 FIRST."
        STR ""
        STR "T: SEND NOW (ABOUT 2 SECONDS)."
        STR "SPACE: SKIP IT.  ESC: CONTENTS."
        STR ""
        STR "IT TIMES THIS //C'S SERIAL CLOCK. THE"
        STR "PORT'S SETTINGS ARE PUT BACK AFTER."
        .byte 0
msg_sending: STR "SENDING 4000 BYTES ON PORT 2..."

; ════════════════════════════════════════════════════════════════════════════
;  R3 — the one-hour frame counter (B-07 b), opt-in
; ════════════════════════════════════════════════════════════════════════════
spc_counter:
        jsr text_page
        LDAX msg_counter
        jsr print_lines
        jmp wait_key

; VBLINT counts every frame (the latch waits for the poll; a loop pass is
; shorter than a frame). Seven big digits from a snapshot taken every 8
; frames, one digit drawn per frame; they move every 3000 frames.
counter_run:
        jsr video_text
        lda #$20
        ldx #$20
        ldy #0
        jsr fillpages
        lda $C050
        lda $C057
        stz pg
        LDAX msg_cnt_hgr
        sta p2
        stx p2+1
        lda #1
        sta hx
        lda #2
        sta hy
        jsr hstr_pg
        stz cnt_bcd
        stz cnt_bcd+1
        stz cnt_bcd+2
        stz cnt_bcd+3
        stz cnt_sub
        lda #2
        sta cnt_x
        lda #80
        sta cnt_y
        ldx #6
        lda #$FF
:       sta cnt_dx,x
        dex
        bpl :-
        LDAX 3000
        sta cnt_mv
        stx cnt_mv+1
        jsr vbl_arm
@loop:  lda KBD
        bpl @nk
        sta KBDSTRB
        cmp #$9B                ; ESC stops; any other key is ignored
        bne @nk
        jmp @stop
@nk:    lda RDVBL
        bpl @loop
        lda $C070
        sed
        clc
        lda cnt_bcd
        adc #1
        sta cnt_bcd
        lda cnt_bcd+1
        adc #0
        sta cnt_bcd+1
        lda cnt_bcd+2
        adc #0
        sta cnt_bcd+2
        lda cnt_bcd+3
        adc #0
        sta cnt_bcd+3
        cld
        lda cnt_mv
        bne :+
        dec cnt_mv+1
:       dec cnt_mv
        lda cnt_mv
        ora cnt_mv+1
        bne @dr
        LDAX 3000
        sta cnt_mv
        stx cnt_mv+1
        lda cnt_x               ; move: x + 5 mod 13, y + 23 within 40-151
        clc
        adc #5
        cmp #13
        bcc :+
        sbc #13
:       sta cnt_x
        lda cnt_y
        clc
        adc #23
        cmp #152
        bcc :+
        sbc #112
:       sta cnt_y
@dr:    lda cnt_sub
        bne @nsn
        ldx #3                  ; frame 0 of 8: snapshot
@sn:    lda cnt_bcd,x
        sta cnt_snap,x
        dex
        bpl @sn
@nsn:   lda cnt_sub
        cmp #7
        bcs @inc
        jsr cnt_digit
@inc:   lda cnt_sub
        inc a
        and #7
        sta cnt_sub
        jmp @loop
@stop:  jsr vbl_disarm
        jmp show

cnt_digit:                      ; digit cnt_sub (0 = millions) of the snapshot
        ldx cnt_sub
        lda cnt_dx,x            ; drawn at another place: blank it there first
        cmp #$FF
        beq @dw
        cmp cnt_x
        bne @cl
        lda cnt_dy,x
        cmp cnt_y
        beq @dw
@cl:    txa
        asl a
        asl a
        clc
        adc cnt_dx,x
        sta hx
        lda cnt_dy,x
        sta hy
        lda #' '
        jsr bchar
        ldx cnt_sub
@dw:    lda cnt_x
        sta cnt_dx,x
        lda cnt_y
        sta cnt_dy,x
        sta hy
        txa
        asl a
        asl a
        clc
        adc cnt_x
        sta hx
        lda #6                  ; nibble 6 - x from the units end
        sec
        sbc cnt_sub
        lsr a
        tay
        lda cnt_snap,y
        bcc :+
        lsr a
        lsr a
        lsr a
        lsr a
:       and #$0F
        ora #'0'
        jmp bchar

msg_counter:
        STR "OPT-IN, THE LAST TEST: A FRAME COUNTER"
        STR "TO TIME THIS //C'S CLOCK AGAINST YOUR"
        STR "PHONE. H: START. PHOTOGRAPH THE"
        STR "COUNTER, WAIT AN HOUR OR MORE, THEN"
        STR "PHOTOGRAPH IT AGAIN: THE PHOTOS' OWN"
        STR "TIMES ARE THE CLOCK (PHONE TIME SET"
        STR "AUTOMATICALLY). THE DIGITS MOVE EVERY"
        STR "MINUTE. ESC STOPS IT."
        .byte 0
msg_cnt_hgr: STR "FRAMES SINCE H. ESC STOPS."
