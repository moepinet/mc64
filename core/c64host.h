/*
 * c64host.h – the C64 for a host layer (macOS window, later the iOS app).
 *
 * One emulation thread, usually the audio callback, calls
 * c64host_render(). The emulation runs exactly until the requested
 * samples are done: audio sets the pace, picture and sound stay in sync.
 * The host layer calls all other functions (main thread). A lock protects
 * the shared state; the host layer holds it only briefly.
 *
 * Keys: the host layer reports each key with its own id (e.g. the
 * system's key code) and the C64 key. A key stays pressed for at least
 * 2 frames, and before the same key is pressed again it is released for
 * 1 frame. This way the KERNAL (scans every 16.7 ms) sees even very fast
 * typing. Events keep their order.
 */
#ifndef C64HOST_H_INCLUDED
#define C64HOST_H_INCLUDED

#include <stddef.h>
#include <stdint.h>

#include "c64.h"
#include "vic6569.h"

/* Modifiers for the C64 key (C64K_...):
 * C64_SHIFTED (from c64keys.h) = force SHIFT,
 * C64HOST_NOSHIFT = suppress the computer's SHIFT for this key
 * (e.g. "/" needs SHIFT on German keyboards, but not on the C64).
 * Without a modifier the computer's SHIFT key applies (letters, cursor). */
#define C64HOST_NOSHIFT 0x400

/* Frame: VIC_VIEW_W × VIC_VIEW_H pixels, 4 bytes each: R, G, B, 255 */
#define C64HOST_W VIC_VIEW_W
#define C64HOST_H VIC_VIEW_H

typedef struct c64host c64host;

c64host *c64host_create(void);
void c64host_destroy(c64host *h);

/* The C64 has a choice of two sets of ROMs: our own, which are part of the
 * program, and files of the user. find_roms reads the files (0 = all three
 * there, otherwise err says what is missing) without touching the running
 * machine; use_roms restarts with one of the sets (-1 = no files found).
 * load_roms does both for the user's files. A snapshot switches to the set it
 * was saved with, until the next restart. */
enum { C64HOST_ROMS_BUILTIN = 0, C64HOST_ROMS_FILES = 1 };
int c64host_find_roms(c64host *h, const char *dir, char *err, size_t errlen);
int c64host_use_roms(c64host *h, int set);
int c64host_roms(c64host *h);           /* the set in use; -1 = none or the demo */
int c64host_load_roms(c64host *h, const char *dir, char *err, size_t errlen);

/* The built-in demo instead of the ROMs (none needed): takes disk and tape
 * out, switches the real 1541 off and restarts. c64host_use_roms ends it. */
void c64host_load_demo(c64host *h);

/* Real 1541 (optional). With the built-in ROMs it runs our own DOS (dos.h), with
 * ROM files the user's DOS ROM if there is one: load_drive_rom takes it from dir (16 KB, e.g. 1541.rom or
 * dos1541, the two chips 325302-01 + 901229-06, or any 16 KB 1541 DOS).
 * 0 = found (a drive that is switched on takes it at the next reset). The drive can replace the fast image traps: it loads at
 * the original speed, and games' own fast loaders work. The disk stays
 * inserted when switching. While it is off, it takes over by itself as soon as a
 * program needs it (own code for the drive, blocks, writing files; see
 * c64_attach_spare), until the next restart: true_drive says what is in use now.
 * A snapshot switches in the same way. drive_status: bit 0 LED, bit 1 motor, bits 8+
 * track (0 when the real drive is off). */
int c64host_load_drive_rom(c64host *h, const char *dir);
int c64host_set_true_drive(c64host *h, int on);     /* -1 = no memory */
int c64host_own_dos(c64host *h);                    /* 1 = the drive has (or would have) our own DOS */
int c64host_true_drive(c64host *h);
int c64host_drive_status(c64host *h);

/* Emulation thread: runs until n samples (44.1 kHz, mono, -1..1) are
 * done. out may be NULL (no audio output). Returns n. */
int c64host_render(c64host *h, float *out, int n);

/* Host layer: keys, the computer's SHIFT, RESTORE */
void c64host_key(c64host *h, int id, int key, int down);
void c64host_shift(c64host *h, int down);
void c64host_restore(c64host *h, int down);
void c64host_release_all(c64host *h);   /* e.g. when the window loses focus */

void c64host_reset(c64host *h);         /* power off and on again */

/* PAL (0, European C64, 50 Hz) or NTSC (1, American C64, 60 Hz). A change
 * switches off and on. A save game brings its own with it. */
void c64host_set_ntsc(c64host *h, int ntsc);
int c64host_ntsc(c64host *h);

/* Type text (UTF-8; line end = RETURN, £ = pound). Returns the number of
 * keys accepted. */
int c64host_paste(c64host *h, const char *utf8);

/* Load a .prg as soon as READY. is on screen; with run = 1 and a BASIC
 * start address, RUN is typed afterwards. 0 = accepted, -1 = too short. */
int c64host_load_prg(c64host *h, const uint8_t *data, size_t len, int run);

/* Newest completed frame; stays valid until the next call. seq counts the
 * frames (0 = none yet). */
const uint8_t *c64host_frame(c64host *h, uint64_t *seq);

/* Disk in drive 8 (.d64, is copied). With autostart = 1, LOAD"*",8,1 and
 * RUN are typed after READY. 0 = ok, -1 = not a valid image. */
int c64host_insert_disk(c64host *h, const uint8_t *data, size_t len, int autostart);
int c64host_new_disk(c64host *h, const char *name);   /* empty disk */
void c64host_eject_disk(c64host *h);
int c64host_disk_name(c64host *h, char *out, size_t len);   /* 0 = no disk */

