/*
 * test_vic.c – VIC-II ohne ROMs: Taktraub durch Badlines und Sprites,
 * Raster-IRQ-Zeitpunkt, Pixel in Text-, Bitmap- und Multicolor-Modus,
 * Rand, XSCROLL, Sprites mit Vergrößerung, Priorität und Kollisionen.
 */
#include "c64.h"

#include <stdio.h>
#include <string.h>

static c64 m;
static int fails;

static void check(const char *what, int ok)
{
    printf("%-52s %s\n", what, ok ? "ok" : "FEHLER");
    if (!ok) fails++;
}

/* Maschine ohne ROMs: nur RAM + I/O ($01 = $35), CPU in einer NOP-Schleife */
static void setup(void)
{
    c64_init(&m);
    c64_poke(&m, 0x0000, 0x2F);
    c64_poke(&m, 0x0001, 0x35);
    memset(&m.ram[0x1000], 0xEA, 0x200);                 /* NOP ... */
    m.ram[0x1200] = 0x4C; m.ram[0x1201] = 0x00; m.ram[0x1202] = 0x10;  /* JMP $1000 */
    m.cpu.p |= CPU_FLAG_I;
    cpu_set_pc(&m.cpu, 0x1000);
    memset(&m.ram[0x0400], 0x00, 1000);                  /* Zeichen 0 */
    memset(&m.ram[0x2000], 0x00, 0x800);                 /* Zeichensatz in RAM $2000 */
    memset(m.color, 0, sizeof m.color);
    c64_poke(&m, 0xD018, 0x18);                          /* Bildschirm $0400, Zeichen $2000 */
    c64_poke(&m, 0xD016, 0x08);                          /* CSEL, XSCROLL 0 */
    c64_poke(&m, 0xD011, 0x1B);                          /* DEN, RSEL, YSCROLL 3 */
    c64_poke(&m, 0xD020, 14);
    c64_poke(&m, 0xD021, 6);
}

static void to_frame_start(void)
{
    while (!(m.vic.raster == 0 && m.vic.cycle == VIC_CYCLES)) c64_tick(&m);
}

/* BA-Takte in einem ganzen Bild */
static int ba_cycles_per_frame(uint64_t *instr)
{
    to_frame_start();
    uint64_t i0 = m.cpu.instructions;
    int ba = 0;
    for (int k = 0; k < VIC_LINES * VIC_CYCLES; k++) {
        c64_tick(&m);
        ba += m.vic.ba;
    }
    if (instr) *instr = m.cpu.instructions - i0;
    return ba;
}

static void run_frames(int n)
{
    uint64_t f = m.vic.frames + (uint64_t)n;
    while (m.vic.frames < f) c64_tick(&m);
}

static uint8_t px(int x, int line)
{
    return vic_frame(&m.vic)[line * VIC_LINE_PIXELS + vic_fb_column(x)];
}

