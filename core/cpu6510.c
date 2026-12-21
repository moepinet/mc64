/*
 * cpu6510.c – MOS 6510, cycle-exact (one cycle per cpu_tick()).
 *
 * Each micro-step performs its bus access first and changes state only
 * afterwards. This way a read cycle can simply be repeated when RDY = 0.
 * Cycle sequences follow "64doc" (John West, Marko Mäkelä).
 *
 * Interrupts: the condition is sampled at the end of every cycle (irq_cond).
 * In the last cycle of an instruction the value from the second-to-last
 * cycle is taken over (int_pending). Hence CLI/SEI/PLP only take effect
 * after the following instruction, RTI immediately. A taken branch without
 * page crossing does not poll again in the third cycle. An NMI edge up to
 * the vector fetch redirects BRK/IRQ to the NMI vector.
 *
 * Undocumented opcodes (NMOS) run with the cycle sequences of their
 * addressing modes: SLO, RLA, SRE, RRA, DCP, ISC (read-modify-write, also
 * abs,Y and (zp),Y), SAX, LAX, LAS, ANC, ALR, ARR, SBX, SBC #, the NOPs with
 * operands, and the unstable ones: ANE and LXA with the constant $EE, SHA,
 * SHX, SHY, TAS store "value AND (high byte + 1)" and on a page crossing
 * use that value as the high byte of the address. If RDY was low in the
 * cycle before the write (the VIC took the bus), the AND is dropped and
 * the plain value is stored. The twelve JAM opcodes halt the CPU.
 */
#include "cpu6510.h"

#include <stddef.h>

/* Addressing modes and special sequences */
enum {
    M_JAM = 0,  /* JAM/KIL: the CPU halts */
    M_IMP, M_IMM, M_ZP, M_ZPX, M_ZPY, M_ABS, M_ABX, M_ABY, M_IZX, M_IZY,
    M_REL, M_BRK, M_JSR, M_RTS, M_RTI, M_JMP, M_JMPI, M_PUSH, M_PULL
};

/* Operations */
enum {
    O_NONE = 0,
    /* read */
    O_LDA, O_LDX, O_LDY, O_ADC, O_SBC, O_AND, O_ORA, O_EOR,
    O_CMP, O_CPX, O_CPY, O_BIT,
    O_LAX, O_LAS, O_ANC, O_ALR, O_ARR, O_SBX, O_ANE, O_LXA, O_NOPR,  /* undocumented */
    /* write */
    O_STA, O_STX, O_STY,
    O_SAX, O_SHA, O_SHX, O_SHY, O_TAS,                              /* undocumented */
    /* read-modify-write (or accumulator for M_IMP) */
    O_ASL, O_LSR, O_ROL, O_ROR, O_INC, O_DEC,
    O_SLO, O_RLA, O_SRE, O_RRA, O_DCP, O_ISC,                       /* undocumented */
    /* implied */
    O_TAX, O_TXA, O_TAY, O_TYA, O_TSX, O_TXS, O_INX, O_INY, O_DEX, O_DEY,
    O_CLC, O_SEC, O_CLI, O_SEI, O_CLD, O_SED, O_CLV, O_NOP,
    /* Jumps */
    O_BPL, O_BMI, O_BVC, O_BVS, O_BCC, O_BCS, O_BNE, O_BEQ,
    /* Stack */
    O_PHA, O_PHP, O_PLA, O_PLP,
    O_COUNT
};

enum { K_READ, K_WRITE, K_RMW };

typedef struct { uint8_t mode, op; } opinfo;

