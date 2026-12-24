/*
 * bench.c - how long the functions of a KERNAL and a DOS take, in clock cycles
 *
 *   bench KERNAL DOS calls               single functions: cycles and instructions
 *   bench KERNAL DOS basic FILE          programs in BASIC, separated by lines with "-- name"
 *   bench KERNAL DOS disk BYTES DELAY    SAVE, LOAD, directory, DELAY cycles before each
 *
 * KERNAL and DOS: orig (roms/), own (the C functions), or a ROM file. BASIC is the
 * original one with "orig" and ours otherwise. The time of a C function is the one
 * that it states itself (takes() in core/kernal.c).
 * With "calls", the screen and the interrupts are off, so every run gives the same numbers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"
#include "d64.h"
#include "dos.h"
#include "drive1541.h"

static c64 M;
static drive1541 D;
static d64 disk;

static struct { long cycles, ops; } last;

/* calls a routine and counts until it has returned */
static void call(uint16_t addr, int a, int x, int y, int p)
{
    static const uint8_t stop[] = { 0x4C, 0x40, 0x03 };
    c64 *m = &M;
    memcpy(&m->ram[0x340], stop, 3);
    while (!cpu_at_fetch(&m->cpu)) c64_tick(m);
    m->cpu.s = 0xF0; m->ram[0x1F2] = 0x03; m->ram[0x1F1] = 0x3F;
    m->cpu.a = (uint8_t)a; m->cpu.x = (uint8_t)x; m->cpu.y = (uint8_t)y; m->cpu.p = (uint8_t)(0x20 | p); m->cpu.pc = addr;
    last.cycles = 0; last.ops = 1;
    for (int before = 1; last.cycles < 200000000; last.cycles++) {
        c64_tick(m);
        int now = cpu_at_fetch(&m->cpu);
        if (now && !before) {
            if (m->cpu.pc == 0x340 && m->cpu.s == 0xF2) { last.cycles++; return; }
            last.ops++;
        }
        before = now;
    }
    printf("%04X does not return\n", addr);
}

/* the KERNAL's own way through an interrupt, from the vector to RTI */
static void interrupt(void)
{
    static const uint8_t code[] = { 0xA9, 0x03, 0x48, 0xA9, 0x59, 0x48, 0xA9, 0x24, 0x48, 0x6C, 0xFE, 0xFF, 0x60 };    /* push $0359 and flags, JMP ($FFFE), RTS */
    memcpy(&M.ram[0x34D], code, sizeof code);
    call(0x34D, 0, 0, 0, 4);
    last.cycles -= 3 * (2 + 3) + 5 + 6; last.ops -= 8;
}

static void quiet(void)
{
    static const uint8_t code[] = { 0xA9, 0x7F, 0x8D, 0x0D, 0xDC, 0xAD, 0x0D, 0xDC, 0xAD, 0x11, 0xD0, 0x29, 0xEF, 0x8D, 0x11, 0xD0, 0x60 };
    memcpy(&M.ram[0x360], code, sizeof code);
    call(0x360, 0, 0, 0, 4);
    c64_run(&M, 40000);
}

enum { CHROUT = 0xFFD2, PLOT = 0xFFF0 };
static void at(int row, int col) { call(PLOT, 0, row, col, 4); }
static void out(int c) { call(CHROUT, c, 0, 0, 4); }
static void show(const char *name) { printf("%-34s %9ld %8ld\n", name, last.cycles, last.ops); }
static void text(const char *s) { while (*s) out(*s++); }

