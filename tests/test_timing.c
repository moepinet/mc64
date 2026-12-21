/*
 * test_timing.c – checks the cycle count of every official and undocumented
 * opcode against the standard NMOS tables, without and with page crossing,
 * the branches, interrupts and RDY, and what the undocumented opcodes do.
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

/* Undocumented opcodes (NMOS), 0 = official or JAM */
static const uint8_t undoc[256] = {
/*       0 1 2 3 4 5 6 7 8 9 A B C D E F */
/* 0 */  0,0,0,8,3,0,0,5,0,0,0,2,4,0,0,6,
/* 1 */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
/* 2 */  0,0,0,8,0,0,0,5,0,0,0,2,0,0,0,6,
/* 3 */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
/* 4 */  0,0,0,8,3,0,0,5,0,0,0,2,0,0,0,6,
/* 5 */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
/* 6 */  0,0,0,8,3,0,0,5,0,0,0,2,0,0,0,6,
/* 7 */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
/* 8 */  2,0,2,6,0,0,0,3,0,2,0,2,0,0,0,4,
/* 9 */  0,0,0,6,0,0,0,4,0,0,0,5,5,0,5,5,
/* A */  0,0,0,6,0,0,0,3,0,0,0,2,0,0,0,4,
/* B */  0,0,0,5,0,0,0,4,0,0,0,4,0,0,0,4,
/* C */  0,0,2,8,0,0,0,5,0,0,0,2,0,0,0,6,
/* D */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
/* E */  0,0,2,8,0,0,0,5,0,0,0,2,0,0,0,6,
/* F */  0,0,0,8,4,0,0,6,0,0,2,7,4,0,0,7,
};

