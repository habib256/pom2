.setcpu "6502"
.import _inflatemem
.importzp sp
.segment "CODE"
; The disk PROM returns through $0801 and uses $26-$41 and pages 2/3.
src=$06
dst=$08
hist=$0a
copy=$0c
text=$0e
slot=$2b
song=$2400
packed=$6000
via=$c400
kbd=$c000
.proc start
 sei
 cld
 lda #$60
 sta $0801
 lda $08f2
 sta track
 lda $08f3
 sta phase
 jsr $fe89
 jsr $fe93
 jsr $fb2f
 bit $c051
 bit $c054
 lda #0
 sta choice
 sta hascard
 sta $c00c
 ; Read back two DDR settings before relying on timer 1 in slot 4.
 ldx #$55
 stx via+3
 cpx via+3
 bne @absent
 ldx #$aa
 stx via+3
 cpx via+3
 bne @absent
 lda #1
 sta hascard
 lda #$ff
 sta via+$83
 sta via+3
 lda #7
 sta via+$82
 sta via+2
 lda #4
 sta via+$80
 sta via
 jsr silence
@absent:
.endproc
menu:
 jsr $fc58
 jsr headline
 ldx #<selectmsg
 ldy #>selectmsg
 lda #4
 jsr draw
 ldy #31
 lda choice
 lsr
 lsr
 lsr
 clc
 adc #$b1
 sta ($28),y
 iny
 lda #$af
 sta ($28),y
 iny
 lda #$b5
 sta ($28),y
 lda choice
 and #$f8
 sta item
 lda #6
 sta row
@titles:
 lda row
 jsr line
 ldx item
 lda titlelo,x
 sta text
 lda titlehi,x
 sta text+1
 lda #$80
 cpx choice
 bne :+
 lda #0
: sta ink
 jsr string
 inc item
 inc row
 inc row
 lda item
 and #7
 bne @titles
 lda #$80
 sta ink
 ldx #<menukeys
 ldy #>menukeys
 lda #23
 jsr draw
menu_key:
 lda kbd
 bpl menu_key
 bit $c010
 and #$7f
 cmp #27
 bne :+
 jmp menu
: cmp #13
 beq loading
 cmp #$0b
 beq up
 cmp #'k'
 beq up
 cmp #'K'
 beq up
 cmp #$0a
 beq down
 cmp #'j'
 beq down
 cmp #'J'
 beq down
 cmp #$08
 beq prevpage
 cmp #$15
 bne menu_key
 lda #8
 bne move
prevpage: lda #32
 bne move
up: lda #39
 bne move
down: lda #1
move: clc
 adc choice
 cmp #40
 bcc :+
 sbc #40
: sta choice
 jmp menu
loading:
 lda hascard
 bne @ready
 ldx #<nocard
 ldy #>nocard
 lda #4
 jsr draw
 jmp menu_key
@ready:
 jsr screen
 ldx #<loadmsg
 ldy #>loadmsg
 lda #10
 jsr draw
 jsr load_song
 bcc :+
 jmp menu
:
 lda #$00
 sta sp
 lda #$24
 sta sp+1
 ; fastcall inflatemem(dest, src), software stack holds dest
 ldy #0
 lda #0
 sta sp
 dec sp+1
 sta (sp),y
 iny
 lda #>song
 sta (sp),y
 ldx choice
 lda offsets,x
 ldx #>packed
 jsr _inflatemem
 jsr screen
 ldx #<controls
 ldy #>controls
 lda #22
 jsr draw
 ldx #<meters
 ldy #>meters
 lda #10
 jsr draw
 ldx #13
 ldy #28
@init:
 lda song,y
 sta streamlo,x
 iny
 lda song,y
 clc
 adc #>song
 sta streamhi,x
 dey
 dey
 dey
 lda #0
 sta leftlo,x
 sta lefthi,x
 sta values,x
 dex
 bpl @init
 lda #0
 sta pos
 sta poshi
 sta paused
 sta frame
 sta secs
 sta mins
 sta channel
 lda song
 sta remain
 lda song+1
 sta remain+1
 lda #$40
 sta via+11
 lda #<$4fe6
 sta via+4
 lda #>$4fe6
 sta via+5
 jsr status