#define E(m, o) { M_##m, O_##o }
static const opinfo optab[256] = {
    [0x00] = E(BRK, NONE), [0x01] = E(IZX, ORA), [0x05] = E(ZP, ORA),
    [0x06] = E(ZP, ASL),   [0x08] = E(PUSH, PHP), [0x09] = E(IMM, ORA),
    [0x0A] = E(IMP, ASL),  [0x0D] = E(ABS, ORA), [0x0E] = E(ABS, ASL),
    [0x10] = E(REL, BPL),  [0x11] = E(IZY, ORA), [0x15] = E(ZPX, ORA),
    [0x16] = E(ZPX, ASL),  [0x18] = E(IMP, CLC), [0x19] = E(ABY, ORA),
    [0x1D] = E(ABX, ORA),  [0x1E] = E(ABX, ASL),
    [0x20] = E(JSR, NONE), [0x21] = E(IZX, AND), [0x24] = E(ZP, BIT),
    [0x25] = E(ZP, AND),   [0x26] = E(ZP, ROL),  [0x28] = E(PULL, PLP),
    [0x29] = E(IMM, AND),  [0x2A] = E(IMP, ROL), [0x2C] = E(ABS, BIT),
    [0x2D] = E(ABS, AND),  [0x2E] = E(ABS, ROL),
    [0x30] = E(REL, BMI),  [0x31] = E(IZY, AND), [0x35] = E(ZPX, AND),
    [0x36] = E(ZPX, ROL),  [0x38] = E(IMP, SEC), [0x39] = E(ABY, AND),
    [0x3D] = E(ABX, AND),  [0x3E] = E(ABX, ROL),
    [0x40] = E(RTI, NONE), [0x41] = E(IZX, EOR), [0x45] = E(ZP, EOR),
    [0x46] = E(ZP, LSR),   [0x48] = E(PUSH, PHA), [0x49] = E(IMM, EOR),
    [0x4A] = E(IMP, LSR),  [0x4C] = E(JMP, NONE), [0x4D] = E(ABS, EOR),
    [0x4E] = E(ABS, LSR),
    [0x50] = E(REL, BVC),  [0x51] = E(IZY, EOR), [0x55] = E(ZPX, EOR),
    [0x56] = E(ZPX, LSR),  [0x58] = E(IMP, CLI), [0x59] = E(ABY, EOR),
    [0x5D] = E(ABX, EOR),  [0x5E] = E(ABX, LSR),
    [0x60] = E(RTS, NONE), [0x61] = E(IZX, ADC), [0x65] = E(ZP, ADC),
    [0x66] = E(ZP, ROR),   [0x68] = E(PULL, PLA), [0x69] = E(IMM, ADC),
    [0x6A] = E(IMP, ROR),  [0x6C] = E(JMPI, NONE), [0x6D] = E(ABS, ADC),
    [0x6E] = E(ABS, ROR),
    [0x70] = E(REL, BVS),  [0x71] = E(IZY, ADC), [0x75] = E(ZPX, ADC),
    [0x76] = E(ZPX, ROR),  [0x78] = E(IMP, SEI), [0x79] = E(ABY, ADC),
    [0x7D] = E(ABX, ADC),  [0x7E] = E(ABX, ROR),
    [0x81] = E(IZX, STA),  [0x84] = E(ZP, STY),  [0x85] = E(ZP, STA),
    [0x86] = E(ZP, STX),   [0x88] = E(IMP, DEY), [0x8A] = E(IMP, TXA),
    [0x8C] = E(ABS, STY),  [0x8D] = E(ABS, STA), [0x8E] = E(ABS, STX),
    [0x90] = E(REL, BCC),  [0x91] = E(IZY, STA), [0x94] = E(ZPX, STY),
    [0x95] = E(ZPX, STA),  [0x96] = E(ZPY, STX), [0x98] = E(IMP, TYA),
    [0x99] = E(ABY, STA),  [0x9A] = E(IMP, TXS), [0x9D] = E(ABX, STA),
    [0xA0] = E(IMM, LDY),  [0xA1] = E(IZX, LDA), [0xA2] = E(IMM, LDX),
    [0xA4] = E(ZP, LDY),   [0xA5] = E(ZP, LDA),  [0xA6] = E(ZP, LDX),
    [0xA8] = E(IMP, TAY),  [0xA9] = E(IMM, LDA), [0xAA] = E(IMP, TAX),
    [0xAC] = E(ABS, LDY),  [0xAD] = E(ABS, LDA), [0xAE] = E(ABS, LDX),
    [0xB0] = E(REL, BCS),  [0xB1] = E(IZY, LDA), [0xB4] = E(ZPX, LDY),
    [0xB5] = E(ZPX, LDA),  [0xB6] = E(ZPY, LDX), [0xB8] = E(IMP, CLV),
    [0xB9] = E(ABY, LDA),  [0xBA] = E(IMP, TSX), [0xBC] = E(ABX, LDY),
    [0xBD] = E(ABX, LDA),  [0xBE] = E(ABY, LDX),
    [0xC0] = E(IMM, CPY),  [0xC1] = E(IZX, CMP), [0xC4] = E(ZP, CPY),
    [0xC5] = E(ZP, CMP),   [0xC6] = E(ZP, DEC),  [0xC8] = E(IMP, INY),
    [0xC9] = E(IMM, CMP),  [0xCA] = E(IMP, DEX), [0xCC] = E(ABS, CPY),
    [0xCD] = E(ABS, CMP),  [0xCE] = E(ABS, DEC),
    [0xD0] = E(REL, BNE),  [0xD1] = E(IZY, CMP), [0xD5] = E(ZPX, CMP),
    [0xD6] = E(ZPX, DEC),  [0xD8] = E(IMP, CLD), [0xD9] = E(ABY, CMP),
    [0xDD] = E(ABX, CMP),  [0xDE] = E(ABX, DEC),
    [0xE0] = E(IMM, CPX),  [0xE1] = E(IZX, SBC), [0xE4] = E(ZP, CPX),
    [0xE5] = E(ZP, SBC),   [0xE6] = E(ZP, INC),  [0xE8] = E(IMP, INX),
    [0xE9] = E(IMM, SBC),  [0xEA] = E(IMP, NOP), [0xEC] = E(ABS, CPX),
    [0xED] = E(ABS, SBC),  [0xEE] = E(ABS, INC),
    [0xF0] = E(REL, BEQ),  [0xF1] = E(IZY, SBC), [0xF5] = E(ZPX, SBC),
    [0xF6] = E(ZPX, INC),  [0xF8] = E(IMP, SED), [0xF9] = E(ABY, SBC),
    [0xFD] = E(ABX, SBC),  [0xFE] = E(ABX, INC),

    /* ---- undocumented ---- */
    [0x03] = E(IZX, SLO), [0x07] = E(ZP, SLO), [0x0F] = E(ABS, SLO), [0x13] = E(IZY, SLO),
    [0x17] = E(ZPX, SLO), [0x1B] = E(ABY, SLO), [0x1F] = E(ABX, SLO),
    [0x23] = E(IZX, RLA), [0x27] = E(ZP, RLA), [0x2F] = E(ABS, RLA), [0x33] = E(IZY, RLA),
    [0x37] = E(ZPX, RLA), [0x3B] = E(ABY, RLA), [0x3F] = E(ABX, RLA),
    [0x43] = E(IZX, SRE), [0x47] = E(ZP, SRE), [0x4F] = E(ABS, SRE), [0x53] = E(IZY, SRE),
    [0x57] = E(ZPX, SRE), [0x5B] = E(ABY, SRE), [0x5F] = E(ABX, SRE),
    [0x63] = E(IZX, RRA), [0x67] = E(ZP, RRA), [0x6F] = E(ABS, RRA), [0x73] = E(IZY, RRA),
    [0x77] = E(ZPX, RRA), [0x7B] = E(ABY, RRA), [0x7F] = E(ABX, RRA),
    [0xC3] = E(IZX, DCP), [0xC7] = E(ZP, DCP), [0xCF] = E(ABS, DCP), [0xD3] = E(IZY, DCP),
    [0xD7] = E(ZPX, DCP), [0xDB] = E(ABY, DCP), [0xDF] = E(ABX, DCP),
    [0xE3] = E(IZX, ISC), [0xE7] = E(ZP, ISC), [0xEF] = E(ABS, ISC), [0xF3] = E(IZY, ISC),
    [0xF7] = E(ZPX, ISC), [0xFB] = E(ABY, ISC), [0xFF] = E(ABX, ISC),
    [0x83] = E(IZX, SAX), [0x87] = E(ZP, SAX), [0x8F] = E(ABS, SAX), [0x97] = E(ZPY, SAX),
    [0xA3] = E(IZX, LAX), [0xA7] = E(ZP, LAX), [0xAF] = E(ABS, LAX), [0xB3] = E(IZY, LAX),
    [0xB7] = E(ZPY, LAX), [0xBF] = E(ABY, LAX),
    [0x0B] = E(IMM, ANC), [0x2B] = E(IMM, ANC), [0x4B] = E(IMM, ALR), [0x6B] = E(IMM, ARR),
    [0x8B] = E(IMM, ANE), [0xAB] = E(IMM, LXA), [0xCB] = E(IMM, SBX), [0xEB] = E(IMM, SBC),
    [0x93] = E(IZY, SHA), [0x9F] = E(ABY, SHA), [0x9E] = E(ABY, SHX), [0x9C] = E(ABX, SHY),
    [0x9B] = E(ABY, TAS), [0xBB] = E(ABY, LAS),
    [0x1A] = E(IMP, NOP), [0x3A] = E(IMP, NOP), [0x5A] = E(IMP, NOP), [0x7A] = E(IMP, NOP),
    [0xDA] = E(IMP, NOP), [0xFA] = E(IMP, NOP),
    [0x80] = E(IMM, NOPR), [0x82] = E(IMM, NOPR), [0x89] = E(IMM, NOPR), [0xC2] = E(IMM, NOPR),
    [0xE2] = E(IMM, NOPR),
    [0x04] = E(ZP, NOPR), [0x44] = E(ZP, NOPR), [0x64] = E(ZP, NOPR), [0x0C] = E(ABS, NOPR),
    [0x14] = E(ZPX, NOPR), [0x34] = E(ZPX, NOPR), [0x54] = E(ZPX, NOPR), [0x74] = E(ZPX, NOPR),
    [0xD4] = E(ZPX, NOPR), [0xF4] = E(ZPX, NOPR),
    [0x1C] = E(ABX, NOPR), [0x3C] = E(ABX, NOPR), [0x5C] = E(ABX, NOPR), [0x7C] = E(ABX, NOPR),
    [0xDC] = E(ABX, NOPR), [0xFC] = E(ABX, NOPR),
};
#undef E

