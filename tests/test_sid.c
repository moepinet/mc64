/*
 * test_sid.c – prüft den SID: Tonhöhe, Hüllkurvenzeiten, Pulsbreite,
 * Test-Bit, Sync, OSC3/ENV3, Rauschen, Filter, Digi über die Lautstärke,
 * Unterschiede 6581/8580.
 */
#include "sid6581.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define CLOCK 985248
#define RATE  44100

static sid6581 s;
static int fails;
static int16_t smp[RATE * 3];
static int nsmp;

static void check(const char *what, int ok)
{
    printf("%-52s %s\n", what, ok ? "ok" : "FEHLER");
    if (!ok) fails++;
}

static void setup(void)
{
    sid_init(&s, CLOCK, RATE);
    nsmp = 0;
}

/* Takte laufen lassen und die Samples sammeln */
static void run(long cycles)
{
    for (long i = 0; i < cycles; i++) {
        sid_tick(&s);
        if ((i & 1023) == 0 && nsmp < (int)(sizeof smp / sizeof smp[0]))
            nsmp += sid_read_samples(&s, smp + nsmp, (int)(sizeof smp / sizeof smp[0]) - nsmp);
    }
    if (nsmp < (int)(sizeof smp / sizeof smp[0]))
        nsmp += sid_read_samples(&s, smp + nsmp, (int)(sizeof smp / sizeof smp[0]) - nsmp);
}

static int crossings(int from, int to)
{
    int n = 0;
    for (int i = from + 1; i < to; i++) if (smp[i - 1] < 0 && smp[i] >= 0) n++;
    return n;
}

static double rms(int from, int to)
{
    double a = 0;
    for (int i = from; i < to; i++) a += (double)smp[i] * smp[i];
    return sqrt(a / (to - from));
}

static void note(int voice, unsigned freq, uint8_t ctrl, uint8_t ad, uint8_t sr)
{
    int b = voice * 7;
    sid_write(&s, (uint8_t)(b + 0), freq & 0xFF);
    sid_write(&s, (uint8_t)(b + 1), (uint8_t)(freq >> 8));
    sid_write(&s, (uint8_t)(b + 5), ad);
    sid_write(&s, (uint8_t)(b + 6), sr);
    sid_write(&s, (uint8_t)(b + 4), ctrl);
}

/* 2-kHz-Rechteck (Stimme 1) durch den Tiefpass mit Grenzregister fc */
static double lowpass_rms(int model, unsigned fc)
{
    setup();
    sid_set_model(&s, model);
    sid_write(&s, 0x18, 0x1F);
    sid_write(&s, 0x17, 0x01);
    sid_write(&s, 0x15, fc & 7);
    sid_write(&s, 0x16, (uint8_t)(fc >> 3));
    note(0, 0x8509, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x03, 0x08);
    run(CLOCK / 2);
    return rms(RATE / 4, nsmp);
}

/* nur die Lautstärke umschalten, keine Stimme */
static double digi_rms(int model)
{
    setup();
    sid_set_model(&s, model);
    for (int i = 0; i < 2000; i++) {
        sid_write(&s, 0x18, (i & 1) ? 0x0F : 0x00);
        run(CLOCK / 2000);
    }
    return rms(RATE / 10, nsmp);
}

/* Rauschen durch Bandpass, höchste Grenze und Resonanz: bleibt es begrenzt? */
static int filter_stable(int model)
{
    setup();
    sid_set_model(&s, model);
    sid_write(&s, 0x18, 0x2F);
    sid_write(&s, 0x17, 0xF1);
    sid_write(&s, 0x15, 0x07);
    sid_write(&s, 0x16, 0xFF);
    note(0, 0xFFFF, 0x81, 0x00, 0xF0);
    run(CLOCK / 2);
    double r = rms(RATE / 4, nsmp);
    return r == r && r < 20000;
}

