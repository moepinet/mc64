/*
 * via6522.c – MOS 6522 VIA (see via6522.h).
 */
#include "via6522.h"

#include <string.h>

static void update_irq(via6522 *v)
{
    v->irq = (v->ifr & v->ier & 0x7F) != 0;
}

void via_init(via6522 *v, via_port_fn port_in, void *ctx)
{
    memset(v, 0, sizeof *v);
    v->port_in = port_in;
    v->ctx = ctx;
    via_reset(v);
}

void via_reset(via6522 *v)
{
    via_port_fn fn = v->port_in;
    void *ctx = v->ctx;
    uint16_t t1c = v->t1c, t1l = v->t1l, t2c = v->t2c;
    uint8_t t2l = v->t2l, sr = v->sr;
    memset(v, 0, sizeof *v);
    v->port_in = fn;
    v->ctx = ctx;
    v->t1c = t1c; v->t1l = t1l; v->t2c = t2c; v->t2l = t2l;   /* not reset on the chip */
    v->sr = sr;
    v->ca1 = v->cb1 = 1;
    v->ca2_hs = v->cb2_hs = 1;
}

uint8_t via_pa_out(const via6522 *v)
{
    return (uint8_t)(v->ora | ~v->ddra);
}

uint8_t via_pb_out(const via6522 *v)
{
    return (uint8_t)(v->orb | ~v->ddrb);
}

static int c2_level(uint8_t mode, uint8_t hs)
{
    switch (mode) {
    case 4: case 5: return hs;              /* handshake, pulse */
    case 6: return 0;                       /* manual low */
    case 7: return 1;                       /* manual high */
    default: return 1;                      /* input */
    }
}

int via_ca2_out(const via6522 *v)
{
    return c2_level((v->pcr >> 1) & 7, v->ca2_hs);
}

int via_cb2_out(const via6522 *v)
{
    return c2_level((v->pcr >> 5) & 7, v->cb2_hs);
}

static uint8_t pins_a(const via6522 *v)
{
    uint8_t out = via_pa_out(v);
    return v->port_in ? (uint8_t)(out & v->port_in(v->ctx, 0, out)) : out;
}

static uint8_t pins_b(const via6522 *v)
{
    uint8_t out = via_pb_out(v);
    return v->port_in ? (uint8_t)(out & v->port_in(v->ctx, 1, out)) : out;
}

static uint8_t read_a(const via6522 *v)
{
    return (v->acr & 0x01) ? v->ila : pins_a(v);
}

static uint8_t read_b(const via6522 *v)
{
    uint8_t in = (v->acr & 0x02) ? v->ilb : pins_b(v);
    return (uint8_t)((v->orb & v->ddrb) | (in & ~v->ddrb));
}

/* access to port A or B with handshake: clears CA1/CB1 and CA2/CB2 (unless
 * CA2/CB2 is an independent interrupt input), starts handshake/pulse */
static void port_access(via6522 *v, int b)
{
    uint8_t mode = b ? (uint8_t)((v->pcr >> 5) & 7) : (uint8_t)((v->pcr >> 1) & 7);
    uint8_t clear = b ? VIA_IFR_CB1 : VIA_IFR_CA1;
    if (mode != 1 && mode != 3) clear |= b ? VIA_IFR_CB2 : VIA_IFR_CA2;
    v->ifr &= (uint8_t)~clear;
    if (mode == 4 || mode == 5) {
        if (b) v->cb2_hs = 0;
        else v->ca2_hs = 0;
    }
    update_irq(v);
}

uint8_t via_peek(const via6522 *v, uint8_t reg)
{
    switch (reg & 15) {
    case 0: return read_b(v);
    case 1: case 15: return read_a(v);
    case 2: return v->ddrb;
    case 3: return v->ddra;
    case 4: return (uint8_t)(v->t1c & 0xFF);
    case 5: return (uint8_t)(v->t1c >> 8);
    case 6: return (uint8_t)(v->t1l & 0xFF);
    case 7: return (uint8_t)(v->t1l >> 8);
    case 8: return (uint8_t)(v->t2c & 0xFF);
    case 9: return (uint8_t)(v->t2c >> 8);
    case 10: return v->sr;
    case 11: return v->acr;
    case 12: return v->pcr;
    case 13: return (uint8_t)(v->ifr | ((v->ifr & v->ier & 0x7F) ? 0x80 : 0));
    default: return (uint8_t)(v->ier | 0x80);
    }
}