static uint8_t kind_of(uint8_t op)
{
    if (op >= O_STA && op <= O_TAS) return K_WRITE;
    if (op >= O_ASL && op <= O_ISC) return K_RMW;
    return K_READ;
}

/* Micro-steps */
enum {
    S_FETCH = 0,
    S_IMP, S_IMM,
    S_ZP, S_ZPI1, S_ZPI2,
    S_ABS1, S_ABS2, S_ABI2,
    S_IZX1, S_IZX2, S_IZX3, S_IZX4,
    S_IZY1, S_IZY2, S_IZY3,
    S_FIX,                     /* indexed: read with unchecked high byte */
    S_R, S_W, S_RMW1, S_RMW2, S_RMW3,
    S_BR1, S_BR2, S_BR3,
    S_JMP1, S_JMP2,
    S_JMPI1, S_JMPI2, S_JMPI3, S_JMPI4,
    S_JSR1, S_JSR2, S_JSR3, S_JSR4, S_JSR5,
    S_RTS1, S_RTS2, S_RTS3, S_RTS4, S_RTS5,
    S_RTI1, S_RTI2, S_RTI3, S_RTI4, S_RTI5,
    S_PUSH1, S_PUSH2,
    S_PULL1, S_PULL2, S_PULL3,
    S_BRK1, S_BRK2, S_BRK3, S_BRK4, S_BRK5, S_BRK6,
    S_JAM
};

/* Read access; with RDY = 0 the cycle is repeated without a state change. */
#define READ(dst, addr) do {                                  \
        if (!c->rdy) return;                                  \
        (dst) = c->read(c->ctx, (uint16_t)(addr));            \
    } while (0)
