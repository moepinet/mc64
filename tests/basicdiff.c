/*
 * basicdiff.c - compares our BASIC (built-in ROMs) with an original one from
 * outside: both get the same lines, then screen, variables and memory have to
 * be the same. Development tool, needs the original in roms/. With -c or -w it
 * runs only ours and checks (writes) a checksum of the screen for each line.
 *
 *   basicdiff tests/basic.txt        lines of the file, "NEW" between programs
 *                                    "!disk" inserts a new disk, "!real" one in a
 *                                    real drive, "!stop N" presses STOP after N
 *                                    cycles of the next line
 *   basicdiff -c tests/basic.sum tests/basic.txt
 *   basicdiff -r SEEDS [LINES]       random lines
 */
#include "c64.h"
#include "d64.h"
#include "drive1541.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { WARM = 0xA474, MAIN = 0xA483, LINE = 0xA486 };

static c64 *M[2];
static long limit = 12000000;          /* cycles for a line */
static int lines, bad, hangs;
static long stop_at;
static int first;                      /* 1: only our ROMs */
static FILE *sums;
static int writing;
static d64 disk[2];
static drive1541 drive[2];

static void insert(int real)
{
    uint8_t rom[16384];
    if (real && !first && drive1541_find_rom("roms", rom)) { printf("no ROM of the 1541\n"); real = 0; }
    limit = real ? 120000000 : 12000000;
    for (int k = first; k < 2; k++) {
        d64_format(&disk[k], "BASICDIFF", "BD");
        c64_attach_disk(M[k], real ? NULL : &disk[k]);
        c64_attach_drive(M[k], NULL);
        if (!real) continue;
        drive1541_init(&drive[k]);
        if (k) dos_make_rom(rom);
        drive1541_load_rom(&drive[k], rom, sizeof rom);
        c64_attach_drive(M[k], &drive[k]);
        drive1541_insert(&drive[k], &disk[k]);
        c64_run(M[k], 3000000);
    }
}

static void compare_disks(void)
{
    if (first || !disk[0].size) return;
    int n = 0;
    for (size_t i = 0; i < disk[0].size; i++) n += disk[0].data[i] != disk[1].data[i];
    printf("disks: %d bytes differ, %d blocks free\n", n, d64_blocks_free(&disk[1]));
    bad += n != 0;
}

/* to the next instruction; a CPU stopped by an unknown opcode is reset (some
 * senseless lines crash the original BASIC too) */
static void next_opcode(c64 *m)
{
    if (m->cpu.jammed) cpu_reset(&m->cpu);
    while (!cpu_at_fetch(&m->cpu)) c64_tick(m);
}

static void start(c64 *m, uint16_t pc, int x, int y)
{
    next_opcode(m);
    m->cpu.s = 0xFA;
    m->cpu.p = 0x20;
    m->cpu.x = (uint8_t)x;
    m->cpu.y = (uint8_t)y;
    m->cpu.int_pending = 0;
    m->cpu.pc = pc;
}

static int finish(c64 *m)
{
    long n = 0;
    if (getenv("WATCH")) {
        int w = (int)strtol(getenv("WATCH"), 0, 16), o = m->ram[w], pc = 0;
        while (!(cpu_at_fetch(&m->cpu) && m->cpu.pc == MAIN) && ++n < limit) {
            if (cpu_at_fetch(&m->cpu)) pc = m->cpu.pc;
            c64_tick(m);
            if (m->ram[w] != o) { printf(" [%d %04X %02X>%02X]", m == M[1], pc, o, m->ram[w]); o = m->ram[w]; }
        }
        return n < limit;
    }
    if (stop_at) {
        while (n < stop_at) { c64_tick(m); n++; }
        c64_key(m, C64K_RUNSTOP, 1);
        while (n < stop_at + 60000) { c64_tick(m); n++; }
        c64_key(m, C64K_RUNSTOP, 0);
    }
    if (cpu_at_fetch(&m->cpu) && m->cpu.pc == MAIN) return 1;
    do c64_tick(m); while (!(cpu_at_fetch(&m->cpu) && m->cpu.pc == MAIN) && ++n < limit);
    return n < limit;
}

