/*
 * c64.h – C64 (PAL or NTSC): memory, banking via the processor port, ROMs.
 * CPU, CIA 1/2, VIC-II, SID, keyboard, joysticks, disk in drive 8
 * (LOAD/SAVE via the KERNAL, without 1541 emulation) and snapshots.
 */
#ifndef C64_H
#define C64_H

#include <stddef.h>
#include <stdint.h>

#include "cia6526.h"
#include "cpu6510.h"
#include "kernal.h"
#include "sid6581.h"
#include "vic6569.h"

#define C64_PAL_HZ          985248
#define C64_PAL_LINES       312
#define C64_PAL_LINE_CYCLES 63
#define C64_NTSC_HZ         1022727     /* 263 lines of 65 cycles, 59.8 frames per second */
#define C64_SAMPLE_RATE     44100

enum { C64_IRQ_CIA1 = 1, C64_IRQ_VIC = 2 };
enum { C64_NMI_CIA2 = 1, C64_NMI_RESTORE = 2 };

/* Keyboard matrix: column = PA bit of CIA1 ($DC00), row = PB bit ($DC01) */
#define C64_KEY(col, row) ((col) * 8 + (row))
enum {
    C64K_DEL = C64_KEY(0, 0), C64K_RETURN = C64_KEY(0, 1), C64K_CRSR_RIGHT = C64_KEY(0, 2),
    C64K_F7 = C64_KEY(0, 3), C64K_F1 = C64_KEY(0, 4), C64K_F3 = C64_KEY(0, 5),
    C64K_F5 = C64_KEY(0, 6), C64K_CRSR_DOWN = C64_KEY(0, 7),
    C64K_3 = C64_KEY(1, 0), C64K_W = C64_KEY(1, 1), C64K_A = C64_KEY(1, 2), C64K_4 = C64_KEY(1, 3),
    C64K_Z = C64_KEY(1, 4), C64K_S = C64_KEY(1, 5), C64K_E = C64_KEY(1, 6), C64K_LSHIFT = C64_KEY(1, 7),
    C64K_5 = C64_KEY(2, 0), C64K_R = C64_KEY(2, 1), C64K_D = C64_KEY(2, 2), C64K_6 = C64_KEY(2, 3),
    C64K_C = C64_KEY(2, 4), C64K_F = C64_KEY(2, 5), C64K_T = C64_KEY(2, 6), C64K_X = C64_KEY(2, 7),
    C64K_7 = C64_KEY(3, 0), C64K_Y = C64_KEY(3, 1), C64K_G = C64_KEY(3, 2), C64K_8 = C64_KEY(3, 3),
    C64K_B = C64_KEY(3, 4), C64K_H = C64_KEY(3, 5), C64K_U = C64_KEY(3, 6), C64K_V = C64_KEY(3, 7),
    C64K_9 = C64_KEY(4, 0), C64K_I = C64_KEY(4, 1), C64K_J = C64_KEY(4, 2), C64K_0 = C64_KEY(4, 3),
    C64K_M = C64_KEY(4, 4), C64K_K = C64_KEY(4, 5), C64K_O = C64_KEY(4, 6), C64K_N = C64_KEY(4, 7),
    C64K_PLUS = C64_KEY(5, 0), C64K_P = C64_KEY(5, 1), C64K_L = C64_KEY(5, 2),
    C64K_MINUS = C64_KEY(5, 3), C64K_PERIOD = C64_KEY(5, 4), C64K_COLON = C64_KEY(5, 5),
    C64K_AT = C64_KEY(5, 6), C64K_COMMA = C64_KEY(5, 7),
    C64K_POUND = C64_KEY(6, 0), C64K_ASTERISK = C64_KEY(6, 1), C64K_SEMICOLON = C64_KEY(6, 2),
    C64K_HOME = C64_KEY(6, 3), C64K_RSHIFT = C64_KEY(6, 4), C64K_EQUALS = C64_KEY(6, 5),
    C64K_UPARROW = C64_KEY(6, 6), C64K_SLASH = C64_KEY(6, 7),
    C64K_1 = C64_KEY(7, 0), C64K_LEFTARROW = C64_KEY(7, 1), C64K_CTRL = C64_KEY(7, 2),
    C64K_2 = C64_KEY(7, 3), C64K_SPACE = C64_KEY(7, 4), C64K_CBM = C64_KEY(7, 5),
    C64K_Q = C64_KEY(7, 6), C64K_RUNSTOP = C64_KEY(7, 7)
};

