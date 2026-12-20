/*
 * test_sid.c – tests the SID: pitch, envelope times, pulse width,
 * test bit, sync, OSC3/ENV3, noise, filter, digi via the volume,
 * differences 6581/8580.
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
    printf("%-52s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) fails++;
}

static void setup(void)
{
    sid_init(&s, CLOCK, RATE);
    nsmp = 0;
}

/* Run cycles and collect the samples */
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

/* 2 kHz pulse (voice 1) through the low-pass with cutoff register fc */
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

/* only toggle the volume, no voice */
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

/* Noise through band-pass, highest cutoff and resonance: does it stay bounded? */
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
    /* Pitch: $1D45 = 440 Hz at PAL clock */
    setup();
    sid_write(&s, 0x18, 0x0F);
    note(0, 0x1D45, 0x21, 0x00, 0xF0);
    run(CLOCK);
    int z = crossings(RATE / 10, RATE);
    check("Sawtooth $1D45 sounds at 440 Hz", z >= 394 && z <= 398);   /* 0.9 s */
    check("Output 44100 samples per second", nsmp >= RATE - 2 && nsmp <= RATE + 2);

    /* Attack 8 = 100 ms */
    setup();
    note(0, 0x1000, 0x21, 0x80, 0xF0);
    run(CLOCK / 20);
    int half = s.v[0].env;
    run(CLOCK / 20 + CLOCK / 100);
    check("Attack 100 ms: half after 50 ms, full after 110 ms",
          half >= 120 && half <= 132 && s.v[0].env == 255);

    /* decay to sustain, then release */
    setup();
    note(0, 0x1000, 0x21, 0x04, 0x80);                 /* decay 114 ms, sustain 8 */
    run(CLOCK);
    check("Decay ends at sustain level $88", s.v[0].env == 0x88);
    sid_write(&s, 0x06, 0x80);                          /* release 6 ms */
    sid_write(&s, 0x04, 0x20);                          /* gate off */
    run(CLOCK / 5);
    check("Release after gate off down to 0", s.v[0].env == 0);

    /* Pulse width: fraction of cycles with a high output */
    setup();
    note(0, 0x1000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x02, 0x00);
    sid_write(&s, 0x03, 0x04);                          /* PW $400 = 25 % */
    long high = 0, total = 4096;                        /* exactly one period */
    for (long i = 0; i < total; i++) { sid_tick(&s); high += sid_wave(&s, 0) == 0x0FFF; }
    check("Pulse width $400 gives 75 % high", high > total * 74 / 100 && high < total * 76 / 100);

    /* Test bit holds the oscillator at 0 */
    sid_write(&s, 0x04, 0x49);
    run(1000);
    check("Test bit: oscillator held at 0", s.v[0].acc == 0);

    /* Sync: voice 2 restarts with voice 1 */
    setup();
    note(0, 0x0800, 0x20, 0, 0);
    note(1, 0x1300, 0x22, 0, 0);
    int synced = 1;
    for (long i = 0; i < 200000; i++) {
        sid_tick(&s);
        if (s.v[0].msb_rise && s.v[1].acc != 0) synced = 0;
    }
    check("Hard sync resets voice 2", synced);

    /* OSC3 and ENV3 */
    setup();
    note(2, 0x4000, 0x21, 0x00, 0xF0);
    run(5000);
    uint8_t o1 = sid_read(&s, 0x1B);
    run(37);
    uint8_t o2 = sid_read(&s, 0x1B);
    check("OSC3 follows voice 3, ENV3 = envelope",
          o1 != o2 && sid_read(&s, 0x1C) == s.v[2].env && s.v[2].env > 0);

    /* Noise: many different values */
    setup();
    note(2, 0x2000, 0x81, 0x00, 0xF0);
    int seen[256] = {0}, distinct = 0;
    for (int i = 0; i < 20000; i++) {
        run(50);
        uint8_t v = sid_read(&s, 0x1B);
        if (!seen[v]++) distinct++;
    }
    check("Noise yields many different values", distinct > 200);

    /* Filter: 3.6 kHz pulse through low-pass with a low cutoff */
    setup();
    sid_write(&s, 0x18, 0x0F);
    note(0, 0xF000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x03, 0x08);
    run(CLOCK / 2);
    double r_direct = rms(RATE / 4, nsmp);
    setup();
    sid_write(&s, 0x18, 0x1F);                          /* LP, volume 15 */
    sid_write(&s, 0x17, 0x01);                          /* voice 1 into the filter */
    sid_write(&s, 0x15, 0x00);
    sid_write(&s, 0x16, 0x10);                          /* 6581 ~230 Hz, 8580 ~770 Hz */
    note(0, 0xF000, 0x41, 0x00, 0xF0);
    sid_write(&s, 0x03, 0x08);
    run(CLOCK / 2);
    double r_lp = rms(RATE / 4, nsmp);
    printf("  (RMS direct %.0f, with low-pass %.0f)\n", r_direct, r_lp);
    check("Low-pass clearly attenuates 3.6 kHz", r_direct > 1000 && r_lp < r_direct * 0.2);

    /* Digi: only change the volume, no voice */
    setup();
    for (int i = 0; i < 2000; i++) {
        sid_write(&s, 0x18, (i & 1) ? 0x0F : 0x00);
        run(CLOCK / 2000);
    }
    check("Volume changes alone produce sound (digi)", rms(RATE / 10, nsmp) > 500);

    /* 6581 and 8580 */
    setup();
    check("Default is the 6581, reset keeps the model",
          s.model == SID_6581 && (sid_set_model(&s, SID_8580), sid_reset(&s), s.model == SID_8580));
    double lp81 = lowpass_rms(SID_6581, 0x200), lp85 = lowpass_rms(SID_8580, 0x200);
    printf("  (Low-pass at fc $200: 6581 RMS %.0f, 8580 RMS %.0f)\n", lp81, lp85);
    check("6581: filter much darker at mid register", lp85 > 1000 && lp81 < lp85 * 0.5);
    double d81 = digi_rms(SID_6581), d85 = digi_rms(SID_8580);
    printf("  (Digi: 6581 RMS %.0f, 8580 RMS %.0f)\n", d81, d85);
    check("8580: digi via volume nearly silent", d81 > 500 && d85 < d81 * 0.15);
    check("Filter stable at highest cutoff and resonance",
          filter_stable(SID_6581) && filter_stable(SID_8580));

    printf("SID: %d failed\n", fails);
    return fails ? 1 : 0;
}
