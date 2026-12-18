/*
 * test_dormann.c – lässt Klaus Dormanns "6502 functional test" laufen.
 * Die Testdatei (GPL-3.0) liegt nur lokal in tests/ext/.
 * Start $0400; Erfolg = Endlosschleife bei $3469 (laut Listing).
 * Jede andere Schleife auf sich selbst ist eine Fehlerfalle.
 */
#include "cpu6510.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint8_t mem[65536];
static uint8_t rd(void *ctx, uint16_t a) { (void)ctx; return mem[a]; }
static void wr(void *ctx, uint16_t a, uint8_t v) { (void)ctx; mem[a] = v; }

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "tests/ext/6502_functional_test.bin";
    unsigned success = argc > 2 ? (unsigned)strtoul(argv[2], NULL, 16) : 0x3469;
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("Dormann-Test übersprungen: %s fehlt\n", path);
        return 0;
    }
    size_t n = fread(mem, 1, sizeof mem, f);
    fclose(f);
    if (n != sizeof mem) {
        printf("Dormann-Test: %s hat %zu statt 65536 Byte\n", path, n);
        return 1;
    }

    cpu6510 c;
    cpu_init(&c, rd, wr, NULL);
    cpu_set_pc(&c, 0x0400);

    clock_t t0 = clock();
    uint16_t prev = 0xFFFF;
    for (;;) {
        cpu_tick(&c);
        if (c.jammed) {
            printf("FEHLER: unbekannter Opcode $%02X bei $%04X\n", c.ir, c.last_op_pc);
            return 1;
        }
        if (cpu_at_fetch(&c)) {
            if (c.pc == prev) break;   /* Sprung auf sich selbst */
            prev = c.pc;
        }
        if (c.cycles > 200000000ULL) {
            printf("FEHLER: kein Ende nach %llu Takten, PC $%04X\n",
                   (unsigned long long)c.cycles, c.pc);
            return 1;
        }
    }
    double secs = (double)(clock() - t0) / CLOCKS_PER_SEC;
    if (c.pc == success) {
        printf("Dormann-Test bestanden: %llu Befehle, %llu Takte, %.2f s (%.0f MHz)\n",
               (unsigned long long)c.instructions, (unsigned long long)c.cycles,
               secs, c.cycles / secs / 1e6);
        return 0;
    }
    printf("FEHLER: Falle bei $%04X (A=%02X X=%02X Y=%02X P=%02X S=%02X), "
           "im Listing nachsehen\n", c.pc, c.a, c.x, c.y, c.p, c.s);
    return 1;
}
