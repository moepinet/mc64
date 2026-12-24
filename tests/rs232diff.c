/*
 * rs232diff.c - RS-232 (device 2) of our KERNAL against the original one.
 *
 * Two computers open the same file and exchange bytes with a serial device in
 * this file, which measures every bit at the pins of the user port. What
 * arrives there, what the computers read, and the status have to be the same.
 *
 *   rs232diff [-v] [-k kernal.rom] [runs [first]]       random settings, bytes, and errors
 *
 * -k tests this KERNAL instead of the built-in one.
 *
 * Known differences, as measured here: the first byte after a start comes shifted
 * by one bit with the original (the test drops it), and at 2400 baud it misreads
 * a bit now and then (runs 27, 287, 307).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"

enum { MAX = 400 };
enum { WRONG_PARITY = 1, WRONG_STOP = 2 };

typedef struct side {
    c64 m;
    char *log;
    size_t len;
    double bit;                             /* cycles */
    /* the device sends */
    int out[MAX], errors[MAX], n, at, pos;
    double next;
    /* and receives */
    int last, in, count;
    double sample;
    int waits;                              /* in the loop of call() */
} side;

static side S[2];
static int verbose, word_length, parity, stops;     /* parity: 0 = none, 1 odd, 3 even, 5 always 1, 7 always 0 */

static void note(side *s, const char *f, int a, int b)
{
    s->len += (size_t)sprintf(s->log + s->len, f, a, b);
}

static int parity_of(int byte)
{
    int ones = 0;
    for (int i = 0; i < 8; i++) ones += byte >> i & 1;
    return parity == 1 ? !(ones & 1) : parity == 3 ? ones & 1 : parity == 5;
}

static int sent_bit(const side *s)                  /* bit "pos" of the current byte */
{
    int byte = s->out[s->at], err = s->errors[s->at], p = s->pos;
    if (!p) return 0;
    if (p <= word_length) return byte >> (p - 1) & 1;
    if (parity && p == word_length + 1) return parity_of(byte) ^ (err & WRONG_PARITY);
    return p == word_length + !!parity + 1 && (err & WRONG_STOP) ? 0 : 1;
}

static void device(side *s)
{
    double now = (double)s->m.cycle;
    if (s->at < s->n && now >= s->next) {
        c64_rxd(&s->m, sent_bit(s));
        s->next += s->bit;
        if (++s->pos == word_length + !!parity + 1 + stops + 1) s->pos = 0, s->at++;    /* one bit of pause */
    }
    int level = cia_pa_out(&s->m.cia2) >> 2 & 1;
    if (!s->count) {
        if (s->last && !level) s->count = 1, s->in = 0, s->sample = now + 1.5 * s->bit;
    } else if (now >= s->sample) {
        s->in |= level << s->count++;
        s->sample += s->bit;
        if (s->count == word_length + !!parity + stops + 1) {
            note(s, "device got %02X, rest %X\n", s->in >> 1 & (0xFF >> (8 - word_length)), s->in >> (word_length + 1));
            s->count = 0;
        }
    }
    s->last = level;
}

static void run(side *s, long cycles)
{
    while (cycles-- > 0) { c64_tick(&s->m); device(s); }
}

/* calls a function of the KERNAL, the computer waits in a loop afterwards */
static void call(side *s, uint16_t addr, int a, int x, int y)
{
    static const uint8_t loop[] = { 0x4C, 0x40, 0x03 };
    c64 *m = &s->m;
    memcpy(&m->ram[0x340], loop, 3);
    while (!(cpu_at_fetch(&m->cpu) && (m->cpu.pc == 0x340 || (!s->waits && m->cpu.pc < 0xFE00)))) run(s, 1);     /* not in an interrupt */
    s->waits = 1;
    m->cpu.s = 0xF0; m->ram[0x1F2] = 0x03; m->ram[0x1F1] = 0x3F;
    m->cpu.a = (uint8_t)a; m->cpu.x = (uint8_t)x; m->cpu.y = (uint8_t)y; m->cpu.p = 0x20; m->cpu.pc = addr;
    for (long n = 0; n < 30000000; n++) {
        run(s, 1);
        if (cpu_at_fetch(&m->cpu) && m->cpu.pc == 0x340 && m->cpu.s == 0xF2) return;
    }
    note(s, "%04X does not return\n", addr, 0);
}

