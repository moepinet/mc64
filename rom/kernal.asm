; kernal.asm - the ROM of our own KERNAL: entry points and tables.
;
; The functions themselves are C code in core/kernal.c. ".call NAME" is the
; way to them: opcode $02 and the number of the function (core/kernal.h). The
; addresses are the ones programs use, from the jump table at $FF81 and from
; books about the C64. Functions that may have to wait have a NOP in front:
; they run in a loop with it, so interrupts go on meanwhile.
; Everything else in the ROM is filled with RTS.

.region $e500, $fff9

* = $e4f0
        .asc "MOEPC64 FREE ROM"

; ---------- screen ----------

* = $e500
        .call IOBASE
        rts
* = $e505
        .call SCREEN
        rts
* = $e50a
        .call PLOT                      ; returns by itself, $E50C is an entry, too
        jmp plotset
* = $e510
        jmp locate                      ; "SYS 58640"
* = $e518
        .call SCREENINIT
        rts
* = $e536
        .call COLORINIT
        rts
* = $e544
        .call CLEAR
        rts
* = $e566
        .call HOME
        rts
* = $e56c
locate: .call LOCATE
        rts
plotset: .call PLOTSET
        rts
* = $e5a0
        .call DEVICES
        rts
* = $e5aa
        .call VICREGS
        rts
* = $e5b4
        .call KEYGET
        rts
* = $e632
        nop
        .call SCREENIN
        rts
* = $e684
        .call QUOTE
        rts
* = $e716
        .call SCREENOUT
        rts
* = $e8ea
        .call SCROLL
        rts
* = $e9ff
        .call CLEARROW
        rts
* = $ea13
        .call DISPLAY
        rts
* = $ea1c
        .call DISPLAY1
        rts
* = $ea24
        .call COLORPTR
        rts

; ---------- keyboard interrupt ----------

* = $ea31
        jmp irq
* = $ea34                               ; without clock and STOP key: "POKE 788,52"
        jmp irq1
irq:    .call CLOCK
irq1:   .call CURSOR
        jsr $ea87
        jmp $ea7e
* = $ea7e                               ; the order on the stack is given by $FF48
        bit $dc0d
        pla
        tay
        pla
        tax
        pla
        rti
* = $ea87
        .call SCNKEY
        rts
* = $eae0
        .call KEYDECODE
        rts
* = $eb48
        .call KEYTABLE
        rts
* = $eb79
        .keys                           ; from rom/keys.py

; ---------- serial bus ----------

* = $ed09
        .call TALK
        rts
* = $ed0c
        .call LISTEN
        rts
* = $ed36
        .call ATTENTION
        rts
* = $ed40
        .call SENDBYTE
        rts
* = $edb9
        .call SECOND
        rts
* = $edbe
        .call ATNHI
        rts
* = $edc7
        .call TKSA
        rts
* = $edcc
        .call TURN
        rts
* = $edd5
        nop
        .call TAKEN                     ; $EDD6
        rts
* = $eddd
        .call CIOUT
        rts
* = $edef
        .call UNTLK
        rts
* = $edfe
        .call UNLSN
        rts
* = $ee13
        .call ACPTR
        rts
* = $ee85
        .call CLKHI
        rts
* = $ee8e
        .call CLKLO
        rts
* = $ee97
        .call DATHI
        rts
* = $eea0
        .call DATLO
        rts
* = $eea9
        .call BUSIN
        rts
* = $eeb3
        .call WAIT1MS
        rts

; ---------- files ----------

* = $f13e
        .call GETIN
        rts
* = $f157
        .call CHRIN
        rts
* = $f1ca
        .call CHROUT
        rts
* = $f20e
        .call CHKIN
        rts
* = $f250
        .call CHKOUT
        rts
* = $f291
        .call CLOSE
        rts
* = $f32f
        .call CLALL
        rts
* = $f333
        .call CLRCHN
        rts
* = $f34a
        .call OPEN
        rts
* = $f3d5
        .call SENDNAME
        rts
* = $f49e
        .call LOAD
* = $f4a5
        sta $93                         ; 0 = LOAD, else VERIFY
* = $f4a7                               ; there are programs that jump here
        .call LOAD2
        rts
* = $f4c4
        .call LOADFILE
        rts
* = $f533                               ; c64_tape_trap() comes first if there is a T64 file
        nop
        .call TAPELOAD
        rts
* = $f5a9
        .call LOADED
        rts
* = $f5af
        .call SEARCHING
        rts
* = $f5c1
        .call FILENAME
        rts
* = $f5d2
        .call LOADING
        rts
* = $f5dd
        .call SAVE
* = $f5ed
        .call SAVE2
        rts
* = $f605
        .call SAVEFILE
        rts
* = $f642
        .call CLOSEFILE
        rts
* = $f657
        clc
        rts
* = $f68f
        .call SAVING
        rts
* = $f6fb                               ; errors 1 to 9
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
        .call ERROR
        rts
* = $fb8e
        .call COPYPTR
        rts
* = $fcd1
        .call ATEND
        rts
* = $fcdb
        .call INCPTR
        rts

; ---------- clock and STOP key ----------

* = $f69b
        .call UDTIM
        rts
