/*
 * test_via.c – MOS 6522 VIA: timers, interrupts, ports, CA1/CA2/CB2.
 */
#include <stdio.h>

#include "via6522.h"

static int errors;
static uint8_t ext_a = 0xFF, ext_b = 0xFF;

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) errors++;
}

static uint8_t port_in(void *ctx, int port, uint8_t out)
{
    (void)ctx; (void)out;
    return port ? ext_b : ext_a;
}

/* cycles until flag appears in IFR (max limit) */
static int until_flag(via6522 *v, uint8_t flag, int limit)
{
    for (int n = 1; n <= limit; n++) {
        via_tick(v);
        if (v->ifr & flag) return n;
    }
    return -1;
}

int main(void)
{
    via6522 v;
    via_init(&v, port_in, NULL);

    /* timer 1 one-shot: interrupt once, N+2 cycles after the start */
    via_write(&v, 4, 10);
    via_write(&v, 5, 0);
    check(via_peek(&v, 4) == 10, "T1: counter loaded from the latch");
    check(until_flag(&v, VIA_IFR_T1, 100) == 12, "T1 one-shot: flag after N+2 cycles (N = 10)");
    via_read(&v, 4);
    check(!(v.ifr & VIA_IFR_T1), "T1: reading T1C-L clears the flag");
    check(until_flag(&v, VIA_IFR_T1, 100) == -1, "T1 one-shot: no second interrupt");

    /* timer 1 free-running: period N+2 */
    via_write(&v, 11, 0x40);
    via_write(&v, 4, 20);
    via_write(&v, 5, 0);
    until_flag(&v, VIA_IFR_T1, 100);
    via_write(&v, 13, VIA_IFR_T1);
    check(until_flag(&v, VIA_IFR_T1, 100) == 22, "T1 free-running: period N+2 (N = 20)");
    via_write(&v, 11, 0x00);

    /* interrupt enable and bit 7 */
    via_write(&v, 14, 0x80 | VIA_IFR_T1);
    check(v.irq && (via_peek(&v, 13) & 0x80), "IER: T1 enabled, IRQ active, IFR bit 7");
    check(via_peek(&v, 14) == (0x80 | VIA_IFR_T1), "IER reads back with bit 7");
    via_write(&v, 13, 0x7F);
    check(!v.irq && via_peek(&v, 13) == 0, "IFR: writing 1s clears, IRQ off");
    via_write(&v, 14, VIA_IFR_T1);
    check(via_peek(&v, 14) == 0x80, "IER: bit 7 = 0 disables");

    /* timer 2 one-shot */
    via_write(&v, 8, 5);
    via_write(&v, 9, 0);
    check(until_flag(&v, VIA_IFR_T2, 100) == 7, "T2 one-shot: flag after N+2 cycles (N = 5)");
    via_read(&v, 8);
    check(until_flag(&v, VIA_IFR_T2, 70000) == -1, "T2: no second interrupt after wrap-around");

    /* ports: outputs read back the register on B, pins on A */
    via_write(&v, 2, 0x0F);
    via_write(&v, 0, 0xA5);
    ext_b = 0x3C;
    check(via_read(&v, 0) == ((0xA5 & 0x0F) | (0x3C & 0xF0)), "PB: outputs from ORB, inputs from pins");
    via_write(&v, 3, 0xFF);
    via_write(&v, 1, 0xFF);
    ext_a = 0xF0;
    check(via_read(&v, 1) == 0xF0, "PA: reads the pin levels (pulled low outside)");
    check(via_pb_out(&v) == (0xA5 | 0xF0), "PB: inputs released high on the pins");
    ext_a = ext_b = 0xFF;

    /* CA1: active edge sets the flag and latches port A */
    via_write(&v, 3, 0x00);
    via_write(&v, 11, 0x01);           /* latch PA */
    via_write(&v, 12, 0x01);           /* CA1 rising edge */
    via_ca1(&v, 0);
    ext_a = 0x42;
    check(!(v.ifr & VIA_IFR_CA1), "CA1: falling edge ignored with PCR bit 0 = 1");
    via_ca1(&v, 1);
    ext_a = 0x99;
    check((v.ifr & VIA_IFR_CA1) && via_read(&v, 1) == 0x42, "CA1: rising edge, PA latched");
    check(!(v.ifr & VIA_IFR_CA1), "reading ORA clears the CA1 flag");
    via_write(&v, 11, 0x00);
    ext_a = 0xFF;

    /* CA2/CB2 as outputs */
    via_write(&v, 12, 0xEC);           /* CB2 high, CA2 low */
    check(via_ca2_out(&v) == 0 && via_cb2_out(&v) == 1, "PCR: CA2 manual low, CB2 manual high");
    via_write(&v, 12, 0xCE);           /* CB2 low, CA2 high */
    check(via_ca2_out(&v) == 1 && via_cb2_out(&v) == 0, "PCR: CA2 manual high, CB2 manual low");
    via_write(&v, 12, 0x0A);           /* CA2 pulse output */
    via_write(&v, 1, 0);
    check(via_ca2_out(&v) == 0, "CA2 pulse: low after writing ORA");
    via_tick(&v);
    check(via_ca2_out(&v) == 1, "CA2 pulse: high again after one cycle");

    printf("VIA: %d failed\n", errors);
    return errors != 0;
}