static int ignored(int a)
{
    return a == 9 || a == 0x49 || a == 0x4A || a == 0x94 || a == 0xA3 || a == 0xA5 || a == 0xB8 || a == 0xB9 || a == 0xBB || a == 0xBC || (a >= 0xA0 && a <= 0xA2) || (a >= 0xAC && a <= 0xAF) || a == 0xC5 || a == 0xC9 || a == 0x2A5 || a == 0xCB || (a >= 0xCD && a <= 0xCF)
        || (a >= 0xF3 && a <= 0xF6) || (a >= 0x110 && a <= 0x1FF) || (a >= 0x277 && a <= 0x280) || a == 0x287
        || (a >= 0x300 && a <= 0x7FF && a < 0x400) || (a >= 0xA9 && a <= 0xAB);
}

static int compare(int show)
{
    int n = 0;
    for (int a = 2; a < 0xD000; a++) {
        if (M[0]->ram[a] == M[1]->ram[a] || ignored(a)) continue;
        if (n++ < 10 && show) printf(" $%04X %02X/%02X", a, M[0]->ram[a], M[1]->ram[a]);
    }
    if (n && show) printf(" (%d)\n", n);
    return n;
}

static void screen(void)
{
    for (int row = 0; row < 25; row++) {
        char t[2][41];
        for (int k = 0; k < 2; k++) {
            for (int i = 0; i < 40; i++) {
                int c = M[k]->ram[0x400 + row * 40 + i] & 0x7F;
                t[k][i] = (char)(c < 32 ? c + 64 : c < 64 ? c : '#');
            }
            t[k][40] = 0;
        }
        if (strcmp(t[0], t[1])) printf("  original |%s|\n  ours     |%s|\n", t[0], t[1]);
    }
}

/* runs one line on both; keys go into the keyboard buffer for INPUT and GET */
static void line(const char *text, const char *keys, const char *name)
{
    int ok[2];
    lines++;
    for (int k = first; k < 2; k++) {
        c64 *m = M[k];
        next_opcode(m);
        m->ram[0xCC] = 1;               /* no cursor */
        m->ram[0xCF] = 0;
        size_t n = strlen(text);
        memcpy(&m->ram[0x200], text, n + 1);
        memset(&m->ram[0xA0], 0, 3);
        size_t q = keys ? strlen(keys) : 0;
        if (q > 10) q = 10;
        for (size_t i = 0; i < q; i++) m->ram[0x277 + i] = (uint8_t)(keys[i] == '|' ? 13 : keys[i]);
        m->ram[0xC6] = (uint8_t)q;
        start(m, LINE, 0xFF, 0x01);
        ok[k] = finish(m);
    }
    if (first) {
        char want[16] = "", got[16];
        snprintf(got, sizeof got, "%08X", (unsigned)c64_crc32(M[1]->ram + 0x400, 1000));
        if (writing) fprintf(sums, "%s\n", got);
        else if (fscanf(sums, "%15s", want) != 1 || strcmp(got, want)) {
            printf("%s: %s: not the expected screen\n", name, text);
            bad++;
        }
        if (ok[1]) return;
        next_opcode(M[1]);
        start(M[1], WARM, 0, 0);
        finish(M[1]);
        return;
    }
    if (ok[0] && ok[1] && !compare(0)) return;
    if (!ok[0] && !ok[1]) { hangs++; printf("%s: %s  endless\n", name, text); }
    else {
        if (bad++ < 12) {
            printf("%s: %s%s%s\n", name, text, ok[0] ? "" : "  ORIGINAL HANGS", ok[1] ? "" : "  OURS HANGS");
            if (ok[0] && ok[1]) { compare(1); screen(); }
        }
    }
    /* go on with the same memory */
    memcpy(M[1]->ram, M[0]->ram, 0xD000);
    for (int k = 0; k < 2; k++) {
        next_opcode(M[k]);
        M[k]->ram[0xC6] = 0;
        start(M[k], 0xA659, 0, 0);     /* CLR: whatever it was, start afresh */
        M[k]->cpu.pc = WARM;
        finish(M[k]);
    }
    memcpy(M[1]->ram, M[0]->ram, 0xD000);
}

