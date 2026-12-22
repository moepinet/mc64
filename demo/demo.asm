; demo.asm - the built-in demo of moepC64. It sits where the KERNAL normally is
; ($E000-$FFFF) and needs none of the C64's ROMs: own code, characters and music.
;
; Title: raster bars behind the name, eight sprites, a scroller, a line to type in.
; Game: catch the stars, avoid the rocks. Joystick in port 2 or W A S D.
; Everything runs in the raster interrupt; "make demo" builds core/demo_rom.c.

scr     = $0400
colr    = $d800
shapes  = $2000         ; sprites are copied here, the VIC cannot see this ROM

; zero page
mode    = $02           ; 0 title, 1 game, 2 game over
phase   = $03           ; which raster interrupt comes next
ticks   = $04
xscr    = $05           ; scroller: fine position
barofs  = $06
seed    = $07
raw     = $08           ; joystick, 1 = pressed
oldraw  = $09
joy     = $0a           ; joystick or W A S D
newkey  = $0b           ; screen code of a key just pressed, 0 = none
colmask = $0c
tmp     = $0d
tmp2    = $0e
tpos    = $0f           ; length of the typed text
ptr     = $10
dst     = $12
cptr    = $14
scp     = $16           ; scroller: next character
msb     = $18
score   = $19           ; BCD, without the last 0
hiscore = $1b
lives   = $1d
level   = $1e
flash   = $1f
keys    = $20           ; key matrix, 8 columns
sx      = $28           ; sprites: x / 2 (0 = left edge of the screen), y
sy      = $30
spd     = $38
mtimer  = $40           ; music
mstep   = $41
ltimer  = $42
lptr    = $43
bar     = $45
sfxt    = $46           ; sound effect on voice 3: frames left
sfxf    = $47
arp     = $48
sfxd    = $49           ; step of the effect's pitch per frame

RET     = $fe           ; key codes beside the screen codes
DEL     = $fd
TYPED   = scr+21*40+15
TYPEMAX = 16
TEMPO   = 7             ; frames per sixteenth

        * = $e000
reset:  sei
        cld
        ldx #$ff
        txs
        lda #$37
        sta $01
        lda #$2f
        sta $00
        lda #0
        ldx #2
r1:     sta $00,x
        inx
        bne r1
        lda #$7f        ; no timer interrupts
        sta $dc0d
        sta $dd0d
        lda $dc0d
        lda $dd0d
        lda #$ff        ; keyboard: columns out, rows in
        sta $dc02
        lda #0
        sta $dc03
        lda #$3f        ; VIC bank 0
        sta $dd02
        lda #$07
        sta $dd00
        ldx #0
r2:     lda sprites,x
        sta shapes,x
        inx
        bne r2
        ldx #63
r3:     lda sprites+256,x
        sta shapes+256,x
        dex
        bpl r3
        lda #$2d
        sta seed
        jsr minit
        jsr title
        lda #72
        sta $d012
        lda #1
        sta $d019
        sta $d01a
        cli
idle:   jmp idle

nmi:    rti

; ---------- raster interrupts: 72 bars, 241 scroller, 251 the rest ----------

irq:    pha
        txa
        pha
        tya
        pha
        lda #1
        sta $d019
        lda phase
        beq ph0
        cmp #1
        beq ph1
        lda #$08
        sta $d016
        lda #0
        sta phase
        lda #72
        sta $d012
        jsr frame
        jmp irqend
ph0:    lda mode
        bne ph0b
        jsr bars
ph0b:   lda #1
        sta phase
        lda #241
        sta $d012
        jmp irqend
ph1:    lda mode
        bne ph1b
        lda xscr        ; 38 columns and shifted
        sta $d016
ph1b:   lda #2
        sta phase
        lda #251
        sta $d012
irqend: pla
        tay
        pla
        tax
        pla
        rti

; A new color every second line, never on a badline (those are odd here)
bars:   ldx barofs
        ldy #76
bars1:  lda bartab,x
bars2:  cpy $d012
        bne bars2
        sta $d021
        inx
        iny
        iny
        cpy #114
        bne bars1
        lda #0