waitframe:
 lda kbd
 bpl @timer
 bit $c010
 and #$7f
 cmp #27
 beq back
 cmp #' '
 bne @timer
 lda paused
 eor #1
 sta paused
 beq @restore
 jsr silence
 jsr animate
 jmp @changed
@restore:
 ldx #10
: lda values,x
 jsr writeay
 dex
 cpx #7
 bne :-
@changed:
 jsr status
@timer:
 lda via+13
 and #$40
 beq waitframe
 bit via+4
 lda paused
 bne waitframe
 lda remain
 ora remain+1
 beq back
 jsr advance
 inc frame
 lda frame
 cmp #50
 bne :+
 lda #0
 sta frame
 inc secs
 lda secs
 cmp #60
 bne :+
 lda #0
 sta secs
 inc mins
: jsr animate
 lda remain
 bne :+
 dec remain+1
: dec remain
 jmp waitframe
back:
 jsr silence
 jmp menu

; Expand one value from each AY register stream into its own 1 KiB history.
advance:
 ldx #0
regloop:
 lda streamlo,x
 sta src
 lda streamhi,x
 sta src+1
 lda leftlo,x
 ora lefthi,x
 bne hasrun
 jsr get
 bmi match
 clc
 adc #1
 sta leftlo,x
 lda #0
 sta mode,x
 beq hasrun
match:
 sta mode,x
 and #3
 sta disthi,x
 jsr get
 sta distlo,x
 lda mode,x
 and #$7c
 lsr
 lsr
 cmp #31
 beq longrun
 adc #3
 sta leftlo,x
 bne hasrun
longrun:
 jsr get
 sta leftlo,x
 jsr get
 sta lefthi,x
hasrun:
 txa
 asl
 asl
 ora #$80
 sta hist+1
 ora poshi
 sta dst+1
 lda pos
 sta dst
 lda mode,x
 bpl literal
 ; position - (stored distance + 1)
 lda pos
 clc
 sbc distlo,x
 sta copy
 lda poshi
 sbc disthi,x
 and #3
 ora hist+1
 sta copy+1
 ldy #0
 lda (copy),y
 jmp save
literal:
 jsr get
save:
 ldy #0
 sta (dst),y
 sta values,x
 cpx #13
 bne store
 cmp #$ff
 beq skip
store:
 jsr writeay
skip:
 lda src
 sta streamlo,x
 lda src+1
 sta streamhi,x
 lda leftlo,x
 bne :+
 dec lefthi,x
: dec leftlo,x
 inx
 cpx #14
 beq :+
 jmp regloop
: inc pos
 bne :+
 inc poshi
 lda poshi
 and #3
 sta poshi
: rts
get:
 ldy #0
 lda (src),y
 inc src
 bne :+
 inc src+1
: ora #0
 rts
writeay:
 stx via+$81
 stx via+1
 ldy #7
 sty via+$80
 sty via
 ldy #4
 sty via+$80
 sty via
 sta via+$81
 sta via+1
 ldy #6
 sty via+$80
 sty via
 ldy #4
 sty via+$80
 sty via
 rts
silence:
 ldx #10
 lda #0
: jsr writeay
 dex
 cpx #7
 bne :-
 rts

load_song:
 ldx slot
 lda $c089,x
 ldx choice
 lda tracks,x
 sta target
 lda sectors,x
 sta idx
 lda pages,x
 sta count
 lda #>packed
 sta page
read_next:
 lda kbd
 cmp #$9b
 bne :+
 bit $c010
 ldx slot
 lda $c088,x
 sec
 rts
:
 lda track
 cmp target
 beq ontrack
 lda #1
 bcc :+
 lda #$ff
: sta direction
 ldy #2
@step:
 lda phase
 asl
 ora slot
 tax
 lda $c080,x
 lda phase
 clc
 adc direction
 and #3
 sta phase
 asl
 ora slot
 tax
 lda $c081,x
 lda #$56
 jsr $fca8
 dey
 bne @step
 lda track
 clc
 adc direction
 sta track
 jmp read_next
ontrack:
 lda track
 sta $41
 ldx idx
 lda $08e0,x
 sta $3d
 clc
 adc #1
 sta $0800
 lda #0
 sta $26
 lda page
 sta $27
 ldx slot
 txa
 lsr
 lsr
 lsr
 lsr
 ora #$c0
 sta diskrom+2