/* Joystick bits (1 = pressed) */
enum { C64_JOY_UP = 1, C64_JOY_DOWN = 2, C64_JOY_LEFT = 4, C64_JOY_RIGHT = 8, C64_JOY_FIRE = 16 };

typedef struct c64 {
    cpu6510 cpu;

    uint8_t ram[65536];
    uint8_t basic[8192];
    uint8_t kernal[8192];
    uint8_t chargen[4096];
    uint8_t color[1024];   /* color RAM, 4 bits */

    uint8_t port_ddr;      /* $00 */
    uint8_t port_data;     /* $01 */
    uint8_t bank;          /* bits 0-2: LORAM, HIRAM, CHAREN as seen on the lines */

    vic6569 vic;           /* $D000: video chip */

    cia6526 cia1;          /* $DC00: keyboard, joysticks, IRQ */
    cia6526 cia2;          /* $DD00: VIC bank, serial bus, NMI */
    sid6581 sid;           /* $D400: sound chip */

    uint8_t keys[8];       /* pressed keys: keys[column] bit row */
    uint8_t joy[2];        /* joystick 1 and 2 */
    uint32_t tod_acc;      /* divider for the 50/60 Hz pulses of the TOD clocks */

    uint64_t cycle;

    struct d64 *disk;      /* disk in drive 8 (owned by the caller) or NULL */
    int disk_result;       /* last SAVE: 1 = saved, -1 = full, -2 = invalid name */

    /* not in the state of a snapshot (k has a place of its own in it) */
    struct drive1541 *drive;   /* real 1541 on the serial bus (owned by the caller) or NULL */
    struct datasette *tape;    /* datasette with TAP images (owned by the caller) or NULL */
    struct drive1541 *spare;   /* the same, switched on, but not connected (c64_attach_spare) */
    uint32_t spare_wait;       /* cycles until it is ready for the next step, */
    uint8_t spare_new;         /* which is to read the disk's ID and BAM */
    uint8_t spare_stale;       /* the image has changed since the spare drive got it */
    uint8_t spare_loaded;      /* programs have put something into its memory */
    kernal_state k, k_outer;   /* our own KERNAL while it waits (kernal.h); k_outer waits for k */
    uint8_t stick[2];          /* joysticks without the mouse buttons */
    uint8_t mouse_port;        /* mouse in control port 1 or 2, 0 = none */
    uint8_t mouse_x, mouse_y, mouse_buttons;
    uint8_t pot[2];            /* POTX, POTY as measured last */
    uint8_t user_low;          /* user port: lines PB0-PB7 that somebody pulls to 0 */
} c64;

void c64_init(c64 *m);
void c64_reset(c64 *m);          /* power on: RAM pattern, everything new */

/* The American C64 (1) instead of the European one (0): video chip with other
 * line and cycle counts, other clock, 60 Hz mains. The KERNAL finds out when it
 * starts, so reset afterwards. Kept by c64_reset, part of a snapshot. */
void c64_set_ntsc(c64 *m, int ntsc);
static inline uint32_t c64_hz(const c64 *m) { return m->vic.ntsc ? C64_NTSC_HZ : C64_PAL_HZ; }

/* Loads basic, kernal, chargen from dir. Returns 0 on success; otherwise
 * err says what is missing. info receives one line per ROM (name, CRC32). */
int c64_load_roms(c64 *m, const char *dir, char *err, size_t errlen,
                  char *info, size_t infolen);

