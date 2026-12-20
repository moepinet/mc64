/*
 * sid6581.h – einfacher eigener SID (MOS 6581/8580), kein reSID.
 *
 * Drei Stimmen mit 24-Bit-Oszillator (pro Takt), Dreieck, Sägezahn,
 * Rechteck, Rauschen (kombinierte Wellenformen als UND), Sync und
 * Ringmodulation, ADSR mit den Zeiten des Datenblatts (Abklingen
 * exponentiell, ADSR-Fehler durch 15-Bit-Zähler), Zustandsvariablen-Filter
 * (Tief-, Band-, Hochpass, Resonanz), Lautstärke mit Gleichspannungsanteil
 * (damit Digis über $D418 klingen). Ausgabe: 16-Bit-Mono-Samples.
 *
 * Zwei Modelle: 6581 (alter C64) mit krummer Filterkurve, schwächerer
 * Resonanz und großem Gleichspannungsanteil (Digis laut), 8580 (C64C) mit
 * gerader Filterkurve, starker Resonanz und fast ohne Gleichspannung.
 */
#ifndef SID6581_H
#define SID6581_H

#include <stdint.h>

#define SID_BUF 16384      /* Samples im Ringpuffer */

enum { SID_6581 = 0, SID_8580 = 1 };

typedef struct sid_voice {
    uint32_t acc;          /* Phasenakkumulator, 24 Bit */
    uint32_t lfsr;         /* Rauschgenerator, 23 Bit */
    uint8_t msb_rise;      /* Bit 23 ist in diesem Takt gestiegen (für Sync) */

    uint8_t env;           /* Hüllkurve 0..255 */
    uint8_t state;         /* 0 Attack, 1 Decay/Sustain, 2 Release */
    uint16_t rate_counter;
    uint16_t rate_period;
    uint8_t exp_counter;
    uint8_t exp_period;
} sid_voice;

typedef struct sid6581 {
    uint8_t reg[32];
    sid_voice v[3];

    /* Filter (Zustandsvariablen, 2-fach überabgetastet) */
    float lp, bp;
    float dc_x, dc_y;      /* Hochpass gegen Gleichspannung am Ausgang */
    uint8_t model;         /* SID_6581 (Vorgabe) oder SID_8580; Reset behält ihn */

    /* Abtastung */
    uint32_t clock_hz, sample_rate;
    uint32_t phase;        /* Bresenham-Zähler Takt -> Sample */
    int64_t acc_filt, acc_direct;
    uint32_t acc_n;

    int16_t buf[SID_BUF];
    uint32_t head, tail;   /* Ringpuffer: schreiben bei head, lesen bei tail */
} sid6581;

void sid_init(sid6581 *s, uint32_t clock_hz, uint32_t sample_rate);
void sid_reset(sid6581 *s);
void sid_set_model(sid6581 *s, int model);

void sid_tick(sid6581 *s);                    /* ein Systemtakt */
uint8_t sid_read(const sid6581 *s, uint8_t reg);
void sid_write(sid6581 *s, uint8_t reg, uint8_t val);

/* Fertige Samples abholen; gibt die Anzahl zurück. */
int sid_read_samples(sid6581 *s, int16_t *out, int max);

/* aktuelle 12-Bit-Wellenform einer Stimme (für Tests und OSC3) */
uint16_t sid_wave(const sid6581 *s, int voice);

#endif