static void calls(void)
{
    static const struct { const char *name; uint16_t addr; int a, x, y; } simple[] = {
        { "SETLFS", 0xFFBA, 1, 8, 1 }, { "SETNAM", 0xFFBD, 3, 0x80, 3 }, { "SETMSG", 0xFF90, 0, 0, 0 }, { "READST", 0xFFB7, 0, 0, 0 },
        { "MEMTOP, read", 0xFF99, 0, 0, 0 }, { "SCREEN", 0xFFED, 0, 0, 0 }, { "IOBASE", 0xFFF3, 0, 0, 0 },
        { "RDTIM", 0xFFDE, 0, 0, 0 }, { "SETTIM", 0xFFDB, 0, 0, 0 }, { "UDTIM", 0xFFEA, 0, 0, 0 }, { "STOP", 0xFFE1, 0, 0, 0 },
        { "RESTOR", 0xFF8A, 0, 0, 0 }, { "GETIN, no key", 0xFFE4, 0, 0, 0 }, { "SCNKEY, no key", 0xFF9F, 0, 0, 0 } };
    quiet();
    M.ram[0xCC] = 1;
    out(0x93);
    M.ram[0xC6] = 0;
    for (size_t i = 0; i < sizeof simple / sizeof *simple; i++) {
        call(simple[i].addr, simple[i].a, simple[i].x, simple[i].y, simple[i].addr == 0xFF99 ? 5 : 4);
        show(simple[i].name);
    }
    M.ram[0xC6] = 1; M.ram[0x277] = 'A'; call(0xFFE4, 0, 0, 0, 4); show("GETIN, one key");
    c64_key(&M, C64K_A, 1); c64_run(&M, 100); call(0xFF9F, 0, 0, 0, 4); show("SCNKEY, new key");
    call(0xFF9F, 0, 0, 0, 4); show("SCNKEY, key held"); c64_key(&M, C64K_A, 0); c64_run(&M, 100); call(0xFF9F, 0, 0, 0, 4);
    M.ram[0xC6] = 0;
    interrupt(); show("interrupt, no key");
    call(PLOT, 0, 10, 5, 4); show("PLOT, set");
    call(PLOT, 0, 0, 0, 5); show("PLOT, read");
    call(0xFFBA, 1, 3, 1, 4); call(0xFFBD, 0, 0, 0, 4);
    call(0xFFC0, 0, 0, 0, 4); show("OPEN, screen");
    call(0xFFC9, 0, 1, 0, 4); show("CHKOUT, screen");
    call(0xFFCC, 0, 0, 0, 4); show("CLRCHN");
    call(0xFFC3, 1, 0, 0, 4); show("CLOSE, screen");
    out(0x93); at(10, 5); out('A'); show("print a letter");
    at(10, 5); out(0x1D); show("print cursor right");
    at(10, 5); out(0x11); show("print cursor down");
    at(10, 5); out(0x1C); show("print a color");
    at(10, 5); out(0x12); show("print reverse on");
    at(10, 5); out(13); show("print RETURN");
    at(10, 0); text("ABCDEFGHIJ"); out(0x14); show("print DEL");
    at(10, 5); out(0x94); show("print INST");
    at(10, 5); out(0x13); show("print HOME");
    for (int r = 0; r < 24; r++) { at(r, 0); text("ABCDEFGHIJ"); }
    at(24, 0); out(13); show("print RETURN, screen scrolls");
    out(0x93); show("print CLR");
    call(0xFF81, 0, 0, 0, 4); show("CINT"); quiet();
    call(0xFF84, 0, 0, 0, 4); show("IOINIT"); quiet();
    call(0xFF87, 0, 0, 0, 4); show("RAMTAS");
}

/* types a line; the time runs from its RETURN to the next cursor */
static long typed(const char *s)
{
    long n = 0;
    for (; *s; s++) {
        while (M.ram[0xC6] || M.ram[0xCC]) { c64_run(&M, 20); if ((n += 20) > 40000000) break; }
        M.ram[0x277] = (uint8_t)*s; M.ram[0xC6] = 1; n = 0;
    }
    while (M.ram[0xC6]) { c64_run(&M, 20); n += 20; }
    M.ram[0x277] = 13; M.ram[0xC6] = 1;
    uint64_t from = M.cycle;
    while (M.ram[0xC6]) c64_tick(&M);
    while (M.ram[0xCC] && M.cycle - from < 1000000000) c64_tick(&M);
    return (long)(M.cycle - from);
}

