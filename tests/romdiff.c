/*
 * romdiff.c - compares our own KERNAL (built-in ROMs) with an original one from
 * outside: the same calls with the same input, then registers, memory and
 * screen have to be the same. Development tool, needs the original in roms/.
 *
 *   romdiff [seeds [length [parts]]]
 *
 * parts: k keyboard, l typed lines, s printed characters (these are the default),
 * h printed characters with the screen at $CC00, d files on the simple drive,
 * r files on the 1541 (seeds is the only seed then), i interrupts
 */
#include "c64.h"
#include "d64.h"
#include "drive1541.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static c64 *M[2];
static int bad;
static long limit = 6000000;          /* cycles, then a call counts as hanging */

typedef struct { int a, x, y, c, z, n, i, ok; long cycles; } regs;

/* JSR addr; returns when the routine comes back */
static regs call(c64 *m, uint16_t addr, int a, int x, int y, int c)
{
    static const uint8_t stop[] = { 0x4C, 0x40, 0x03 };
    memcpy(&m->ram[0x340], stop, 3);
    while (!cpu_at_fetch(&m->cpu)) c64_tick(m);
    m->cpu.s = 0xF0;
    m->ram[0x1F2] = 0x03;
    m->ram[0x1F1] = 0x3F;
    m->cpu.a = (uint8_t)a; m->cpu.x = (uint8_t)x; m->cpu.y = (uint8_t)y;
    m->cpu.p = (uint8_t)(0x24 | (c & 1));
    m->cpu.int_pending = 0;
    m->cpu.pc = addr;
    long n = 0;
    do c64_tick(m); while (!(cpu_at_fetch(&m->cpu) && m->cpu.pc == 0x340 && m->cpu.s == 0xF2) && ++n < limit);
    regs r = { m->cpu.a, m->cpu.x, m->cpu.y, m->cpu.p & 1, m->cpu.p >> 1 & 1, m->cpu.p >> 7, m->cpu.p >> 2 & 1,
               n < limit, n };
    return r;
}

static int differs(const char *what, uint16_t from, uint16_t to, int show)
{
    int n = 0;
    for (int a = from; a <= to; a++) {
        uint8_t u = c64_peek(M[0], (uint16_t)a), v = c64_peek(M[1], (uint16_t)a);
        if (u == v) continue;
        if (n++ < 12 && show) printf("%s %s$%04X %02X/%02X", n == 1 ? what : "", n == 1 ? ": " : "", a, u, v);
    }
    if (n && show) printf(" (%d)\n", n);
    return n;
}

static void both(const char *name, uint16_t addr, int a, int x, int y, int c, const char *check)
{
    regs r = call(M[0], addr, a, x, y, c), s = call(M[1], addr, a, x, y, c);
    int e = !r.ok || !s.ok;
    if (strchr(check, 'a') && r.a != s.a) e = 1;
    if (strchr(check, 'x') && r.x != s.x) e = 1;
    if (strchr(check, 'y') && r.y != s.y) e = 1;
    if (strchr(check, 'c') && r.c != s.c) e = 1;
    if (e) printf("%s: A %02X/%02X X %02X/%02X Y %02X/%02X C %d/%d%s%s\n", name, r.a, s.a, r.x, s.x, r.y, s.y,
                  r.c, s.c, r.ok ? "" : " original hangs", s.ok ? "" : " ours hangs");
    int n = differs(name, 0x0002, 0x00FF, 1) + differs(name, 0x0200, 0x033F, 1) + differs(name, 0x0400, 0x07FF, 1)
          + differs(name, 0xD011, 0xD011, 0) * 0 + differs(name, 0xD013, 0xD018, 1) + differs(name, 0xD01A, 0xD02E, 1)
          + differs(name, 0xD800, 0xDBFF, 1) + differs(name, 0xDD00, 0xDD03, 1) + differs(name, 0xDC02, 0xDC03, 1)
          + differs(name, 0xDC0E, 0xDC0F, 1) + differs(name, 0xDD0E, 0xDD0F, 1);
    bad += e || n;
    if (!e && !n) printf("%s: ok (%ld/%ld cycles)\n", name, r.cycles, s.cycles);
}