/* Our own ROMs (rom/), part of the program, instead of ROM files. Reset afterwards. */
void c64_load_builtin_roms(c64 *m);

/* Kind of a ROM file by content (for arbitrary file names, e.g. on the
 * iPhone): 4 KB = character set, 8 KB with "CBMBASIC" = BASIC, 8 KB with
 * RESET vector from $E000 = KERNAL, 16 KB = BASIC and KERNAL back to back,
 * 16 KB with "CBM DOS V2" (C with bit 7) = the 1541's DOS. */
enum { C64_ROM_UNKNOWN, C64_ROM_BASIC, C64_ROM_KERNAL, C64_ROM_CHARGEN, C64_ROM_BASIC_KERNAL,
       C64_ROM_DRIVE1541 };
int c64_rom_kind(const uint8_t *data, size_t len);

/* The built-in demo (demo/) instead of the ROMs: our own program in place of
 * the KERNAL and our own characters. Reset afterwards; no disk or tape then,
 * their traps belong to the KERNAL. */
void c64_load_demo(c64 *m);

void c64_tick(c64 *m);
void c64_run(c64 *m, uint64_t cycles);

/* Keys (C64K_...), RESTORE (triggers NMI), joystick port 1 or 2 */
void c64_key(c64 *m, int key, int down);
void c64_restore(c64 *m, int down);
/* Level at the RS-232 input of the user port: PB0 and FLAG of CIA 2 */
void c64_rxd(c64 *m, int level);
void c64_joystick(c64 *m, int port, uint8_t bits);

/* Mouse (Commodore 1351) in control port 1 or 2, 0 = pulled out. It puts the lowest
 * 6 bits of its position on the port's paddle lines (x grows to the right, y
 * upwards), where the SID measures them every 512 cycles ($D419/$D41A, bits 1-6)
 * if CIA 1 has selected the port (PA6 = 1, PA7 = 2). Its left button is the
 * joystick's fire, the right one is up. */
enum { C64_MOUSE_LEFT = 1, C64_MOUSE_RIGHT = 2 };
void c64_mouse(c64 *m, int port, int x, int y, int buttons);

/* Loads a .prg (2-byte load address + data) directly into RAM. For the
 * BASIC start address the BASIC pointers are set (as after LOAD).
 * Returns 0, otherwise -1. start/end: occupied range (end exclusive). */
int c64_load_prg(c64 *m, const uint8_t *data, size_t len, uint16_t *start, uint16_t *end);

/* Insert a disk (NULL = eject). LOAD and SAVE on device 8 then go
 * straight through the image: the KERNAL still shows "SEARCHING FOR" and
 * "LOADING"/"SAVING", the data arrives without the serial bus. The KERNAL's
 * bus routines (OPEN, GET#, INPUT#, error channel 15) are answered from the
 * image as well, reading only. Games' own fast loaders still see no drive. */
void c64_attach_disk(c64 *m, struct d64 *d);

/* Connect a real 1541 to the serial bus (NULL = none). It then runs along
 * at its own 1 MHz, gets reset with the C64 (the bus has a RESET line) and
 * answers instead of the image traps; leave c64_attach_disk at NULL then. */
void c64_attach_drive(c64 *m, struct drive1541 *d);

/* A real 1541 (with ROM; NULL = none) beside the image of c64_attach_disk, with the
 * same disk in it, for what the image cannot do: programs with own code for the
 * drive, reading and writing blocks, writing files, commands that change the disk.
 * It gets switched on, reads the disk's ID and waits. What programs write into the
 * drive's memory (M-W) goes there. With the first order that needs it, it takes over
 * for good: open files stay open, drive points to it, disk and spare are NULL.
 * After another disk has been put into both call c64_spare_disk. */
void c64_attach_spare(c64 *m, struct drive1541 *d);
void c64_spare_disk(c64 *m);