#define WRITE(addr, val) c->write(c->ctx, (uint16_t)(addr), (uint8_t)(val))

/* Last cycle of an instruction: poll interrupts, then fetch the opcode. */
#define DONE() do { c->int_pending = c->irq_cond; c->state = S_FETCH; } while (0)

static inline void set_nz(cpu6510 *c, uint8_t v)
{
    c->p = (uint8_t)((c->p & ~(CPU_FLAG_N | CPU_FLAG_Z)) | (v & 0x80) | (v ? 0 : CPU_FLAG_Z));
}

static inline void set_flag(cpu6510 *c, uint8_t f, int on)
{
    if (on) c->p |= f; else c->p &= (uint8_t)~f;
}

static void op_adc(cpu6510 *c, uint8_t v)
{
    unsigned a = c->a, carry = c->p & CPU_FLAG_C;
    if (c->p & CPU_FLAG_D) {
        /* NMOS decimal mode; Z comes from the binary sum, N/V from the
         * intermediate result after correcting the low digit. */
        unsigned t = (a & 0x0F) + (v & 0x0F) + carry;
        if (t > 0x09) t += 0x06;
        if (t <= 0x0F) t = (t & 0x0F) + (a & 0xF0) + (v & 0xF0);
        else           t = (t & 0x0F) + (a & 0xF0) + (v & 0xF0) + 0x10;
        set_flag(c, CPU_FLAG_Z, ((a + v + carry) & 0xFF) == 0);
        set_flag(c, CPU_FLAG_N, t & 0x80);
        set_flag(c, CPU_FLAG_V, ((a ^ t) & 0x80) && !((a ^ v) & 0x80));
        if ((t & 0x1F0) > 0x90) t += 0x60;
        set_flag(c, CPU_FLAG_C, (t & 0xFF0) > 0xF0);
        c->a = (uint8_t)t;
    } else {
        unsigned t = a + v + carry;
        set_flag(c, CPU_FLAG_C, t > 0xFF);
        set_flag(c, CPU_FLAG_V, (~(a ^ v) & (a ^ t)) & 0x80);
        c->a = (uint8_t)t;
        set_nz(c, c->a);
    }
}

static void op_sbc(cpu6510 *c, uint8_t v)
{
    unsigned a = c->a, borrow = (c->p & CPU_FLAG_C) ? 0 : 1;
    unsigned t = a - v - borrow;    /* flags always from the binary calculation */
    set_flag(c, CPU_FLAG_C, t < 0x100);
    set_flag(c, CPU_FLAG_V, ((a ^ t) & 0x80) && ((a ^ v) & 0x80));
    set_nz(c, (uint8_t)t);
    if (c->p & CPU_FLAG_D) {
        unsigned d = (a & 0x0F) - (v & 0x0F) - borrow;
        if (d & 0x10) d = ((d - 0x06) & 0x0F) | ((a & 0xF0) - (v & 0xF0) - 0x10);
        else          d = (d & 0x0F) | ((a & 0xF0) - (v & 0xF0));
        if (d & 0x100) d -= 0x60;
        c->a = (uint8_t)d;
    } else {
        c->a = (uint8_t)t;
    }
}

static void op_cmp(cpu6510 *c, uint8_t reg, uint8_t v)
{
    unsigned t = (unsigned)reg - v;
    set_flag(c, CPU_FLAG_C, reg >= v);
    set_nz(c, (uint8_t)t);
}

/* ARR: AND, then ROR A; flags from the rotation, in decimal mode the NMOS
 * correction of both digits (after "64doc") */
static void op_arr(cpu6510 *c, uint8_t v)
{
    uint8_t t = c->a & v, carry = c->p & CPU_FLAG_C;
    uint8_t r = (uint8_t)((t >> 1) | (carry << 7));
    if (c->p & CPU_FLAG_D) {
        set_flag(c, CPU_FLAG_N, carry);
        set_flag(c, CPU_FLAG_Z, r == 0);
        set_flag(c, CPU_FLAG_V, (t ^ r) & 0x40);
        if ((t & 0x0F) + (t & 0x01) > 0x05) r = (uint8_t)((r & 0xF0) | ((r + 0x06) & 0x0F));
        if ((t & 0xF0) + (t & 0x10) > 0x50) {
            r = (uint8_t)((r & 0x0F) | ((r + 0x60) & 0xF0));
            c->p |= CPU_FLAG_C;
        } else {
            c->p &= (uint8_t)~CPU_FLAG_C;
        }
    } else {
        set_nz(c, r);
        set_flag(c, CPU_FLAG_C, r & 0x40);
        set_flag(c, CPU_FLAG_V, ((r >> 6) ^ (r >> 5)) & 0x01);
    }
    c->a = r;
}

