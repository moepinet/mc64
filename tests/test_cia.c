/*
 * test_cia.c – prüft das CIA-Modell: Timerperiode, Startverzögerung,
 * One-Shot, Interrupts, Kaskade, TOD-Uhr mit Latch und Alarm, PB6.
 */
#include "cia6526.h"

#include <stdio.h>

static cia6526 c;
static int fails;

static void check(const char *what, int ok)
{
    printf("%-50s %s\n", what, ok ? "ok" : "FEHLER");
    if (!ok) fails++;
}

/* Takte bis zum nächsten Unterlauf von Timer A (höchstens max) */
static int ticks_to_underflow(cia_timer *t, int max)
{
    for (int n = 1; n <= max; n++) {
        cia_tick(&c);
        if (t->underflow) return n;
    }
    return -1;
}

int main(void)
{
    /* 1. Periode Latch+1 */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 10);
    cia_write(&c, 0x5, 0);
    cia_write(&c, 0xE, 0x11);                 /* START + LOAD */
    ticks_to_underflow(&c.ta, 100);
    int p1 = ticks_to_underflow(&c.ta, 100);
    int p2 = ticks_to_underflow(&c.ta, 100);
    check("Timer A, Latch 10: Periode 11 Takte", p1 == 11 && p2 == 11);

    /* 2. Startverzögerung: erstes Zählen 2 Takte nach dem Schreiben */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 0x00);
    cia_write(&c, 0x5, 0x01);                 /* steht: lädt $0100 */
    cia_tick(&c); cia_tick(&c);
    int loaded = c.ta.counter == 0x0100;
    cia_write(&c, 0xE, 0x01);
    cia_tick(&c); uint16_t v0 = c.ta.counter;
    cia_tick(&c); uint16_t v1 = c.ta.counter;
    cia_tick(&c); uint16_t v2 = c.ta.counter;
    check("Laden bei stehendem Timer, Start nach 2 Takten",
          loaded && v0 == 0x0100 && v1 == 0x0100 && v2 == 0x00FF);

    /* 3. One-Shot */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 5);
    cia_write(&c, 0x5, 0);
    cia_write(&c, 0xE, 0x19);                 /* START + ONESHOT + LOAD */
    int under = 0;
    for (int i = 0; i < 40; i++) { cia_tick(&c); under += c.ta.underflow; }
    check("One-Shot: ein Unterlauf, dann Stopp mit Latchwert",
          under == 1 && !(c.ta.cr & 0x01) && c.ta.counter == 5);

    /* 4. Interrupt einen Takt nach dem Unterlauf, Lesen löscht */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 3);
    cia_write(&c, 0x5, 0);
    cia_write(&c, 0xD, 0x81);
    cia_write(&c, 0xE, 0x11);
    ticks_to_underflow(&c.ta, 100);
    int irq_at = c.irq;
    cia_tick(&c);
    int irq_after = c.irq;
    uint8_t icr = cia_read(&c, 0xD);
    check("IRQ 1 Takt nach Unterlauf, ICR = $81, Lesen löscht",
          !irq_at && irq_after && icr == 0x81 && !c.irq && cia_read(&c, 0xD) == 0x00);

    /* 5. gesperrter Interrupt: Bit gesetzt, kein IRQ */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 3);
    cia_write(&c, 0x5, 0);
    cia_write(&c, 0xE, 0x11);
    ticks_to_underflow(&c.ta, 100);
    cia_tick(&c);
    check("gesperrter Interrupt: ICR-Bit ohne IRQ", !c.irq && cia_peek(&c, 0xD) == 0x01);

    /* 6. Kaskade: Timer B zählt Unterläufe von Timer A */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 3);  cia_write(&c, 0x5, 0);     /* A: alle 4 Takte */
    cia_write(&c, 0x6, 2);  cia_write(&c, 0x7, 0);     /* B: alle 3 A-Unterläufe */
    cia_write(&c, 0xF, 0x51);                          /* START + LOAD + A-Unterläufe */
    cia_write(&c, 0xE, 0x11);
    ticks_to_underflow(&c.tb, 200);
    int pb1 = ticks_to_underflow(&c.tb, 200);
    int pb2 = ticks_to_underflow(&c.tb, 200);
    check("Kaskade: Timer B alle 3 x 4 = 12 Takte", pb1 == 12 && pb2 == 12);

    /* 7. TOD mit 50-Hz-Impulsen, Latch beim Lesen der Stunden */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0xE, 0x80);                 /* 50 Hz */
    cia_write(&c, 0xB, 0x01); cia_write(&c, 0xA, 0x00);
    cia_write(&c, 0x9, 0x00); cia_write(&c, 0x8, 0x00);
    for (int i = 0; i < 5; i++) cia_tod_pulse(&c);
    int tenth = cia_read(&c, 0x8) == 1;
    for (int i = 0; i < 45; i++) cia_tod_pulse(&c);
    int sec = cia_read(&c, 0x9) == 0x01 && cia_read(&c, 0x8) == 0;
    cia_read(&c, 0xB);                        /* friert ein */
    for (int i = 0; i < 5; i++) cia_tod_pulse(&c);
    int latched = cia_read(&c, 0x8) == 0;     /* alter Wert, gibt frei */
    int released = cia_read(&c, 0x8) == 1;
    check("TOD: 1/10 s nach 5 Impulsen, 1 s nach 50", tenth && sec);
    check("TOD: Lesen der Stunden friert bis zu den Zehnteln ein", latched && released);

    /* 8. Alarm */
    cia_write(&c, 0xF, 0x80);                 /* Schreiben setzt den Alarm */
    cia_write(&c, 0xB, 0x01); cia_write(&c, 0xA, 0x00);
    cia_write(&c, 0x9, 0x02); cia_write(&c, 0x8, 0x00);
    cia_write(&c, 0xF, 0x00);
    cia_write(&c, 0xD, 0x84);
    for (int i = 0; i < 50; i++) cia_tod_pulse(&c);
    cia_tick(&c);
    check("TOD-Alarm löst IRQ aus", c.irq && (cia_peek(&c, 0xD) & 0x04));

    /* 9. Stundenwechsel 11:59:59.9 AM -> 12:00:00.0 PM */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0xE, 0x80);
    cia_write(&c, 0xB, 0x11); cia_write(&c, 0xA, 0x59);
    cia_write(&c, 0x9, 0x59); cia_write(&c, 0x8, 0x09);
    for (int i = 0; i < 5; i++) cia_tod_pulse(&c);
    check("TOD: 11:59:59.9 AM -> 12:00:00.0 PM",
          cia_read(&c, 0xB) == 0x92 && cia_read(&c, 0xA) == 0 && cia_read(&c, 0x9) == 0
          && cia_read(&c, 0x8) == 0);

    /* 10. Timer A kippt PB6 */
    cia_init(&c, NULL, NULL);
    cia_write(&c, 0x4, 4); cia_write(&c, 0x5, 0);
    cia_write(&c, 0xE, 0x17);                 /* START + PBON + TOGGLE + LOAD */
    int b0 = (cia_pb_out(&c) >> 6) & 1;
    ticks_to_underflow(&c.ta, 100);
    int b1 = (cia_pb_out(&c) >> 6) & 1;
    ticks_to_underflow(&c.ta, 100);
    int b2 = (cia_pb_out(&c) >> 6) & 1;
    check("PB6 kippt bei jedem Unterlauf", b0 == 1 && b1 == 0 && b2 == 1);

    printf("CIA: %d Fehler\n", fails);
    return fails ? 1 : 0;
}
