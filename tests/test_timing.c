/*
 * test_timing.c – checks the cycle count of every official opcode against the
 * standard NMOS table, without and with page crossing, and the branches.
 */
#include "cpu6510.h"

#include <stdio.h>
#include <string.h>

static uint8_t mem[65536];
static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return mem[a]; }
static void wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; mem[a] = v; }

/* Standard table (base cycles), 0 = not official */
static const uint8_t base[256] = {
/*       0 1 2 3 4 5 6 7 8 9 A B C D E F */
/* 0 */  7,6,0,0,0,3,5,0,3,2,2,0,0,4,6,0,
/* 1 */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/* 2 */  6,6,0,0,3,3,5,0,4,2,2,0,4,4,6,0,
/* 3 */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/* 4 */  6,6,0,0,0,3,5,0,3,2,2,0,3,4,6,0,
/* 5 */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/* 6 */  6,6,0,0,0,3,5,0,4,2,2,0,5,4,6,0,
/* 7 */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/* 8 */  0,6,0,0,3,3,3,0,2,0,2,0,4,4,4,0,
/* 9 */  2,6,0,0,4,4,4,0,2,5,2,0,0,5,0,0,
/* A */  2,6,2,0,3,3,3,0,2,2,2,0,4,4,4,0,
/* B */  2,5,0,0,4,4,4,0,2,4,2,0,4,4,4,0,
/* C */  2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0,
/* D */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
/* E */  2,6,0,0,3,3,5,0,2,2,2,0,4,4,6,0,
/* F */  2,5,0,0,0,4,6,0,2,4,0,0,0,4,7,0,
};

/* Read instructions with abs,X / abs,Y / (zp),Y: +1 on page crossing */
static int page_penalty(uint8_t op)
{
    switch (op) {
    case 0x11: case 0x19: case 0x1D: case 0x31: case 0x39: case 0x3D:
    case 0x51: case 0x59: case 0x5D: case 0x71: case 0x79: case 0x7D:
    case 0xB1: case 0xB9: case 0xBD: case 0xBC: case 0xBE:
    case 0xD1: case 0xD9: case 0xDD: case 0xF1: case 0xF9: case 0xFD:
        return 1;
    }
    return 0;
}

static int is_branch(uint8_t op) { return (op & 0x1F) == 0x10; }

/* Set the flags so that the branch is (not) taken */
static uint8_t branch_flags(uint8_t op, int taken)
{
    static const uint8_t flag[4] = { CPU_FLAG_N, CPU_FLAG_V, CPU_FLAG_C, CPU_FLAG_Z };
    uint8_t f = flag[op >> 6];
    int set_means_taken = (op >> 5) & 1;
    int set = taken ? set_means_taken : !set_means_taken;
    return (uint8_t)(CPU_FLAG_U | (set ? f : 0));
}

static int run_one(uint16_t at, uint8_t op, uint8_t b1, uint8_t b2,
                   uint8_t xy, uint8_t p)
{
    cpu6510 c;
    memset(mem, 0, sizeof mem);
    mem[at] = op; mem[(uint16_t)(at + 1)] = b1; mem[(uint16_t)(at + 2)] = b2;
    mem[0x0010] = 0xF0; mem[0x0011] = 0x30;   /* pointer for (zp),Y / (zp,X) */
    mem[0x00F0] = 0xF0; mem[0x00F1] = 0x30;
    cpu_init(&c, rd, wr, NULL);
    cpu_set_pc(&c, at);
    c.x = c.y = xy;
    c.p = p;
    c.s = 0xF0;
    int n = 0;
    do { cpu_tick(&c); n++; } while (!cpu_at_fetch(&c) && n < 20);
    if (c.jammed) return -1;
    return n;
}


/* ---------- Interrupts and RDY ---------- */

static cpu6510 ic;

static void irq_setup(const uint8_t *prog, size_t n, uint8_t p)
{
    memset(mem, 0xEA, sizeof mem);          /* NOP everywhere */
    memcpy(&mem[0x0200], prog, n);
    mem[0xFFFE] = 0x00; mem[0xFFFF] = 0x03; /* IRQ/BRK -> $0300 */
    mem[0xFFFA] = 0x00; mem[0xFFFB] = 0x04; /* NMI     -> $0400 */
    cpu_init(&ic, rd, wr, NULL);
    cpu_set_pc(&ic, 0x0200);
    ic.p = p;
    ic.s = 0xFF;
}

/* runs until the opcode fetch at target; returns the cycles or -1 */
static int run_until(uint16_t target, int max)
{
    for (int n = 1; n <= max; n++) {
        cpu_tick(&ic);
        if (cpu_at_fetch(&ic) && ic.pc == target && !ic.int_pending) return n;
    }
    return -1;
}

static int check(const char *what, int ok)
{
    printf("%-46s %s\n", what, ok ? "ok" : "FAILED");
    return ok ? 0 : 1;
}

