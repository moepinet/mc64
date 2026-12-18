/*
 * vic6569.h – MOS 6569 VIC-II (PAL), ein Takt pro vic_tick().
 *
 * Nach Christian Bauer, "The MOS 6567/6569 video controller (VIC-II) and
 * its application in the Commodore 64": 63 Takte × 312 Zeilen, 8 Pixel pro
 * Takt. Badlines, Rand-Flipflops, alle Grafikmodi, Sprites mit DMA nach
 * Bauers Regeln, Kollisionen, Raster-IRQ. BA (= CPU anhalten) wird pro Takt
 * berechnet.
 *
 * Bildspeicher: 312 Zeilen × 504 Pixel in Taktreihenfolge (Spalte 0 =
 * Takt 1 = X-Koordinate $194). Sichtbarer Ausschnitt: VIC_VIEW_*.
 */
#ifndef VIC6569_H
#define VIC6569_H

#include <stdint.h>

#define VIC_LINES        312
#define VIC_CYCLES       63
#define VIC_LINE_PIXELS  504

/* üblicher sichtbarer Ausschnitt 384 × 272, Anzeigefenster bei (32, 35) */
#define VIC_VIEW_X0      92
#define VIC_VIEW_Y0      16
#define VIC_VIEW_W       384
#define VIC_VIEW_H       272

/* Speicherzugriff des VIC: 14-Bit-Adresse innerhalb der aktuellen Bank */
typedef uint8_t (*vic_mem_fn)(void *ctx, uint16_t addr14);

typedef struct vic6569 {
    uint8_t reg[64];        /* Register wie geschrieben */

    uint16_t raster;        /* Rasterzeile 0..311 */
    uint8_t cycle;          /* Takt in der Zeile 1..63 */
    uint16_t raster_cmp;
    uint8_t raster_match;   /* Vergleich war schon wahr (Flanke) */
    uint8_t irq_latch;      /* $D019 Bits 0-3 */
    uint8_t irq;            /* IRQ-Ausgang */

    /* Videologik */
    uint16_t vc, vcbase;
    uint8_t rc, vmli;
    uint8_t display;        /* 1 = Display-, 0 = Idle-Zustand */
    uint8_t badline;
    uint8_t den_latch;      /* DEN war in Zeile $30 gesetzt */
    uint16_t matrix[40];    /* Videomatrix-Zeile: Farbe << 8 | Zeichen */
    uint8_t ba;             /* 1 = BA low, CPU hält bei Lesezugriffen */

    /* Rand */
    uint8_t main_ff, vert_ff;

    /* Sprites */
    uint8_t mc[8], mcbase[8], ptr[8];
    uint8_t exp_ff;         /* Bitmasken je Sprite */
    uint8_t dma;
    uint8_t disp;
    uint32_t sdata[8];      /* 24 Bit aus den s-Zugriffen */
    uint32_t shift[8];      /* Schieberegister der laufenden Ausgabe */
    int16_t spos[8];        /* Ausgabeposition in Pixeln, -1 = wartet */
    uint8_t ss_coll, sb_coll;

    /* Grafikdaten der Zeile nach X: Farbe 0-15 oder 16+n = Hintergrund n */
    uint8_t gfx_col[VIC_LINE_PIXELS];
    uint8_t gfx_fg[VIC_LINE_PIXELS];

    uint8_t fb[2][VIC_LINES * VIC_LINE_PIXELS];
    uint8_t cur;            /* Puffer, in den gerade gezeichnet wird */
    uint64_t frames;        /* fertige Bilder */

    vic_mem_fn mem;
    void *ctx;
    const uint8_t *color_ram;
} vic6569;

void vic_init(vic6569 *v, vic_mem_fn mem, void *ctx, const uint8_t *color_ram);
void vic_reset(vic6569 *v);

void vic_tick(vic6569 *v);  /* ein Takt (Phase 1: Zugriffe, Logik, 8 Pixel) */

uint8_t vic_read(vic6569 *v, uint8_t reg);         /* mit Nebenwirkungen */
uint8_t vic_peek(const vic6569 *v, uint8_t reg);
void vic_write(vic6569 *v, uint8_t reg, uint8_t val);

/* zuletzt fertiges Bild (VIC_LINES × VIC_LINE_PIXELS Farbnummern) */
const uint8_t *vic_frame(const vic6569 *v);

/* Spalte im Bildspeicher für eine X-Koordinate */
int vic_fb_column(int x);

/* Pepto-Palette, RGB */
extern const uint8_t vic_palette[16][3];

#endif