/* programs switch the STOP key off with the low byte of its vector */
static void stop_vectors(void)
{
    static const uint8_t low[] = { 0xE1, 0xEA, 0xEF, 0xED };
    int n = 0;
    for (int i = 0; i < 8; i++) {
        regs r[2];
        for (int k = 0; k < 2; k++) {
            uint8_t clock[3];
            memcpy(clock, &M[k]->ram[0xA0], 3);
            M[k]->ram[0x328] = low[i / 2];
            M[k]->ram[0x91] = i & 1 ? 0x7F : 0xFF;
            r[k] = call(M[k], 0xFFE1, 1, 2, 3, 0);
            memcpy(&M[k]->ram[0xA0], clock, 3);         /* $E1 changes it in the original */
            M[k]->ram[0x91] = 0xFF;
        }
        if (r[0].z == r[1].z && r[0].ok && r[1].ok) continue;
        printf("STOP vector $F6%02X, key %d: Z %d/%d\n", low[i / 2], i & 1, r[0].z, r[1].z);
        n++;
    }
    printf("STOP vectors: %d different\n", n);
    bad += n;
}

/* what the screen editor leaves behind */
static int editor(int show)
{
    uint16_t screen = (uint16_t)(M[0]->ram[0x288] << 8);
    return differs("screen", screen, (uint16_t)(screen + 0x3E7), show) + differs("colors", 0xD800, 0xDBE7, show)
         + differs("variables", 0x00C7, 0x00C7, show) + differs("variables", 0x00D0, 0x00F2, show)
         + differs("variables", 0x0286, 0x0292, show) + differs("VIC", 0xD018, 0xD018, show);
}

static void fuzz(int seeds, int len, int mask)
{
    static const uint8_t ctl[] = { 0x0D, 0x8D, 0x11, 0x91, 0x1D, 0x9D, 0x14, 0x94, 0x13, 0x93, 0x12, 0x92, 0x22, 0x20,
                                   0x05, 0x1C, 0x9E, 0x0E, 0x8E, 0x08, 0x09, 0x90, 0xFF, 0xDE, 0x94, 0x14, 0x22, 0x91 };
    int fails = 0;
    for (int s = 0; s < seeds && fails < 3; s++) {
        uint8_t hist[4096];
        srand((unsigned)s + 1);
        for (int k = 0; k < 2; k++) { M[k]->ram[0x292] = M[k]->ram[0xD4] = M[k]->ram[0xD8] = M[k]->ram[0xC7] = 0; call(M[k], 0xE518, 0, 0, 0, 0); }
        int run = 0;
        for (int i = 0; i < len; i++) {
            int c;
            if (run > 0) { run--; c = 0x41 + rand() % 26; }
            else if (rand() % 12 == 0) { run = 30 + rand() % 60; c = 'X'; }
            else if (rand() % 100 < mask) c = ctl[rand() % (int)sizeof ctl];
            else c = rand() % 256;
            if (rand() % 40 == 0) M[0]->ram[0x292] = M[1]->ram[0x292] = (uint8_t)(rand() % 2);
            hist[i] = (uint8_t)c;
            regs r = call(M[0], 0xFFD2, c, i, 255 - i, 0), q = call(M[1], 0xFFD2, c, i, 255 - i, 0);
            if (r.a != q.a || r.x != q.x || r.y != q.y || r.c != q.c || !q.ok || editor(0)) {
                printf("seed %d, character %d ($%02X): A %02X/%02X X %02X/%02X Y %02X/%02X C %d/%d %s\n  before:", s, i, c,
                       r.a, q.a, r.x, q.x, r.y, q.y, r.c, q.c, q.ok ? "" : "ours hangs");
                for (int k = i > 24 ? i - 24 : 0; k <= i; k++) printf(" %02X", hist[k]);
                printf("\n");
                editor(1);
                fails++;
                break;
            }
        }
    }
    printf("CHROUT: %d sequences of %d characters, %d failed\n", seeds, len, fails);
    bad += fails;
}

/* every key with every combination of the shift keys, held for a while */
static void keyboard(void)
{
    static const int shifts[] = { C64K_LSHIFT, C64K_RSHIFT, C64K_CBM, C64K_CTRL };
    int fails = 0;
    for (int combo = 0; combo < 16; combo++) {
        for (int key = 0; key <= 64; key++) {
            for (int rep = 0; rep < (combo < 2 ? 3 : 1); rep++) {
                for (int k = 0; k < 2; k++) {
                    M[k]->ram[0xC6] = 0;
                    M[k]->ram[0x28A] = (uint8_t)(rep == 1 ? 0x80 : rep == 2 ? 0x40 : 0);
                    memset(&M[k]->ram[0x277], 0, 10);
                }
                for (int t = 0; t < 44; t++) {
                    for (int k = 0; k < 2; k++) {
                        for (int s = 0; s < 4; s++) c64_key(M[k], shifts[s], (combo >> s & 1) && t > 1 && t < 40);
                        if (key < 64) c64_key(M[k], key, t > 3 && t < 38);
                        if (key < 64 && combo == 5) c64_key(M[k], (key * 7 + 3) % 64, t > 8 && t < 30);
                        if (t % 9 == 8) M[k]->ram[0xC6] = 0;
                        call(M[k], 0xFF9F, 0, 0, 0, 0);
                    }
                    if (differs("", 0xC5, 0xC6, 0) + differs("", 0xCB, 0xCB, 0) + differs("", 0xF5, 0xF6, 0) +
                        differs("", 0x277, 0x292, 0) + differs("", 0xD018, 0xD018, 0) && fails++ < 6) {
                        printf("key %d shift %d repeat %d scan %d\n", key, combo, rep, t);
                        differs(" ", 0xC5, 0xF6, 1);
                        differs(" ", 0x277, 0x292, 1);
                    }
                }
            }
        }
    }
    printf("SCNKEY: 65 keys with 16 combinations, %d differences\n", fails);
    bad += fails;
}