bars3:  cpy $d012
        bne bars3
        sta $d021
        rts

frame:  inc ticks
        jsr music
        jsr input
        lda mode
        beq ftitle
        cmp #1
        beq fgame
        jmp over
fgame:  jmp game

; ---------- title ----------

title:  jsr clear
        sta mode        ; A = 0
        sta tpos
        sta $d015
        sta $d017
        sta $d01b
        sta $d01c
        sta $d01d
        lda #<message
        sta scp
        lda #>message
        sta scp+1
        ldx #0          ; name: letters are holes in black blocks
        ldy #0
ti1:    lda logo,x
        sta tmp
        lda #8
        sta tmp2
ti2:    lda #0
        sta colr+3*40,y
        lda #$20
        asl tmp
        bcs ti3
        lda #$a0
ti3:    sta scr+3*40,y
        iny
        dec tmp2
        bne ti2
        inx
        cpx #25
        bne ti1
        lda #<t_title
        ldy #>t_title
        jsr print
        ldx #39         ; scroller line
        lda #3
ti4:    sta colr+24*40,x
        dex
        bpl ti4
        ldx #7
ti5:    lda #shapes/64
        sta scr+$3f8,x
        lda ballcol,x
        sta $d027,x
        dex
        bpl ti5
        jsr balls
        lda #$ff
        sta $d015
        rts

ftitle: jsr balls
        jsr scroll
        lda ticks
        lsr a
        bcc ft1
        inc barofs
        lda barofs
        and #15
        sta barofs
ft1:    lda ticks       ; "press fire" in changing colors
        lsr a
        lsr a
        and #15
        tax
        lda bartab,x
        bne ft2
        lda #6
ft2:    ldx #39
ft3:    sta colr+17*40,x
        dex
        bpl ft3
        ldx tpos        ; typed text with a cursor
        lda newkey
        beq ft5
        cmp #RET
        beq start
        cmp #DEL
        bne ft4
        cpx #0
        beq ft5
        lda #$20
        sta TYPED,x
        dec tpos
        jmp ft5
ft4:    cpx #TYPEMAX
        bcs ft5
        sta TYPED,x
        inc tpos
ft5:    ldx tpos
        lda ticks
        and #16
        beq ft6
        lda #$80
ft6:    ora #$20
        sta TYPED,x
        lda oldraw
        eor #$ff
        and raw
        and #16
        bne start
        rts
start:  jmp newgame

balls:  ldx #7
ba1:    txa
        asl a
        asl a
        asl a
        asl a
        clc
        adc ticks
        tay
        lda sine,y      ; 0..40
        clc
        adc #128
        sta sy,x
        txa
        asl a
        asl a
        asl a
        asl a
        sta tmp
        lda ticks
        lsr a
        clc
        adc tmp
        tay
        lda sine,y
        lsr a
        clc
        adc ballx,x
        sta sx,x
        dex
        bpl ba1

; sx, sy into the VIC (x is a 9 bit number)
sprput: lda #0
        sta msb
        ldx #7
sp1:    txa
        asl a
        tay
        lda sy,x
        sta $d001,y
        lda #0
        sta tmp
        lda sx,x
        asl a
        rol tmp
        clc
        adc #24
        sta $d000,y
        bcc sp2
        inc tmp
sp2:    lsr tmp
        rol msb
        dex
        bpl sp1
        lda msb
        sta $d010
        rts

scroll: lda xscr
        sec
        sbc #2
        bcs sc4
        ldx #0
sc1:    lda scr+24*40+1,x
        sta scr+24*40,x
        inx
        cpx #39
        bne sc1
        ldy #0
        lda (scp),y
        cmp #$ff
        bne sc2
        lda #<message
        sta scp
        lda #>message
        sta scp+1
        lda (scp),y
sc2:    sta scr+24*40+39
        inc scp
        bne sc3
        inc scp+1
sc3:    lda #6
sc4:    sta xscr
        rts

; ---------- game ----------

newgame: jsr clear
        lda #1
        sta mode
        lda #0
        sta score
        sta score+1
        sta level
        lda #3
        sta lives
        ldx #60         ; stars in the background