static void exec_read(cpu6510 *c, uint8_t op, uint8_t v)
{
    switch (op) {
    case O_LDA: c->a = v; set_nz(c, v); break;
    case O_LDX: c->x = v; set_nz(c, v); break;
    case O_LDY: c->y = v; set_nz(c, v); break;
    case O_ADC: op_adc(c, v); break;
    case O_SBC: op_sbc(c, v); break;
    case O_AND: c->a &= v; set_nz(c, c->a); break;
    case O_ORA: c->a |= v; set_nz(c, c->a); break;
    case O_EOR: c->a ^= v; set_nz(c, c->a); break;
    case O_CMP: op_cmp(c, c->a, v); break;
    case O_CPX: op_cmp(c, c->x, v); break;
    case O_CPY: op_cmp(c, c->y, v); break;
    case O_BIT:
        c->p = (uint8_t)((c->p & ~(CPU_FLAG_N | CPU_FLAG_V | CPU_FLAG_Z))
                         | (v & (CPU_FLAG_N | CPU_FLAG_V)) | ((c->a & v) ? 0 : CPU_FLAG_Z));
        break;
    /* undocumented */
    case O_LAX: c->a = c->x = v; set_nz(c, v); break;
    case O_LAS: c->a = c->x = c->s = v & c->s; set_nz(c, c->a); break;
    case O_ANC: c->a &= v; set_nz(c, c->a); set_flag(c, CPU_FLAG_C, c->a & 0x80); break;
    case O_ALR:
        c->a &= v;
        set_flag(c, CPU_FLAG_C, c->a & 0x01);
        c->a >>= 1;
        set_nz(c, c->a);
        break;
    case O_ARR: op_arr(c, v); break;
    case O_SBX: {
        uint8_t t = c->a & c->x;
        set_flag(c, CPU_FLAG_C, t >= v);
        c->x = (uint8_t)(t - v);
        set_nz(c, c->x);
        break;
    }
    case O_ANE: c->a = (uint8_t)((c->a | 0xEE) & c->x & v); set_nz(c, c->a); break;
    case O_LXA: c->a = c->x = (uint8_t)((c->a | 0xEE) & v); set_nz(c, c->a); break;
    default: break;  /* O_NOPR: read only */
    }
}

static uint8_t store_value(const cpu6510 *c, uint8_t op)
{
    switch (op) {
    case O_STA: return c->a;
    case O_STX: case O_SHX: return c->x;
    case O_SAX: case O_SHA: return c->a & c->x;
    case O_TAS: return c->s;
    default:    return c->y;    /* O_STY, O_SHY */
    }
}

static uint8_t exec_rmw(cpu6510 *c, uint8_t op, uint8_t v)
{
    uint8_t r;
    switch (op) {
    /* undocumented: shift or count, then combine with A (flags from that) */
    case O_SLO: r = exec_rmw(c, O_ASL, v); c->a |= r; set_nz(c, c->a); return r;
    case O_RLA: r = exec_rmw(c, O_ROL, v); c->a &= r; set_nz(c, c->a); return r;
    case O_SRE: r = exec_rmw(c, O_LSR, v); c->a ^= r; set_nz(c, c->a); return r;
    case O_RRA: r = exec_rmw(c, O_ROR, v); op_adc(c, r); return r;
    case O_DCP: r = (uint8_t)(v - 1); op_cmp(c, c->a, r); return r;
    case O_ISC: r = (uint8_t)(v + 1); op_sbc(c, r); return r;
    case O_ASL: set_flag(c, CPU_FLAG_C, v & 0x80); r = (uint8_t)(v << 1); break;
    case O_LSR: set_flag(c, CPU_FLAG_C, v & 0x01); r = v >> 1; break;
    case O_ROL: r = (uint8_t)((v << 1) | (c->p & CPU_FLAG_C));
                set_flag(c, CPU_FLAG_C, v & 0x80); break;
    case O_ROR: r = (uint8_t)((v >> 1) | ((c->p & CPU_FLAG_C) << 7));
                set_flag(c, CPU_FLAG_C, v & 0x01); break;
    case O_INC: r = (uint8_t)(v + 1); break;
    default:    r = (uint8_t)(v - 1); break;  /* O_DEC */
    }
    set_nz(c, r);
    return r;
}

static void exec_implied(cpu6510 *c, uint8_t op)
{
    switch (op) {
    case O_ASL: case O_LSR: case O_ROL: case O_ROR:
        c->a = exec_rmw(c, op, c->a); break;
    case O_TAX: c->x = c->a; set_nz(c, c->x); break;
    case O_TXA: c->a = c->x; set_nz(c, c->a); break;
    case O_TAY: c->y = c->a; set_nz(c, c->y); break;
    case O_TYA: c->a = c->y; set_nz(c, c->a); break;
    case O_TSX: c->x = c->s; set_nz(c, c->x); break;
    case O_TXS: c->s = c->x; break;
    case O_INX: c->x++; set_nz(c, c->x); break;
    case O_INY: c->y++; set_nz(c, c->y); break;
    case O_DEX: c->x--; set_nz(c, c->x); break;
    case O_DEY: c->y--; set_nz(c, c->y); break;
    case O_CLC: c->p &= (uint8_t)~CPU_FLAG_C; break;
    case O_SEC: c->p |= CPU_FLAG_C; break;
    case O_CLI: c->p &= (uint8_t)~CPU_FLAG_I; break;
    case O_SEI: c->p |= CPU_FLAG_I; break;
    case O_CLD: c->p &= (uint8_t)~CPU_FLAG_D; break;
    case O_SED: c->p |= CPU_FLAG_D; break;
    case O_CLV: c->p &= (uint8_t)~CPU_FLAG_V; break;
    default: break;  /* O_NOP */
    }
}