/* lines typed into the keyboard buffer, read back with CHRIN */
static void lines(int count)
{
    static const uint8_t some[] = { 0x11, 0x91, 0x1D, 0x9D, 0x14, 0x94, 0x22, 0x22, 0x20, 0x20, 0x12, 0x92, 0xFF, 0xDE, 0x13, 0x05, 0x83 };
    int fails = 0;
    srand(7);
    for (int n = 0; n < count && fails < 3; n++) {
        uint8_t in[10];
        int len = 1 + rand() % 9, start = rand() % 3 == 0;
        for (int i = 0; i < len; i++) in[i] = (uint8_t)(rand() % 2 ? some[rand() % (int)sizeof some] : 0x20 + rand() % 0x40);
        in[len] = 0x0D;
        for (int k = 0; k < 2; k++) {
            memcpy(&M[k]->ram[0x277], in, (size_t)len + 1);
            M[k]->ram[0xC6] = (uint8_t)(len + 1);
            if (n % 50 == 0) call(M[k], 0xE544, 0, 0, 0, 0);
        }
        if (start) for (int i = rand() % 60; i > 0; i--) { int c = 0x41 + rand() % 26; call(M[0], 0xFFD2, c, 0, 0, 0); call(M[1], 0xFFD2, c, 0, 0, 0); }
        for (int i = 0; i < 90; i++) {
            regs r = call(M[0], 0xFFCF, 0, i, 9, 0), q = call(M[1], 0xFFCF, 0, i, 9, 0);
            int e = r.a != q.a || r.x != q.x || r.y != q.y || r.c != q.c || editor(0) || differs("", 0xC6, 0xC8, 0);
            if (e) {
                printf("line %d, byte %d: A %02X/%02X; typed:", n, i, r.a, q.a);
                for (int j = 0; j <= len; j++) printf(" %02X", in[j]);
                printf("\n");
                editor(1);
                differs("", 0xC6, 0xC8, 1);
                fails++;
            }
            if (e || r.a == 0x0D || !r.ok || !q.ok) break;
        }
        call(M[0], 0xFFD2, 13, 0, 0, 0);
        call(M[1], 0xFFD2, 13, 0, 0, 0);
    }
    printf("CHRIN: %d lines, %d failed\n", count, fails);
    bad += fails;
}

/* ---------- files: from a disk image or with the real drive ---------- */

static const char *step = "";

/* the same call on both; compares registers, status, files, screen */
static regs file_call(const char *name, uint16_t addr, int a, int x, int y, const char *check)
{
    regs r = call(M[0], addr, a, x, y, 0), s = call(M[1], addr, a, x, y, 0);
    int e = !r.ok || !s.ok || r.i != s.i;
    if (strchr(check, 'a') && r.a != s.a) e = 1;
    if (strchr(check, 'c') && r.c != s.c) e = 1;
    if (strchr(check, 'e') && (r.c != s.c || (r.c && r.a != s.a))) e = 1;       /* error number */
    if (strchr(check, 'z') && (r.z != s.z || r.n != s.n)) e = 1;
    if (strchr(check, 'x') && r.x != s.x) e = 1;
    if (strchr(check, 'y') && r.y != s.y) e = 1;
    static const uint16_t areas[][2] = { { 0x90, 0x90 }, { 0x93, 0x93 }, { 0x98, 0x9D }, { 0xB7, 0xBC },
                                         { 0xC3, 0xC4 }, { 0x259, 0x276 }, { 0xD3, 0xD3 }, { 0xD6, 0xD6 },
                                         { 0x400, 0x7E7 }, { 0x801, 0x1FFF }, { 0x2000, 0x5FFF } };
    /* device not present: whether a timeout is noted, too, depends on the moment */
    if (M[0]->ram[0x90] & M[1]->ram[0x90] & 0x80) M[0]->ram[0x90] = M[1]->ram[0x90] = 0x80;
    int n = 0;
    for (size_t i = 0; i < sizeof areas / sizeof areas[0]; i++) n += differs("", areas[i][0], areas[i][1], 0);
    if (e || n) {
        printf("%s, %s: A %02X/%02X X %02X/%02X Y %02X/%02X C %d/%d Z %d/%d N %d/%d I %d/%d%s%s\n", step, name, r.a, s.a, r.x, s.x,
               r.y, s.y, r.c, s.c, r.z, s.z, r.n, s.n, r.i, s.i, r.ok ? "" : " original hangs", s.ok ? "" : " ours hangs");
        for (size_t i = 0; i < sizeof areas / sizeof areas[0]; i++) differs("  memory", areas[i][0], areas[i][1], 1);
        if (++bad > 6) {
            printf("too many differences, stopped\n");
            exit(1);
        }
    }
    return r;
}