/* Tape in the datasette (.t64, is copied): LOAD on device 1 finds its
 * programs. With autostart = 1, LOAD and RUN are typed after READY.
 * 0 = ok, -1 = not a T64 image or no program in it. */
int c64host_insert_tape(c64host *h, const uint8_t *data, size_t len, int autostart);
void c64host_eject_tape(c64host *h);
int c64host_tape_name(c64host *h, char *out, size_t len);   /* 0 = no tape */

/* CRC32 of a .t64 image (e.g. a file, to find a snapshot's tape):
 * 0 = ok, -1 = not a T64 image */
int c64host_tape_ident(const uint8_t *data, size_t len, uint32_t *crc);

/* Name and ID of a .d64 image (e.g. a file, to find a snapshot's disk):
 * 0 = ok, -1 = not a .d64. name at least 17, id at least 3 bytes. */
int c64host_disk_ident(const uint8_t *data, size_t len, char *name, char *id);

/* Image modified by SAVE (malloc, to write back to the file) or NULL if
 * nothing changed. */
uint8_t *c64host_take_dirty_disk(c64host *h, size_t *len);

/* Result of the last SAVE (fetch once): 0 = none, 1 = saved,
 * -1 = disk full, -2 = invalid name */
int c64host_disk_event(c64host *h);

/* Joystick in port 1 or 2: C64_JOY_UP | ... | C64_JOY_FIRE */
void c64host_joystick(c64host *h, int port, int bits);
int c64host_joystick_bits(c64host *h, int port);   /* current state (tests) */

/* Finer control for touch screens, on top of c64host_joystick (x > 0 = right,
 * y > 0 = down). stick: deflection -256..256; the direction is pressed for a
 * share of the time, at 256 all the time. slide: press a direction for
 * exactly this many frames (in 1/256 frames, added to what is still to go, at
 * most C64HOST_SLIDE_MAX), so a bat that moves a fixed step per frame follows
 * the finger. stop: end both on both ports. */
#define C64HOST_SLIDE_MAX (30 * 256)
void c64host_joystick_stick(c64host *h, int port, int x, int y);
void c64host_joystick_slide(c64host *h, int port, int dx, int dy);
void c64host_joystick_stop(c64host *h);

/* Mouse: the 1351 (c64_mouse) in port 1 or 2, or C64HOST_MOUSE_AUTO (default): in
 * port 1 as long as GEOS is running. GEOS needs no driver for it (geos.h): its
 * pointer goes where the host's one is.
 * state: NONE = no mouse; MOVES = the program only gets the movement (move);
 * POINTER = GEOS: also to and x, y (0-319, 0-199; may be NULL) are possible.
 * move: C64 pixels, y down. to: same scale as x and y; the first pixel of the
 * screen is C64HOST_SCREEN_X/Y in the frame. button: C64_MOUSE_LEFT or RIGHT; short
 * clicks last long enough for the program, after the way that was asked for before. */
enum { C64HOST_MOUSE_AUTO = -1 };
enum { C64HOST_MOUSE_NONE = 0, C64HOST_MOUSE_MOVES = 1, C64HOST_MOUSE_POINTER = 2 };
#define C64HOST_SCREEN_X 32
#define C64HOST_SCREEN_Y 35
void c64host_mouse(c64host *h, int port);
int c64host_mouse_state(c64host *h, int *x, int *y);
void c64host_mouse_move(c64host *h, double dx, double dy);
void c64host_mouse_to(c64host *h, int x, int y);
void c64host_mouse_button(c64host *h, int button, int down);

/* SID chip: 6581 (SID_6581, default) or 8580 (SID_8580); persists across
 * reset and snapshots */
void c64host_sid_model(c64host *h, int model);

/* Snapshot (without ROMs and disk): malloc buffer / load.
 * Load: 0 = ok, -1 = does not match this program version. */
uint8_t *c64host_snapshot_save(c64host *h, size_t *len);
int c64host_snapshot_load(c64host *h, const uint8_t *data, size_t len);

/* Check before loading (info may be NULL): 0 = loads as saved, otherwise
 * flags. NOT_SNAPSHOT and INCOMPATIBLE cannot be loaded; the others are
 * warnings: ROMs that are not there (the program may crash), its disk (name and ID) or its
 * tape (CRC32) is not inserted, it was saved with the other SID chip (the
 * setting stays), or with the real 1541 whose ROM is not loaded (it then
 * continues with the fast drive). A snapshot taken with the real 1541 turns
 * it on and restores its state. */
enum {
    C64SNAP_NOT_SNAPSHOT = 1,
    C64SNAP_INCOMPATIBLE = 2,
    C64SNAP_OTHER_ROMS = 4,
    C64SNAP_DISK_MISSING = 8,
    C64SNAP_OTHER_SID = 16,
    C64SNAP_TAPE_MISSING = 32,
    C64SNAP_NEEDS_1541 = 64     /* saved with the real 1541 and its ROM, which is missing here */
};
int c64host_snapshot_check(c64host *h, const uint8_t *data, size_t len, c64_snapinfo *info);

/* Play a SID music file (.sid), song 1..n (0 = default song). The first
 * time the C64 restarts and plays after READY.; if a SID file is already
 * running, the song changes immediately. 0 = ok, -1 = not a SID file. */
int c64host_play_sid(c64host *h, const uint8_t *data, size_t len, int song);

int c64host_ready(c64host *h);          /* READY. is on screen */
uint8_t c64host_ram(c64host *h, uint16_t addr);   /* RAM without ROM/I/O (tests, debugging) */
uint64_t c64host_frames(c64host *h);    /* emulated frames since start */

/* Screen as text: 25 lines of 40 characters with '\n', ASCII.
 * out needs 25 * 41 + 1 bytes. */
void c64host_screen_text(c64host *h, char *out, size_t len);

#endif