ng1:    jsr random
        sta tmp
        jsr random
        and #3
        clc
        adc #>scr
        sta dst+1
        sta cptr+1
        lda cptr+1
        clc
        adc #>(colr-scr)
        sta cptr+1
        lda tmp
        sta dst
        sta cptr
        lda dst+1       ; not into the sprite pointers and the first four lines
        cmp #>(scr+$300)
        bne ng2
        lda dst
        cmp #$c0
        bcs ng4
ng2:    lda dst+1
        cmp #>scr
        bne ng3
        lda dst
        cmp #160
        bcc ng4
ng3:    ldy #0
        lda #$40
        sta (dst),y
        lda ngcol,x
        sta (cptr),y
ng4:    dex
        bne ng1
        lda #<t_game
        ldy #>t_game
        jsr print
        lda #72
        sta sx
        lda #215
        sta sy
        ldx #7
ng5:    lda gshape,x
        sta scr+$3f8,x
        lda gcolor,x
        sta $d027,x
        cpx #0
        beq ng6
        jsr spawn
        txa             ; spread them over the height at first
        asl a
        asl a
        asl a
        asl a
        clc
        adc sy,x
        sec
        sbc #16
        sta sy,x
ng6:    dex
        bpl ng5
        jsr sprput
        lda #$ff
        sta $d015
        jmp status

game:   lda flash
        beq ga1
        dec flash
        bne ga1
        lda #0
        sta $d020
ga1:    ldy #2          ; fire = faster
        lda joy
        and #16
        beq ga2
        ldy #4
ga2:    sty tmp
        lda joy
        and #4
        beq ga3
        lda sx
        sec
        sbc tmp
        bcs ga2b
        lda #0
ga2b:   sta sx
ga3:    lda joy
        and #8
        beq ga4
        lda sx
        clc
        adc tmp
        cmp #148
        bcc ga3b
        lda #148
ga3b:   sta sx
ga4:    lda joy
        and #1
        beq ga5
        lda sy
        sec
        sbc tmp
        cmp #130
        bcs ga4b
        lda #130
ga4b:   sta sy
ga5:    lda joy
        and #2
        beq ga6
        lda sy
        clc
        adc tmp
        cmp #229
        bcc ga5b
        lda #229
ga5b:   sta sy
ga6:    ldx #7          ; things fall
ga7:    lda sy,x
        clc
        adc spd,x
        sta sy,x
        cmp #250
        bcs ga10
        sec             ; distance to the ship
        sbc sy
        bcs ga8
        eor #$ff
        adc #1
ga8:    cmp #15
        bcs ga11
        lda sx,x
        sec
        sbc sx
        bcs ga9
        eor #$ff
        adc #1
ga9:    cmp #9
        bcs ga11
        cpx #6
        bcs rock
        jsr catch
ga10:   jsr spawn
ga11:   dex
        bne ga7
        lda ticks       ; stars and flame flicker
        lsr a
        lsr a
        and #1
        clc
        adc #shapes/64+1
        sta scr+$3f8
        jmp sprput

rock:   lda #$81        ; noise
        jsr sfx
        lda #2
        sta $d020
        lda #10
        sta flash
        jsr spawn
        dec lives
        beq gameover
        jsr status
        jmp ga11

catch:  sed
        lda score
        clc
        adc #1
        sta score
        lda score+1
        adc #0
        sta score+1
        cld
        lda score       ; every ten stars a bit faster
        and #15
        bne ca1
        lda level
        cmp #4
        bcs ca1
        inc level
ca1:    lda #$11        ; triangle
        jsr sfx
        jmp status

gameover: lda #2
        sta mode
        lda #0
        sta $d015
        sta $d020
        sta flash
        lda score+1
        cmp hiscore+1
        bcc go2
        bne go1
        lda score
        cmp hiscore
        bcc go2
go1:    lda score
        sta hiscore
        lda score+1
        sta hiscore+1
go2:    jsr status
        lda #<t_over
        ldy #>t_over
        jmp print

over:   lda newkey
        cmp #RET
        beq ov1
        lda oldraw
        eor #$ff
        and raw
        and #16
        bne ov1
        rts
ov1:    jmp title

