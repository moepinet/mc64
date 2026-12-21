/*
 * via6522.h – MOS 6522 VIA, one cycle per via_tick() (the 1541 has two).
 *
 * Ports A/B with data direction, input latching on CA1/CB1, timer 1
 * (one-shot or free-running, reload from the latch, period N+2 cycles),
 * timer 2 (one-shot), interrupt flags and enable, CA2/CB2 as outputs
 * (manual, handshake, pulse) or interrupt inputs. The shift register only
 * stores its value (the 1541 does not use it).
 *
 * Like the CIA, the ports read the levels at the pins: the owner says via
 * port_in() which lines are pulled to 0 from outside. On port B, pins set
 * as outputs read back the output register, as on the real chip.
 */
#ifndef VIA6522_H
#define VIA6522_H

#include <stdint.h>

enum {
    VIA_IFR_CA2 = 0x01, VIA_IFR_CA1 = 0x02, VIA_IFR_SR = 0x04, VIA_IFR_CB2 = 0x08,
    VIA_IFR_CB1 = 0x10, VIA_IFR_T2 = 0x20, VIA_IFR_T1 = 0x40
};

/* External levels: bit = 0 means pulled to 0 from outside. port 0 = A, 1 = B;
 * out: what the VIA itself drives on that port (inputs = 1). */
typedef uint8_t (*via_port_fn)(void *ctx, int port, uint8_t out);

typedef struct via6522 {
    uint8_t ora, orb, ddra, ddrb;
    uint8_t ila, ilb;       /* input latches (ACR bits 0/1) */
    uint16_t t1c, t1l;      /* timer 1 counter and latch */
    uint16_t t2c;           /* timer 2 counter */
    uint8_t t2l;            /* timer 2 latch (low byte only) */
    uint8_t t1_armed;       /* one-shot: interrupt at the next underflow */
    uint8_t t2_armed;
    uint8_t t1_load;        /* counter was just loaded: no count in this cycle */
    uint8_t t1_reload;      /* underflow happened: reload from the latch next */
    uint8_t t2_load;
    uint8_t sr, acr, pcr;
    uint8_t ifr, ier;
    uint8_t ca1, cb1;       /* input levels last seen */
    uint8_t ca2_hs, cb2_hs; /* handshake/pulse output level */
    uint8_t irq;            /* IRQ output active */

    via_port_fn port_in;
    void *ctx;
} via6522;

void via_init(via6522 *v, via_port_fn port_in, void *ctx);
void via_reset(via6522 *v);

uint8_t via_read(via6522 *v, uint8_t reg);         /* with side effects */
uint8_t via_peek(const via6522 *v, uint8_t reg);   /* without */
void via_write(via6522 *v, uint8_t reg, uint8_t val);

void via_tick(via6522 *v);

/* Input lines (level 0 or 1); the active edge is chosen in PCR. */
void via_ca1(via6522 *v, int level);
void via_cb1(via6522 *v, int level);

/* What the VIA drives: ports (inputs = 1) and CA2/CB2 (1 when not an output). */
uint8_t via_pa_out(const via6522 *v);
uint8_t via_pb_out(const via6522 *v);
int via_ca2_out(const via6522 *v);
int via_cb2_out(const via6522 *v);

#endif
