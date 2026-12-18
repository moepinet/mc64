/*
 * c64cli.c – startet den C64 ohne Grafik und gibt den Bildschirmspeicher
 * ($0400) als Text aus.
 *
 *   c64cli [-r romverzeichnis] [-s sekunden]
 *
 * Ohne -s läuft er, bis "READY." auf dem Bildschirm steht (höchstens 10 s
 * emulierte Zeit), dann noch eine halbe Sekunde weiter.
 */
#include "c64.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static c64 machine;

/* Bildschirmcode -> UTF-8 */
static const char *screen_char(uint8_t code, int lowercase, char buf[2])
{
    code &= 0x7F;
    if (code < 0x20) {
        switch (code) {
        case 0x00: return "@";
        case 0x1B: return "[";
        case 0x1C: return "£";
        case 0x1D: return "]";
        case 0x1E: return "↑";
        case 0x1F: return "←";
        default:
            buf[0] = (char)((lowercase ? 'a' : 'A') + code - 1);
            buf[1] = 0;
            return buf;
        }
    }
    if (code < 0x40) { buf[0] = (char)code; buf[1] = 0; return buf; }
    if (lowercase && code >= 0x41 && code <= 0x5A) {
        buf[0] = (char)('A' + code - 0x41); buf[1] = 0; return buf;
    }
    switch (code) {
    case 0x40: return "─";
    case 0x5B: return "┼";
    case 0x5D: return "│";
    case 0x60: return " ";
    case 0x66: return "▒";
    default:   return "·";   /* übrige Grafikzeichen */
    }
}

static int screen_has_ready(const c64 *m)
{
    static const uint8_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };  /* READY. */
    for (int i = 0; i + (int)sizeof ready <= 1000; i++) {
        if (memcmp(&m->ram[0x0400 + i], ready, sizeof ready) == 0) return 1;
    }
    return 0;
}

static void print_screen(const c64 *m)
{
    int tty = isatty(STDOUT_FILENO);
    int lowercase = (m->vic[0x18] & 0x02) != 0;
    char buf[2];
    printf("+----------------------------------------+\n");
    for (int row = 0; row < 25; row++) {
        putchar('|');
        for (int col = 0; col < 40; col++) {
            uint8_t code = m->ram[0x0400 + row * 40 + col];
            int rev = code & 0x80;
            const char *s = screen_char(code, lowercase, buf);
            if (rev && !tty) s = (code & 0x7F) == 0x20 ? "█" : s;
            if (rev && tty) printf("\033[7m%s\033[0m", s);
            else fputs(s, stdout);
        }
        printf("|\n");
    }
    printf("+----------------------------------------+\n");
}

int main(int argc, char **argv)
{
    const char *romdir = "roms";
    double seconds = 0;
    int opt;
    while ((opt = getopt(argc, argv, "r:s:h")) != -1) {
        switch (opt) {
        case 'r': romdir = optarg; break;
        case 's': seconds = atof(optarg); break;
        default:
            fprintf(stderr, "Aufruf: %s [-r romverzeichnis] [-s sekunden]\n", argv[0]);
            return opt == 'h' ? 0 : 2;
        }
    }

    c64_init(&machine);
    char err[512], info[512];
    int rc = c64_load_roms(&machine, romdir, err, sizeof err, info, sizeof info);
    fputs(info, stderr);
    if (rc != 0) {
        fprintf(stderr, "ROMs: %s\n", err);
        return 1;
    }
    c64_reset(&machine);

    clock_t t0 = clock();
    if (seconds > 0) {
        c64_run(&machine, (uint64_t)(seconds * C64_PAL_HZ));
    } else {
        uint64_t limit = 10ULL * C64_PAL_HZ;
        while (machine.cycle < limit && !screen_has_ready(&machine) && !machine.cpu.jammed) {
            c64_run(&machine, C64_PAL_LINES * C64_PAL_LINE_CYCLES);   /* ein Bild */
        }
        if (screen_has_ready(&machine)) c64_run(&machine, C64_PAL_HZ / 2);
    }
    double host = (double)(clock() - t0) / CLOCKS_PER_SEC;

    print_screen(&machine);
    const cpu6510 *c = &machine.cpu;
    fprintf(stderr, "%.2f s emuliert (%llu Takte) in %.3f s; PC=$%04X A=%02X X=%02X Y=%02X "
            "S=%02X P=%02X%s\n",
            (double)machine.cycle / C64_PAL_HZ, (unsigned long long)machine.cycle, host,
            c->pc, c->a, c->x, c->y, c->s, c->p,
            c->jammed ? "  [CPU steht: unbekannter Opcode]" : "");
    if (c->jammed) {
        fprintf(stderr, "Opcode $%02X bei $%04X\n", c->ir, c->last_op_pc);
        return 1;
    }
    return screen_has_ready(&machine) ? 0 : 3;
}