; thing X back to the top: random column and speed
spawn:  jsr random
        and #127
        clc
        adc #10
        sta sx,x
        jsr random
        and #15
        clc
        adc #16
        sta sy,x
        jsr random
        and #1
        sec
        adc level
        sta spd,x
        rts

random: lda seed
        asl a
        bcc rn1
        eor #$1d
rn1:    sta seed
        eor ticks
        rts

status: ldy #6
        lda score+1
        jsr bcd
        lda score
        jsr bcd
        ldy #18
        lda hiscore+1
        jsr bcd
        lda hiscore
        jsr bcd
        lda lives
        ora #$30
        sta scr+41+37
        rts
bcd:    pha
        lsr a
        lsr a
        lsr a
        lsr a
        ora #$30
        sta scr+41,y
        iny
        pla
        and #15
        ora #$30
        sta scr+41,y
        iny
        rts

; ---------- screen ----------

clear:  lda #$1b
        sta $d011
        lda #$14
        sta $d018
        lda #$08
        sta $d016
        lda #0
        sta $d020
        sta $d021
        tax
cl1:    lda #$20
        sta scr,x
        sta scr+$100,x
        sta scr+$200,x
        sta scr+$2e8,x
        lda #1
        sta colr,x
        sta colr+$100,x
        sta colr+$200,x
        sta colr+$2e8,x
        inx
        bne cl1
        txa
        rts

; list at A/Y: address, color, text, $ff ... ending with a zero word
print:  sta ptr
        sty ptr+1
pr1:    jsr next
        sta dst
        sta cptr
        jsr next
        beq pr5
        sta dst+1
        clc
        adc #>(colr-scr)
        sta cptr+1
        jsr next
        sta tmp
pr2:    jsr next
        cmp #$ff
        beq pr1
        sta (dst),y
        lda tmp
        sta (cptr),y
        inc dst
        inc cptr
        bne pr2
        inc dst+1
        inc cptr+1
        bne pr2
pr5:    rts
next:   ldy #0
        lda (ptr),y
        inc ptr
        bne nx1
        inc ptr+1
nx1:    tax
        rts

; ---------- keyboard and joystick ----------

input:  lda raw
        sta oldraw
        lda #0
        sta newkey
        lda #$ff
        sta $dc00
        lda $dc00
        eor #$ff
        and #$1f
        sta raw
        sta joy
        bne in6         ; the joystick shares lines with the keys
        lda #$fe
        sta colmask
        ldx #0
in1:    lda colmask
        sta $dc00
        lda $dc01
        eor #$ff
        sta tmp
        lda keys,x
        eor #$ff
        and tmp         ; pressed now, not before
        beq in4
        ldy #0
in2:    lsr a
        bcs in3
        iny
        bne in2
in3:    sty tmp2
        txa
        asl a
        asl a
        asl a
        ora tmp2
        tay
        lda keymap,y
        beq in4
        sta newkey
in4:    lda tmp
        sta keys,x
        sec
        rol colmask
        inx
        cpx #8
        bne in1
        lda #$ff
        sta $dc00
        ldx #4          ; W A S D and space as a joystick
in5:    ldy wasdcol,x
        lda keys,y
        and wasdrow,x
        beq in5b
        lda wasdjoy,x
        ora joy
        sta joy
in5b:   dex
        bpl in5
in6:    rts

; ---------- music: bass, broken chords, melody ----------

minit:  ldx #24
mi1:    lda sidinit,x
        sta $d400,x
        dex
        bpl mi1
        lda #<melody
        sta lptr
        lda #>melody
        sta lptr+1
        lda #1
        sta ltimer
        rts

music:  lda ticks       ; pulse width moves slowly
        sta $d402
        eor #$ff
        sta $d410
        lda ticks
        asl a
        sta $d409
        dec mtimer
        bpl mu5
        lda #TEMPO-1
        sta mtimer
        lda mstep
        lsr a
        lsr a
        lsr a
        lsr a
        sta bar
        lda mstep
        lsr a
        bcs mu2
        and #7          ; bass on every eighth
        tax
        ldy bar
        lda root,y
        clc
        adc basspat,x
        tay
        lda #$40
        sta $d404
        lda freqlo,y
        sta $d400
        lda freqhi,y
        sta $d401
        lda #$41
        sta $d404
