/* run.c - runs a 6502 program (image of 64 KB) and prints every byte written to $DF00;
 * a write to $DF01 ends it.
 *
 *     run image entry [cycles [handler first [every]]]        (entry and handler in hex)
 *
 * With a handler there are interrupts: the first one at the cycle "first", then one every
 * "every" cycles. Each saves the registers and calls the handler. What the program prints
 * must not depend on them. The tests build this file themselves (fuzz.py, runner()):
 *
 *     clang -O2 -o build/c6502/run tools/c6502/test/run.c core/cpu6510.c
 */
#include <stdio.h>
#include <stdlib.h>
#include "../../../core/cpu6510.h"

static uint8_t ram[65536];
static int done;

static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return ram[a]; }
static void wr(void *ctx, uint16_t a, uint8_t v)
{
    (void)ctx;
    if (a == 0xDF00)
        printf("%02x\n", v);
    else if (a == 0xDF01)
        done = 1;
    else
        ram[a] = v;
}

/* what an interrupt does before and after the handler; the address of the handler goes to STUB + 6 */
#define STUB 0xFF00
static const uint8_t stub[] = { 0x48, 0x8A, 0x48, 0x98, 0x48, 0x20, 0, 0, 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };

int main(int argc, char **argv)
{
    static cpu6510 c;
    if (argc < 3)
        return 2;
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(ram, 1, 65536, f) != 65536)
        return 2;
    fclose(f);
    cpu_init(&c, rd, wr, 0);
    c.s = 0xFF;
    c.p = 0x24;
    cpu_set_pc(&c, (uint16_t)strtol(argv[2], 0, 16));
    long limit = argc > 3 ? atol(argv[3]) : 50000000;
    long next = -1, every = argc > 6 ? atol(argv[6]) : 0, taken = 0;
    int raised = 0;
    if (argc > 5) {
        long handler = strtol(argv[4], 0, 16);
        for (unsigned i = 0; i < sizeof stub; i++)
            ram[STUB + i] = stub[i];
        ram[STUB + 6] = (uint8_t)handler;
        ram[STUB + 7] = (uint8_t)(handler >> 8);
        ram[0xFFFE] = (uint8_t)STUB;
        ram[0xFFFF] = STUB >> 8;
        c.p = 0x20;                             /* interrupts are allowed */
        next = atol(argv[5]);
    }
    while (!done && (long)c.cycles < limit && !c.jammed) {
        if (next >= 0 && (long)c.cycles >= next && !raised) {
            cpu_set_irq(&c, 1, 1);
            raised = 1;
        }
        if (raised && c.pc >= STUB && c.pc < STUB + sizeof stub) {     /* it has been taken */
            cpu_set_irq(&c, 1, 0);
            raised = 0;
            taken++;
            next = every ? next + every : -1;
        }
        cpu_tick(&c);
    }
    fprintf(stderr, "%ld cycles, %ld interrupts\n", (long)c.cycles, taken);
    if (!done)
        printf("NOT FINISHED at %04x\n", c.last_op_pc);
    return !done;
}
