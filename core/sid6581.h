/*
 * sid6581.h – simple custom SID (MOS 6581/8580), not reSID.
 *
 * Three voices with a 24-bit oscillator (per cycle), triangle, sawtooth,
 * pulse, noise (combined waveforms as AND), sync and ring modulation,
 * ADSR with the datasheet timings (exponential decay, ADSR bug through the
 * 15-bit counter), state-variable filter (low-, band-, high-pass,
 * resonance), volume with DC offset (so that digis via $D418 are audible).
 * Output: 16-bit mono samples.
 *
 * Two models: 6581 (old C64) with a crooked filter curve, weaker
 * resonance and a large DC offset (digis loud), 8580 (C64C) with a
 * straight filter curve, strong resonance and almost no DC offset.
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

    /* filter (state variable, 2× oversampled) */
    float lp, bp;
    float dc_x, dc_y;      /* high-pass against DC at the output */
    uint8_t model;         /* SID_6581 (default) or SID_8580; reset keeps it */

    /* sampling */
    uint32_t clock_hz, sample_rate;
    uint32_t phase;        /* Bresenham counter cycle -> sample */
    int64_t acc_filt, acc_direct;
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