mu2:    lda mstep
        and #3
        bne mu3
        lda #$40        ; chord starts again on every beat
        sta $d40b
        lda #$41
        sta $d40b
mu3:    dec ltimer
        bne mu4
        jsr lead
mu4:    lda mstep
        clc
        adc #1
        and #127
        sta mstep
mu5:    lda ticks       ; chord: another note every other frame
        lsr a
        bcs mu7
        ldx arp
        inx
        cpx #3
        bcc mu6
        ldx #0
mu6:    stx arp
        lda bar
        clc
        adc arpofs,x
        tay
        lda chord,y
        tay
        lda freqlo,y
        sta $d407
        lda freqhi,y
        sta $d408
mu7:    lda sfxt
        beq mu9
        dec sfxt
        bne mu8
        lda #$10
        sta $d412
        rts
mu8:    lda sfxf        ; stars go up, rocks go down
        clc
        adc sfxd
        sta sfxf
        sta $d40f
mu9:    rts

lead:   ldy #0
        lda (lptr),y
        bne le1
        lda #<melody
        sta lptr
        lda #>melody
        sta lptr+1
        lda (lptr),y
le1:    sta ltimer
        iny
        lda (lptr),y
        tay
        lda lptr
        clc
        adc #2
        sta lptr
        bcc le2
        inc lptr+1
le2:    lda sfxt
        bne le3
        lda #$40
        sta $d412
        cpy #0
        beq le3
        lda freqlo,y
        sta $d40e
        lda freqhi,y
        sta $d40f
        lda #$41
        sta $d412
le3:    rts

; effect with waveform A on voice 3 (X stays)
sfx:    pha
        lda #$08
        sta $d412
        pla
        sta $d412
        cmp #$81
        beq sf1
        lda #28
        sta sfxf
        lda #6
        sta sfxd
        lda #9
        sta sfxt
        rts
sf1:    lda #40
        sta sfxf
        lda #$fe
        sta sfxd
        lda #18
        sta sfxt
        rts

; ---------- data ----------

logo:   .bits ..X...X..XX..XXXX.XXX...XXX..XXX.X..X...
        .bits ..XX.XX.X..X.X....X..X.X....X....X..X...
        .bits ..X.X.X.X..X.XXX..XXX..X....XXX..XXXX...
        .bits ..X...X.X..X.X....X....X....X..X....X...
        .bits ..X...X..XX..XXXX.X.....XXX..XX.....X...

bartab: .byte 14,14,14,3,3,13,13,1,1,13,13,3,3,14,14,4
        .byte 14,14,14,3,3,13,13,1,1,13,13,3,3,14,14,4
        .byte 14,14,14

ballcol: .byte 14,3,13,7,10,4,5,1
ballx:  .byte 0,16,32,48,64,80,96,112
sine:   .list [round(20 + 20 * sin(i * pi / 64)) for i in range(256)]

gshape: .byte shapes/64+1, shapes/64+3, shapes/64+3, shapes/64+3
        .byte shapes/64+3, shapes/64+3, shapes/64+4, shapes/64+4
gcolor: .byte 14,7,7,13,7,3,8,2
ngcol:  .list [[11, 12, 15, 6][i * 7 % 4] for i in range(61)]

t_title: .word scr+9*40+3
        .byte 14
        .text "BUILT-IN DEMO, NO ROM FILES NEEDED"
        .byte $ff
        .word scr+17*40+6
        .byte 1
        .text "PRESS FIRE OR RETURN TO PLAY"
        .byte $ff
        .word scr+19*40+6
        .byte 15
        .text "MOVE: JOYSTICK OR W, A, S, D"
        .byte $ff
        .word scr+21*40+4
        .byte 12
        .text "TYPE HERE:"
        .byte $ff
        .word 0

t_game: .word scr+41
        .byte 14
        .text "SCORE     0  HIGH     0        SHIPS"
        .byte $ff
        .word scr+3*40+4
        .byte 12
        .text "CATCH THE STARS, AVOID THE ROCKS"
        .byte $ff
        .word 0

