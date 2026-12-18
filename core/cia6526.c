/*
 * cia6526.c – MOS 6526 CIA.
 *
 * Reihenfolge im C64: im Takt n schreibt/liest erst die CPU, dann läuft
 * cia_tick(). Daraus ergeben sich diese Verzögerungen:
 *   - START im Takt n  -> erstes Herunterzählen im Takt n+2
 *   - LOAD  im Takt n  -> Zähler = Latch im Takt n+1 (dort kein Zählen)
 *   - Unterlauf im Takt n -> IRQ-Ausgang ab Takt n+1
 * Ein Timer mit Latch N läuft alle N+1 Takte über (Zähler N..0, beim
 * Zählen von 0 aus: Unterlauf und Neuladen).
 * Die feinen Grenzfälle sind noch nicht gegen Lorenz' Testsuite geprüft.
 */
#include "cia6526.h"

#include <string.h>

enum {
    CR_START = 0x01, CR_PBON = 0x02, CR_TOGGLE = 0x04, CR_ONESHOT = 0x08,
    CR_LOAD = 0x10, CRA_SPOUT = 0x40, CRA_TOD50 = 0x80, CRB_ALARM = 0x80
};

static void event(cia6526 *c, uint8_t flag)
{
    c->icr_data |= flag;
    if (c->icr_mask & flag) c->irq_pipe |= 0x01;
}

static void timer_tick(cia_timer *t, int phi2)
{
    t->underflow = 0;
    if (t->pipe_load & 1) {
        t->counter = t->latch;
    } else if (t->pipe_count & 1) {
        if (t->counter == 0) {
            t->underflow = 1;
            t->counter = t->latch;
            t->toggle ^= 1;
            if (t->cr & CR_ONESHOT) {
                t->cr &= (uint8_t)~CR_START;
                t->pipe_count = 0;
            }
        } else {
            t->counter--;
        }
    }
    t->pipe_load >>= 1;
    t->pipe_count >>= 1;
    if ((t->cr & CR_START) && phi2) t->pipe_count |= 0x02;
}

static void write_cr(cia_timer *t, uint8_t v)
{
    if ((v & CR_START) && !(t->cr & CR_START)) t->toggle = 1;
    if (v & CR_LOAD) t->pipe_load |= 0x02;
    t->cr = v & (uint8_t)~CR_LOAD;
}

static uint8_t bcd_inc(uint8_t v)
{
    v++;
    if ((v & 0x0F) > 9) v = (uint8_t)(v + 6);
    return v;
}

static void tod_advance(cia6526 *c)
{
    c->tod[0] = (uint8_t)((c->tod[0] + 1) & 0x0F);
    if (c->tod[0] <= 9) return;
    c->tod[0] = 0;
    c->tod[1] = bcd_inc(c->tod[1]);
    if (c->tod[1] < 0x60) return;
    c->tod[1] = 0;
    c->tod[2] = bcd_inc(c->tod[2]);
    if (c->tod[2] < 0x60) return;
    c->tod[2] = 0;
    uint8_t h = c->tod[3] & 0x1F, pm = c->tod[3] & 0x80;
    if (h == 0x11) { h = 0x12; pm ^= 0x80; }
    else if (h == 0x12) h = 0x01;
    else h = bcd_inc(h);
    c->tod[3] = (uint8_t)(h | pm);
}

/* ---------- öffentliche Funktionen ---------- */

void cia_init(cia6526 *c, cia_port_fn port_in, void *ctx)
{
    memset(c, 0, sizeof *c);
    c->port_in = port_in;
    c->ctx = ctx;
    cia_reset(c);
}

void cia_reset(cia6526 *c)
{
    cia_port_fn fn = c->port_in;
    void *ctx = c->ctx;
    memset(c, 0, sizeof *c);
    c->port_in = fn;
    c->ctx = ctx;
    c->ta.latch = c->ta.counter = 0xFFFF;
    c->tb.latch = c->tb.counter = 0xFFFF;
    c->tod[3] = 0x01;
}

uint8_t cia_pa_out(const cia6526 *c)
{
    return (uint8_t)(c->pra | (uint8_t)~c->ddra);
}

uint8_t cia_pb_out(const cia6526 *c)
{
    uint8_t v = (uint8_t)(c->prb | (uint8_t)~c->ddrb);
    if (c->ta.cr & CR_PBON) {
        int bit = (c->ta.cr & CR_TOGGLE) ? c->ta.toggle : c->ta.underflow;
        v = (uint8_t)((v & ~0x40) | (bit ? 0x40 : 0));
    }
    if (c->tb.cr & CR_PBON) {
        int bit = (c->tb.cr & CR_TOGGLE) ? c->tb.toggle : c->tb.underflow;
        v = (uint8_t)((v & ~0x80) | (bit ? 0x80 : 0));
    }
    return v;
}

static uint8_t port_pins(const cia6526 *c, int port)
{
    uint8_t pa = cia_pa_out(c), pb = cia_pb_out(c);
    uint8_t ext = c->port_in ? c->port_in(c->ctx, port, pa, pb) : 0xFF;
    return (uint8_t)((port ? pb : pa) & ext);
}