static void name_file(int la, int fa, int sa, const char *name)
{
    for (int k = 0; k < 2; k++) memcpy(&M[k]->ram[0x380], name, strlen(name));
    file_call("SETNAM", 0xFFBD, (int)strlen(name), 0x80, 0x03, "axy");
    file_call("SETLFS", 0xFFBA, la, fa, sa, "axy");
}

static void read_file(int la, int max, int getin)
{
    file_call("CHKIN", 0xFFC6, 0, la, 0, "ca");
    for (int i = 0; i < max; i++) {
        file_call(getin ? "GETIN" : "CHRIN", getin ? 0xFFE4 : 0xFFCF, 0, 3, 4, "axycz");
        if (file_call("READST", 0xFFB7, 0, 0, 0, "az").a) break;
    }
    file_call("CLRCHN", 0xFFCC, 0, 0, 0, "ax");
}

static void write_text(int la, const char *text)
{
    file_call("CHKOUT", 0xFFC9, 0, la, 0, "ca");
    for (; *text; text++) file_call("CHROUT", 0xFFD2, *text, 1, 2, "caxy");
    file_call("CLRCHN", 0xFFCC, 0, 0, 0, "ax");
}

static const char TEXT[] = "SOME TEXT FOR A FILE\rAND ANOTHER LINE\r";

/* is the file on the disk, with this content? */
static int wrong_file(const char *who, const d64 *d, const char *name, const uint8_t *want, size_t n)
{
    d64_entry e;
    size_t len = 0;
    uint8_t *data = d64_find(d, (const uint8_t *)name, (int)strlen(name), &e) == 0 ? d64_read_file(d, &e, &len) : NULL;
    int wrong = !data || len != n || memcmp(data, want, n) != 0 || !(e.type & 0x80);
    if (wrong) printf("%s: %s %s (%zu of %zu bytes)\n", who, name, data ? "is damaged" : "is missing", len, n);
    free(data);
    return wrong;
}

/* Some programs are loaded over the stack: the RTS of LOAD leads to $0102 then. Notes X, Y, S and C and goes back to call(). */
static const uint8_t OVER_STACK[] = { 0x02, 0x01, 0x8E, 0x00, 0x5F, 0x8C, 0x01, 0x5F, 0xBA, 0x8E, 0x02, 0x5F, 0xA9, 0x00, 0x2A, 0x8D, 0x03, 0x5F,
                                      0x4C, 0x40, 0x03 };