static int branch_taken(const cpu6510 *c, uint8_t op)
{
    switch (op) {
    case O_BPL: return !(c->p & CPU_FLAG_N);
    case O_BMI: return  (c->p & CPU_FLAG_N);
    case O_BVC: return !(c->p & CPU_FLAG_V);
    case O_BVS: return  (c->p & CPU_FLAG_V);
    case O_BCC: return !(c->p & CPU_FLAG_C);
    case O_BCS: return  (c->p & CPU_FLAG_C);
    case O_BNE: return !(c->p & CPU_FLAG_Z);
    default:    return  (c->p & CPU_FLAG_Z);  /* O_BEQ */
    }
}

/* After address calculation: data cycles depending on the operation. */
static inline void to_data(cpu6510 *c)
{
    switch (kind_of(optab[c->ir].op)) {
    case K_READ:  c->state = S_R; break;
    case K_WRITE: c->state = S_W; break;
    default:      c->state = S_RMW1; break;
    }
}

static const uint8_t first_state[] = {
    [M_JAM] = S_JAM,   [M_IMP] = S_IMP,   [M_IMM] = S_IMM,   [M_ZP] = S_ZP,
    [M_ZPX] = S_ZPI1,  [M_ZPY] = S_ZPI1,  [M_ABS] = S_ABS1,  [M_ABX] = S_ABS1,
    [M_ABY] = S_ABS1,  [M_IZX] = S_IZX1,  [M_IZY] = S_IZY1,  [M_REL] = S_BR1,
    [M_BRK] = S_BRK1,  [M_JSR] = S_JSR1,  [M_RTS] = S_RTS1,  [M_RTI] = S_RTI1,
    [M_JMP] = S_JMP1,  [M_JMPI] = S_JMPI1, [M_PUSH] = S_PUSH1, [M_PULL] = S_PULL1,
};