int main(void)
{
    uint64_t on, off;

    /* ---- Taktraub ---- */
    setup();
    run_frames(1);
    int ba_on = ba_cycles_per_frame(&on);
    c64_poke(&m, 0xD011, 0x0B);                          /* DEN aus */
    run_frames(1);
    int ba_off = ba_cycles_per_frame(&off);
    long diff = (long)off - (long)on;
    check("Badlines: 25 × 43 BA-Takte pro Bild", ba_on == 25 * 43 && ba_off == 0);
    check("Badlines bremsen die CPU (~537 NOPs weniger)", diff >= 530 && diff <= 545);

    m.ram[0x07F8] = 0x0F;
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(1);
    check("Sprite 0: 21 Zeilen × 5 BA-Takte", ba_cycles_per_frame(NULL) == 105);
    c64_poke(&m, 0xD015, 0x08);
    c64_poke(&m, 0xD007, 100);
    run_frames(1);
    check("Sprite 3: 21 Zeilen × 5 BA-Takte (über Zeilenende)", ba_cycles_per_frame(NULL) == 105);

    /* ---- Raster-IRQ ---- */
    setup();
    c64_poke(&m, 0xD012, 100);
    c64_poke(&m, 0xD01A, 0x01);
    to_frame_start();
    c64_poke(&m, 0xD019, 0x0F);                          /* alte Ereignisse quittieren */
    while (!m.vic.irq) c64_tick(&m);
    check("Raster-IRQ Zeile 100 in Takt 1", m.vic.raster == 100 && m.vic.cycle == 1);
    c64_poke(&m, 0xD019, 0x01);
    check("Quittieren über $D019 löscht den IRQ", !m.vic.irq);
    c64_poke(&m, 0xD012, 0);
    while (!m.vic.irq) c64_tick(&m);
    check("Raster-IRQ Zeile 0 erst in Takt 2", m.vic.raster == 0 && m.vic.cycle == 2);

    /* ---- Text, Rand, XSCROLL ---- */
    setup();
    for (int r = 0; r < 8; r++) m.ram[0x2008 + r] = 0x80;  /* Zeichen 1: linke Spalte */
    m.ram[0x0400] = 1;
    m.color[0] = 7;
    run_frames(2);
    check("Text: Zeichenpixel bei X 24, Zeile 51", px(24, 51) == 7 && px(24, 58) == 7);
    check("Text: Hintergrund daneben", px(25, 51) == 6 && px(24, 59) == 6);
    check("Rand links/oben/unten/rechts",
          px(23, 51) == 14 && px(24, 50) == 14 && px(24, 251) == 14 && px(344, 100) == 14
          && px(343, 100) == 6);
    c64_poke(&m, 0xD016, 0x0B);                          /* XSCROLL 3 */
    run_frames(2);
    check("XSCROLL 3 verschiebt um 3 Pixel", px(27, 51) == 7 && px(24, 51) == 6);
    c64_poke(&m, 0xD016, 0x00);                          /* 38 Spalten */
    c64_poke(&m, 0xD011, 0x13);                          /* 24 Zeilen */
    run_frames(2);
    check("38 Spalten / 24 Zeilen: breiterer Rand",
          px(30, 100) == 14 && px(31, 100) == 6 && px(335, 100) == 14 && px(100, 54) == 14
          && px(100, 55) == 6);

    /* ---- Bitmap und Multicolor ---- */
    setup();
    c64_poke(&m, 0xD011, 0x3B);                          /* BMM */
    m.ram[0x2000] = 0x80;
    m.ram[0x0400] = 0x25;
    run_frames(2);
    check("Bitmap: Farbe aus Bildschirmbyte (hi/lo)", px(24, 51) == 2 && px(25, 51) == 5);
    c64_poke(&m, 0xD016, 0x18);                          /* MCM */
    m.ram[0x2000] = 0x1B;                                /* 00 01 10 11 */
    m.color[0] = 9;
    run_frames(2);
    check("Multicolor-Bitmap: 4 Farben in Doppelpixeln",
          px(24, 51) == 6 && px(25, 51) == 6 && px(26, 51) == 2 && px(28, 51) == 5
          && px(30, 51) == 9 && px(31, 51) == 9);

    /* ---- Sprites ---- */
    setup();
    m.ram[0x07F8] = 0x0F;                                /* Daten bei $03C0 */
    memset(&m.ram[0x03C0], 0, 63);
    for (int r = 0; r < 21; r++) m.ram[0x03C0 + 3 * r] = 0xC0;
    c64_poke(&m, 0xD000, 100);
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD027, 1);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(2);
    check("Sprite: erste Zeile eine Rasterzeile unter Y",
          px(100, 100) == 6 && px(100, 101) == 1 && px(101, 101) == 1 && px(102, 101) == 6);
    check("Sprite: 21 Zeilen hoch", px(100, 121) == 1 && px(100, 122) == 6);
    c64_poke(&m, 0xD01D, 0x01);                          /* X doppelt */
    c64_poke(&m, 0xD017, 0x01);                          /* Y doppelt */
    run_frames(2);
    check("Sprite vergrößert: 4 Pixel breit, 42 Zeilen hoch",
          px(103, 101) == 1 && px(104, 101) == 6 && px(100, 142) == 1 && px(100, 143) == 6);

    /* Priorität und Kollision mit Text */
    setup();
    for (int r = 0; r < 8; r++) m.ram[0x2008 + r] = 0xFF;  /* Zeichen 1: voll */
    m.ram[0x0400] = 1;
    m.color[0] = 7;
    m.ram[0x07F8] = 0x0F;
    for (int r = 0; r < 21; r++) m.ram[0x03C0 + 3 * r] = 0x80;
    c64_poke(&m, 0xD000, 24);
    c64_poke(&m, 0xD001, 50);                            /* erste Zeile 51 */
    c64_poke(&m, 0xD027, 1);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(2);
    check("Sprite vor dem Text", px(24, 51) == 1);
    check("Kollision Sprite-Grafik: $D01F und IRQ-Bit 1",
          (vic_peek(&m.vic, 0x1F) & 1) && (vic_peek(&m.vic, 0x19) & 0x02));
    vic_read(&m.vic, 0x1F);
    check("Lesen von $D01F löscht", vic_peek(&m.vic, 0x1F) == 0);
    c64_poke(&m, 0xD01B, 0x01);                          /* hinter dem Text */
    run_frames(2);
    check("Sprite hinter dem Text", px(24, 51) == 7);

    /* Sprite-Sprite-Kollision */
    m.ram[0x07F9] = 0x0F;
    c64_poke(&m, 0xD002, 24);
    c64_poke(&m, 0xD003, 50);
    c64_poke(&m, 0xD015, 0x03);
    vic_read(&m.vic, 0x1E);
    run_frames(2);
    check("Kollision Sprite-Sprite: $D01E = %00000011", vic_peek(&m.vic, 0x1E) == 0x03);

    printf("VIC: %d Fehler\n", fails);
    return fails ? 1 : 0;
}
