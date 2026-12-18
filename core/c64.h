/*
 * c64.h – C64 (PAL): Speicher, Banking über den Prozessorport, ROMs.
 * CIA 1/2 vollständig, Tastatur und Joysticks; VIC-II und SID sind noch
 * Stummel (Register, Rasterzähler).
 */
#ifndef C64_H
#define C64_H

#include <stddef.h>
#include <stdint.h>

#include "cia6526.h"
#include "cpu6510.h"

#define C64_PAL_HZ          985248
#define C64_PAL_LINES       312
#define C64_PAL_LINE_CYCLES 63

enum { C64_IRQ_CIA1 = 1, C64_IRQ_VIC = 2 };
enum { C64_NMI_CIA2 = 1, C64_NMI_RESTORE = 2 };

/* Tastaturmatrix: Spalte = PA-Bit von CIA1 ($DC00), Zeile = PB-Bit ($DC01) */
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

/* Joystick-Bits (1 = gedrückt) */
enum { C64_JOY_UP = 1, C64_JOY_DOWN = 2, C64_JOY_LEFT = 4, C64_JOY_RIGHT = 8, C64_JOY_FIRE = 16 };

typedef struct c64 {
    cpu6510 cpu;

    uint8_t ram[65536];
    uint8_t basic[8192];
    uint8_t kernal[8192];
    uint8_t chargen[4096];
    uint8_t color[1024];   /* Farb-RAM, 4 Bit */

    uint8_t port_ddr;      /* $00 */
    uint8_t port_data;     /* $01 */
    uint8_t bank;          /* Bits 0-2: LORAM, HIRAM, CHAREN an den Leitungen */

    /* VIC-II-Stummel */
    uint8_t vic[64];
    uint16_t raster;       /* aktuelle Rasterzeile */
    uint8_t raster_x;      /* Takt in der Zeile, 0..62 */
    uint16_t raster_cmp;   /* Vergleichswert für den Raster-IRQ */
    uint8_t vic_irq;       /* $D019 */
    uint8_t vic_irq_mask;  /* $D01A */

    cia6526 cia1;          /* $DC00: Tastatur, Joysticks, IRQ */
    cia6526 cia2;          /* $DD00: VIC-Bank, serieller Bus, NMI */
    uint8_t sid[32];       /* SID-Stummel */

    uint8_t keys[8];       /* gedrückte Tasten: keys[Spalte] Bit Zeile */
    uint8_t joy[2];        /* Joystick 1 und 2 */
    uint32_t tod_acc;      /* Teiler für die 50-Hz-Impulse der TOD-Uhren */

    uint64_t cycle;
} c64;

void c64_init(c64 *m);
void c64_reset(c64 *m);

/* Lädt basic, kernal, chargen aus dir. Gibt 0 bei Erfolg zurück, sonst
 * steht in err, was fehlt. info erhält eine Zeile pro ROM (Name, CRC32). */
int c64_load_roms(c64 *m, const char *dir, char *err, size_t errlen,
                  char *info, size_t infolen);

void c64_tick(c64 *m);
void c64_run(c64 *m, uint64_t cycles);

/* Tasten (C64K_...), RESTORE (löst NMI aus), Joystick port 1 oder 2 */
void c64_key(c64 *m, int key, int down);
void c64_restore(c64 *m, int down);
void c64_joystick(c64 *m, int port, uint8_t bits);

/* Lädt ein .prg (2 Byte Ladeadresse + Daten) direkt ins RAM. Bei der
 * BASIC-Startadresse werden die BASIC-Zeiger gesetzt (wie nach LOAD).
 * Gibt 0 zurück, sonst -1. start/end: belegter Bereich (end exklusiv). */
int c64_load_prg(c64 *m, const uint8_t *data, size_t len, uint16_t *start, uint16_t *end);

/* Adresse des Bildschirmspeichers, den der VIC-II gerade zeigt */
uint16_t c64_screen_addr(const c64 *m);

/* Speicher aus Sicht der CPU, ohne Nebenwirkungen (I/O liefert Registerkopie). */
uint8_t c64_peek(const c64 *m, uint16_t addr);

#endif