static void step(cpu6510 *c)
{
    const opinfo *oi = &optab[c->ir];
    uint8_t v;

    switch (c->state) {
    case S_FETCH:
        if (c->int_pending) {
            /* Opcode is read but replaced by BRK; PC stays. */
            READ(v, c->pc);
            (void)v;
            c->ir = 0x00;
            c->intr = 1;
            c->int_pending = 0;
            c->state = S_BRK1;
            return;
        }
        READ(c->ir, c->pc);
        c->last_op_pc = c->pc;
        c->pc++;
        c->instructions++;
        oi = &optab[c->ir];
        c->idx = (oi->mode == M_ABY || oi->mode == M_IZY || oi->mode == M_ZPY) ? c->y : c->x;
        c->intr = 0;
        c->state = first_state[oi->mode];
        return;

    /* ---- implied, immediate ---- */
    case S_IMP:
        READ(v, c->pc); (void)v;
        exec_implied(c, oi->op);
        DONE();
        return;
    case S_IMM:
        READ(v, c->pc);
        c->pc++;
        exec_read(c, oi->op, v);
        DONE();
        return;

    /* ---- zero page ---- */
    case S_ZP:
        READ(v, c->pc);
        c->pc++;
        c->ea = v;
        to_data(c);
        return;
    case S_ZPI1:
        READ(c->zp, c->pc);
        c->pc++;
        c->state = S_ZPI2;
        return;
    case S_ZPI2:
        READ(v, c->zp); (void)v;  /* dummy read of the unindexed address */
        c->ea = (uint8_t)(c->zp + c->idx);
        to_data(c);
        return;

    /* ---- absolute ---- */
    case S_ABS1:
        READ(c->lat, c->pc);
        c->pc++;
        c->state = (oi->mode == M_ABS) ? S_ABS2 : S_ABI2;
        return;
    case S_ABS2:
        READ(v, c->pc);
        c->pc++;
        c->ea = (uint16_t)(v << 8 | c->lat);
        to_data(c);
        return;
    case S_ABI2:
        READ(v, c->pc);
        c->pc++;
        c->crossed = (c->lat + c->idx) > 0xFF;
        c->ea = (uint16_t)(v << 8 | (uint8_t)(c->lat + c->idx));
        c->state = S_FIX;
        return;

    /* ---- (zp,X) ---- */
    case S_IZX1:
        READ(c->zp, c->pc);
        c->pc++;
        c->state = S_IZX2;
        return;
    case S_IZX2:
        READ(v, c->zp); (void)v;
        c->zp = (uint8_t)(c->zp + c->x);
        c->state = S_IZX3;
        return;
    case S_IZX3:
        READ(c->lat, c->zp);
        c->state = S_IZX4;
        return;
    case S_IZX4:
        READ(v, (uint8_t)(c->zp + 1));
        c->ea = (uint16_t)(v << 8 | c->lat);
        to_data(c);
        return;

    /* ---- (zp),Y ---- */
    case S_IZY1:
        READ(c->zp, c->pc);
        c->pc++;
        c->state = S_IZY2;
        return;
    case S_IZY2:
        READ(c->lat, c->zp);
        c->state = S_IZY3;
        return;
    case S_IZY3:
        READ(v, (uint8_t)(c->zp + 1));
        c->crossed = (c->lat + c->y) > 0xFF;
        c->ea = (uint16_t)(v << 8 | (uint8_t)(c->lat + c->y));
        c->state = S_FIX;
        return;

    /* ---- indexed: read with unchecked high byte ---- */
    case S_FIX:
        /* SHA/SHX/SHY/TAS: remember (bit 1 of crossed) that the CPU was
         * halted in the cycle before the write */
        if (!c->rdy && oi->op >= O_SHA && oi->op <= O_TAS) c->crossed |= 2;
        READ(v, c->ea);
        if (kind_of(oi->op) == K_READ && !(c->crossed & 1)) {
            exec_read(c, oi->op, v);
            DONE();
            return;
        }
        if (c->crossed & 1) c->ea = (uint16_t)(c->ea + 0x100);
        to_data(c);
        return;

    /* ---- data cycles ---- */
    case S_R:
        READ(v, c->ea);
        exec_read(c, oi->op, v);
        DONE();
        return;
    case S_W:
        if (oi->op >= O_SHA && oi->op <= O_TAS) {
            /* value AND (high byte of the base address + 1); on a page
             * crossing that value also becomes the high byte of the address */
            int crossed = c->crossed & 1, halted = c->crossed & 2;
            uint8_t h1 = (uint8_t)((c->ea >> 8) + 1 - crossed);
            if (oi->op == O_TAS) c->s = c->a & c->x;
            uint8_t val = store_value(c, oi->op);
            if (!halted) val &= h1;
            uint16_t addr = crossed ? (uint16_t)(val << 8 | (c->ea & 0xFF)) : c->ea;
            WRITE(addr, val);
        } else {
            WRITE(c->ea, store_value(c, oi->op));
        }
        DONE();
        return;
    case S_RMW1:
        READ(c->lat, c->ea);
        c->state = S_RMW2;
        return;
    case S_RMW2:
        WRITE(c->ea, c->lat);     /* old value is written back */
        c->lat = exec_rmw(c, oi->op, c->lat);
        c->state = S_RMW3;
        return;
    case S_RMW3:
        WRITE(c->ea, c->lat);
        DONE();
        return;

    /* ---- conditional branches ---- */
    case S_BR1:
        READ(c->lat, c->pc);
        c->pc++;
        c->int_pending = c->irq_cond;          /* poll in cycle 2 */
        if (!branch_taken(c, oi->op)) {
            c->state = S_FETCH;
            return;
        }
        c->state = S_BR2;
        return;
    case S_BR2:
        READ(v, c->pc); (void)v;
        c->ea = (uint16_t)(c->pc + (int8_t)c->lat);
        c->pc = (uint16_t)((c->pc & 0xFF00) | (c->ea & 0x00FF));
        if (c->ea == c->pc) {
            c->state = S_FETCH;                /* no new poll */
            return;
        }
        c->state = S_BR3;
        return;
    case S_BR3:
        READ(v, c->pc); (void)v;               /* wrong high byte */
        c->pc = c->ea;
        DONE();
        return;

    /* ---- JMP ---- */
    case S_JMP1:
        READ(c->lat, c->pc);
        c->pc++;
        c->state = S_JMP2;
        return;
    case S_JMP2:
        READ(v, c->pc);
        c->pc = (uint16_t)(v << 8 | c->lat);
        DONE();
        return;
    case S_JMPI1:
        READ(c->lat, c->pc);
        c->pc++;
        c->state = S_JMPI2;
        return;
    case S_JMPI2:
        READ(v, c->pc);
        c->pc++;
        c->ea = (uint16_t)(v << 8 | c->lat);
        c->state = S_JMPI3;
        return;
    case S_JMPI3:
        READ(c->lat, c->ea);
        c->state = S_JMPI4;
        return;
    case S_JMPI4:
        /* Bug of the original: no carry into the pointer's high byte */
        READ(v, (c->ea & 0xFF00) | (uint8_t)(c->ea + 1));
        c->pc = (uint16_t)(v << 8 | c->lat);
        DONE();
        return;

    /* ---- JSR / RTS / RTI ---- */
    case S_JSR1:
        READ(c->lat, c->pc);
        c->pc++;
        c->state = S_JSR2;
        return;
    case S_JSR2:
        READ(v, 0x100 | c->s); (void)v;
        c->state = S_JSR3;
        return;
    case S_JSR3:
        WRITE(0x100 | c->s, c->pc >> 8);
        c->s--;
        c->state = S_JSR4;
        return;
    case S_JSR4:
        WRITE(0x100 | c->s, c->pc & 0xFF);
        c->s--;
        c->state = S_JSR5;
        return;
    case S_JSR5:
        READ(v, c->pc);
        c->pc = (uint16_t)(v << 8 | c->lat);
        DONE();
        return;
    case S_RTS1:
        READ(v, c->pc); (void)v;
        c->state = S_RTS2;
        return;
    case S_RTS2:
        READ(v, 0x100 | c->s); (void)v;
        c->s++;
        c->state = S_RTS3;
        return;
    case S_RTS3:
        READ(c->lat, 0x100 | c->s);
        c->s++;
        c->state = S_RTS4;
        return;
    case S_RTS4:
        READ(v, 0x100 | c->s);
        c->pc = (uint16_t)(v << 8 | c->lat);
        c->state = S_RTS5;
        return;
    case S_RTS5:
        READ(v, c->pc); (void)v;
        c->pc++;
        DONE();
        return;
    case S_RTI1:
        READ(v, c->pc); (void)v;
        c->state = S_RTI2;
        return;
    case S_RTI2:
        READ(v, 0x100 | c->s); (void)v;
        c->s++;
        c->state = S_RTI3;
        return;
    case S_RTI3:
        READ(v, 0x100 | c->s);
        c->p = (uint8_t)((v & ~CPU_FLAG_B) | CPU_FLAG_U);
        c->s++;
        c->state = S_RTI4;
        return;
    case S_RTI4:
        READ(c->lat, 0x100 | c->s);
        c->s++;
        c->state = S_RTI5;
        return;
    case S_RTI5:
        READ(v, 0x100 | c->s);
        c->pc = (uint16_t)(v << 8 | c->lat);
        DONE();
        return;

    /* ---- stack ---- */
    case S_PUSH1:
        READ(v, c->pc); (void)v;
        c->state = S_PUSH2;
        return;
    case S_PUSH2:
        WRITE(0x100 | c->s, oi->op == O_PHA ? c->a : (c->p | CPU_FLAG_B | CPU_FLAG_U));
        c->s--;
        DONE();
        return;
    case S_PULL1:
        READ(v, c->pc); (void)v;
        c->state = S_PULL2;
        return;
    case S_PULL2:
        READ(v, 0x100 | c->s); (void)v;
        c->s++;
        c->state = S_PULL3;
        return;
    case S_PULL3:
        READ(v, 0x100 | c->s);
        if (oi->op == O_PLA) {
            c->a = v;
            set_nz(c, v);
        } else {
            c->p = (uint8_t)((v & ~CPU_FLAG_B) | CPU_FLAG_U);
        }
        DONE();
        return;

    /* ---- BRK, IRQ, NMI, RESET ---- */
    case S_BRK1:
        READ(v, c->pc); (void)v;
        if (c->intr == 0) c->pc++;             /* BRK skips one byte */
        c->state = S_BRK2;
        return;
    case S_BRK2:
        if (c->intr == 2) { READ(v, 0x100 | c->s); (void)v; }
        else WRITE(0x100 | c->s, c->pc >> 8);
        c->s--;
        c->state = S_BRK3;
        return;
    case S_BRK3:
        if (c->intr == 2) { READ(v, 0x100 | c->s); (void)v; }
        else WRITE(0x100 | c->s, c->pc & 0xFF);
        c->s--;
        c->state = S_BRK4;
        return;
    case S_BRK4:
        if (c->intr == 2) { READ(v, 0x100 | c->s); (void)v; }
        else WRITE(0x100 | c->s, c->p | CPU_FLAG_U | (c->intr == 0 ? CPU_FLAG_B : 0));
        c->s--;
        /* Vector selection: an NMI edge detected up to here wins. */
        if (c->intr == 2) {
            c->ea = 0xFFFC;
        } else if (c->nmi_latch) {
            c->nmi_latch = 0;
            c->ea = 0xFFFA;
        } else {
            c->ea = 0xFFFE;
        }
        c->state = S_BRK5;
        return;
    case S_BRK5:
        READ(c->lat, c->ea);
        c->p |= CPU_FLAG_I;
        c->state = S_BRK6;
        return;
    case S_BRK6:
        READ(v, c->ea + 1);
        c->pc = (uint16_t)(v << 8 | c->lat);
        c->int_pending = 0;    /* only after one instruction of the routine has run */
        c->state = S_FETCH;
        return;

    case S_JAM:
    default:
        c->jammed = 1;
        c->pc = c->last_op_pc;
        return;
    }
}

