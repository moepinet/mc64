/* run.c - runs a 6502 program (image of 64 KB) and prints every byte written to $DF00;
 * a write to $DF01 ends it. */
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
    while (!done && (long)c.cycles < limit && !c.jammed)
        cpu_tick(&c);
    fprintf(stderr, "%ld cycles\n", (long)c.cycles);
    if (!done)
        printf("NOT FINISHED at %04x\n", c.last_op_pc);
    return !done;
}