uint8_t cia_peek(const cia6526 *c, uint8_t reg)
{
    switch (reg & 0x0F) {
    case 0x0: return port_pins(c, 0);
    case 0x1: return port_pins(c, 1);
    case 0x2: return c->ddra;
    case 0x3: return c->ddrb;
    case 0x4: return (uint8_t)(c->ta.counter & 0xFF);
    case 0x5: return (uint8_t)(c->ta.counter >> 8);
    case 0x6: return (uint8_t)(c->tb.counter & 0xFF);
    case 0x7: return (uint8_t)(c->tb.counter >> 8);
    case 0x8: return c->tod_latched ? c->tod_latch[0] : c->tod[0];
    case 0x9: return c->tod_latched ? c->tod_latch[1] : c->tod[1];
    case 0xA: return c->tod_latched ? c->tod_latch[2] : c->tod[2];
    case 0xB: return c->tod_latched ? c->tod_latch[3] : c->tod[3];
    case 0xC: return c->sdr;
    case 0xD: return (uint8_t)(c->icr_data | (c->irq ? 0x80 : 0));
    case 0xE: return c->ta.cr;
    default:  return c->tb.cr;
    }
}

uint8_t cia_read(cia6526 *c, uint8_t reg)
{
    uint8_t v = cia_peek(c, reg);
    switch (reg & 0x0F) {
    case 0x8:
        c->tod_latched = 0;
        break;
    case 0xB:
        if (!c->tod_latched) {
            memcpy(c->tod_latch, c->tod, sizeof c->tod);
            c->tod_latched = 1;
        }
        break;
    case 0xD:
        c->icr_data = 0;
        c->irq = 0;
        c->irq_pipe = 0;
        break;
    default:
        break;
    }
    return v;
}

void cia_write(cia6526 *c, uint8_t reg, uint8_t v)
{
    switch (reg & 0x0F) {
    case 0x0: c->pra = v; break;
    case 0x1: c->prb = v; break;
    case 0x2: c->ddra = v; break;
    case 0x3: c->ddrb = v; break;
    case 0x4: c->ta.latch = (uint16_t)((c->ta.latch & 0xFF00) | v); break;
    case 0x5:
        c->ta.latch = (uint16_t)((c->ta.latch & 0x00FF) | (v << 8));
        if (!(c->ta.cr & CR_START)) c->ta.pipe_load |= 0x02;
        break;
    case 0x6: c->tb.latch = (uint16_t)((c->tb.latch & 0xFF00) | v); break;
    case 0x7:
        c->tb.latch = (uint16_t)((c->tb.latch & 0x00FF) | (v << 8));
        if (!(c->tb.cr & CR_START)) c->tb.pipe_load |= 0x02;
        break;
    case 0x8: case 0x9: case 0xA: case 0xB: {
        static const uint8_t mask[4] = { 0x0F, 0x7F, 0x7F, 0x9F };
        int i = (reg & 0x0F) - 0x8;
        if (c->tb.cr & CRB_ALARM) {
            c->alarm[i] = v & mask[i];
        } else {
            c->tod[i] = v & mask[i];
            if (i == 3) c->tod_stopped = 1;
            if (i == 0) { c->tod_stopped = 0; c->tod_pulses = 0; }
        }
        break;
    }
    case 0xC:
        c->sdr = v;
        if (c->ta.cr & CRA_SPOUT) c->sdr_shift = 16;
        break;
    case 0xD:
        if (v & 0x80) c->icr_mask |= v & 0x1F;
        else c->icr_mask &= (uint8_t)~(v & 0x1F);
        if ((c->icr_data & c->icr_mask) && !c->irq) c->irq_pipe |= 0x02;
        break;
    case 0xE: write_cr(&c->ta, v); break;
    default:  write_cr(&c->tb, v); break;
    }
}

void cia_tick(cia6526 *c)
{
    if (c->irq_pipe & 1) c->irq = 1;
    c->irq_pipe >>= 1;

    timer_tick(&c->ta, !(c->ta.cr & 0x20));      /* CNT-Zählung: kein Signal */
    if (c->ta.underflow) {
        event(c, CIA_ICR_TA);
        if (c->sdr_shift && --c->sdr_shift == 0) event(c, CIA_ICR_SDR);
    }

    int tb_mode = (c->tb.cr >> 5) & 0x03;        /* 0 = Takt, 2/3 = TA-Unterläufe */
    if (tb_mode >= 2 && (c->tb.cr & CR_START) && c->ta.underflow) c->tb.pipe_count |= 0x01;
    timer_tick(&c->tb, tb_mode == 0);
    if (c->tb.underflow) event(c, CIA_ICR_TB);
}

void cia_tod_pulse(cia6526 *c)
{
    if (c->tod_stopped) return;
    if (++c->tod_pulses < ((c->ta.cr & CRA_TOD50) ? 5 : 6)) return;
    c->tod_pulses = 0;
    tod_advance(c);
    if (memcmp(c->tod, c->alarm, sizeof c->tod) == 0) event(c, CIA_ICR_ALARM);
}

void cia_flag(cia6526 *c)
{
    event(c, CIA_ICR_FLAG);
}
