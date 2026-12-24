/*
 * kernal.h - our own KERNAL: the operating system functions of the C64 as part
 * of the emulator, so that no original ROM is needed.
 *
 * The ROM image that goes with it (rom/kernal.asm) has little more than the
 * well-known entry points. There the CPU finds an opcode that no program uses
 * ($02, it would stop a real 6510) and the number of a function in this file.
 * c64_tick() calls it instead of the opcode.
 */
#ifndef KERNAL_H
#define KERNAL_H

#include <stdint.h>

struct c64;

#define KERNAL_OPCODE 0x02
#define KERNAL_SIGNATURE "MOEPC64 FREE ROM"     /* at $E4F0 */

/* Functions; tools/mkroms.py reads the numbers for ".call NAME" from here */
enum {
    KC_NONE,
    /* waiting: PAUSE until the time of the last function is over, BUSY goes on
     * with a function that talks to a drive, READY waits after a reset */
    KC_PAUSE, KC_BUSY, KC_READY,
    /* start and interrupts */
    KC_RESET, KC_RESET2, KC_WARM, KC_CARTRIDGE, KC_RESTOR, KC_VECTOR, KC_RAMTAS, KC_MEMORY,
    KC_IOINIT, KC_CINT, KC_TIMER,
    KC_INTERRUPT, KC_FAKE, KC_NMI, KC_CLOCK, KC_CURSOR,
    /* screen */
    KC_SCREENINIT, KC_COLORINIT, KC_CLEAR, KC_HOME, KC_LOCATE, KC_DEVICES, KC_VICREGS, KC_PLOT, KC_PLOTSET,
    KC_SCREEN, KC_IOBASE, KC_QUOTE, KC_SCREENOUT, KC_SCREENIN, KC_SCROLL, KC_CLEARROW, KC_DISPLAY, KC_DISPLAY1,
    KC_COLORPTR,
    /* keyboard and clock */
    KC_SCNKEY, KC_KEYTABLE, KC_KEYDECODE, KC_KEYGET, KC_UDTIM, KC_STOPSCAN, KC_STOP, KC_NOSTOP, KC_RDTIM, KC_SETTIM,
    /* serial bus */
    KC_LISTEN, KC_TALK, KC_SECOND, KC_TKSA, KC_CIOUT, KC_ACPTR, KC_UNTLK, KC_UNLSN, KC_ATTENTION, KC_SENDBYTE,
    KC_TURN, KC_TAKEN, KC_ATNHI, KC_CLKHI, KC_CLKLO, KC_DATHI, KC_DATLO, KC_BUSIN, KC_WAIT1MS,
    /* files */
    KC_GETIN, KC_CHRIN, KC_CHROUT, KC_CHKIN, KC_CHKOUT, KC_CLRCHN, KC_CLOSE, KC_CLALL, KC_OPEN, KC_SENDNAME,
    KC_CLOSEFILE, KC_LOAD, KC_LOAD2, KC_LOADFILE, KC_TAPELOAD, KC_LOADED, KC_SAVE, KC_SAVE2, KC_SAVEFILE,
    KC_SEARCHING, KC_FILENAME, KC_LOADING, KC_SAVING, KC_ERROR,
    KC_SETNAM, KC_SETLFS, KC_READST, KC_SETMSG, KC_ORST, KC_SETTMO, KC_MEMTOP, KC_MEMTOPSET, KC_MEMBOT,
    KC_COPYPTR, KC_ATEND, KC_INCPTR,
    /* not called from the ROM */
    KC_TAPESAVE, KC_TAPEOPEN, KC_TAPECLOSE, KC_TAPEGET, KC_TAPEPUT, KC_RS232GET, KC_RS232PUT
};

/* Addresses in our ROM that the functions continue at */
enum {
    KERNAL_AT_PAUSE = 0xFEC8,       /* NOP, call PAUSE, RTS */
    KERNAL_AT_BUSY = 0xFECC,        /* NOP, call BUSY, RTS */
    KERNAL_AT_READY = 0xFED0,       /* NOP, call READY */
    KERNAL_AT_RTS = 0xFED3,
    KERNAL_AT_TAPE = 0xFED4,        /* JMP $F533 */
    KERNAL_AT_IRQ = 0xFED8,         /* to the vector at $0314 after 14 cycles, */
    KERNAL_AT_BRK = 0xFEE2          /* at $0316 after 15 */
};

/* What a function has to remember while it waits. A snapshot keeps it, but only
 * the same version of kernal.c goes on with it ("at" are lines in there):
 * kernal_state_id. Without it a waiting function ends with an error. */
typedef struct kernal_state {
    uint64_t until;         /* the last function takes until this cycle */
    uint64_t since;         /* begin of a pause */
    int job;                /* function that waits, 0 = none */
    int at[4];              /* where it goes on: job, file, command or block, byte */
    int bit, last;
    uint8_t a, sa, out, in;
    uint8_t stack;          /* stack pointer at its begin */
    int pos;
} kernal_state;

uint32_t kernal_state_id(void);

/* 1 if this ROM image is ours */
int kernal_is_own(const uint8_t *rom);

/* The CPU is about to fetch KERNAL_OPCODE at PC: carry out the function */
void kernal_run(struct c64 *m);

#endif
