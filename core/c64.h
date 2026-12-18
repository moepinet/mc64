/*
 * c64.h – C64 (PAL): Speicher, Banking über den Prozessorport, ROMs.
 * VIC-II, CIA und SID sind in Etappe 1 nur Stummel (Register, Rasterzähler).
 */
#ifndef C64_H
#define C64_H

#include <stddef.h>
#include <stdint.h>

#include "cpu6510.h"

#define C64_PAL_HZ          985248
#define C64_PAL_LINES       312
#define C64_PAL_LINE_CYCLES 63

enum { C64_IRQ_CIA1 = 1, C64_IRQ_VIC = 2 };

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

    /* CIA- und SID-Stummel */
    uint8_t cia1[16];
    uint8_t cia2[16];
    uint8_t sid[32];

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

/* Speicher aus Sicht der CPU, ohne Nebenwirkungen (I/O liefert Registerkopie). */
uint8_t c64_peek(const c64 *m, uint16_t addr);

#endif