t_over: .word scr+10*40+15
        .byte 7
        .text "GAME OVER"
        .byte $ff
        .word scr+13*40+10
        .byte 1
        .text "PRESS FIRE OR RETURN"
        .byte $ff
        .word 0

message: .text "      WELCOME TO MOEPC64!   THIS LITTLE DEMO IS PART OF THE APP. "
        .text "ITS CODE, CHARACTERS AND MUSIC WERE WRITTEN FOR IT, SO IT RUNS WITHOUT ANY "
        .text "ROM FILES.   YOU SEE RASTER BARS, EIGHT SPRITES AND A SMOOTH SCROLLER, YOU "
        .text "HEAR THE THREE VOICES OF THE SOUND CHIP.   WITH YOUR OWN ROM FILES THE APP "
        .text "BECOMES A FULL COMPUTER: PROGRAMS, DISKS, TAPES, SAVE GAMES ...   HAVE FUN!"
        .text "            "
        .byte $ff

; screen codes in the order of the key matrix (column * 8 + row)
keymap: .byte DEL,RET,0,0,0,0,0,0
        .text "3WA4ZSE"
        .byte 0
        .text "5RD6CFTX"
        .text "7YG8BHUV"
        .text "9IJ0MKON"
        .text "+PL-.:@,"
        .byte 0
        .text "*;"
        .byte 0,0
        .text "="
        .byte 0
        .text "/1"
        .byte 0,0
        .text "2 "
        .byte 0
        .text "Q"
        .byte 0

wasdcol: .byte 1,1,1,2,7
wasdrow: .byte 2,4,32,4,16
wasdjoy: .byte 1,4,2,8,16

; SID after power on: pulse, pulse, pulse; volume 15
sidinit: .byte 0,0,0,8,$40,$09,$58
        .byte 0,0,0,4,$40,$08,$46
        .byte 0,0,0,6,$40,$0a,$89
        .byte 0,0,0,15

root:   .byte 33,29,36,31,33,29,31,33
basspat: .byte 0,0,12,0,0,12,0,12
arpofs: .byte 0,8,16
chord:  .byte 45,45,43,43,45,45,43,45
        .byte 48,48,48,47,48,48,47,48
        .byte 52,53,52,50,52,53,50,52

; length in sixteenths, note (0 = rest); 0 = start again
melody: .byte 4,64, 2,60, 2,62, 4,64, 4,69
        .byte 2,67, 2,65, 4,64, 4,65, 4,60
        .byte 4,64, 4,67, 2,64, 2,62, 4,60
        .byte 6,62, 2,59, 4,55, 4,59
        .byte 4,60, 4,64, 6,69, 2,67
        .byte 4,65, 4,69, 2,67, 2,65, 4,64
        .byte 4,62, 4,67, 2,65, 2,64, 4,62
        .byte 12,57, 4,0
        .byte 0

; note 0 = C0, 57 = A4 (440 Hz), PAL clock
freqlo: .list [round(440 * 2 ** ((n - 57) / 12) * 16777216 / 985248) & 255 for n in range(94)]
freqhi: .list [round(440 * 2 ** ((n - 57) / 12) * 16777216 / 985248) >> 8 for n in range(94)]