int main(void)
{
    /* Tonhöhe: $1D45 = 440 Hz bei PAL-Takt */
    setup();
    sid_write(&s, 0x18, 0x0F);
    note(0, 0x1D45, 0x21, 0x00, 0xF0);
    run(CLOCK);
    int z = crossings(RATE / 10, RATE);
    check("Sägezahn $1D45 klingt mit 440 Hz", z >= 394 && z <= 398);   /* 0,9 s */
    check("Ausgabe 44100 Samples pro Sekunde", nsmp >= RATE - 2 && nsmp <= RATE + 2);

    /* Attack 8 = 100 ms */
    setup();
    note(0, 0x1000, 0x21, 0x80, 0xF0);
    run(CLOCK / 20);
    int half = s.v[0].env;
    run(CLOCK / 20 + CLOCK / 100);
    check("Attack 100 ms: nach 50 ms halb, nach 110 ms voll",
          half >= 120 && half <= 132 && s.v[0].env == 255);

    /* Decay auf Sustain, dann Release */
    setup();
    note(0, 0x1000, 0x21, 0x04, 0x80);                 /* Decay 114 ms, Sustain 8 */
    run(CLOCK);
    check("Decay endet auf dem Sustain-Pegel $88", s.v[0].env == 0x88);
    sid_write(&s, 0x06, 0x80);                          /* Release 6 ms */
    sid_write(&s, 0x04, 0x20);                          /* Gate aus */
    run(CLOCK / 5);
    check("Release nach Gate aus bis 0", s.v[0].env == 0);

    /* Pulsbreite: Anteil der Takte mit hohem Ausgang */
    setup();
    note(0, 0x1000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x02, 0x00);
    sid_write(&s, 0x03, 0x04);                          /* PW $400 = 25 % */
    long high = 0, total = 4096;                        /* genau eine Periode */
    for (long i = 0; i < total; i++) { sid_tick(&s); high += sid_wave(&s, 0) == 0x0FFF; }
    check("Pulsbreite $400 ergibt 75 % hoch", high > total * 74 / 100 && high < total * 76 / 100);

    /* Test-Bit hält den Oszillator auf 0 */
    sid_write(&s, 0x04, 0x49);
    run(1000);
    check("Test-Bit: Oszillator steht auf 0", s.v[0].acc == 0);

    /* Sync: Stimme 2 startet mit Stimme 1 neu */
    setup();
    note(0, 0x0800, 0x20, 0, 0);
    note(1, 0x1300, 0x22, 0, 0);
    int synced = 1;
    for (long i = 0; i < 200000; i++) {
        sid_tick(&s);
        if (s.v[0].msb_rise && s.v[1].acc != 0) synced = 0;
    }
    check("Hard-Sync setzt Stimme 2 zurück", synced);

    /* OSC3 und ENV3 */
    setup();
    note(2, 0x4000, 0x21, 0x00, 0xF0);
    run(5000);
    uint8_t o1 = sid_read(&s, 0x1B);
    run(37);
    uint8_t o2 = sid_read(&s, 0x1B);
    check("OSC3 folgt Stimme 3, ENV3 = Hüllkurve",
          o1 != o2 && sid_read(&s, 0x1C) == s.v[2].env && s.v[2].env > 0);

    /* Rauschen: viele verschiedene Werte */
    setup();
    note(2, 0x2000, 0x81, 0x00, 0xF0);
    int seen[256] = {0}, distinct = 0;
    for (int i = 0; i < 20000; i++) {
        run(50);
        uint8_t v = sid_read(&s, 0x1B);
        if (!seen[v]++) distinct++;
    }
    check("Rauschen liefert viele verschiedene Werte", distinct > 200);

    /* Filter: 3,6 kHz Rechteck durch Tiefpass mit niedriger Grenze */
    setup();
    sid_write(&s, 0x18, 0x0F);
    note(0, 0xF000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x03, 0x08);
    run(CLOCK / 2);
    double r_direct = rms(RATE / 4, nsmp);
    setup();
    sid_write(&s, 0x18, 0x1F);                          /* LP, Lautstärke 15 */
    sid_write(&s, 0x17, 0x01);                          /* Stimme 1 ins Filter */
    sid_write(&s, 0x15, 0x00);
    sid_write(&s, 0x16, 0x10);                          /* 6581 ~230 Hz, 8580 ~770 Hz */
    note(0, 0xF000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x03, 0x08);
    run(CLOCK / 2);
    double r_lp = rms(RATE / 4, nsmp);
    printf("  (RMS direkt %.0f, mit Tiefpass %.0f)\n", r_direct, r_lp);
    check("Tiefpass dämpft 3,6 kHz deutlich", r_direct > 1000 && r_lp < r_direct * 0.2);

    /* Digi: nur Lautstärke wechseln, keine Stimme */
    setup();
    for (int i = 0; i < 2000; i++) {
        sid_write(&s, 0x18, (i & 1) ? 0x0F : 0x00);
        run(CLOCK / 2000);
    }
    check("Lautstärkewechsel allein ergeben Ton (Digi)", rms(RATE / 10, nsmp) > 500);

    /* 6581 und 8580 */
    setup();
    check("Vorgabe ist der 6581, Reset behält das Modell",
          s.model == SID_6581 && (sid_set_model(&s, SID_8580), sid_reset(&s), s.model == SID_8580));
    double lp81 = lowpass_rms(SID_6581, 0x200), lp85 = lowpass_rms(SID_8580, 0x200);
    printf("  (Tiefpass bei fc $200: 6581 RMS %.0f, 8580 RMS %.0f)\n", lp81, lp85);
    check("6581: Filter bei mittlerem Register viel dunkler", lp85 > 1000 && lp81 < lp85 * 0.5);
    double d81 = digi_rms(SID_6581), d85 = digi_rms(SID_8580);
    printf("  (Digi: 6581 RMS %.0f, 8580 RMS %.0f)\n", d81, d85);
    check("8580: Digi über die Lautstärke fast stumm", d81 > 500 && d85 < d81 * 0.15);
    check("Filter stabil bei höchster Grenze und Resonanz",
          filter_stable(SID_6581) && filter_stable(SID_8580));

    printf("SID: %d Fehler\n", fails);
    return fails ? 1 : 0;
}
