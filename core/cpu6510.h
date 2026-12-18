/*
 * cpu6510.h – MOS 6510, taktgenau.
 *
 * Ein Aufruf von cpu_tick() ist genau ein Takt mit genau einem Buszugriff
 * (Lesen oder Schreiben), auch die Blindzugriffe des Originals.
 * Der Prozessorport ($00/$01) gehört zum Speichersystem (core/c64.c),
 * damit derselbe Kern auch als reiner 6502 testbar ist.
 */
#ifndef CPU6510_H
#define CPU6510_H

#include <stdint.h>

enum {
    CPU_FLAG_C = 0x01,
    CPU_FLAG_Z = 0x02,
    CPU_FLAG_I = 0x04,
    CPU_FLAG_D = 0x08,
    CPU_FLAG_B = 0x10,  /* nur auf dem Stapel */
    CPU_FLAG_U = 0x20,  /* immer 1 */
    CPU_FLAG_V = 0x40,
    CPU_FLAG_N = 0x80
};

typedef uint8_t (*cpu_read_fn)(void *ctx, uint16_t addr);
typedef void (*cpu_write_fn)(void *ctx, uint16_t addr, uint8_t val);

typedef struct cpu6510 {
    /* Register */
    uint16_t pc;
    uint8_t a, x, y, s, p;

    /* Zustand innerhalb eines Befehls */
    uint8_t ir;         /* aktueller Opcode */
    uint8_t state;      /* nächster Mikroschritt (intern) */
    uint8_t idx;        /* X oder Y für indizierte Adressierung */
    uint8_t lat;        /* Zwischenspeicher (Datum, Adress-Low) */
    uint8_t zp;         /* Zeiger in der Zeropage */
    uint8_t crossed;    /* Seitengrenze überschritten */
    uint8_t intr;       /* 0 = BRK, 1 = IRQ/NMI-Folge, 2 = RESET */
    uint16_t ea;        /* effektive Adresse */

    /* Interrupts */
    uint8_t irq_lines;  /* Bitmaske aktiver IRQ-Quellen (low-aktiv gedacht) */
    uint8_t nmi_lines;  /* Bitmaske aktiver NMI-Quellen */
    uint8_t nmi_prev;   /* NMI-Leitung im vorigen Takt */
    uint8_t nmi_latch;  /* erkannte NMI-Flanke, noch nicht bedient */
    uint8_t irq_cond;   /* Interruptbedingung am Ende des vorigen Takts */
    uint8_t int_pending;/* im letzten Befehlstakt abgefragt: Interrupt folgt */

    uint8_t rdy;        /* 1 = läuft; 0 = hält bei Lesezugriffen an (VIC-II BA) */
    uint8_t jammed;     /* bei unbekanntem Opcode stehengeblieben */

    uint64_t cycles;    /* gezählte Takte */
    uint64_t instructions;
    uint16_t last_op_pc;/* Adresse des zuletzt geholten Opcodes */

    cpu_read_fn read;
    cpu_write_fn write;
    void *ctx;
} cpu6510;

void cpu_init(cpu6510 *c, cpu_read_fn rd, cpu_write_fn wr, void *ctx);

/* Löst die RESET-Folge aus (7 Takte, Vektor $FFFC). */
void cpu_reset(cpu6510 *c);

/* Setzt PC direkt; der nächste Takt holt dort einen Opcode (für Tests). */
void cpu_set_pc(cpu6510 *c, uint16_t pc);

/* Ein Takt: cpu_step() (Buszugriff) und cpu_end_cycle() (Interrupt-
 * leitungen abtasten). Im C64 laufen dazwischen CIA und VIC-II, damit die
 * CPU deren Leitungen am Ende desselben Takts sieht. */
void cpu_tick(cpu6510 *c);
void cpu_step(cpu6510 *c);
void cpu_end_cycle(cpu6510 *c);

/* 1, wenn der nächste Takt einen Opcode holt (Befehlsgrenze). */
int cpu_at_fetch(const cpu6510 *c);

/* Interruptleitungen; source ist ein Bit (z. B. 1 = CIA1, 2 = VIC). */
void cpu_set_irq(cpu6510 *c, uint8_t source, int active);
void cpu_set_nmi(cpu6510 *c, uint8_t source, int active);

#endif