/* ---- random lines */
static const char *const WORDS[] = {
    "END", "FOR I=1 TO 3", "NEXT", "NEXT I", "DATA 1,2,\"X\",Y", "READ A", "READ A$", "DIM Q(3,2)", "DIM A$(4)", "LET", "GOTO 100",
    "RUN", "IF", "THEN", "RESTORE", "GOSUB 200", "RETURN", "REM X", "STOP", "ON A GOTO 100,200", "ON 2 GOSUB 100,200", "PRINT",
    "?", "CONT", "LIST", "LIST -100", "LIST 100-", "CLR", "TAB(", "SPC(", "FN", "NOT", "STEP", "+", "-", "*", "/", "\x5E", "AND",
    "OR", ">", "=", "<", "SGN(", "INT(", "ABS(", "FRE(", "POS(", "SQR(", "RND(", "LOG(", "EXP(", "COS(", "SIN(", "TAN(",
    "ATN(", "PEEK(", "LEN(", "STR$(", "VAL(", "ASC(", "CHR$(", "LEFT$(", "RIGHT$(", "MID$(", "GO TO 100", "DEF FNA(X)=X*2",
    "FNA(3)", "(", ")", ")", ")", ",", ";", ":", ":", "A", "B", "I", "A%", "B%", "A$", "B$", "C$", "A(1)", "B$(2)", "Q(1,2)", "A%(3)",
    "0", "1", "2", "3", "7", "255", "256", "32767", "32768", "65535", "1E9", "1E38", "1.5", ".1", "-1", "-.5", "1E-39", "\"\"",
    "\"A\"", "\"HELLO\"", "\"12.5\"", "\"-1E3X\"", "\xFF", "ST", " ", "A=", "B=", "A$=", "B$=", "C$=", "B$(2)=", "Q(1,2)=", "A%=",
    "TI*0",                                     /* the clock itself may differ by a tick */
};
enum { NWORDS = sizeof WORDS / sizeof WORDS[0] };

static void expression(char *t, int depth, int string)
{
    static const char *const fn[] = { "SGN(", "INT(", "ABS(", "SQR(", "LOG(", "EXP(", "COS(", "SIN(", "TAN(", "ATN(", "FNA(", "-(", "NOT(", "(", "FRE(", "POS(" };
    static const char *const op[] = { "+", "-", "*", "/", "\x5E", " AND ", " OR ", ">", "<", "=", "<=", ">=", "<>", "+", "*", "-" };
    char *e;
    if (string) {
        switch (depth <= 0 ? rand() % 3 : rand() % 10) {
        case 0: strcat(t, "A$"); break;
        case 1: strcat(t, "B$(2)"); break;
        case 2: e = t + strlen(t); *e++ = '"'; for (int n = rand() % 9; n > 0; n--) *e++ = (char)("ABC 0123.-E+5$,:"[rand() % 16]); *e++ = '"'; *e = 0; break;
        case 3: strcat(t, "CHR$("); expression(t, depth - 1, 0); strcat(t, ")"); break;
        case 4: strcat(t, "STR$("); expression(t, depth - 1, 0); strcat(t, ")"); break;
        case 5: strcat(t, "LEFT$("); goto two;
        case 6: strcat(t, "RIGHT$("); goto two;
        case 7: strcat(t, "MID$(");
        two:    expression(t, depth - 1, 1); sprintf(t + strlen(t), ",%d", rand() % 12);
                if (strstr(t, "MID$(") && rand() % 2) sprintf(t + strlen(t), ",%d", rand() % 6);
                strcat(t, ")"); break;
        default: expression(t, depth - 1, 1); strcat(t, "+"); expression(t, depth - 1, 1);
        }
        return;
    }
    switch (depth <= 0 ? rand() % 4 : rand() % 12) {
    case 0: strcat(t, (const char *const[]){ "A", "B", "A%", "Q(1,2)", "\xFF", "I", "A(3)", "ST" }[rand() % 8]); break;
    case 1: sprintf(t + strlen(t), "%d", rand() % 100); break;
    case 2: sprintf(t + strlen(t), "%.*G", 1 + rand() % 10, (rand() - 1e9) * (double)rand() / 1e13); break;
    case 3: sprintf(t + strlen(t), "%d.%dE%d", rand() % 10, rand() % 100000, rand() % 80 - 40); break;
    case 4: strcat(t, "LEN("); expression(t, depth - 1, 1); strcat(t, ")"); break;
    case 5: strcat(t, "VAL("); expression(t, depth - 1, 1); strcat(t, ")"); break;
    case 6: strcat(t, "ASC("); expression(t, depth - 1, 1); strcat(t, ")"); break;
    case 7: if (rand() % 2) { expression(t, depth - 1, 1); strcat(t, op[7 + rand() % 6]); expression(t, depth - 1, 1); break; } /* fall through */
    case 8: strcat(t, fn[rand() % 16]); expression(t, depth - 1, 0); strcat(t, ")"); break;
    default: expression(t, depth - 1, 0); strcat(t, op[rand() % 16]); expression(t, depth - 1, 0);
    }
}

