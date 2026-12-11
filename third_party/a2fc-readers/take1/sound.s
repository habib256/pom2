; Speaker delay routines from A2FileCmd XL 1.0, src/take1/take1.s.
; Run on the private preview CPU so sound commands occupy their original time.
; The speaker read is silent. Workspace below the engine's $60..$ff zero page.
.export t1_sound_cycles, t1_sound_seed
fxp = $40
tcnt = $42
tpv = $43
scnt = $44
seed = $46
SPKR = $C030
t1_sound_seed = seed
t1_sound_cycles = sound
.code
tone:   ldy     tcnt                    ; (12 p + 11 cycles a toggle)
@t:     ldx     tpv                     ; 3
@s:     nop                             ; 12 p - 1
        nop
        bit     tcnt
        dex
        bne     @s
        lda     SPKR                    ; 4
        dey                             ; 2
        bne     @t                      ; 3
        rts

; A steps (0: 256) of 12 cycles.
steps:  tax
@s:     nop
        nop
        bit     tcnt
        dex
        bne     @s
        rts

SND_END = 0
SND_TONE = 1
SND_SIL = 2
SND_ROUGH = 3
SND_BURST = 4

sound:  asl
        tay
        lda     fxtab,y
        sta     fxp
        lda     fxtab+1,y
        sta     fxp+1
@step:  ldy     #0
        lda     (fxp),y
        beq     @done
        cmp     #SND_SIL
        bcc     @tone
        beq     @sil
        cmp     #SND_BURST
        beq     @burst
        iny                             ; rough: count toggles, random waits
        lda     (fxp),y
        sta     tcnt
        jsr     rough
        lda     #2
        bne     @next                   ; (always)
@tone:  iny
        lda     (fxp),y
        sta     tcnt
        iny
        lda     (fxp),y
        sta     tpv
        jsr     tone
        lda     #3
        bne     @next                   ; (always)
@sil:   iny
        lda     (fxp),y
        sta     scnt
        iny
        lda     (fxp),y
        sta     scnt+1
        jsr     silence
        lda     #3
        bne     @next                   ; (always)
@burst: jsr     rnd                     ; silence of 1-256 steps, half the
        jsr     steps                   ; time 512 more
        jsr     rnd
        lsr
        bcc     :+
        lda     #0
        jsr     steps
        lda     #0
        jsr     steps
:       jsr     rnd                     ; then 1-31 toggles (odd)
        and     #30
        ora     #1
        sta     tcnt
        jsr     rough
        lda     #1
@next:  clc
        adc     fxp
        sta     fxp
        bcc     @step
        inc     fxp+1
        bne     @step                   ; (always)
@done:  rts

; tcnt toggles, each after a random 1-256 steps.
rough:
@r:     jsr     rnd
        jsr     steps
        lda     SPKR
        dec     tcnt
        bne     @r
        rts

; scnt steps.
silence:
        lda     scnt
        beq     :+
        jsr     steps
:       ldy     scnt+1
        beq     @done
:       lda     #0
        jsr     steps
        dey
        bne     :-
@done:  rts

; A = a pseudo-random byte (a 16-bit Galois LFSR, never 0).
rnd:    lsr     seed+1
        ror     seed
        bcc     :+
        lda     seed+1
        eor     #$B4
        sta     seed+1
:       lda     seed
        rts

fxtab:  .word   fx0, fx1, fx2, fx3, fx4, fx5, fx6, fx7, fx8, fx9
        .word   fx10, fx11, fx12, fx13, fx14, fx15, fx16, fx17
.macro  TONE c, p
        .byte   SND_TONE, c, p
.endmacro
.macro  SIL n
        .byte   SND_SIL, <(n), >(n)
.endmacro
.macro  ROUGH c
        .byte   SND_ROUGH, c
.endmacro
fx0:    TONE 24, 8
        TONE 24, 6
        .byte   SND_END
fx1:    TONE 10, 11
        TONE 19, 15
        TONE 5, 23
        .byte   SND_END
fx2:    TONE 3, 21
        SIL 3457
        TONE 3, 24
        .byte   SND_END
fx3:    TONE 56, 112
        TONE 3, 21
        .byte   SND_END
fx4:    TONE 44, 136
        TONE 32, 168
        TONE 3, 21
        .byte   SND_END
fx5:    TONE 10, 10
        TONE 19, 14
        .byte   SND_BURST, SND_BURST
        SIL 1
        .byte   SND_BURST
        SIL 257
        ROUGH 6
        SIL 1
        ROUGH 5
        SIL 769
        ROUGH 4
        .byte   SND_END
fx6:    TONE 10, 11
        TONE 20, 15
        .byte   SND_BURST, SND_BURST, SND_BURST
        SIL 64
        ROUGH 10
        SIL 127
        ROUGH 9
        SIL 129
        ROUGH 8
        SIL 641
        ROUGH 7
        SIL 1665
        ROUGH 6
        SIL 129
        ROUGH 5
        SIL 1665
        ROUGH 3
        .byte   SND_END
fx7:    TONE 96, 32
        TONE 18, 33
        TONE 16, 36
        TONE 10, 41
        TONE 3, 160
        TONE 3, 208
        .byte   SND_END
fx8:    .repeat 10, i
        TONE 16, 192 - 16 * i - (i / 9) * 16
        .endrepeat
        .byte   SND_END
fx9:    .repeat 11, i
        TONE 16, 32 + 16 * i
        .endrepeat
        .byte   SND_END
fx10:    TONE 36, 168
        .byte   SND_END
fx11:    TONE 42, 152
        .byte   SND_END
fx12:    TONE 48, 136
        .byte   SND_END
fx13:    TONE 54, 128
        .byte   SND_END
fx14:    TONE 60, 112
        .byte   SND_END
fx15:    TONE 66, 100
        .byte   SND_END
fx16:    TONE 72, 90
        .byte   SND_END
fx17:    TONE 78, 84
        .byte   SND_END