/* Read instructions with abs,X / abs,Y / (zp),Y: +1 on page crossing */
static int page_penalty(uint8_t op)
{
    switch (op) {
    case 0xB3: case 0xBF: case 0xBB:                    /* LAX, LAS */
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:  /* NOP abs,X */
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

/* ---------- What the undocumented opcodes do ---------- */

typedef struct { uint8_t a, x, y, s, p; } regs;

/* one instruction at $0200 with the given registers; returns the CPU */
static cpu6510 one(const uint8_t *code, int n, regs r)
{
    cpu6510 c;
    memcpy(&mem[0x0200], code, (size_t)n);
    cpu_init(&c, rd, wr, NULL);
    cpu_set_pc(&c, 0x0200);
    c.a = r.a; c.x = r.x; c.y = r.y; c.s = r.s; c.p = (uint8_t)(r.p | CPU_FLAG_U);
    int k = 0;
    do { cpu_tick(&c); k++; } while (!cpu_at_fetch(&c) && k < 20);
    return c;
}

#define C_ CPU_FLAG_C
#define Z_ CPU_FLAG_Z
#define V_ CPU_FLAG_V
#define N_ CPU_FLAG_N

static int undoc_tests(void)
{
    int f = 0;
    cpu6510 c;
    memset(mem, 0, sizeof mem);

    mem[0x10] = 0x83;
    c = one((const uint8_t[]){ 0xA7, 0x10 }, 2, (regs){ 0, 0, 0, 0xFF, 0 });
    f += check("LAX zp: A = X = value, N", c.a == 0x83 && c.x == 0x83 && (c.p & N_) && c.pc == 0x0202);

    c = one((const uint8_t[]){ 0x87, 0x20 }, 2, (regs){ 0xF0, 0x3C, 0, 0xFF, 0 });
    f += check("SAX zp: stores A AND X", mem[0x20] == 0x30 && c.a == 0xF0 && c.x == 0x3C);

    mem[0x20] = 0x81;
    c = one((const uint8_t[]){ 0x07, 0x20 }, 2, (regs){ 0x04, 0, 0, 0xFF, 0 });
    f += check("SLO: ASL memory, ORA", mem[0x20] == 0x02 && c.a == 0x06 && (c.p & C_));

    mem[0x20] = 0x81;
    c = one((const uint8_t[]){ 0x27, 0x20 }, 2, (regs){ 0xFF, 0, 0, 0xFF, 0 });
    f += check("RLA: ROL memory, AND", mem[0x20] == 0x02 && c.a == 0x02 && (c.p & C_));

    mem[0x20] = 0x03;
    c = one((const uint8_t[]){ 0x47, 0x20 }, 2, (regs){ 0x01, 0, 0, 0xFF, 0 });
    f += check("SRE: LSR memory, EOR", mem[0x20] == 0x01 && c.a == 0x00 && (c.p & Z_) && (c.p & C_));

    mem[0x20] = 0x02;
    c = one((const uint8_t[]){ 0x67, 0x20 }, 2, (regs){ 0x10, 0, 0, 0xFF, C_ });
    f += check("RRA: ROR memory, ADC with its carry", mem[0x20] == 0x81 && c.a == 0x91 && !(c.p & C_));

    mem[0x20] = 0x11;
    c = one((const uint8_t[]){ 0xC7, 0x20 }, 2, (regs){ 0x10, 0, 0, 0xFF, 0 });
    f += check("DCP: DEC memory, CMP", mem[0x20] == 0x10 && (c.p & Z_) && (c.p & C_) && c.a == 0x10);

    mem[0x20] = 0x0F;
    c = one((const uint8_t[]){ 0xE7, 0x20 }, 2, (regs){ 0x20, 0, 0, 0xFF, C_ });
    f += check("ISC: INC memory, SBC", mem[0x20] == 0x10 && c.a == 0x10 && (c.p & C_));

    mem[0x3010] = 0x7E;
    c = one((const uint8_t[]){ 0xDB, 0x00, 0x30 }, 3, (regs){ 0x7D, 0, 0x10, 0xFF, 0 });
    f += check("DCP abs,Y (not in the official set)", mem[0x3010] == 0x7D && (c.p & Z_));

    c = one((const uint8_t[]){ 0x0B, 0x80 }, 2, (regs){ 0xFF, 0, 0, 0xFF, 0 });
    f += check("ANC #: AND, C = N", c.a == 0x80 && (c.p & N_) && (c.p & C_));

    c = one((const uint8_t[]){ 0x4B, 0x03 }, 2, (regs){ 0xFF, 0, 0, 0xFF, 0 });
    f += check("ALR #: AND, LSR A", c.a == 0x01 && (c.p & C_));

    c = one((const uint8_t[]){ 0x6B, 0xFF }, 2, (regs){ 0xC0, 0, 0, 0xFF, C_ });
    f += check("ARR #: AND, ROR A, C = bit 6, V = bit 6 ^ bit 5",
               c.a == 0xE0 && (c.p & C_) && !(c.p & V_) && (c.p & N_));
    c = one((const uint8_t[]){ 0x6B, 0xFF }, 2, (regs){ 0x40, 0, 0, 0xFF, 0 });
    f += check("ARR #: V when bit 6 and bit 5 differ", c.a == 0x20 && !(c.p & C_) && (c.p & V_));

    c = one((const uint8_t[]){ 0xCB, 0x02 }, 2, (regs){ 0xFF, 0x0F, 0, 0xFF, 0 });
    f += check("SBX #: X = (A AND X) - value, C as CMP", c.x == 0x0D && (c.p & C_) && c.a == 0xFF);

    c = one((const uint8_t[]){ 0xEB, 0x01 }, 2, (regs){ 0x05, 0, 0, 0xFF, C_ });
    f += check("SBC # ($EB) like $E9", c.a == 0x04 && (c.p & C_));

    c = one((const uint8_t[]){ 0xAB, 0x0F }, 2, (regs){ 0x00, 0x55, 0, 0xFF, 0 });
    f += check("LXA #: A = X = (A OR $EE) AND value", c.a == 0x0E && c.x == 0x0E);

    c = one((const uint8_t[]){ 0x8B, 0xFF }, 2, (regs){ 0x00, 0x3C, 0, 0xFF, 0 });
    f += check("ANE #: A = (A OR $EE) AND X AND value", c.a == 0x2C);

    mem[0x3010] = 0xF5;
    c = one((const uint8_t[]){ 0xBB, 0x00, 0x30 }, 3, (regs){ 0, 0, 0x10, 0xF0, 0 });
    f += check("LAS abs,Y: A = X = S = value AND S", c.a == 0xF0 && c.x == 0xF0 && c.s == 0xF0);

    c = one((const uint8_t[]){ 0x9E, 0x10, 0x30 }, 3, (regs){ 0, 0xFF, 0x01, 0xFF, 0 });
    f += check("SHX abs,Y: X AND (high byte + 1)", mem[0x3011] == 0x31);
    mem[0x3110] = 0;
    c = one((const uint8_t[]){ 0x9E, 0xF0, 0x30 }, 3, (regs){ 0, 0xFF, 0x20, 0xFF, 0 });
    f += check("SHX page crossing: value becomes the high byte", mem[0x3110] == 0x31);
    c = one((const uint8_t[]){ 0x9C, 0x20, 0x30 }, 3, (regs){ 0, 0x01, 0xF7, 0xFF, 0 });
    f += check("SHY abs,X: Y AND (high byte + 1)", mem[0x3021] == 0x31);
    c = one((const uint8_t[]){ 0x9F, 0x40, 0x30 }, 3, (regs){ 0xFF, 0x7E, 0x01, 0xFF, 0 });
    f += check("SHA abs,Y: A AND X AND (high byte + 1)", mem[0x3041] == 0x30);
    c = one((const uint8_t[]){ 0x9B, 0x50, 0x30 }, 3, (regs){ 0xF3, 0x3F, 0x01, 0xFF, 0 });
    f += check("TAS abs,Y: S = A AND X, stores S AND (high + 1)", c.s == 0x33 && mem[0x3051] == 0x31);

    /* RDY low in the cycle before the write (VIC DMA): the AND is dropped */
    memcpy(&mem[0x0200], (const uint8_t[]){ 0x9E, 0x10, 0x30 }, 3);
    mem[0x3011] = 0;
    cpu_init(&c, rd, wr, NULL);
    cpu_set_pc(&c, 0x0200);
    c.x = 0xFF; c.y = 0x01;
    for (int i = 0; i < 3; i++) cpu_tick(&c);      /* opcode, address low, address high */
    c.rdy = 0;
    cpu_tick(&c);                                  /* halted in the dummy read */
    cpu_tick(&c);
    c.rdy = 1;
    for (int i = 0; i < 5 && !cpu_at_fetch(&c); i++) cpu_tick(&c);
    f += check("SHX with RDY low before the write: no AND", mem[0x3011] == 0xFF);

    mem[0x1234] = 0x99;
    c = one((const uint8_t[]){ 0x0C, 0x34, 0x12 }, 3, (regs){ 0x11, 0x22, 0x33, 0xFF, 0 });
    f += check("NOP abs: 3 bytes, nothing changes", c.pc == 0x0203 && c.a == 0x11 && c.x == 0x22
               && c.y == 0x33 && c.p == CPU_FLAG_U && mem[0x1234] == 0x99);
    return f;
}

int main(void)
{
    int fails = 0, checked = 0;
    for (int op = 0; op < 256; op++) {
        if (!base[op] && !undoc[op]) {
            /* JAM: the CPU halts */
            checked++;
            if (run_one(0x0200, (uint8_t)op, 0x10, 0x30, 0, CPU_FLAG_U | CPU_FLAG_I) != -1) {
                printf("FAILED $%02X: should halt the CPU (JAM)\n", op);
                fails++;
            }
            continue;
        }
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
        int cycles = base[op] ? base[op] : undoc[op];
        int n = run_one(0x0200, (uint8_t)op, 0x10, 0x30, 0x00, p);
        checked++;
        if (n != cycles) {
            printf("FAILED $%02X: %d instead of %d cycles\n", op, n, cycles);
            fails++;
        }
        /* with page crossing: $30F0+$20 resp. ($F0),Y with Y=$20 -> $3110 */
        n = run_one(0x0200, (uint8_t)op, 0xF0, 0x30, 0x20, p);
        int want = cycles + page_penalty((uint8_t)op);
        checked++;
        if (n != want) {
            printf("FAILED $%02X with page crossing: %d instead of %d cycles\n", op, n, want);
            fails++;
        }
    }
    printf("cycle table: %d cases, %d failed\n", checked, fails);
    fails += interrupt_tests();
    fails += undoc_tests();
    return fails ? 1 : 0;
}
