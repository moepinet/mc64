/*
 * sid6581.c – simple custom SID.
 *
 * Per cycle: oscillators (phase + frequency), noise generator, sync,
 * envelopes, mixing of the three voices (waveform - $800) × envelope,
 * filter, volume with DC offset. Per sample: average of those cycles,
 * high-pass against DC offset, 16 bit into the ring buffer. So register
 * writes (filter sweeps, volume digis) take effect in the cycle they happen.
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
    return any ? out : v->dac;                               /* no waveform: DAC holds */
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

/* ---------- Analog model (own, after the public circuit descriptions) ----------
 *
 * The filter is a two-integrator loop (state variable). On the 6581 each
 * integrator's resistor is a MOSFET in triode, a voltage-controlled resistor
 * whose gate voltage comes from the cutoff DAC. Its conductance follows a
 * smooth curve of the gate overdrive (exponential below the threshold,
 * linear above, EKV-like), and the overdrive shrinks with the signal at the
 * transistor: the cutoff moves with the signal, which is the 6581's
 * distortion. The amplifiers are NMOS inverters, not op-amps: their outputs
 * saturate softly. The DACs are R-2R ladders whose 2R/R ratio is not exactly
 * 2 on the 6581 (uneven steps). The 8580 is close to ideal: linear DACs,
 * linear cutoff, saturation only at large levels. All values are own
 * estimates, fitted to the known curves (cutoff ~220 Hz to ~14 kHz on the
 * 6581, 30 Hz to 12 kHz on the 8580); no reSID code or tables. */

#define VCR_N     2048
#define VCR_LO    -1.5f      /* gate overdrive range of the table */
#define VCR_SPAN  3.0f
#define VT_6581   0.5f       /* threshold in DAC units (0..1) */
#define SIG_6581  0.08f      /* overdrive lost per unit of signal */

static float vcr_hz[VCR_N + 1];          /* 6581: cutoff over the gate overdrive */
static float wave_dac[2][4096];          /* waveform DAC per model, -1..1 */
static float cut_dac_6581[2048];         /* 6581 cutoff DAC, 0..1 */
static int tables_ready;

/* Output of an n-bit R-2R ladder with 2R/R ratio r, 0..1 */
static void ladder(float *out, int bits, float r)
{
    float w[12], sum = 0;
    for (int i = 0; i < bits; i++) { w[i] = powf(r, (float)(i - (bits - 1))); sum += w[i]; }
    for (int code = 0; code < (1 << bits); code++) {
        float v = 0;
        for (int i = 0; i < bits; i++) if (code & (1 << i)) v += w[i];
        out[code] = v / sum;
    }
}

static void build_tables(void)
{
    if (tables_ready) return;
    const float slope = 0.06f, floor_hz = 220.0f, k = 27600.0f;
    for (int i = 0; i <= VCR_N; i++) {
        float x = VCR_LO + VCR_SPAN * (float)i / VCR_N;
        vcr_hz[i] = floor_hz + k * slope * log1pf(expf(x / slope));
    }
    static float tmp[4096];
    ladder(tmp, 12, 2.05f);                               /* 6581: slightly uneven */
    for (int c = 0; c < 4096; c++) wave_dac[SID_6581][c] = 2.0f * tmp[c] - 1.0f;
    ladder(tmp, 12, 2.0f);                                /* 8580: linear */
    for (int c = 0; c < 4096; c++) wave_dac[SID_8580][c] = 2.0f * tmp[c] - 1.0f;
    ladder(cut_dac_6581, 11, 2.2f);
    tables_ready = 1;
}

/* 6581: cutoff in Hz for a gate overdrive (table, linear interpolation) */
static inline float cutoff_vcr(float x)
{
    float p = (x - VCR_LO) * ((float)VCR_N / VCR_SPAN);
    if (p <= 0) return vcr_hz[0];
    if (p >= (float)VCR_N) return vcr_hz[VCR_N];
    int i = (int)p;
    float t = p - (float)i;
    return vcr_hz[i] + t * (vcr_hz[i + 1] - vcr_hz[i]);
}

/* Soft saturation of an amplifier stage near its rails: exactly linear up
 * to 60 % of the limit (it acts on the integrator states every cycle, so it
 * must not leak at normal levels), then a rational tanh shape up to lim */
static inline float soft_clip(float x, float lim)
{
    float knee = 0.6f * lim, a = x < 0 ? -x : x;
    if (a <= knee) return x;
    float r = lim - knee, t = (a - knee) / r;
    float y = t >= 3.0f ? 1.0f : t * (27.0f + t * t) / (27.0f + 9.0f * t * t);
    return x < 0 ? -(knee + r * y) : knee + r * y;
}

static void push_sample(sid6581 *s, int16_t x)
{
    s->buf[s->head] = x;
    s->head = (s->head + 1) % SID_BUF;
    if (s->head == s->tail) s->tail = (s->tail + 1) % SID_BUF;   /* drop the oldest */
}

/* Filter parameters for the cutoff and resonance registers: on the 8580 the
 * coefficient at the system clock, on the 6581 the cutoff DAC voltage (the
 * coefficient follows from it and the signal every cycle) */