static int stacked_pc(void) { return mem[0x01FF] << 8 | mem[0x01FE]; }

static int interrupt_tests(void)
{
    int f = 0, n;
    static const uint8_t cli_nop[] = { 0x58, 0xEA, 0xEA };
    static const uint8_t sei_nop[] = { 0x78, 0xEA };
    static const uint8_t brk[] = { 0x00, 0xEA };
    static const uint8_t sta[] = { 0x8D, 0x34, 0x12 };

    /* CLI takes effect only after the following instruction */
    irq_setup(cli_nop, sizeof cli_nop, CPU_FLAG_U | CPU_FLAG_I);
    cpu_set_irq(&ic, 1, 1);
    n = run_until(0x0300, 50);
    f += check("IRQ after CLI only after one more instruction", n > 0 && stacked_pc() == 0x0202);

    /* IRQ right after SEI: 2 + 7 cycles, stacked P has I=1, B=0 */
    irq_setup(sei_nop, sizeof sei_nop, CPU_FLAG_U);
    cpu_set_irq(&ic, 1, 1);
    n = run_until(0x0300, 50);
    f += check("IRQ after SEI: sequence 7 cycles, PC and P stacked",
               n == 9 && stacked_pc() == 0x0201 && (mem[0x01FD] & 0x34) == 0x24
               && (ic.p & CPU_FLAG_I) && ic.s == 0xFC);

    /* NMI in the last cycle of NOP 2 -> only after NOP 3 */
    irq_setup(cli_nop, 0, CPU_FLAG_U | CPU_FLAG_I);
    for (int i = 0; i < 3; i++) cpu_tick(&ic);
    cpu_set_nmi(&ic, 1, 1);
    n = run_until(0x0400, 50);
    f += check("NMI edge in last cycle: after next instruction", n > 0 && stacked_pc() == 0x0203);

    /* NMI during BRK redirects to the NMI vector, B stays set */
    irq_setup(brk, sizeof brk, CPU_FLAG_U);
    for (int i = 0; i < 3; i++) cpu_tick(&ic);
    cpu_set_nmi(&ic, 1, 1);
    n = run_until(0x0400, 50);
    f += check("NMI hijacks BRK (vector $FFFA, B=1)",
               n > 0 && stacked_pc() == 0x0202 && (mem[0x01FD] & 0x10));

    /* RDY = 0: read cycles stall, write cycles run */
    irq_setup(sta, sizeof sta, CPU_FLAG_U | CPU_FLAG_I);
    ic.a = 0x5A;
    ic.rdy = 0;
    for (int i = 0; i < 10; i++) cpu_tick(&ic);
    int stalled = cpu_at_fetch(&ic) && ic.pc == 0x0200;
    ic.rdy = 1;
    for (int i = 0; i < 3; i++) cpu_tick(&ic);
    ic.rdy = 0;
    cpu_tick(&ic);
    f += check("RDY halts reads, writes continue",
               stalled && mem[0x1234] == 0x5A && cpu_at_fetch(&ic) && ic.pc == 0x0203);
    return f;
}

int main(void)
{
    int fails = 0, checked = 0;
    for (int op = 0; op < 256; op++) {
        if (!base[op]) continue;
        uint8_t p = CPU_FLAG_U | CPU_FLAG_I;
        if (is_branch((uint8_t)op)) {
            struct { uint16_t at; uint8_t off; int taken, want; } t[] = {
                { 0x0200, 0x10, 0, 2 },   /* not taken */
                { 0x0200, 0x10, 1, 3 },   /* taken, same page */
                { 0x02F0, 0x7F, 1, 4 },   /* taken, page crossing */
            };
            for (int i = 0; i < 3; i++) {
                int n = run_one(t[i].at, (uint8_t)op, t[i].off, 0, 0,
                                branch_flags((uint8_t)op, t[i].taken));
                checked++;
                if (n != t[i].want) {
                    printf("FAILED $%02X branch %d: %d instead of %d cycles\n", op, i, n, t[i].want);
                    fails++;
                }
            }
            continue;
        }
        /* without page crossing: index 0, operand $10/$30F0 */
        int n = run_one(0x0200, (uint8_t)op, 0x10, 0x30, 0x00, p);
        checked++;
        if (n != base[op]) {
            printf("FAILED $%02X: %d instead of %d cycles\n", op, n, base[op]);
            fails++;
        }
        /* with page crossing: $30F0+$20 resp. ($F0),Y with Y=$20 -> $3110 */
        n = run_one(0x0200, (uint8_t)op, 0xF0, 0x30, 0x20, p);
        int want = base[op] + page_penalty((uint8_t)op);
        checked++;
        if (n != want) {
            printf("FAILED $%02X with page crossing: %d instead of %d cycles\n", op, n, want);
            fails++;
        }
    }
    printf("cycle table: %d cases, %d failed\n", checked, fails);
    fails += interrupt_tests();
    return fails ? 1 : 0;
}
