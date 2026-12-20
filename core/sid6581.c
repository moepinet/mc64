/*
 * sid6581.c – simple custom SID.
 *
 * Per cycle: oscillators (phase + frequency), noise generator, sync,
 * envelopes, mixing of the three voices (waveform - $800) × envelope.
 * Per sample (average over the cycles since the last sample): filter,
 * volume, high-pass against DC offset, 16 bit into the ring buffer.
 */
#include "sid6581.h"

#include <math.h>
#include <string.h>

enum { ATTACK, DECAY_SUSTAIN, RELEASE };

/* Cycles per envelope step for each register value (attack 2 ms ... 8 s for
 * 256 steps; decay/release three times as long via the exponential divider) */
static const uint16_t rate_period[16] = {
    9, 32, 63, 95, 149, 220, 267, 313, 392, 977, 1954, 3126, 3907, 11720, 19532, 31251
};

#define VREG(s, n, r) ((s)->reg[(n) * 7 + (r)])

/* Exponential divider: the quieter, the slower the envelope decays */
static uint8_t exp_period_for(uint8_t e)
{
    if (e == 0) return 1;
    if (e <= 0x06) return 30;
    if (e <= 0x0E) return 16;
    if (e <= 0x1A) return 8;
    if (e <= 0x36) return 4;
    if (e <= 0x5D) return 2;
    return 1;
}

uint16_t sid_wave(const sid6581 *s, int n)
{
    const sid_voice *v = &s->v[n];
    uint8_t ctrl = VREG(s, n, 4);
    uint32_t acc = v->acc;
    uint16_t out = 0x0FFF;
    int any = 0;
    if (ctrl & 0x10) {                                      /* triangle */
        uint32_t msb = acc & 0x800000;
        if (ctrl & 0x04) msb ^= s->v[(n + 2) % 3].acc & 0x800000;   /* ring modulation */
        out &= (uint16_t)(((msb ? ~acc : acc) >> 11) & 0x0FFF);
        any = 1;
    }
    if (ctrl & 0x20) {                                      /* sawtooth */
        out &= (uint16_t)(acc >> 12);
        any = 1;
    }
    if (ctrl & 0x40) {                                      /* pulse */
        uint16_t pw = (uint16_t)(VREG(s, n, 2) | (VREG(s, n, 3) & 0x0F) << 8);
        out &= ((ctrl & 0x08) || (acc >> 12) >= pw) ? 0x0FFF : 0;
        any = 1;
    }
    if (ctrl & 0x80) {                                      /* noise */
        uint32_t r = v->lfsr;
        out &= (uint16_t)(((r >> 9) & 0x800) | ((r >> 8) & 0x400) | ((r >> 5) & 0x200)
                          | ((r >> 3) & 0x100) | ((r >> 2) & 0x080) | ((r << 1) & 0x040)
                          | ((r << 3) & 0x020) | ((r << 4) & 0x010));
        any = 1;
    }
    return any ? out : 0;
}

static void env_tick(sid6581 *s, int n)
{
    sid_voice *v = &s->v[n];
    /* 15-bit counter, compared for equality: a smaller new value
     * makes it run past 32768 first (the well-known ADSR bug) */
    if (++v->rate_counter & 0x8000) v->rate_counter = (v->rate_counter + 1) & 0x7FFF;
    if (v->rate_counter != v->rate_period) return;
    v->rate_counter = 0;
    if (v->state != ATTACK && ++v->exp_counter != v->exp_period) return;
    v->exp_counter = 0;
    switch (v->state) {
    case ATTACK:
        if (++v->env == 0xFF) {
            v->state = DECAY_SUSTAIN;
            v->rate_period = rate_period[VREG(s, n, 5) & 0x0F];
        }
        break;
    case DECAY_SUSTAIN: {
        uint8_t sustain = (uint8_t)((VREG(s, n, 6) >> 4) * 0x11);
        if (v->env > sustain) v->env--;
        break;
    }
    default:
        if (v->env) v->env--;
        break;
    }
    v->exp_period = exp_period_for(v->env);
}

