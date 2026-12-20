/*
 * cia6526.h – MOS 6526 CIA, one cycle per cia_tick().
 *
 * Timer A/B with delays as in the original (start takes effect after 2 cycles,
 * load after 1 cycle, IRQ 1 cycle after the underflow), interrupt register,
 * time-of-day clock (TOD) with 50 Hz pulses, shift register (output only),
 * timer outputs on PB6/PB7.
 *
 * The ports read the levels at the pins: outputs with 1 and inputs are
 * "released" and can be pulled to 0 from outside (keyboard, joystick, bus).
 * The owner supplies this via port_in().
 */
#ifndef CIA6526_H
#define CIA6526_H

#include <stdint.h>

enum {
    CIA_ICR_TA = 0x01, CIA_ICR_TB = 0x02, CIA_ICR_ALARM = 0x04,
    CIA_ICR_SDR = 0x08, CIA_ICR_FLAG = 0x10
};

typedef struct cia_timer {
    uint16_t latch;
    uint16_t counter;
    uint8_t cr;          /* control register without the LOAD bit */
    uint8_t pipe_count;  /* bit k: count in k cycles */
    uint8_t pipe_load;   /* bit k: load from the latch in k cycles */
    uint8_t toggle;      /* toggle output */
    uint8_t underflow;   /* underflow in this cycle */
} cia_timer;

/* External levels: bit = 0 means the line is pulled to 0 from outside.
 * port: 0 = A, 1 = B. pa/pb: what the CIA itself drives (1 = high/released). */
typedef uint8_t (*cia_port_fn)(void *ctx, int port, uint8_t pa, uint8_t pb);

typedef struct cia6526 {
    uint8_t pra, prb, ddra, ddrb;
    cia_timer ta, tb;

    uint8_t icr_data;    /* events that have occurred */
    uint8_t icr_mask;    /* enabled events */
    uint8_t irq;         /* IRQ output active */
    uint8_t irq_pipe;    /* bit k: set IRQ in k cycles */

    /* TOD: 0 = tenths, 1 = seconds, 2 = minutes, 3 = hours (BCD, bit 7 = PM) */
    uint8_t tod[4], alarm[4], tod_latch[4];
    uint8_t tod_latched; /* hours read, values frozen */
    uint8_t tod_stopped; /* hours written, clock stopped until tenths */
    uint8_t tod_pulses;

    uint8_t sdr;
    uint8_t sdr_shift;   /* half-bits still to be output */

    cia_port_fn port_in;
    void *ctx;
} cia6526;

void cia_init(cia6526 *c, cia_port_fn port_in, void *ctx);
void cia_reset(cia6526 *c);

uint8_t cia_read(cia6526 *c, uint8_t reg);         /* with side effects */
uint8_t cia_peek(const cia6526 *c, uint8_t reg);   /* without */
void cia_write(cia6526 *c, uint8_t reg, uint8_t v);

void cia_tick(cia6526 *c);       /* one system cycle */
void cia_tod_pulse(cia6526 *c);  /* one 50 Hz pulse from the power supply */
void cia_flag(cia6526 *c);       /* falling edge on the FLAG pin */

/* What the CIA drives on the ports (inputs = 1), including timer outputs. */
uint8_t cia_pa_out(const cia6526 *c);
uint8_t cia_pb_out(const cia6526 *c);

#endif
