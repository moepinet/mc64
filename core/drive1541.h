/*
 * drive1541.h – Commodore 1541 floppy drive as the hardware is built.
 *
 * Its own 6502 at 1 MHz with 2 KB RAM ($0000) and the 16 KB DOS ROM
 * ($C000), VIA 1 ($1800: serial bus, ATN on CA1) and VIA 2 ($1C00: head,
 * motor, LED, write protect, density, SYNC on PB7, GCR data on port A,
 * "byte ready" on CA1 and the CPU's SO pin, read/write mode on CB2).
 *
 * The head runs over GCR bit streams (gcr.h): one bit per bit cell of the
 * density chosen in VIA 2 (3.25 to 4 microseconds), a stepper motor with
 * four phases moves it by half tracks (full tracks at phases 0 and 2). Ten one-bits in a row are a SYNC;
 * after it the bits are counted in bytes, each one latched on port A with a
 * byte-ready pulse. Writing goes the same way in the other direction; the
 * written tracks are decoded back into the image (drive1541_flush).
 *
 * Serial bus: the C64 drives ATN, both drive CLK and DATA, a line is low if
 * any side pulls it. Besides PB1, the drive pulls DATA when ATN and the
 * acknowledge bit PB4 differ (the XOR gate on the board), so it answers ATN
 * before its CPU notices.
 */
#ifndef DRIVE1541_H
#define DRIVE1541_H

#include <stdint.h>

#include "cpu6510.h"
#include "d64.h"
#include "dos.h"
#include "gcr.h"
#include "via6522.h"

#define DRIVE1541_HZ 1000000

typedef struct drive1541 {
    cpu6510 cpu;
    via6522 via1, via2;
    uint8_t ram[2048];

    /* mechanics */
    uint8_t halftrack;      /* 0 = track 1, 2 = track 2, ... */
    uint8_t phase;          /* stepper phase last driven (VIA 2 PB0-1) */
    uint32_t bitpos;        /* head position on the track in bits */
    uint8_t cell;           /* quarter microseconds into the current bit cell */
    uint16_t last_bits;     /* the last ten bits read (SYNC) */
    uint8_t shift;          /* read or write shift register */
    uint8_t bitcount;       /* bits since the last byte boundary */
    uint8_t sync;           /* SYNC is being read (PB7 = 0) */
    uint8_t writing;        /* VIA 2 CB2 low: the head writes */
    uint8_t ca1_low;        /* byte-ready pulse: release CA1 in the next cycle */
    uint32_t wps_timer;     /* disk change: write protect sensor covered */
    uint8_t write_protect;  /* inserted disk is protected */

    /* serial bus as the C64 drives it (updated by c64.c every cycle) */
    uint8_t c64_atn, c64_clk, c64_data;

    uint32_t clock_frac;    /* C64 cycles into the next drive cycle (ratio) */
    uint64_t cycles;

    /* not part of a snapshot: */
    uint8_t rom[16384];
    int has_rom;
    int own_dos;            /* the ROM is ours: dos.c does the work */
    dos_state dos;
    gcr_disk *disk;         /* bit streams of the inserted disk, NULL = none */
    d64 *image;             /* image the writes go back into */
} drive1541;

void drive1541_init(drive1541 *d);
void drive1541_reset(drive1541 *d);

/* ROM: 16 KB ($C000-$FFFF) or two 8 KB halves. 0 = ok. Also the one of our own
 * DOS (dos_make_rom). */
int drive1541_load_rom(drive1541 *d, const uint8_t *data, size_t len);
int drive1541_load_rom_halves(drive1541 *d, const uint8_t *lo, const uint8_t *hi);

/* Look for the ROM in dir: 16 KB under a usual name (1541.rom, dos1541,
 * d1541II, 251968-03.bin ...), the two chips 325302-01 + 901229-0x, or any
 * 16 KB file holding "CBM DOS V2" (the C with bit 7 set). 0 = found. */
int drive1541_find_rom(const char *dir, uint8_t rom[16384]);

/* Insert (img != NULL) or remove the disk. The drive keeps a pointer to
 * img for writing back; the caller keeps it alive while inserted. */
int drive1541_insert(drive1541 *d, d64 *img);
void drive1541_eject(drive1541 *d);

/* Decode tracks the drive has written back into the image (sets its dirty
 * flag). Returns the number of tracks written back. */
int drive1541_flush(drive1541 *d);

/* Drive state for snapshots (CPU, VIAs, RAM, head; no ROM and no disk):
 * size, save into out, load from in. layout changes when the structures
 * do (then the state does not fit). Load keeps ROM and disk. With our own DOS
 * (own_dos) its state belongs to it. */
size_t drive1541_state_size(int own_dos);
uint32_t drive1541_state_layout(int own_dos);
void drive1541_save_state(const drive1541 *d, uint8_t *out);
void drive1541_load_state(drive1541 *d, const uint8_t *in);

/* One drive cycle. */
void drive1541_tick(drive1541 *d);

/* What the drive pulls on the bus (1 = pulls low). */
int drive1541_clk_out(const drive1541 *d);
int drive1541_data_out(const drive1541 *d);

/* The serial bus without a C64: while no C64 is connected, listen sends n bytes to
 * the drive (sa = $60 + channel for data and commands, $F0 + channel to open a file;
 * n = 0: only waits until the drive has time) and talk reads up to n bytes from a
 * channel into out. The drive runs as long as it takes. With hold the UNLISTEN is
 * sent, but ATN and CLK stay low, like in the C64 after the KERNAL has sent it: it
 * can be connected then and goes on from there. listen: 0 = ok, -1 = no answer;
 * talk: the number of bytes. */
int drive1541_listen(drive1541 *d, int sa, const uint8_t *b, int n, int hold);
size_t drive1541_talk(drive1541 *d, int channel, uint8_t *out, size_t n);

int drive1541_motor(const drive1541 *d);
int drive1541_led(const drive1541 *d);

#endif