; ball, ship, ship with a longer flame, star, rock
sprites:
        .bits ........................
        .bits .........XXXXXX.........
        .bits .......XXXXXXXXXX.......
        .bits ......XXXXXXXXXXXX......
        .bits .....XXX..XXXXXXXXX.....
        .bits ....XXX....XXXXXXXXX....
        .bits ....XX....XXXXXXXXXX....
        .bits ...XXX...XXXXXXXXXXXX...
        .bits ...XXXX.XXXXXXXXXXXXX...
        .bits ...XXXXXXXXXXXXXXXXXX...
        .bits ...XXXXXXXXXXXXXXXXXX...
        .bits ...XXXXXXXXXXXXXXXXXX...
        .bits ...XXXXXXXXXXXXXXXXXX...
        .bits ....XXXXXXXXXXXXXXXX....
        .bits ....XXXXXXXXXXXXXXXX....
        .bits .....XXXXXXXXXXXXXX.....
        .bits ......XXXXXXXXXXXX......
        .bits .......XXXXXXXXXX.......
        .bits .........XXXXXX.........
        .bits ........................
        .bits ........................
        .byte 0
        .bits ...........XX...........
        .bits ...........XX...........
        .bits ..........XXXX..........
        .bits ..........XXXX..........
        .bits .........XXXXXX.........
        .bits .........XX..XX.........
        .bits .........XX..XX.........
        .bits ........XXX..XXX........
        .bits ........XXXXXXXX........
        .bits ..X.....XXXXXXXX.....X..
        .bits ..X....XXXXXXXXXX....X..
        .bits ..XX..XXXXXXXXXXXX..XX..
        .bits ..XXXXXXXXXXXXXXXXXXXX..
        .bits ..XXXXXXXXXXXXXXXXXXXX..
        .bits ..XXX.XXXXXXXXXXXX.XXX..
        .bits ..XX...XXXXXXXXXX...XX..
        .bits ..X......XX..XX......X..
        .bits .........XX..XX.........
        .bits ..........X..X..........
        .bits ........................
        .bits ........................
        .byte 0
        .bits ...........XX...........
        .bits ...........XX...........
        .bits ..........XXXX..........
        .bits ..........XXXX..........
        .bits .........XXXXXX.........
        .bits .........XX..XX.........
        .bits .........XX..XX.........
        .bits ........XXX..XXX........
        .bits ........XXXXXXXX........
        .bits ..X.....XXXXXXXX.....X..
        .bits ..X....XXXXXXXXXX....X..
        .bits ..XX..XXXXXXXXXXXX..XX..
        .bits ..XXXXXXXXXXXXXXXXXXXX..
        .bits ..XXXXXXXXXXXXXXXXXXXX..
        .bits ..XXX.XXXXXXXXXXXX.XXX..
        .bits ..XX...XXXXXXXXXX...XX..
        .bits ..X......XX..XX......X..
        .bits .........XX..XX.........
        .bits .........XX..XX.........
        .bits ..........X..X..........
        .bits ..........X..X..........
        .byte 0
        .bits ........................
        .bits ...........XX...........
        .bits ...........XX...........
        .bits ..........XXXX..........
        .bits ..........XXXX..........
        .bits .........XXXXXX.........
        .bits ..XXXXXXXXXXXXXXXXXXXX..
        .bits ...XXXXXXXXXXXXXXXXXX...
        .bits .....XXXXXXXXXXXXXX.....
        .bits ......XXXXXXXXXXXX......
        .bits .......XXXXXXXXXX.......
        .bits .......XXXXXXXXXX.......
        .bits ......XXXXXXXXXXXX......
        .bits ......XXXXX..XXXXX......
        .bits .....XXXX......XXXX.....
        .bits .....XX..........XX.....
        .bits ....X..............X....
        .bits ........................
        .bits ........................
        .bits ........................
        .bits ........................
        .byte 0
        .bits ........................
        .bits ........................
        .bits ........XXXXXX..........
        .bits ......XXXXXXXXXXX.......
        .bits .....XXXXXXXXXXXXXX.....
        .bits ....XXXX..XXXXXXXXXX....
        .bits ....XXX....XXXXXXXXXX...
        .bits ...XXXX....XXXXXXXXXX...
        .bits ...XXXXX..XXXXXXXXXXXX..
        .bits ..XXXXXXXXXXXXXX..XXXX..
        .bits ..XXXXXXXXXXXXX....XXX..
        .bits ..XXXXXXXXXXXXX....XXX..
        .bits ...XXXXXXXXXXXXX..XXXX..
        .bits ...XXXXX.XXXXXXXXXXXX...
        .bits ....XXX...XXXXXXXXXXX...
        .bits ....XXXX.XXXXXXXXXXX....
        .bits .....XXXXXXXXXXXXXX.....
        .bits .......XXXXXXXXXXX......
        .bits .........XXXXXX.........
        .bits ........................
        .bits ........................
        .byte 0

        * = $fffa
        .word nmi, reset, irq