static void update_filter(sid6581 *s)
{
    unsigned fc = (unsigned)((s->reg[0x15] & 0x07) | s->reg[0x16] << 3);
    int is8580 = s->model == SID_8580;
    if (is8580) s->fc_f = 2.0f * sinf(3.14159265f * (30.0f + (float)fc * 5.8f) / (float)s->clock_hz);
    else        s->fc_f = cut_dac_6581[fc];
    float res = (float)(s->reg[0x17] >> 4) / 15.0f;
    s->fc_q = 1.4f - res * (is8580 ? 1.2f : 0.8f);         /* 6581: weaker resonance */
}

/* One cycle of the analog part: filter, mixer with DC offset, volume */
static void analog_cycle(sid6581 *s, float in_f, float in_d)
{
    uint8_t mode = s->reg[0x18];
    float hp;
    if (s->model == SID_8580) {
        const float lim = 3.0f;
        s->lp = soft_clip(s->lp + s->fc_f * s->bp, lim);
        hp = soft_clip(in_f - s->lp - s->fc_q * s->bp, lim);
        s->bp = soft_clip(s->bp + s->fc_f * hp, lim);
    } else {
        /* each integrator's resistor sees the signal at its input */
        const float lim = 1.5f, w = 6.2831853f / (float)s->clock_hz;
        float f2 = w * cutoff_vcr(s->fc_f - VT_6581 - SIG_6581 * s->bp);
        s->lp = soft_clip(s->lp + f2 * s->bp, lim);
        hp = soft_clip(in_f - s->lp - s->fc_q * s->bp, lim);
        float f1 = w * cutoff_vcr(s->fc_f - VT_6581 - SIG_6581 * hp);
        s->bp = soft_clip(s->bp + f1 * hp, lim);
    }
    float out_f = ((mode & 0x10) ? s->lp : 0) + ((mode & 0x20) ? s->bp : 0)
                  + ((mode & 0x40) ? hp : 0);
    /* DC offset of the mixer: volume changes alone are audible,
     * on the 8580 only very faintly */
    float dc = s->model == SID_8580 ? -0.02f : -0.25f;
    float y = (out_f + in_d + dc) * (float)(mode & 0x0F) * (1.0f / 15.0f);
    s->out_lp1 += s->out_a * (y - s->out_lp1);              /* output low-pass, 2 poles */
    s->out_lp2 += s->out_a * (s->out_lp1 - s->out_lp2);
    s->acc_out += s->out_lp2;
    s->acc_n++;
}

static void make_sample(sid6581 *s)
{
    float mix = s->acc_n ? s->acc_out / (float)s->acc_n : 0.0f;
    s->acc_out = 0;
    s->acc_n = 0;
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

    float filt = 0, direct = 0;
    uint8_t route = s->reg[0x17], mode = s->reg[0x18];
    const float *dac = wave_dac[s->model == SID_8580 ? SID_8580 : SID_6581];
    for (int n = 0; n < 3; n++) {
        sid_voice *v = &s->v[n];
        uint8_t ctrl = VREG(s, n, 4);
        env_tick(s, n);
        uint16_t w = sid_wave(s, n);
        if (ctrl & 0xF0) v->dac = w;
        if ((ctrl & 0x80) && (ctrl & 0x70)) {
            /* noise combined with another waveform: the bits the AND pulled
             * low are cleared in the shift register too */
            static const uint8_t tap[8] = { 0, 2, 5, 9, 11, 14, 18, 20 };
            for (int b = 0; b < 8; b++)
                if (!(w & (0x010 << b))) v->lfsr &= ~(1u << tap[b]);
        }
        float o = dac[w] * (float)v->env * (1.0f / 255.0f);   /* 1.0 = one voice at full scale */
        if (route & (1 << n)) filt += o;
        else if (!(n == 2 && (mode & 0x80))) direct += o;   /* 3OFF */
    }
    analog_cycle(s, filt, direct);
    if (s->bus_ttl && --s->bus_ttl == 0) s->bus = 0;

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
    default:   return s->bus;                               /* write-only: last value written */
    }
}

void sid_write(sid6581 *s, uint8_t reg, uint8_t val)
{
    reg &= 0x1F;
    s->bus = val;
    s->bus_ttl = s->model == SID_8580 ? 700000 : 8000;
    if (reg > 0x18) return;
    uint8_t old = s->reg[reg];
    s->reg[reg] = val;
    if (reg >= 0x15 && reg <= 0x17) update_filter(s);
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
    build_tables();
    memset(s, 0, sizeof *s);
    s->clock_hz = clock_hz;
    s->sample_rate = sample_rate;
    s->out_a = 1.0f - expf(-2.0f * 3.14159265f * 16000.0f / (float)clock_hz);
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
    s->out_lp1 = s->out_lp2 = 0;
    s->bus = 0;
    s->bus_ttl = 0;
    s->phase = 0;
    s->acc_out = 0;
    s->acc_n = 0;
    s->head = s->tail = 0;
    update_filter(s);
}

void sid_set_model(sid6581 *s, int model)
{
    s->model = model == SID_8580 ? SID_8580 : SID_6581;
    update_filter(s);
}