/* seed: other data and other distances in time between C64 and drive */
static void files(int real, int seed)
{
    static d64 disk[2];
    static uint8_t saved[0x233 + 2];
    static drive1541 drive[2];
    uint8_t rom[16384], data[5002];
    int before = bad;
    if (real) limit = 25000000;
    if (real && drive1541_find_rom("roms", rom) != 0) {
        printf("no ROM of the 1541, real drive not tested\n");
        return;
    }
    srand((unsigned)seed);
    for (size_t i = 0; i < sizeof data; i++) data[i] = (uint8_t)rand();
    for (int k = 0; k < 2; k++) {
        d64_format(&disk[k], "ROMDIFF", "RD");
        data[0] = 0x00; data[1] = 0x20;
        d64_save(&disk[k], (const uint8_t *)"HELLO", 5, data, 700);
        d64_save(&disk[k], (const uint8_t *)"BIG", 3, data, sizeof data);
        uint8_t over[2 + 0xFE];
        memset(over, 0x01, sizeof over);
        memcpy(over, OVER_STACK, sizeof OVER_STACK);
        d64_save(&disk[k], (const uint8_t *)"STACK", 5, over, sizeof over);
        if (real) {
            drive1541_init(&drive[k]);
            if (k) dos_make_rom(rom);
            drive1541_load_rom(&drive[k], rom, sizeof rom);
            c64_attach_drive(M[k], &drive[k]);
            drive1541_insert(&drive[k], &disk[k]);
        } else {
            c64_attach_disk(M[k], &disk[k]);
        }
        c64_reset(M[k]);
        c64_run(M[k], 3500000);
        memset(&M[k]->ram[0x400], 0x20, 1000);
        memset(&M[k]->ram[0x800], 0, 0x6000);
        call(M[k], 0xFFB7, 0, 0, 0, 0);                         /* out of BASIC's input */
        M[k]->ram[0xCC] = 1;                                    /* no cursor */
        memset(&M[k]->ram[0x400], 0x20, 1000);
        M[k]->ram[0xD3] = M[k]->ram[0xD6] = 0;
    }
    long total[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) total[k] = -(long)M[k]->cycle;
    for (int round = 0; round < (real ? 4 : 2); round++) {
        for (int k = 0; k < 2; k++) c64_run(M[k], (uint64_t)(rand() % 50000));
        step = round & 1 ? "messages on" : "messages off";
        file_call("SETMSG", 0xFF90, round & 1 ? 0xC0 : 0, 0, 0, "a");
        name_file(1, 8, 1, "HELLO");
        file_call("LOAD", 0xFFD5, 0, 0x34, 0x12, "cxy");
        name_file(1, 8, 0, "HEL*");
        file_call("LOAD to $4000", 0xFFD5, 0, 0x00, 0x40, "cxy");
        name_file(1, 8, 1, "HELLO");
        file_call("VERIFY", 0xFFD5, 1, 0, 0, "cxy");
        M[0]->ram[0x2010] ^= 1; M[1]->ram[0x2010] ^= 1;
        file_call("VERIFY other", 0xFFD5, 1, 0, 0, "cxy");
        for (int k = 0; k < 2; k++) M[k]->ram[0x93] = 0;
        file_call("LOAD at $F4A7", 0xF4A7, 0x55, 0, 0, "cxy");  /* behind STA $93 */
        name_file(1, 8, 1, "STACK");
        file_call("LOAD over the stack", 0xFFD5, 0, 0, 0, "cxy");
        name_file(1, 8, 1, "NONE");
        file_call("LOAD none", 0xFFD5, 0, 0, 0, "ca");
        file_call("CLALL", 0xFFE7, 0, 0, 0, "");
        name_file(15, 8, 15, "");
        file_call("OPEN 15", 0xFFC0, 0, 0, 0, "e");
        read_file(15, 60, 0);
        write_text(15, "XYZ\r");
        read_file(15, 60, 1);
        write_text(15, "I0\r");
        read_file(15, 60, 0);
        name_file(1, 8, 0, "$");
        file_call("LOAD $", 0xFFD5, 0, 0x01, 0x08, "cxy");
        name_file(5, 8, 2, "HELLO");
        file_call("OPEN 5", 0xFFC0, 0, 0, 0, "e");
        read_file(5, 100, 0);
        read_file(5, 700, 1);
        file_call("CLOSE 5", 0xFFC3, 5, 0, 0, "c");
        file_call("CLOSE 15", 0xFFC3, 15, 0, 0, "c");
        for (int k = 0; k < 2; k++) { M[k]->ram[0xFB] = 0x00; M[k]->ram[0xFC] = 0x20; }
        static const char *const names[] = { "FIRST", "SECOND", "THIRD", "FOURTH" };
        name_file(1, 8, 1, names[round]);
        saved[0] = 0x00; saved[1] = 0x20;
        memcpy(saved + 2, &M[0]->ram[0x2000], sizeof saved - 2);
        file_call("SAVE", 0xFFD8, 0xFB, 0x33, 0x22, "c");
        if (real) {
            static const char *const texts[] = { "TEXT,S,W", "TEXT2,S,W", "TEXT3,S,W", "TEXT4,S,W" };
            name_file(3, 8, 3, texts[round]);
            file_call("OPEN 3", 0xFFC0, 0, 0, 0, "e");
            write_text(3, TEXT);
            file_call("CLOSE 3", 0xFFC3, 3, 0, 0, "c");
            name_file(3, 8, 3, "TEXT,S,R");
            file_call("OPEN 3", 0xFFC0, 0, 0, 0, "e");
            read_file(3, 200, 0);
            file_call("CLOSE 3", 0xFFC3, 3, 0, 0, "c");
            name_file(1, 8, 1, "BIG");
            file_call("LOAD BIG", 0xFFD5, 0, 0, 0, "cxy");
        }
        step = "bus";
        for (int k = 0; k < 2; k++) M[k]->ram[0x90] = 0;
        file_call("LISTEN", 0xFFB1, 8, 1, 2, "xy");
        file_call("SECOND", 0xFF93, 0x6F, 1, 2, "xy");
        file_call("CIOUT", 0xFFA8, 'I', 1, 2, "xy");
        file_call("UNLSN", 0xFFAE, 0, 1, 2, "xy");
        file_call("TALK", 0xFFB4, 8, 1, 2, "xy");
        file_call("TKSA", 0xFF96, 0x6F, 1, 2, "xy");
        for (int i = 0; i < 12; i++) file_call("ACPTR", 0xFFA5, 0, 1, 2, "axy");
        file_call("UNTLK", 0xFFAB, 0, 1, 2, "xy");
        step = "errors";
        name_file(4, 9, 4, "X");
        file_call("OPEN 4,9", 0xFFC0, 0, 0, 0, "e");
        /* CHKIN 4 would hang here on the original, ours says "device not present" */
        file_call("OPEN again", 0xFFC0, 0, 0, 0, "e");
        file_call("CLOSE 4", 0xFFC3, 4, 0, 0, "c");
        file_call("LOAD 9", 0xFFD5, 0, 0, 0, "ca");
        name_file(4, 8, 1, "");
        file_call("LOAD without name", 0xFFD5, 0, 0, 0, "ca");
        name_file(4, 0, 1, "X");
        file_call("LOAD 0", 0xFFD5, 0, 0, 0, "ca");
        file_call("SAVE 0", 0xFFD8, 0xFB, 0, 0, "ca");
        for (int i = 1; i < 12; i++) {
            name_file(i, 3, 0, "");
            file_call("OPEN many", 0xFFC0, 0, 0, 0, "e");
        }
        file_call("CLOSE 6", 0xFFC3, 6, 0, 0, "c");
        file_call("CLALL", 0xFFE7, 0, 0, 0, "");
    }
    for (int k = 0; k < 2; k++) {
        total[k] += (long)M[k]->cycle;
        if (real) drive1541_flush(&drive[k]);
    }
    for (int k = 0; k < 2; k++) {
        static const char *const names[] = { "FIRST", "SECOND", "THIRD", "FOURTH", "TEXT", "TEXT2", "TEXT3", "TEXT4" };
        const char *who = k ? "ours" : "original";
        int n = wrong_file(who, &disk[k], "HELLO", data, 700) + wrong_file(who, &disk[k], "BIG", data, sizeof data);
        for (int i = 0; i < (real ? 8 : 2); i++)
            n += i < 4 ? wrong_file(who, &disk[k], names[i], saved, sizeof saved)
                       : wrong_file(who, &disk[k], names[i], (const uint8_t *)TEXT, sizeof TEXT - 1);
        if (k) bad += n;
    }
    d64_entry dir[20];
    printf("%s: %d files on the disk, %ld/%ld cycles, %d differences\n", real ? "real drive" : "disk image",
           d64_dir(&disk[1], dir, 20), total[0], total[1], bad - before);
    for (int k = 0; k < 2 && !real; k++) c64_attach_disk(M[k], NULL);     /* the next part may need the bus */
}