/* Cutoff of a typical 6581: almost flat for a long stretch at the bottom
 * (~220 Hz), steep in the middle, up to about 14 kHz at the top. Own
 * approximation as an S curve; real chips vary a lot. */
static float cutoff_6581(unsigned fc)
{
    const float s0 = 1.0f / (1.0f + expf(6.0f)), s1 = 1.0f / (1.0f + expf(-4.0f));
    float x = (float)fc / 2047.0f;
    float sg = 1.0f / (1.0f + expf(-10.0f * (x - 0.6f)));
    return 220.0f + 13800.0f * (sg - s0) / (s1 - s0);
}

static void push_sample(sid6581 *s, int16_t x)
{
    s->buf[s->head] = x;
    s->head = (s->head + 1) % SID_BUF;
    if (s->head == s->tail) s->tail = (s->tail + 1) % SID_BUF;   /* drop the oldest */
}

static void make_sample(sid6581 *s)
{
    float n = s->acc_n ? (float)s->acc_n : 1.0f;
    float in_f = (float)s->acc_filt / n / 524288.0f;      /* 1.0 = one voice at full scale */
    float in_d = (float)s->acc_direct / n / 524288.0f;
    s->acc_filt = s->acc_direct = 0;
    s->acc_n = 0;

    uint8_t mode = s->reg[0x18];
    unsigned fc = (unsigned)((s->reg[0x15] & 0x07) | s->reg[0x16] << 3);
    int is8580 = s->model == SID_8580;
    float hz = is8580 ? 30.0f + (float)fc * 5.8f           /* 8580: straight, 30 Hz .. 12 kHz */
                      : cutoff_6581(fc);
    float f = 2.0f * sinf(3.14159265f * hz / (2.0f * (float)s->sample_rate));
    if (f > 0.95f) f = 0.95f;                              /* otherwise the filter becomes unstable */
    float res = (float)(s->reg[0x17] >> 4) / 15.0f;
    float q = 1.4f - res * (is8580 ? 1.2f : 0.8f);         /* 6581: weaker resonance */
    float hp = 0;
    for (int k = 0; k < 2; k++) {                          /* 2× oversampled */
        s->lp += f * s->bp;
        hp = in_f - s->lp - q * s->bp;
        s->bp += f * hp;
    }
    float out_f = ((mode & 0x10) ? s->lp : 0) + ((mode & 0x20) ? s->bp : 0)
                  + ((mode & 0x40) ? hp : 0);

    /* DC offset of the mixer: volume changes alone are audible,
     * on the 8580 only very faintly */
    float dc = is8580 ? -0.02f : -0.25f;
    float mix = (out_f + in_d + dc) * (float)(mode & 0x0F) / 15.0f;
    float y = mix - s->dc_x + 0.995f * s->dc_y;
    s->dc_x = mix;
    s->dc_y = y;

    float v = y * 7000.0f;                                 /* some headroom against clipping */
    if (v > 32767.0f) v = 32767.0f;
    if (v < -32768.0f) v = -32768.0f;
    push_sample(s, (int16_t)v);
}

