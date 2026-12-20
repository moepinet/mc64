/*
 * c64.h – C64 (PAL): Speicher, Banking über den Prozessorport, ROMs.
 * CPU, CIA 1/2, VIC-II, SID, Tastatur, Joysticks, Diskette in Laufwerk 8
 * (LOAD/SAVE über das KERNAL, ohne 1541-Emulation) und Spielstände.
 */
#ifndef C64_H
#define C64_H

#include <stddef.h>
#include <stdint.h>

#include "cia6526.h"
#include "cpu6510.h"
#include "sid6581.h"
#include "vic6569.h"

#define C64_PAL_HZ          985248
#define C64_PAL_LINES       312
#define C64_PAL_LINE_CYCLES 63
#define C64_SAMPLE_RATE     44100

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

    vic6569 vic;           /* $D000: Videochip */

    cia6526 cia1;          /* $DC00: Tastatur, Joysticks, IRQ */
    cia6526 cia2;          /* $DD00: VIC-Bank, serieller Bus, NMI */
    sid6581 sid;           /* $D400: Klangchip */

    uint8_t keys[8];       /* gedrückte Tasten: keys[Spalte] Bit Zeile */
    uint8_t joy[2];        /* Joystick 1 und 2 */
    uint32_t tod_acc;      /* Teiler für die 50-Hz-Impulse der TOD-Uhren */

    uint64_t cycle;

    struct d64 *disk;      /* Diskette in Laufwerk 8 (gehört dem Aufrufer) oder NULL */
    int disk_result;       /* letztes SAVE: 1 = gespeichert, -1 = voll, -2 = Name ungültig */
} c64;

void c64_init(c64 *m);
void c64_reset(c64 *m);

/* Lädt basic, kernal, chargen aus dir. Gibt 0 bei Erfolg zurück, sonst
 * steht in err, was fehlt. info erhält eine Zeile pro ROM (Name, CRC32). */
int c64_load_roms(c64 *m, const char *dir, char *err, size_t errlen,
                  char *info, size_t infolen);

/* Art einer ROM-Datei nach Inhalt (für beliebige Dateinamen, z. B. auf dem
 * iPhone): 4 KB = Zeichensatz, 8 KB mit "CBMBASIC" = BASIC, 8 KB mit
 * RESET-Vektor ab $E000 = KERNAL, 16 KB = BASIC und KERNAL hintereinander. */
enum { C64_ROM_UNKNOWN, C64_ROM_BASIC, C64_ROM_KERNAL, C64_ROM_CHARGEN, C64_ROM_BASIC_KERNAL };
int c64_rom_kind(const uint8_t *data, size_t len);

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

/* Diskette einlegen (NULL = auswerfen). LOAD und SAVE auf Gerät 8 laufen
 * dann sofort über das Abbild: Das KERNAL zeigt noch "SEARCHING FOR" und
 * "LOADING"/"SAVING", die Daten kommen ohne seriellen Bus. Andere Zugriffe
 * (OPEN, eigene Schnelllader der Spiele) sehen weiter kein Laufwerk. */
void c64_attach_disk(c64 *m, struct d64 *d);

/* Spielstand: der ganze Zustand außer ROMs und Diskette. Nur mit derselben
 * Programmversion lesbar (Größe und Version stehen im Kopf). */
size_t c64_snapshot_size(void);
int c64_snapshot_save(const c64 *m, uint8_t *out, size_t len);   /* 0 = gut */
int c64_snapshot_load(c64 *m, const uint8_t *in, size_t len);    /* 0 = gut, -1 = passt nicht */

/* Adresse des Bildschirmspeichers, den der VIC-II gerade zeigt */
uint16_t c64_screen_addr(const c64 *m);

/* Schreiben wie die CPU (mit Banking und I/O) */
void c64_poke(c64 *m, uint16_t addr, uint8_t val);

/* Speicher aus Sicht der CPU, ohne Nebenwirkungen (I/O liefert Registerkopie). */
uint8_t c64_peek(const c64 *m, uint16_t addr);

#endif