* = $f6bc
        .call STOPSCAN
        rts
* = $f6dd
        .call RDTIM
        rts
* = $f6e1
        .call NOSTOP
        rts
* = $f6e4
        .call SETTIM
        rts
* = $f6ea                               ; "POKE 808,234": STOP key off
        .call NOSTOP
        rts
* = $f6ed
        .call STOP                      ; returns by itself
* = $f6ef                               ; "POKE 808,239": STOP key off
        .call NOSTOP
        rts

; ---------- start and memory ----------

* = $fce2
        .call RESET
* = $fcef
        .call RESET2
* = $fd02
        .call CARTRIDGE
        rts
* = $fd15
        .call RESTOR
        rts
* = $fd1a
        .call VECTOR
        rts
* = $fd30
        .word $ea31,$fe66,$fe47                         ; IRQ, BRK, NMI
        .word $f34a,$f291,$f20e,$f250,$f333             ; OPEN, CLOSE, CHKIN, CHKOUT, CLRCHN
        .word $f157,$f1ca,$f6ed,$f13e,$f32f             ; CHRIN, CHROUT, STOP, GETIN, CLALL
        .word $fe66,$f4a5,$f5ed                         ; not used, LOAD, SAVE
* = $fd50
        .call RAMTAS
        rts
* = $fd8c                               ; X/Y = end of the memory; cartridges start here,
        .call MEMORY                    ; because the memory test takes two seconds
        rts
* = $fda3
        .call IOINIT
        rts
* = $fddd
        .call TIMER
        rts
* = $fdf9
        .call SETNAM
        rts
* = $fe00
        .call SETLFS
        rts
* = $fe07
        .call READST
        rts
* = $fe18
        .call SETMSG
        rts
* = $fe1c
        .call ORST
        rts
* = $fe21
        .call SETTMO
        rts
* = $fe25
        .call MEMTOP
        rts
* = $fe2d
        .call MEMTOPSET
        rts
* = $fe34
        .call MEMBOT
        rts
* = $fe43
        sei
        jmp ($0318)
* = $fe47
        .call NMI
* = $fe66
        .call WARM
* = $febc                               ; end of an NMI; "POKE 792,193" uses the RTI
        pla
        tay
        pla
        tax
        pla
        rti

; ---------- where the functions go on, addresses in core/kernal.h ----------

* = KERNAL_AT_PAUSE
        nop
        .call PAUSE
        rts
* = KERNAL_AT_BUSY
        nop
        .call BUSY
        rts
* = KERNAL_AT_READY
        nop
        .call READY
* = KERNAL_AT_RTS
        rts
* = KERNAL_AT_TAPE
        jmp $f533
* = KERNAL_AT_IRQ                       ; together with INTERRUPT as long as on the
        nop                             ; original: raster programs count these cycles
        nop
        nop
        bit $00
        nop
        jmp ($0314)
* = KERNAL_AT_BRK
        nop
        nop
        nop
        nop
        nop
        jmp ($0316)

; ---------- interrupts and jump table ----------

* = $ff43                               ; a program calls it like an interrupt
        php
        .call FAKE
        nop
        nop
* = $ff48                               ; interrupt: A, X, Y on the stack, in 13 cycles
        pha
        txa
        pha
        tya
        pha
        .call INTERRUPT
* = $ff5b
        .call CINT
        rts
* = $ff80
        .byte 3                         ; version
        jmp $ff5b                       ; CINT
        jmp $fda3                       ; IOINIT
        jmp $fd50                       ; RAMTAS
        jmp $fd15                       ; RESTOR
        jmp $fd1a                       ; VECTOR
        jmp $fe18                       ; SETMSG
        jmp $edb9                       ; SECOND
        jmp $edc7                       ; TKSA
        jmp $fe25                       ; MEMTOP
        jmp $fe34                       ; MEMBOT
        jmp $ea87                       ; SCNKEY
        jmp $fe21                       ; SETTMO
        jmp $ee13                       ; ACPTR
        jmp $eddd                       ; CIOUT
        jmp $edef                       ; UNTLK
        jmp $edfe                       ; UNLSN
        jmp $ed0c                       ; LISTEN
        jmp $ed09                       ; TALK
        jmp $fe07                       ; READST
        jmp $fe00                       ; SETLFS
        jmp $fdf9                       ; SETNAM
        jmp ($031a)                     ; OPEN
        jmp ($031c)                     ; CLOSE
        jmp ($031e)                     ; CHKIN
        jmp ($0320)                     ; CHKOUT
        jmp ($0322)                     ; CLRCHN
        jmp ($0324)                     ; CHRIN
        jmp ($0326)                     ; CHROUT
        jmp $f49e                       ; LOAD
        jmp $f5dd                       ; SAVE
        jmp $f6e4                       ; SETTIM
        jmp $f6dd                       ; RDTIM
        jmp ($0328)                     ; STOP
        jmp ($032a)                     ; GETIN
        jmp ($032c)                     ; CLALL
        jmp $f69b                       ; UDTIM
        jmp $e505                       ; SCREEN
        jmp $e50a                       ; PLOT
        jmp $e500                       ; IOBASE
* = $fffa
        .word $fe43,$fce2,$ff48