void sid_tick(sid6581 *s)
{
    for (int n = 0; n < 3; n++) {
        sid_voice *v = &s->v[n];
        uint8_t ctrl = VREG(s, n, 4);
        if (ctrl & 0x08) {                                  /* TEST holds the oscillator */
            v->acc = 0;
            v->msb_rise = 0;
            continue;
        }
        uint32_t prev = v->acc;
        v->acc = (prev + (uint32_t)(VREG(s, n, 0) | VREG(s, n, 1) << 8)) & 0xFFFFFF;
        v->msb_rise = !(prev & 0x800000) && (v->acc & 0x800000);
        if (!(prev & 0x080000) && (v->acc & 0x080000)) {    /* clock the noise */
            uint32_t bit = ((v->lfsr >> 22) ^ (v->lfsr >> 17)) & 1;
            v->lfsr = ((v->lfsr << 1) | bit) & 0x7FFFFF;
        }
    }
    for (int n = 0; n < 3; n++) {                           /* hard sync */
        if ((VREG(s, n, 4) & 0x02) && s->v[(n + 2) % 3].msb_rise) s->v[n].acc = 0;
    }

    int32_t filt = 0, direct = 0;
    uint8_t route = s->reg[0x17], mode = s->reg[0x18];
    for (int n = 0; n < 3; n++) {
        env_tick(s, n);
        int32_t o = ((int32_t)sid_wave(s, n) - 0x800) * s->v[n].env;
        if (route & (1 << n)) filt += o;
        else if (!(n == 2 && (mode & 0x80))) direct += o;   /* 3OFF */
    }
    s->acc_filt += filt;
    s->acc_direct += direct;
    s->acc_n++;

    s->phase += s->sample_rate;
    if (s->phase >= s->clock_hz) {
        s->phase -= s->clock_hz;
        make_sample(s);
    }
}

uint8_t sid_read(const sid6581 *s, uint8_t reg)
{
    switch (reg & 0x1F) {
    case 0x19: case 0x1A: return 0xFF;                      /* no paddles */
    case 0x1B: return (uint8_t)(sid_wave(s, 2) >> 4);       /* OSC3 */
    case 0x1C: return s->v[2].env;                          /* ENV3 */
    default:   return 0x00;                                 /* write-only */
    }
}

void sid_write(sid6581 *s, uint8_t reg, uint8_t val)
{
    reg &= 0x1F;
    if (reg > 0x18) return;
    uint8_t old = s->reg[reg];
    s->reg[reg] = val;
    if (reg >= 21) return;
    int n = reg / 7;
    sid_voice *v = &s->v[n];
    switch (reg % 7) {
    case 4:
        if (!(old & 0x01) && (val & 0x01)) {                /* gate on: attack */
            v->state = ATTACK;
            v->rate_period = rate_period[VREG(s, n, 5) >> 4];
        } else if ((old & 0x01) && !(val & 0x01)) {         /* gate off: release */
            v->state = RELEASE;
            v->rate_period = rate_period[VREG(s, n, 6) & 0x0F];
        }
        if (val & 0x08) v->lfsr = 0x7FFFF8;
        break;
    case 5:
        if (v->state == ATTACK) v->rate_period = rate_period[val >> 4];
        else if (v->state == DECAY_SUSTAIN) v->rate_period = rate_period[val & 0x0F];
        break;
    case 6:
        if (v->state == RELEASE) v->rate_period = rate_period[val & 0x0F];
        break;
    default:
        break;
    }
}

int sid_read_samples(sid6581 *s, int16_t *out, int max)
{
    int n = 0;
    while (n < max && s->tail != s->head) {
        out[n++] = s->buf[s->tail];
        s->tail = (s->tail + 1) % SID_BUF;
    }
    return n;
}

void sid_init(sid6581 *s, uint32_t clock_hz, uint32_t sample_rate)
{
    memset(s, 0, sizeof *s);
    s->clock_hz = clock_hz;
    s->sample_rate = sample_rate;
    sid_reset(s);
}

void sid_reset(sid6581 *s)
{
    memset(s->reg, 0, sizeof s->reg);
    for (int n = 0; n < 3; n++) {
        sid_voice *v = &s->v[n];
        memset(v, 0, sizeof *v);
        v->lfsr = 0x7FFFF8;
        v->state = RELEASE;
        v->rate_period = rate_period[0];
        v->exp_period = 1;
    }
    s->lp = s->bp = 0;
    s->dc_x = s->dc_y = 0;
    s->phase = 0;
    s->acc_filt = s->acc_direct = 0;
    s->acc_n = 0;
    s->head = s->tail = 0;
}

void sid_set_model(sid6581 *s, int model)
{
    s->model = model == SID_8580 ? SID_8580 : SID_6581;
}