uint8_t via_read(via6522 *v, uint8_t reg)
{
    uint8_t r = via_peek(v, reg);
    switch (reg & 15) {
    case 0: port_access(v, 1); break;
    case 1: port_access(v, 0); break;
    case 4: v->ifr &= (uint8_t)~VIA_IFR_T1; update_irq(v); break;
    case 8: v->ifr &= (uint8_t)~VIA_IFR_T2; update_irq(v); break;
    case 10: v->ifr &= (uint8_t)~VIA_IFR_SR; update_irq(v); break;
    }
    return r;
}

void via_write(via6522 *v, uint8_t reg, uint8_t val)
{
    switch (reg & 15) {
    case 0: v->orb = val; port_access(v, 1); break;
    case 1: v->ora = val; port_access(v, 0); break;
    case 15: v->ora = val; break;
    case 2: v->ddrb = val; break;
    case 3: v->ddra = val; break;
    case 4: case 6: v->t1l = (uint16_t)((v->t1l & 0xFF00) | val); break;
    case 5:
        v->t1l = (uint16_t)((v->t1l & 0x00FF) | val << 8);
        v->t1c = v->t1l;
        v->t1_load = 1;
        v->t1_reload = 0;
        v->t1_armed = 1;
        v->ifr &= (uint8_t)~VIA_IFR_T1;
        update_irq(v);
        break;
    case 7:
        v->t1l = (uint16_t)((v->t1l & 0x00FF) | val << 8);
        v->ifr &= (uint8_t)~VIA_IFR_T1;
        update_irq(v);
        break;
    case 8: v->t2l = val; break;
    case 9:
        v->t2c = (uint16_t)(v->t2l | val << 8);
        v->t2_load = 1;
        v->t2_armed = 1;
        v->ifr &= (uint8_t)~VIA_IFR_T2;
        update_irq(v);
        break;
    case 10: v->sr = val; v->ifr &= (uint8_t)~VIA_IFR_SR; update_irq(v); break;
    case 11: v->acr = val; break;
    case 12: v->pcr = val; break;
    case 13: v->ifr &= (uint8_t)~(val & 0x7F); update_irq(v); break;
    case 14:
        if (val & 0x80) v->ier |= (uint8_t)(val & 0x7F);
        else v->ier &= (uint8_t)~(val & 0x7F);
        update_irq(v);
        break;
    }
}

void via_tick(via6522 *v)
{
    /* timer 1: N, N-1, ..., 0, $FFFF, N, ... (period N+2), reload in both modes */
    if (v->t1_load) {
        v->t1_load = 0;
    } else if (v->t1_reload) {
        v->t1_reload = 0;
        v->t1c = v->t1l;
    } else if (v->t1c == 0) {
        v->t1c = 0xFFFF;
        v->t1_reload = 1;
        if (v->t1_armed) {
            v->ifr |= VIA_IFR_T1;
            update_irq(v);
        }
        if (!(v->acr & 0x40)) v->t1_armed = 0;   /* one-shot: once per start */
    } else {
        v->t1c--;
    }

    /* timer 2: one-shot, keeps counting down after the underflow */
    if (v->t2_load) {
        v->t2_load = 0;
    } else if (!(v->acr & 0x20)) {
        if (v->t2c == 0 && v->t2_armed) {
            v->ifr |= VIA_IFR_T2;
            v->t2_armed = 0;
            update_irq(v);
        }
        v->t2c--;
    }

    /* pulse output: low for one cycle only */
    if (((v->pcr >> 1) & 7) == 5) v->ca2_hs = 1;
    if (((v->pcr >> 5) & 7) == 5) v->cb2_hs = 1;
}

void via_ca1(via6522 *v, int level)
{
    level = level != 0;
    if (level == v->ca1) return;
    v->ca1 = (uint8_t)level;
    if (level != (v->pcr & 0x01)) return;      /* not the active edge */
    if (v->acr & 0x01) v->ila = pins_a(v);
    if (((v->pcr >> 1) & 7) == 4) v->ca2_hs = 1;
    v->ifr |= VIA_IFR_CA1;
    update_irq(v);
}

void via_cb1(via6522 *v, int level)
{
    level = level != 0;
    if (level == v->cb1) return;
    v->cb1 = (uint8_t)level;
    if (level != ((v->pcr >> 4) & 0x01)) return;
    if (v->acr & 0x02) v->ilb = pins_b(v);
    if (((v->pcr >> 5) & 7) == 4) v->cb2_hs = 1;
    v->ifr |= VIA_IFR_CB1;
    update_irq(v);
}