/* ---------- interrupts ---------- */

/* the same state on both machines, only the ROMs differ */
static void same_state(void)
{
    size_t n = c64_snapshot_size();
    uint8_t *b = malloc(n);
    c64_snapshot_save(M[0], b, n);
    if (c64_snapshot_load(M[1], b, n) != 0) { printf("snapshot does not fit\n"); bad++; }
    free(b);
}

static void irq_timing(void)
{
    /* CIA and VIC interrupts, BRK, NMI: the handler notes the timer, 256 times */
    static const uint8_t prog[] = {
        0x78, 0xA2, 0x00, 0x86, 0xFB,                           /* SEI, LDX #0, STX $FB */
        0xA9, 0x40, 0x8D, 0x14, 0x03, 0x8D, 0x16, 0x03,         /* vectors to $C040 */
        0xA9, 0xC0, 0x8D, 0x15, 0x03, 0x8D, 0x17, 0x03,
        0xA9, 0x91, 0x8D, 0x04, 0xDC, 0xA9, 0x05, 0x8D, 0x05, 0xDC,     /* timer 1425 */
        0x58, 0xE6, 0xFC, 0xEE, 0x00, 0xC3, 0xA5, 0xFB, 0x29, 0x07, 0xD0, 0xF5, 0x00, 0xEA, 0x4C, 0x20, 0xC0 };
    static const uint8_t handler[] = {
        0xAD, 0x04, 0xDC, 0xA6, 0xFB, 0x9D, 0x00, 0xC1,         /* timer -> $C100,X */
        0xBA, 0xBD, 0x04, 0x01, 0xA6, 0xFB, 0x9D, 0x00, 0xC2,   /* status -> $C200,X */
        0xE6, 0xFB, 0x4C, 0x7E, 0xEA };
    c64_poke(M[0], 0xDC0D, 0x81);
    c64_poke(M[0], 0xD01A, 0x01);
    same_state();
    for (int k = 0; k < 2; k++) {
        memcpy(&M[k]->ram[0xC000], prog, sizeof prog);
        memcpy(&M[k]->ram[0xC040], handler, sizeof handler);
        while (!cpu_at_fetch(&M[k]->cpu)) c64_tick(M[k]);
        M[k]->cpu.pc = 0xC000;
        M[k]->cpu.int_pending = 0;
        c64_run(M[k], 300000);
    }
    int n = differs("interrupts", 0xC100, 0xC2FF, 1) + differs("interrupts", 0xFB, 0xFC, 1);
    printf("interrupts: %d handled, %d differences\n", M[0]->ram[0xFB], n);
    bad += n;

    /* the normal keyboard interrupt with a program's hook for its own keys, then RESTORE */
    static const uint8_t hook[] = { 0xEE, 0x00, 0xC4, 0xA5, 0xCB, 0x8D, 0x01, 0xC4, 0x4C, 0x48, 0xEB };
    static const uint8_t loop[] = { 0x58, 0xEE, 0x02, 0xC4, 0x4C, 0x01, 0xC5 };
    for (int k = 0; k < 2; k++) {
        c64_reset(M[k]);
        c64_run(M[k], 3000000);
        memcpy(&M[k]->ram[0xC410], hook, sizeof hook);
        memcpy(&M[k]->ram[0xC500], loop, sizeof loop);
        M[k]->ram[0xC400] = 0;
        M[k]->ram[0x28F] = 0x10;
        M[k]->ram[0x290] = 0xC4;
        while (!cpu_at_fetch(&M[k]->cpu)) c64_tick(M[k]);
        M[k]->cpu.pc = 0xC500;
        M[k]->ram[0xC6] = 0;
        c64_key(M[k], C64K_A, 1);
        c64_run(M[k], 200000);
        c64_key(M[k], C64K_A, 0);
        c64_restore(M[k], 1);                                   /* without STOP: nothing happens */
        c64_run(M[k], 100000);
        c64_restore(M[k], 0);
    }
    n = differs("key hook", 0xC400, 0xC401, 1) + differs("key hook", 0x277, 0x280, 1) + differs("key hook", 0xC6, 0xC6, 1);
    printf("key hook: called %d times, %d differences\n", M[0]->ram[0xC400], n);
    bad += n;
    for (int k = 0; k < 2; k++) {
        c64_key(M[k], C64K_RUNSTOP, 1);
        c64_run(M[k], 60000);
        c64_restore(M[k], 1);
        c64_run(M[k], 200000);
        c64_restore(M[k], 0);
        c64_key(M[k], C64K_RUNSTOP, 0);
        c64_run(M[k], 400000);
    }
    n = differs("STOP+RESTORE", 0x28F, 0x290, 1) + (M[1]->ram[0xCC] != 0) + (M[0]->ram[0xCC] != 0);
    printf("STOP+RESTORE: %s\n", n ? "differs" : "both are back in BASIC");
    bad += n;
}