static void basic(const char *file)
{
    char line[200], name[100] = "";
    FILE *f = fopen(file, "r");
    if (!f) { perror(file); exit(2); }
    for (int more = 1; more; ) {
        more = fgets(line, sizeof line, f) != NULL;
        line[strcspn(line, "\n")] = 0;
        if (more && strncmp(line, "-- ", 3)) { if (*line) typed(line); continue; }
        if (*name) { printf("%-34s %9ld\n", name, typed("\x93RUN")); fflush(stdout); typed("NEW"); }
        snprintf(name, sizeof name, "%s", line + 3);
    }
    fclose(f);
}

static void whole_disk(int bytes, int delay)
{
    bytes &= ~255;
    char line[80];
    for (int i = 0; i < bytes; i++) M.ram[0x4000 + i] = (uint8_t)(i * 7);
    c64_run(&M, (uint64_t)delay);
    typed("POKE43,0:POKE44,64:POKE45,0");
    snprintf(line, sizeof line, "POKE46,%d", 0x40 + bytes / 256); typed(line);
    c64_run(&M, (uint64_t)delay); printf("%-34s %9ld\n", "SAVE", typed("SAVE\"BIG\",8"));
    M.ram[43] = 1; M.ram[44] = 8; M.ram[45] = M.ram[47] = M.ram[49] = 3; M.ram[46] = M.ram[48] = M.ram[50] = 8;
    memset(&M.ram[0x4000], 0, (size_t)bytes);
    c64_run(&M, 3000000 + (uint64_t)delay); printf("%-34s %9ld\n", "LOAD", typed("LOAD\"BIG\",8,1"));
    for (int i = 0; i < bytes; i++) if (M.ram[0x4000 + i] != (uint8_t)(i * 7)) { printf("wrong at %d\n", i); exit(1); }
    M.ram[45] = M.ram[47] = M.ram[49] = 3; M.ram[46] = M.ram[48] = M.ram[50] = 8;
    c64_run(&M, 3000000 + (uint64_t)delay); printf("%-34s %9ld\n", "directory", typed("LOAD\"$\",8"));
}

static void file(const char *name, uint8_t *to, size_t n)
{
    FILE *f = fopen(name, "rb");
    if (!f || fread(to, 1, n, f) != n) { perror(name); exit(2); }
    fclose(f);
}

int main(int argc, char **argv)
{
    static uint8_t rom[16384];
    char err[512];
    if (argc < 4) { fprintf(stderr, "bench orig|own|FILE orig|own|FILE calls | basic FILE | disk BYTES DELAY\n"); return 2; }
    c64_init(&M);
    if (strcmp(argv[1], "orig")) c64_load_builtin_roms(&M);
    else if (c64_load_roms(&M, "roms", err, sizeof err, NULL, 0)) { fprintf(stderr, "%s\n", err); return 2; }
    if (strcmp(argv[1], "orig") && strcmp(argv[1], "own")) file(argv[1], M.kernal, 8192);
    drive1541_init(&D);
    if (!strcmp(argv[2], "orig")) {
        if (drive1541_find_rom("roms", rom)) { printf("no ROM of the 1541 in roms/\n"); return 2; }
        drive1541_load_rom(&D, rom, sizeof rom);
    }
    else {
        if (strcmp(argv[2], "own")) file(argv[2], rom, sizeof rom); else dos_make_rom(rom);
        drive1541_load_rom(&D, rom, sizeof rom);
    }
    d64_format(&disk, "BENCH", "BE");
    c64_attach_drive(&M, &D); drive1541_insert(&D, &disk);
    c64_reset(&M);
    uint64_t from = M.cycle;
    while (M.ram[0xCC] || M.ram[0x2B] != 1) c64_tick(&M);
    if (!strcmp(argv[3], "calls")) printf("%-34s %9ld\n", "start until the prompt", (long)(M.cycle - from));
    c64_run(&M, 3000000);
    if (!strcmp(argv[3], "calls")) calls();
    else if (!strcmp(argv[3], "basic") && argc > 4) basic(argv[4]);
    else if (!strcmp(argv[3], "disk") && argc > 5) whole_disk(atoi(argv[4]), atoi(argv[5]));
    return 0;
}