diskrom: jsr $c65c
 inc page
 inc idx
 lda idx
 and #15
 sta idx
 bne :+
 inc target
: dec count
 beq :+
 jmp read_next
:
 ldx slot
 lda $c088,x
 clc
 rts

screen:
 jsr $fc58
 jsr headline
 ldx choice
 lda titlehi,x
 tay
 lda titlelo,x
 tax
 lda #6
 jmp draw
headline:
 ldx #<brand
 ldy #>brand
 lda #1
 jsr draw
 ldy #39
@band:
 lda ($28),y
 and #$3f
 sta ($28),y
 dey
 bpl @band
 ldx #<subtitle
 ldy #>subtitle
 lda #2
 jmp draw
status:
 ldx #<playing
 ldy #>playing
 lda paused
 beq :+
 ldx #<pausemsg
 ldy #>pausemsg
: lda #8
 jmp draw
line:
 jsr $fbc1
 ; BASCALC uses A for the row and puts its address at $28/29
 rts
draw:
 stx text
 sty text+1
 jsr line
 lda #$80
 sta ink
string:
 ldy #0
@next:
 lda (text),y
 beq @done
 and #$3f
 ldx ink
 beq @char
 lda (text),y
 ora #$80
@char:
 sta ($28),y
 iny
 bne @next
@done: rts
animate:
 ; Three AY level meters. R8-R10 bit 4 selects the hardware envelope.
 ldx #0
@channel:
 txa
 asl
 clc
 adc #12
 jsr line
 ldx channel
 txa
 clc
 adc #$c1
 ldy #1
 sta ($28),y
 lda paused
 bne @silent
 lda values+8,x
 and #31
 cmp #16
 bcc :+
 lda #16
: jmp @level
@silent:
 lda #0
@level:
 sta level
 ldy #4
@bar:
 lda #$ae
 ldx level
 beq :+
 lda #$20
 dec level
: sta ($28),y
 iny
 cpy #20
 bne @bar
 inc channel
 ldx channel
 cpx #3
 bne @channel
 lda #0
 sta channel
 lda #18
 jsr line
 ldy #1
 lda mins
 jsr digits
 lda #$ba
 sta ($28),y
 iny
 lda secs
 jsr digits
 lda frame
 lsr
 lsr
 and #3
 tax
 lda spinner,x
 ldy #9
 sta ($28),y
 rts
digits:
 ldx #$b0
: cmp #10
 bcc :+
 sbc #10
 inx
 bne :-
: pha
 txa
 sta ($28),y
 iny
 pla
 ora #$b0
 sta ($28),y
 iny
 rts
brand: .asciiz "ATARIST COLLECTION FOR APPLE II"
subtitle: .asciiz "MOCKINBOARD  /  40 TITRES"
nocard: .asciiz "MOCKINGBOARD ABSENTE EN SLOT 4"
selectmsg: .asciiz "CHOISISSEZ UN MORCEAU"
menukeys: .asciiz "J/K TITRE   <-/-> PAGE   ENTREE JOUER"
controls: .asciiz "ESPACE PAUSE / REPRISE    ESC MENU"
playing: .asciiz "> LECTURE"
pausemsg: .asciiz "= PAUSE  "
loadmsg: .asciiz "CHARGEMENT ET DECOMPRESSION..."
meters: .asciiz "MIXEUR AY-3-8910     SLOT 4"
spinner: .byte $fc,$af,$ad,$dc
.include "catalog.inc"
.segment "BSS"
streamlo: .res 14
streamhi: .res 14
leftlo: .res 14
lefthi: .res 14
mode: .res 14
distlo: .res 14
disthi: .res 14
values: .res 14
hascard: .res 1
choice: .res 1
row: .res 1
item: .res 1
ink: .res 1
target: .res 1
track: .res 1
phase: .res 1
direction: .res 1
idx: .res 1
count: .res 1
page: .res 1
pos: .res 1
poshi: .res 1
paused: .res 1
remain: .res 2
frame: .res 1
secs: .res 1
mins: .res 1
channel: .res 1
level: .res 1
