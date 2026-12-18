/*
 * cia6526.h – MOS 6526 CIA, ein Takt pro cia_tick().
 *
 * Timer A/B mit Verzögerungen wie beim Original (Start wirkt nach 2 Takten,
 * Laden nach 1 Takt, IRQ 1 Takt nach dem Unterlauf), Interruptregister,
 * Echtzeituhr (TOD) mit 50-Hz-Impulsen, Schieberegister (nur Ausgabe),
 * Timerausgänge an PB6/PB7.
 *
 * Die Ports lesen die Pegel an den Pins: Ausgänge mit 1 und Eingänge sind
 * "losgelassen" und können von außen (Tastatur, Joystick, Bus) auf 0
 * gezogen werden. Das liefert der Besitzer über port_in().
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
    uint8_t cr;          /* Steuerregister ohne LOAD-Bit */
    uint8_t pipe_count;  /* Bit k: in k Takten zählen */
    uint8_t pipe_load;   /* Bit k: in k Takten aus dem Latch laden */
    uint8_t toggle;      /* Kippausgang */
    uint8_t underflow;   /* Unterlauf in diesem Takt */
} cia_timer;

/* Externe Pegel: Bit = 0 heißt, die Leitung wird von außen auf 0 gezogen.
 * port: 0 = A, 1 = B. pa/pb: was die CIA selbst treibt (1 = high/los). */
typedef uint8_t (*cia_port_fn)(void *ctx, int port, uint8_t pa, uint8_t pb);

typedef struct cia6526 {
    uint8_t pra, prb, ddra, ddrb;
    cia_timer ta, tb;

    uint8_t icr_data;    /* aufgetretene Ereignisse */
    uint8_t icr_mask;    /* freigegebene Ereignisse */
    uint8_t irq;         /* IRQ-Ausgang aktiv */
    uint8_t irq_pipe;    /* Bit k: IRQ in k Takten setzen */

    /* TOD: 0 = Zehntel, 1 = Sekunden, 2 = Minuten, 3 = Stunden (BCD, Bit 7 = PM) */
    uint8_t tod[4], alarm[4], tod_latch[4];
    uint8_t tod_latched; /* Stunden gelesen, Werte eingefroren */
    uint8_t tod_stopped; /* Stunden geschrieben, Uhr steht bis Zehntel */
    uint8_t tod_pulses;

    uint8_t sdr;
    uint8_t sdr_shift;   /* noch auszugebende Halbbits */

    cia_port_fn port_in;
    void *ctx;
} cia6526;

void cia_init(cia6526 *c, cia_port_fn port_in, void *ctx);
void cia_reset(cia6526 *c);

uint8_t cia_read(cia6526 *c, uint8_t reg);         /* mit Nebenwirkungen */
uint8_t cia_peek(const cia6526 *c, uint8_t reg);   /* ohne */
void cia_write(cia6526 *c, uint8_t reg, uint8_t v);

void cia_tick(cia6526 *c);       /* ein Systemtakt */
void cia_tod_pulse(cia6526 *c);  /* ein 50-Hz-Impuls vom Netzteil */
void cia_flag(cia6526 *c);       /* fallende Flanke am FLAG-Pin */

/* Was die CIA an den Ports treibt (Eingänge = 1), mit Timerausgängen. */
uint8_t cia_pa_out(const cia6526 *c);
uint8_t cia_pb_out(const cia6526 *c);

#endif