static void status(side *s)
{
    call(s, 0xFFB7, 0, 0, 0);
    int a = s->m.cpu.a;
    if (word_length < 8 && (a & 0x80)) a = (a & 0x7F) | 2;      /* the original finds a break reliably only with 8 bits */
    note(s, "status %02X\n", a, 0);
}

static void memory(side *s, const char *what)
{
    note(s, what, s->m.cpu.a, s->m.cpu.p & 1);
    note(s, "top %02X%02X", s->m.ram[0x284], s->m.ram[0x283]);
    note(s, " NMIs %02X, X %02X\n", s->m.ram[0x2A1], s->m.cpu.x);
}

static int number(int n) { return rand() % n; }

static void test(side *s, int seed)
{
    static const double rates[] = { 50, 75, 110, 134.5, 150, 300, 600, 1200, 1800, 2400 };
    int mask;
    static const int kinds[] = { 0, 1, 3, 5, 7 };
    srand((unsigned)seed);
    int rate = number(10), handshake = !number(5), missing = handshake ? number(3) : 0;
    word_length = 5 + number(4); parity = kinds[number(5)]; stops = 1 + number(2);
    mask = 0xFF >> (8 - word_length);
    s->bit = c64_hz(&s->m) / rates[rate];
    s->last = 1;
    note(s, "rate %d, %d bits, ", (int)rates[rate], word_length);
    note(s, "parity %d, %d stop bits, ", parity, stops);
    note(s, "handshake %d, missing %d\n", handshake, missing);
    s->m.ram[0x3F0] = (uint8_t)((stops - 1) << 7 | (8 - word_length) << 5 | (rate + 1));
    s->m.ram[0x3F1] = (uint8_t)(parity << 5 | handshake);
    call(s, 0xFFBA, 2, 2, 3); call(s, 0xFFBD, 2, 0xF0, 0x03);
    call(s, 0xFFC0, 0, 0, 0); memory(s, "OPEN %02X carry %d, ");
    int off = (int)((s->m.ram[0x299] | s->m.ram[0x29A] << 8) - s->bit);
    if (abs(off) > s->bit / 50) note(s, "the time of a bit is wrong by %d\n", off, 0);
    s->m.user_low = missing == 1 ? 0x80 : missing == 2 ? 0x40 : 0;
    /* the original shifts the first byte after it has been switched on */
    call(s, 0xFFC6, 2, 2, 0); run(s, 3000);
    s->next = (double)s->m.cycle; s->out[0] = mask; s->errors[0] = 0; s->n = 1;
    run(s, (long)(s->bit * 40));
    for (int i = 0; i < 3; i++) call(s, 0xFFE4, 0, 0, 0);
    call(s, 0xFFB7, 0, 0, 0);
    for (int round = 0; round < 3; round++) {
        int out = round == 1 ? 0 : 1 + number(12), in = round == 0 ? 0 : 1 + number(12);
        if (round == 2 && rate > 6) out = 0;        /* both at once is too fast for the C64 */
        s->n = s->at = s->pos = 0;
        for (int i = 0; i < in; i++) {
            s->out[i] = number(256) & mask; s->errors[i] = number(6) ? 0 : 1 + number(2);
            if (!parity || parity > 4) s->errors[i] &= ~WRONG_PARITY;
        }
        if (in) { call(s, 0xFFC6, 2, 2, 0); note(s, "CHKIN carry %d\n", s->m.cpu.p & 1, 0); }
        if (out) {
            call(s, 0xFFC9, 2, 2, 0);
            note(s, "CHKOUT carry %d\n", s->m.cpu.p & 1, 0);
        }
        run(s, 3000);
        s->next = (double)s->m.cycle; s->n = in;
        for (int i = 0; i < out; i++) { int b = number(256) & mask; call(s, 0xFFD2, b, 0, 0); note(s, "CHROUT %02X carry %d\n", s->m.cpu.a, s->m.cpu.p & 1); }
        run(s, (long)(s->bit * 12 * ((in > out ? in : out) + 3)));
        note(s, "NMIs %02X\n", s->m.ram[0x2A1], 0);
        status(s);
        for (int i = 0; i < in + 1; i++) {
            if (!in) break;
            call(s, 0xFFE4, 0, 0, 0);
            note(s, "GETIN %02X carry %d ", s->m.cpu.a, s->m.cpu.p & 1);
            status(s);
        }
        if (in && !number(3)) {                     /* the line stays low for a while */
            s->n = s->at = 0;
            int bits = word_length + 3 + number(20);
            c64_rxd(&s->m, 0); run(s, (long)(s->bit * bits)); c64_rxd(&s->m, 1); run(s, (long)(s->bit * 30));
            note(s, "low for %d of %d bits: ", bits, word_length + !!parity + stops + 1); status(s);
            for (int i = 0; i < 5; i++) { call(s, 0xFFE4, 0, 0, 0); note(s, "GETIN %02X ", s->m.cpu.a, 0); status(s); }
        }
        if (!number(3)) { call(s, 0xFFCC, 0, 0, 0); note(s, "CLRCHN, NMIs %02X\n", s->m.ram[0x2A1], 0); }
    }
    s->m.user_low = 0;
    call(s, 0xFFC3, 2, 0, 0); memory(s, "CLOSE %02X carry %d, ");
    note(s, "files %d\n", s->m.ram[0x98], 0);
}