static void random_line(char *t, int allow_number)
{
    int kind = rand() % 10;
    t[0] = 0;
    if (allow_number && rand() % 3 == 0) sprintf(t, "%d ", (1 + rand() % 25) * 10);
    if (kind < 3) for (int n = 1 + rand() % 8; n > 0; n--) strcat(t, WORDS[rand() % NWORDS]);
    else if (kind < 7) { strcat(t, "PRINT"); expression(t, 3, rand() % 3 == 0); }
    else if (kind < 8) { strcat(t, "A="); expression(t, 2, 0); strcat(t, ":PRINTA;INT(A);A/3,-A"); }
    else if (kind < 9) { strcat(t, "A$="); expression(t, 2, 1); strcat(t, ":PRINTA$,LEN(A$)"); }
    else { strcat(t, "IF"); expression(t, 2, 0); strcat(t, "THENPRINT\"Y\":B="); expression(t, 1, 0); strcat(t, ":PRINTB"); }
    if (strlen(t) > 78) t[78] = 0;
}

int main(int argc, char **argv)
{
    if (argc > 3 && (!strcmp(argv[1], "-c") || !strcmp(argv[1], "-w"))) {
        first = 1;
        writing = argv[1][1] == 'w';
        sums = fopen(argv[2], writing ? "w" : "r");
        if (!sums) { perror(argv[2]); return 1; }
        argv += 2;
        argc -= 2;
    }
    for (int k = first; k < 2; k++) {
        char err[512];
        M[k] = calloc(1, sizeof *M[k]);
        c64_init(M[k]);
        if (k) c64_load_builtin_roms(M[k]);
        else if (c64_load_roms(M[k], "roms", err, sizeof err, NULL, 0)) { fprintf(stderr, "%s\n", err); return 1; }
        c64_reset(M[k]);
        for (long i = 0; i < 3000000; i++) c64_tick(M[k]);
    }
    if (!first) {
        printf("after the start:");
        if (!compare(1)) printf(" the same\n");
        screen();
        memcpy(M[1]->ram + 0x400, M[0]->ram + 0x400, 0x400);
        M[1]->ram[0xA000] = M[0]->ram[0xA000];  /* left over from the memory test */
    }
    line("PRINT\"\x93\"", 0, "start");
    if (argc > 2 && !strcmp(argv[1], "-r")) {
        int seeds = atoi(argv[2]), n = argc > 3 ? atoi(argv[3]) : 100, first = argc > 4 ? atoi(argv[4]) : 1;
        limit = 3000000;
        for (int s = first; s < first + seeds; s++) {
            srand((unsigned)s);
            line("NEW", 0, "new");
            line("DEF FNA(X)=X*X+1", 0, "new");
            for (int i = 0; i < n; i++) {
                char t[1024], name[32];
                random_line(t, 1);
                snprintf(name, sizeof name, "seed %d line %d", s, i);
                if (i % 20 == 19) strcpy(t, "RUN");
                if (i % 20 == 18) strcpy(t, "LIST");
                line(t, "5|A|", name);
            }
        }
    } else for (int f = 1; f < argc; f++) {
        FILE *in = fopen(argv[f], "r");
        char buf[256], keys[64] = "", name[300];
        if (!in) { perror(argv[f]); return 1; }
        for (int no = 1; fgets(buf, sizeof buf, in); no++) {
            buf[strcspn(buf, "\n")] = 0;
            if (buf[0] == '#') continue;
            if (buf[0] == '!') {
                if (!strcmp(buf, "!disk")) { compare_disks(); insert(0); }
                if (!strcmp(buf, "!real")) { compare_disks(); insert(1); }
                if (!strncmp(buf, "!stop", 5)) stop_at = atol(buf + 5);
                continue;
            }
            if (buf[0] == '<') { snprintf(keys, sizeof keys, "%s", buf + 1); continue; }
            char *o = buf;               /* {FF} is a character by its number */
            for (char *i = buf; *i; ) {
                unsigned v;
                if (*i == '{' && sscanf(i, "{%2x}", &v) == 1) { *o++ = (char)v; i += 4; } else *o++ = *i++;
            }
            *o = 0;
            snprintf(name, sizeof name, "%s:%d", argv[f], no);
            line(buf, keys, name);
            keys[0] = 0;
            stop_at = 0;
        }
        fclose(in);
    }
    compare_disks();
    if (first) printf("basic: %d lines, %d wrong\n", lines, bad);
    else printf("%d lines, %d different, %d endless on both\n", lines, bad, hangs);
    return bad != 0;
}
