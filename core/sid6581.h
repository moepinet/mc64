/*
 * sid6581.h – simple custom SID (MOS 6581/8580), not reSID.
 *
 * Everything runs per system cycle: three voices with a 24-bit oscillator,
 * triangle, sawtooth, pulse, noise (combined waveforms as AND; noise
 * combined with another waveform clears bits of its shift register),
 * sync and ring modulation, ADSR with the datasheet timings (exponential
 * decay, ADSR bug through the 15-bit counter), state-variable filter
 * (low-, band-, high-pass, resonance), volume with DC offset (so that
 * digis via $D418 are audible, at any rate). Without a waveform the DAC
 * keeps its last value. Reading a write-only register returns the last
 * value written to the SID, which fades after a while (6581 ~8 ms, 8580
 * ~0.7 s, own estimate). Output: low-pass at about 16 kHz per cycle (like
 * the output stage, and against aliasing), then 16-bit mono samples, each
 * the average of the cycles since the previous one.
 *
 * Two models, each with an own analog model (see sid6581.c): 6581 (old
 * C64) with a transistor as voltage-controlled resistor in the filter
 * (S-shaped cutoff curve that moves with the signal: distortion), softly
 * saturating stages, uneven DAC steps, weaker resonance and a large DC
 * offset (digis loud); 8580 (C64C) close to ideal: straight filter curve,
 * strong resonance, almost no DC offset. No reSID code.
 */
#ifndef SID6581_H
#define SID6581_H

#include <stdint.h>

#define SID_BUF 16384      /* samples in the ring buffer */

enum { SID_6581 = 0, SID_8580 = 1 };

typedef struct sid_voice {
    uint32_t acc;          /* phase accumulator, 24 bit */
    uint32_t lfsr;         /* noise generator, 23 bit */
    uint8_t msb_rise;      /* bit 23 rose in this cycle (for sync) */

    uint16_t dac;          /* last waveform output (held without a waveform) */
    uint8_t env;           /* envelope 0..255 */
    uint8_t state;         /* 0 Attack, 1 Decay/Sustain, 2 Release */
    uint16_t rate_counter;
    uint16_t rate_period;
    uint8_t exp_counter;
    uint8_t exp_period;
} sid_voice;

typedef struct sid6581 {
    uint8_t reg[32];
    sid_voice v[3];

    /* filter (state variable, per cycle) */
    float lp, bp;
    float fc_f, fc_q;      /* 8580: coefficient, 6581: cutoff DAC voltage; resonance */
    float dc_x, dc_y;      /* high-pass against DC at the output */
    float out_lp1, out_lp2, out_a;  /* output low-pass (~16 kHz, 2 poles, per cycle) */
    uint8_t model;         /* SID_6581 (default) or SID_8580; reset keeps it */

    uint8_t bus;           /* last value written (read back from write-only registers) */
    uint32_t bus_ttl;      /* cycles until it has faded */

    /* sampling */
    uint32_t clock_hz, sample_rate;
    uint32_t phase;        /* Bresenham counter cycle -> sample */
    float acc_out;         /* sum of the output since the last sample */
    uint32_t acc_n;

    int16_t buf[SID_BUF];
    uint32_t head, tail;   /* ring buffer: write at head, read at tail */
} sid6581;

void sid_init(sid6581 *s, uint32_t clock_hz, uint32_t sample_rate);
void sid_reset(sid6581 *s);
void sid_set_model(sid6581 *s, int model);

void sid_tick(sid6581 *s);                    /* one system cycle */
uint8_t sid_read(const sid6581 *s, uint8_t reg);
void sid_write(sid6581 *s, uint8_t reg, uint8_t val);

/* Fetch finished samples; returns the count. */
int sid_read_samples(sid6581 *s, int16_t *out, int max);

/* current 12-bit waveform of a voice (for tests and OSC3) */
uint16_t sid_wave(const sid6581 *s, int voice);

#endif