int main(int argc, char **argv)
{
    static char logs[2][1 << 20];
    char err[512];
    const char *file = NULL;
    int a = 1, bad = 0;
    for (; a < argc && argv[a][0] == '-'; a++) {
        if (argv[a][1] == 'v') verbose = 1;
        if (argv[a][1] == 'k' && a + 1 < argc) file = argv[++a];
    }
    int runs = a < argc ? atoi(argv[a]) : 20, first = a + 1 < argc ? atoi(argv[a + 1]) : 1;
    static c64 ready[2];
    for (int k = 0; k < 2; k++) {
        c64 *m = &ready[k];
        c64_init(m);
        if (k) c64_load_builtin_roms(m);
        else if (c64_load_roms(m, "roms", err, sizeof err, NULL, 0)) { fprintf(stderr, "%s\n", err); return 2; }
        if (k && file) {
            FILE *f = fopen(file, "rb");
            if (!f || fread(m->kernal, 1, sizeof m->kernal, f) != sizeof m->kernal) { perror(file); return 2; }
            fclose(f);
        }
        c64_reset(m);
        c64_run(m, 4000000);
    }
    for (int seed = first; seed < first + runs; seed++) {
        for (int k = 0; k < 2; k++) {
            memset(&S[k], 0, sizeof S[k]);
            S[k].log = logs[k];
            c64_init(&S[k].m);                      /* its chips point into it */
            size_t size = c64_snapshot_size();
            uint8_t *snap = malloc(size);
            memcpy(S[k].m.basic, ready[k].basic, sizeof ready[k].basic);
            memcpy(S[k].m.kernal, ready[k].kernal, sizeof ready[k].kernal);
            c64_snapshot_save(&ready[k], snap, size); c64_snapshot_load(&S[k].m, snap, size);
            free(snap);
            test(&S[k], seed);
        }
        int differs = strcmp(logs[0], logs[1]) != 0;
        bad += differs;
        if (!differs && !verbose) continue;
        printf("--- run %d%s\n", seed, differs ? " differs" : "");
        char *p = logs[0], *q = logs[1];
        printf("%.*s\n", (int)strcspn(p, "\n"), p);
        for (int n = 0; (*p || *q) && n < 12; ) {
            int lp = (int)strcspn(p, "\n"), lq = (int)strcspn(q, "\n");
            int same = lp == lq && !strncmp(p, q, (size_t)lp);
            if (!same || verbose) printf("  %-44.*s| %.*s\n", lp, p, lq, q), n += !same;
            p += lp + (p[lp] == '\n'); q += lq + (q[lq] == '\n');
        }
    }
    printf("%d runs, %d different\n", runs, bad);
    return bad != 0;
}