void cpu_step(cpu6510 *c)
{
    if (!c->jammed) step(c);
}

void cpu_end_cycle(cpu6510 *c)
{
    /* Sample the interrupt lines at the end of the cycle */
    if (c->nmi_lines && !c->nmi_prev) c->nmi_latch = 1;
    c->nmi_prev = c->nmi_lines != 0;
    c->irq_cond = c->nmi_latch || (c->irq_lines && !(c->p & CPU_FLAG_I));
    c->cycles++;
}

void cpu_tick(cpu6510 *c)
{
    cpu_step(c);
    cpu_end_cycle(c);
}

void cpu_init(cpu6510 *c, cpu_read_fn rd, cpu_write_fn wr, void *ctx)
{
    *c = (cpu6510){0};
    c->read = rd;
    c->write = wr;
    c->ctx = ctx;
    c->p = CPU_FLAG_U | CPU_FLAG_I;
    c->rdy = 1;
    cpu_reset(c);
}

void cpu_reset(cpu6510 *c)
{
    c->jammed = 0;
    c->ir = 0x00;
    c->intr = 2;
    c->int_pending = 0;
    c->nmi_latch = 0;
    c->state = S_BRK1;
}

void cpu_set_pc(cpu6510 *c, uint16_t pc)
{
    c->pc = pc;
    c->jammed = 0;
    c->int_pending = 0;
    c->state = S_FETCH;
}

int cpu_at_fetch(const cpu6510 *c)
{
    return c->state == S_FETCH;
}

void cpu_set_irq(cpu6510 *c, uint8_t source, int active)
{
    if (active) c->irq_lines |= source; else c->irq_lines &= (uint8_t)~source;
}

void cpu_set_overflow(cpu6510 *c)
{
    c->p |= CPU_FLAG_V;
}

void cpu_set_nmi(cpu6510 *c, uint8_t source, int active)
{
    if (active) c->nmi_lines |= source; else c->nmi_lines &= (uint8_t)~source;
}