/* Tape in the datasette (T64 image, owned by the caller). It is not part of
 * the machine state (snapshots stay the same): run with c64_run_tape, which
 * checks before each cycle whether the KERNAL's tape LOAD starts; then the
 * program comes straight from the image ("SEARCHING", "LOADING", no
 * PRESS PLAY ON TAPE). c64_tape_trap is that check for a single cycle. */
void c64_tape_trap(c64 *m, const uint8_t *img, size_t len);
void c64_run_tape(c64 *m, uint64_t cycles, const uint8_t *img, size_t len);

/* Snapshot: the entire state except ROMs and disk, after a header of
 * C64_SNAPSHOT_HEADER bytes with details for checks before loading (format
 * version, layout of the state, CRC32 of the ROMs, SID chip, disk name and
 * ID, time). Loadable only if format and layout match this program; version 1
 * files (16-byte header without details) load if their size still fits. */
#define C64_SNAPSHOT_HEADER 128

typedef struct c64_snapinfo {
    int version;            /* format version of the file */
    int compatible;         /* 1 = this program can load it */
    uint32_t layout;        /* layout fingerprint stored in the file (0 = unknown) */
    uint32_t rom_crc[3];    /* BASIC, KERNAL, CHARGEN when saved (0 = unknown) */
    int sid_model;          /* SID_6581 / SID_8580, -1 = unknown */
    int has_disk;           /* a disk was inserted when saving */
    char disk_name[17];     /* its name and ID (ASCII) */
    char disk_id[3];
    int64_t time;           /* seconds since 1970, 0 = unknown */
    int has_tape;           /* a tape was in the datasette when saving */
    uint32_t tape_crc;      /* CRC32 of its image */
    char tape_name[25];     /* its name and the name of its first program (ASCII) */
    char tape_program[17];
    int ntsc;               /* saved on the American C64 */
} c64_snapinfo;

size_t c64_snapshot_size(void);
int c64_snapshot_save(const c64 *m, uint8_t *out, size_t len);   /* 0 = ok */
int c64_snapshot_load(c64 *m, const uint8_t *in, size_t len);    /* 0 = ok, -1 = does not fit */

/* Reads the header: 0 = a snapshot (info->compatible says whether it loads),
 * -1 = not a snapshot */
int c64_snapshot_info(const uint8_t *in, size_t len, c64_snapinfo *info);

/* Notes the tape in the datasette (T64 image) in a saved snapshot's header:
 * CRC32, tape name and first program, so that it can be inserted again */
void c64_snapshot_set_tape(uint8_t *snap, size_t len, const uint8_t *img, size_t imglen);

uint32_t c64_crc32(const uint8_t *p, size_t n);

/* Fingerprint of the state layout (sizes and offsets of struct c64 and its
 * chips). Changes whenever a change to the structs makes old snapshots
 * unloadable; tests/test_host.c checks it against the expected value. */
uint32_t c64_snapshot_layout(void);

/* CRC32 of the loaded ROMs: 0 BASIC, 1 KERNAL, 2 CHARGEN */
uint32_t c64_rom_crc(const c64 *m, int which);

/* Address of the screen memory the VIC-II is currently showing */
uint16_t c64_screen_addr(const c64 *m);

/* Write like the CPU (with banking and I/O) */
void c64_poke(c64 *m, uint16_t addr, uint8_t val);

/* Read like the CPU, with side effects */
uint8_t c64_read(c64 *m, uint16_t addr);

/* For our own KERNAL (kernal.c): the disk image as drive 8. LOAD and SAVE with
 * the KERNAL's variables, both set PC; the byte in $95 to the drive (1 = it was
 * for the drive); a byte from the drive (0 = it is not talking). */
void c64_image_load(c64 *m);
void c64_image_save(c64 *m);
int c64_image_send(c64 *m);
int c64_image_receive(c64 *m, uint8_t *byte);

/* Memory as seen by the CPU, without side effects (I/O returns a register copy). */
uint8_t c64_peek(const c64 *m, uint16_t addr);

#endif
