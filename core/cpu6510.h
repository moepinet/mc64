/*
 * cpu6510.h – MOS 6510, cycle-exact.
 *
 * One call of cpu_tick() is exactly one cycle with exactly one bus access
 * (read or write), including the dummy accesses of the original.
 * The processor port ($00/$01) belongs to the memory system (core/c64.c),
 * so the same core can also be tested as a plain 6502.
 */
#ifndef CPU6510_H
#define CPU6510_H

#include <stdint.h>

enum {
    CPU_FLAG_C = 0x01,
    CPU_FLAG_Z = 0x02,
    CPU_FLAG_I = 0x04,
    CPU_FLAG_D = 0x08,
    CPU_FLAG_B = 0x10,  /* only on the stack */
    CPU_FLAG_U = 0x20,  /* always 1 */
    CPU_FLAG_V = 0x40,
    CPU_FLAG_N = 0x80
};

typedef uint8_t (*cpu_read_fn)(void *ctx, uint16_t addr);
typedef void (*cpu_write_fn)(void *ctx, uint16_t addr, uint8_t val);

typedef struct cpu6510 {
    /* Registers */
    uint16_t pc;
    uint8_t a, x, y, s, p;

    /* State within an instruction */
    uint8_t ir;         /* current opcode */
    uint8_t state;      /* next micro-step (internal) */
    uint8_t idx;        /* X or Y for indexed addressing */
    uint8_t lat;        /* scratch latch (data, address low) */
    uint8_t zp;         /* pointer in the zero page */
    uint8_t crossed;    /* page boundary crossed */
    uint8_t intr;       /* 0 = BRK, 1 = IRQ/NMI sequence, 2 = RESET */
    uint16_t ea;        /* effective address */

    /* Interrupts */
    uint8_t irq_lines;  /* bit mask of active IRQ sources (conceptually active low) */
    uint8_t nmi_lines;  /* bit mask of active NMI sources */
    uint8_t nmi_prev;   /* NMI line in the previous cycle */
    uint8_t nmi_latch;  /* detected NMI edge, not yet serviced */
    uint8_t irq_cond;   /* interrupt condition at the end of the previous cycle */
    uint8_t int_pending;/* polled in the last instruction cycle: interrupt follows */

    uint8_t rdy;        /* 1 = running; 0 = stalls on read accesses (VIC-II BA) */
    uint8_t jammed;     /* stopped on an unknown opcode */

    uint64_t cycles;    /* cycles counted */
    uint64_t instructions;
    uint16_t last_op_pc;/* address of the most recently fetched opcode */

    cpu_read_fn read;
    cpu_write_fn write;
    void *ctx;
} cpu6510;

void cpu_init(cpu6510 *c, cpu_read_fn rd, cpu_write_fn wr, void *ctx);

/* Triggers the RESET sequence (7 cycles, vector $FFFC). */
void cpu_reset(cpu6510 *c);

/* Sets PC directly; the next cycle fetches an opcode there (for tests). */
void cpu_set_pc(cpu6510 *c, uint16_t pc);

/* One cycle: cpu_step() (bus access) and cpu_end_cycle() (sample the
 * interrupt lines). In the C64 the CIAs and VIC-II run in between, so the
 * CPU sees their lines at the end of the same cycle. */
void cpu_tick(cpu6510 *c);
void cpu_step(cpu6510 *c);
void cpu_end_cycle(cpu6510 *c);

/* 1 if the next cycle fetches an opcode (instruction boundary). */
int cpu_at_fetch(const cpu6510 *c);

/* Interrupt lines; source is one bit (e.g. 1 = CIA1, 2 = VIC). */
void cpu_set_irq(cpu6510 *c, uint8_t source, int active);
void cpu_set_nmi(cpu6510 *c, uint8_t source, int active);

/* SO pin (set overflow): a falling edge sets V. The 1541 wires its
 * "byte ready" signal there, loaders wait for it with BVC. */
void cpu_set_overflow(cpu6510 *c);

#endif