int main(int argc, char **argv)
{
    char err[512];
    for (int k = 0; k < 2; k++) {
        M[k] = calloc(1, sizeof(c64));
        c64_init(M[k]);
        if (k) c64_load_builtin_roms(M[k]);
        else if (c64_load_roms(M[k], "roms", err, sizeof err, NULL, 0) != 0) {
            printf("ROMs missing: %s\n", err);
            return 2;
        }
        c64_reset(M[k]);
        c64_run(M[k], 3000000);
        memset(&M[k]->ram[2], 0, 0xFE);
        memset(&M[k]->ram[0x200], 0, 0x200);
        M[k]->ram[0x288] = 4;
        memset(&M[k]->ram[0x400], 0x20, 0x400);
    }
    int seeds = argc > 1 ? atoi(argv[1]) : 200, len = argc > 2 ? atoi(argv[2]) : 600;
    both("RAMTAS", 0xFF87, 0, 0, 0, 0, "");
    both("end of RAMTAS", 0xFD8C, 0, 0x34, 0x56, 0, "axy");
    both("RAMTAS", 0xFF87, 0, 0, 0, 0, "axy");
    both("RESTOR", 0xFF8A, 0, 0, 0, 0, "");
    both("VECTOR get", 0xFF8D, 0, 0x00, 0x07, 1, "xc");
    for (int k = 0; k < 2; k++) M[k]->ram[0x702] ^= 0x01, M[k]->ram[0x71F] ^= 0x02;
    both("VECTOR set", 0xFF8D, 0, 0x00, 0x07, 0, "xc");
    both("RESTOR", 0xFF8A, 0, 0, 0, 0, "");
    both("IOINIT", 0xFF84, 0, 0, 0, 0, "");
    both("CINT", 0xFF81, 0, 0, 0, 0, "");
    static const uint8_t ack[] = { 0xAD, 0x0D, 0xDC, 0x60 };        /* LDA $DC0D, RTS */
    for (int k = 0; k < 2; k++) {
        c64_poke(M[k], 0xDC0D, 0x7F);
        memcpy(&M[k]->ram[0x350], ack, 4);
        call(M[k], 0x350, 0, 0, 0, 0);
    }
    both("E536", 0xE536, 5, 0, 0, 0, "");
    both("E5A0", 0xE5A0, 5, 0, 0, 0, "x");
    both("SCREEN", 0xFFED, 0, 0, 0, 0, "xy");
    both("IOBASE", 0xFFF3, 0, 0, 0, 0, "xy");
    both("PLOT set", 0xFFF0, 0, 12, 20, 0, "xyc");
    both("PLOT get", 0xFFF0, 0, 0, 0, 1, "xyc");
    both("MEMTOP get", 0xFF99, 0, 0, 0, 1, "xyc");
    both("MEMBOT get", 0xFF9C, 0, 0, 0, 1, "xyc");
    both("MEMTOP set", 0xFF99, 0, 0, 0x80, 0, "xyc");
    both("SETNAM", 0xFFBD, 3, 0x12, 0x34, 0, "axy");
    both("SETLFS", 0xFFBA, 1, 8, 2, 0, "axy");
    both("SETMSG", 0xFF90, 0x80, 0, 0, 0, "");
    both("READST", 0xFFB7, 0, 0, 0, 0, "a");
    both("SETTIM", 0xFFDB, 0xFE, 0x19, 0x4F, 0, "axy");
    for (int i = 0; i < 4; i++) both("UDTIM", 0xFFEA, 0, 0, 0, 0, "");
    both("RDTIM", 0xFFDE, 0, 0, 0, 0, "axy");
    both("STOP", 0xFFE1, 0, 5, 6, 0, "xy");
    stop_vectors();
    both("GETIN empty", 0xFFE4, 0, 5, 6, 0, "axy");
    both("CLALL", 0xFFE7, 0, 5, 6, 0, "x");
    both("OPEN screen", 0xFFC0, 0, 5, 6, 0, "c");
    both("SETLFS", 0xFFBA, 7, 3, 2, 0, "axy");
    both("SETNAM", 0xFFBD, 0, 0x12, 0x34, 0, "axy");
    both("OPEN 7,3", 0xFFC0, 0, 5, 6, 0, "c");
    both("CHKIN 7", 0xFFC6, 0, 7, 6, 0, "c");
    both("CHKOUT 7", 0xFFC9, 0, 7, 6, 0, "c");
    for (int i = 0; i < 2; i++) {               /* a file that is not open: ST gets 0 */
        for (int k = 0; k < 2; k++) M[k]->ram[0x90] = 0x42;
        both(i ? "CHKOUT 9" : "CHKIN 9", i ? 0xFFC9 : 0xFFC6, 0, 9, 6, 0, "ac");
    }
    both("CLRCHN", 0xFFCC, 0, 9, 6, 0, "");
    both("CLOSE 7", 0xFFC3, 7, 0, 0, 0, "c");
    const char *part = argc > 3 ? argv[3] : "kls";
    if (strchr(part, 'k')) keyboard();
    if (strchr(part, 'l')) lines(400);
    if (strchr(part, 'h')) {                    /* screen memory in the upper half of the RAM */
        for (int k = 0; k < 2; k++) M[k]->ram[0x288] = 0xCC;
        fuzz(seeds, len, 60);
    }
    if (strchr(part, 's')) fuzz(seeds, len, 60);
    if (strchr(part, 'd')) files(0, seeds);
    if (strchr(part, 'r')) files(1, seeds);
    if (strchr(part, 'i')) irq_timing();
    printf(bad ? "%d differences\n" : "romdiff: no difference\n", bad);
    return bad != 0;
}
