/*
 * dosdiff.c - our own DOS of the 1541 (core/dos.c) against the original one.
 *
 * Two drives get the same orders over the serial bus, from a bus master in
 * this file (no C64). What they answer and what is on the disks afterwards has
 * to be the same. Unused rests of blocks do not count.
 *
 *   dosdiff [-v] [-t] script ...     compare with roms/ (-t: times, too)
 *   dosdiff -r seeds [n [first]]     random orders
 *   dosdiff -c sums script ...       only ours, against checksums (-w: write them)
 *   dosdiff -m file ...              another ROM file as ours: our DOS as 6502 code
 *
 * Script, one order per line (SA = secondary address):
 *   o SA NAME      open             c SA           close
 *   w SA TEXT      send; {0D} is a byte in hex
 *   W SA N         send N bytes     r SA N         read up to N bytes
 *   R SA           read to the end  s              error channel
 *   !disk NAME,ID  new formatted disk      !none   no disk
 *   !protect 0/1   write protection        !cmp    compare the disks
 *   !wait N        N ms                    !err T S E   .d64 error code
 *   !off           switched off and on again, the disk is still there
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "drive1541.h"
#include "dos.h"
#include "c64.h"

typedef struct side {
    drive1541 d;
    d64 img;
    int st;                     /* 1 = nobody there, 2 = no answer, 64 = last byte */
    uint8_t out[70000];
    size_t n;
    uint64_t took;
} side;

static side S[2];
static int random_test;
static int first, verbose, times, bad, orders;
static FILE *sums;
static int writing;

/* ---------- bus master ---------- */

/* The original goes back to a DOS for two drives. Sometimes it looks for a missing file on the second one, which
 * the 1541 does not have, and reports 74. Then one of its jobs has the code 81 (read from drive 1). */
static int second_drive;

static void tick(side *s)
{
    drive1541_tick(&s->d);
    for (int b = 0; s == &S[0] && b < 5; b++) if (s->d.ram[b] == 0x81) second_drive = 1;
}

static void run(side *s, int us) { while (us-- > 0) tick(s); }

static void atn(side *s, int low)
{
    s->d.c64_atn = (uint8_t)low;
    via_ca1(&s->d.via1, low);
}

static int clk(side *s) { return !(s->d.c64_clk || drive1541_clk_out(&s->d)); }
static int dat(side *s) { return !(s->d.c64_data || drive1541_data_out(&s->d)); }

static int wait_for(side *s, int (*line)(side *), int level, long max)
{
    for (; max > 0; max--) {
        if (line(s) == level) return 1;
        tick(s);
    }
    return 0;
}

#ifndef LONG
#define LONG 200000000L
#endif

static void send(side *s, int byte, int eoi)
{
    if (s->st & 3) return;
    s->d.c64_data = 0;
    run(s, 20);
    if (dat(s)) { s->st |= 1; return; }
    s->d.c64_clk = 0;
    if (!wait_for(s, dat, 1, LONG)) { s->st |= 2; return; }
    if (eoi) {
        wait_for(s, dat, 0, 100000);
        wait_for(s, dat, 1, 100000);
    }
    run(s, 40);
    s->d.c64_clk = 1;
    for (int i = 0; i < 8; i++) {
        run(s, 20);
        s->d.c64_data = !(byte >> i & 1);
        run(s, 50);
        s->d.c64_clk = 0;
        run(s, 25);
        s->d.c64_clk = 1;
        s->d.c64_data = 0;
    }
    if (!wait_for(s, dat, 0, 1000)) s->st |= 2;
    run(s, 60);
}

static void command(side *s, int byte, int sa)
{
    s->st = 0;
    s->d.c64_data = 0;
    s->d.c64_clk = 1;
    atn(s, 1);
    run(s, 1000);
    send(s, byte, 0);
    if (sa >= 0) send(s, sa, 0);
}

static void release(side *s)
{
    atn(s, 0);
    run(s, 60);
    s->d.c64_clk = 0;
    s->d.c64_data = 0;
    run(s, 100);
}

static int after_atn = 100;     /* cycles until the first byte; the KERNAL needs about 190 at least, BASIC far more */

static void listen(side *s, int sa)
{
    command(s, 0x28, sa);
    int st = s->st;
    atn(s, 0);
    run(s, after_atn);
    s->st = st;
}

static void unlisten(side *s) { int st = s->st; command(s, 0x3F, -1); release(s); s->st |= st; }

static void put(side *s, int sa, const uint8_t *b, size_t n)
{
    listen(s, sa);
    for (size_t i = 0; i < n; i++) send(s, b[i], i == n - 1);
    unlisten(s);
}

static void get(side *s, int sa, size_t max)
{
    command(s, 0x48, 0x60 | sa);
    s->d.c64_data = 1;                          /* turn around */
    atn(s, 0);
    s->d.c64_clk = 0;
    if (!wait_for(s, clk, 0, 100000)) s->st |= 2;
    for (size_t i = 0; i < max && !s->st; i++) {
        if (!wait_for(s, clk, 1, LONG)) { s->st |= 2; break; }
        s->d.c64_data = 0;
        if (!wait_for(s, clk, 0, 250)) {
            s->d.c64_data = 1;
            run(s, 65);
            s->d.c64_data = 0;
            s->st |= 64;
            if (!wait_for(s, clk, 0, 1000)) { s->st |= 2; break; }
        }
        int byte = 0;
        for (int k = 0; k < 8; k++) {
            if (!wait_for(s, clk, 1, 100000)) s->st |= 2;
            run(s, 12);
            byte |= dat(s) << k;
            if (!wait_for(s, clk, 0, 100000)) s->st |= 2;
        }
        s->d.c64_data = 1;
        s->out[s->n++] = (uint8_t)byte;
        if (s->n >= sizeof s->out) break;
        run(s, 100);
    }
    int st = s->st;
    command(s, 0x5F, -1);
    release(s);
    s->st |= st;
}

/* ---------- comparison ---------- */

static void show(const char *who, const side *s)
{
    printf("  %-8s st %d, %zu bytes, %.2f s:", who, s->st, s->n, s->took / 1e6);
    for (size_t i = 0; i < s->n && i < 200; i++) {
        int c = s->out[i];
        if (c >= 32 && c < 96) putchar(c); else printf("{%02X}", c);
    }
    putchar('\n');
}

static void result(const char *text)
{
    orders++;
    if (first) {
        char want[16] = "", got[16];
        S[1].out[S[1].n] = (uint8_t)S[1].st;
        snprintf(got, sizeof got, "%08X", (unsigned)c64_crc32(S[1].out, S[1].n + 1));
        if (writing) fprintf(sums, "%s\n", got);
        else if (fscanf(sums, "%15s", want) != 1 || strcmp(want, got)) {
            printf("%s: not the expected answer\n", text);
            show("ours", &S[1]);
            bad++;
        }
        return;
    }
    int same = S[0].st == S[1].st && S[0].n == S[1].n && !memcmp(S[0].out, S[1].out, S[0].n);
    if (random_test && second_drive) { orders--; return; }
    if (!same && bad++ < 40) {
        printf("%s\n", text);
        show("original", &S[0]);
        show("ours", &S[1]);
    } else if (verbose) {
        printf("%s\n", text);
        show("both", &S[1]);
    }
    if (times) printf("  %-40s %8.2f s %8.2f s\n", text, S[0].took / 1e6, S[1].took / 1e6);
}

/* Only what belongs to the directory and to files counts: old contents of other
 * blocks and the rests of last blocks go. */
static void clean(d64 *d)
{
    static uint8_t belongs[36][21];
    memset(belongs, 0, sizeof belongs);
    belongs[18][0] = 1;
    for (int t = 18, s = 1, n = 0; t && n < 40; n++) {
        uint8_t *b = d64_sector(d, t, s);
        if (!b) break;
        belongs[t][s] = 1;
        for (int e = 0; e < 8; e++) {
            uint8_t *f = b + 32 * e + 2;
            for (int side = 0; side < 2; side++) {
                int ft = f[side ? 19 : 1], fs = f[side ? 20 : 2];
                if (!(f[0] & 7)) continue;
                for (int k = 0; ft && k < 800; k++) {
                    uint8_t *x = d64_sector(d, ft, fs);
                    if (!x || ft > 35) break;
                    belongs[ft][fs] = 1;
                    if (!x[0]) memset(x + x[1] + 1, 0, (size_t)(255 - x[1]));
                    ft = x[0];
                    fs = x[1];
                }
            }
        }
        t = b[0];
        s = b[1];
    }
    for (int t = 1; t <= 35; t++)
        for (int s = 0; s < d64_sectors_in(t); s++) if (!belongs[t][s]) memset(d64_sector(d, t, s), 0, 256);
}

static void compare_disks(const char *text)
{
    static d64 c[2];
    for (int k = first; k < 2; k++) {
        if (!S[k].img.data) return;
        drive1541_flush(&S[k].d);
        d64_open(&c[k], S[k].img.data, S[k].img.size);
        clean(&c[k]);
    }
    if (first) {
        S[1].n = 4;
        uint32_t crc = c64_crc32(c[1].data, c[1].size);
        memcpy(S[1].out, &crc, 4);
        S[1].st = 0;
        result(text);
    } else {
        orders++;
        int blocks = 0;
        for (int t = 1; t <= 35; t++)
            for (int s = 0; s < d64_sectors_in(t); s++) {
                uint8_t *a = d64_sector(&c[0], t, s), *b = d64_sector(&c[1], t, s);
                int n = 0, at = -1;
                for (int i = 255; i >= 0; i--) if (a[i] != b[i]) { n++; at = i; }
                if (!n) continue;
                if (blocks++ < 6 && bad < 40)
                    printf("%s: block %d,%d: %d bytes differ, first %02X: original %02X %02X %02X %02X, ours %02X %02X %02X %02X\n",
                           text, t, s, n, at, a[at], a[(at + 1) & 255], a[(at + 2) & 255], a[(at + 3) & 255],
                           b[at], b[(at + 1) & 255], b[(at + 2) & 255], b[(at + 3) & 255]);
            }
        if (blocks) { bad++; printf("%s: %d blocks differ\n", text, blocks); }
    }
    for (int k = first; k < 2; k++) d64_free(&c[k]);
}

static void insert(int k, const char *name, const char *id)
{
    drive1541_insert(&S[k].d, NULL);
    d64_free(&S[k].img);
    if (name) {
        d64_format(&S[k].img, name, id);
        drive1541_insert(&S[k].d, &S[k].img);
    }
    run(&S[k], 700000);
}

static void switch_off_on(int k)
{
    int was = second_drive;
    memset(S[k].d.ram, 0, sizeof S[k].d.ram);
    drive1541_reset(&S[k].d);
    atn(&S[k], 0);
    run(&S[k], 2000000);
    second_drive = was;                         /* not from the test of the memory */
}

static void switch_on(int k)
{
    insert(k, NULL, NULL);
    switch_off_on(k);
}

static size_t unescape(const char *in, uint8_t *out)
{
    size_t n = 0;
    unsigned v;
    while (*in) {
        if (*in == '{' && sscanf(in, "{%2x}", &v) == 1) { out[n++] = (uint8_t)v; in += 4; }
        else out[n++] = (uint8_t)*in++;
    }
    return n;
}

static void order(const char *text)
{
    static uint8_t b[70000];
    char op = text[0], arg[300] = "";
    int sa = 15, a = 0, e = 0, used = 0;
    if (op == '!') {
        if (!strcmp(text, "!cmp")) { compare_disks(text); return; }
        for (int k = first; k < 2; k++) {
            if (sscanf(text, "!disk %255[^,],%2s", arg, (char *)b) == 2) insert(k, arg, (char *)b);
            else if (!strcmp(text, "!none")) insert(k, NULL, NULL);
            else if (sscanf(text, "!protect %d", &a) == 1) S[k].d.write_protect = (uint8_t)a;
            else if (sscanf(text, "!wait %d", &a) == 1) run(&S[k], a * 1000);
            else if (!strcmp(text, "!off")) {
                drive1541_insert(&S[k].d, NULL);
                switch_off_on(k);
                drive1541_insert(&S[k].d, &S[k].img);
                run(&S[k], 700000);
            }
            else if (sscanf(text, "!err %d %d %d", &a, &e, &used) == 3) {
                drive1541_flush(&S[k].d);
                d64 n = { 0 };
                size_t size = S[k].img.size;
                uint8_t *p = calloc(1, D64_SIZE_35_ERR);
                memcpy(p, S[k].img.data, size);
                if (size == D64_SIZE_35) memset(p + size, 1, 683);
                int at = 0;
                for (int t = 1; t < a; t++) at += d64_sectors_in(t);
                p[D64_SIZE_35 + at + e] = (uint8_t)used;
                d64_open(&n, p, D64_SIZE_35_ERR);
                free(p);
                drive1541_insert(&S[k].d, NULL);
                d64_free(&S[k].img);
                S[k].img = n;
                drive1541_insert(&S[k].d, &S[k].img);
                run(&S[k], 700000);
            }
        }
        return;
    }
    if (op != 's') {
        if (sscanf(text + 1, "%d%n", &sa, &used) != 1) return;
        text[1 + used] ? snprintf(arg, sizeof arg, "%s", text + 2 + used) : 0;
    }
    size_t n = unescape(arg, b);
    for (int k = first; k < 2; k++) {
        side *s = &S[k];
        s->n = 0;
        s->st = 0;
        uint64_t t0 = s->d.cycles;
        switch (op) {
        case 'o': if (n) put(s, 0xF0 | sa, b, n); break;
        case 'c': listen(s, 0xE0 | sa); unlisten(s); break;
        case 'w': put(s, 0x60 | sa, b, n); break;
        case 'W':
            n = (size_t)atoi(arg);
            for (size_t i = 0; i < n; i++) b[i] = (uint8_t)(i * 7 + (i >> 8) * 13 + n);
            put(s, 0x60 | sa, b, n);
            break;
        case 'r': get(s, sa, (size_t)atoi(arg)); break;
        case 'R': get(s, sa, sizeof s->out - 1); break;
        case 's': get(s, 15, 1000); break;
        }
        s->took = s->d.cycles - t0;
    }
    result(text);
}

/* ---------- random orders ---------- */

static int rnd(int n) { return rand() % n; }

static const char *a_name(void)
{
    static const char *const names[] = { "A", "B", "ALPHA", "ALPINE", "BETA", "GAMMA RAY", "SIXTEEN LETTERS!", "X1", "X2", "X3" };
    return names[rnd(10)];
}

/* Was the block of this U1 order read, and is it the same on both disks? After an
 * error the buffer has what was in it before, and in unused blocks and rests of last
 * blocks there may be something else; compare_disks() looks at all the others. */
static int same_block(const char *text)
{
    int t, s;
    if (memcmp(S[0].out, "00", 2) || sscanf(text, "w 15 U%*[^,],0,%d,%d", &t, &s) != 2) return 0;
    for (int k = 0; k < 2; k++) drive1541_flush(&S[k].d);
    const uint8_t *a = d64_sector(&S[0].img, t, s), *b = d64_sector(&S[1].img, t, s);
    return a && b && !memcmp(a, b, 256);
}

/* Off and on again. Before that, a file is written, because the original leaves a wrong list of the free blocks on the
 * disk for some time after a new relative file. */
static void off_and_on(void)
{
    order("o 3 LAST,S,W"); order("c 3"); order("o 15 S0:LAST"); order("s"); order("!off"); order("s");
}

static void random_orders(int seed, int n)
{
    char t[200];
    int open[4] = { 0 };
    srand((unsigned)seed);
    order("!disk RANDOM,RN");
    random_test = 1;
    second_drive = 0;
    for (int i = 0; i < n && !second_drive; i++) {
        int sa = 2 + rnd(2);
        switch (rnd(19)) {
        case 0: case 1: case 2:
            snprintf(t, sizeof t, "o %d %s%s,%c,W", sa, rnd(4) ? "" : "@0:", a_name(), "SPU"[rnd(3)]);
            order(t); order("s");
            snprintf(t, sizeof t, "W %d %d", sa, rnd(5) ? rnd(700) + 1 : rnd(4) * 254 + rnd(3) + 1);
            order(t);
            if (rnd(3)) { snprintf(t, sizeof t, "W %d %d", sa, rnd(300) + 1); order(t); }
            snprintf(t, sizeof t, "c %d", sa); order(t); break;
        case 3: snprintf(t, sizeof t, "o %d %s,%c,A", sa, a_name(), "SPU"[rnd(3)]); order(t); order("s");
            snprintf(t, sizeof t, "W %d %d", sa, rnd(300) + 1); order(t);
            snprintf(t, sizeof t, "c %d", sa); order(t); break;
        case 4: case 5: case 6: snprintf(t, sizeof t, rnd(2) ? "o %d %s" : "o %d %.1s*", sa, a_name()); order(t);
            snprintf(t, sizeof t, rnd(3) ? "R %d" : "r %d 50", sa); order(t);
            snprintf(t, sizeof t, "c %d", sa); order(t); break;
        case 7: snprintf(t, sizeof t, rnd(3) ? "o 15 S0:%s" : "o 15 S:%.1s*", a_name()); order(t); break;
        case 8: snprintf(t, sizeof t, "o 15 R0:%s=%s", a_name(), a_name()); order(t); break;
        case 9: snprintf(t, sizeof t, rnd(2) ? "o 15 C0:%s=0:%s" : "o 15 C:%s=%s,X1", a_name(), a_name()); order(t); break;
        case 10: order("o 0 $"); order("R 0"); order("c 0"); break;
        case 11: snprintf(t, sizeof t, "o 0 $0:%.1s*%s", a_name(), rnd(2) ? "" : "=S"); order(t); order("R 0"); order("c 0"); break;
        case 12: order(rnd(2) ? "o 15 V0" : "o 15 I"); break;
        case 13: snprintf(t, sizeof t, "o 1 %s", a_name()); order(t);
            snprintf(t, sizeof t, "W 1 %d", rnd(3000) + 3); order(t); order("c 1"); break;
        case 14: snprintf(t, sizeof t, "o 0 %s", a_name()); order(t); order("R 0"); order("c 0"); break;
        case 15: order("o 2 #"); snprintf(t, sizeof t, "w 15 U%s2,0,%d,%d", rnd(4) ? "1:" : "A:", 1 + rnd(36), rnd(18)); order(t);
            order("s"); int same = same_block(t);
            snprintf(t, sizeof t, "w 15 B-P:2,%d", rnd(256)); order(t);
            snprintf(t, sizeof t, "r 2 %d", 1 + rnd(100)); if (same) order(t);
            order("c 2"); break;
        /* Cases that need many buffers. The original has fewer of them after some errors, for example the copy of a
         * missing file, and also after some reading from one file while writing to another one. Later it mixes up the
         * open files then. So the drive is switched off before and after these cases.
         * 4 and 5 are only used here, each address for one file at a time. */
        case 16: off_and_on();
            snprintf(t, sizeof t, "o 4 %s", a_name()); order(t); order("s");
            snprintf(t, sizeof t, "r 4 %d", 1 + rnd(400)); order(t);
            switch (rnd(3)) {                   /* no "@" here: the original damages the disk then */
            case 0: snprintf(t, sizeof t, "o 15 S0:%s", a_name()); order(t); order("s"); break;
            case 1: snprintf(t, sizeof t, "o 5 %s", a_name()); order(t); snprintf(t, sizeof t, "r 5 %d", 1 + rnd(300)); order(t); break;
            case 2: snprintf(t, sizeof t, "o 5 %s,%c,W", a_name(), "SPU"[rnd(3)]); order(t); order("s");
                snprintf(t, sizeof t, "W 5 %d", 1 + rnd(600)); order(t); break;
            }
            snprintf(t, sizeof t, "r 4 %d", 1 + rnd(400)); order(t);
            order("c 5"); order("R 4"); order("c 4"); off_and_on(); break;
        case 17: case 18: {                     /* relative files, 32 or more bytes in a record */
            int which = rnd(2), len = which ? 64 : 32, top = which ? 40 : 90, write = rnd(3);
            off_and_on();
            snprintf(t, sizeof t, "o 4 REL%d,L,{%02X}", which, len); order(t); order("s");
            for (int k = 1 + rnd(4); k > 0; k--) {
                /* read only whole records, and not before CLOSE: the original has errors there */
                snprintf(t, sizeof t, "w 15 P{64}{%02X}{00}{%02X}", 1 + rnd(top), write ? 1 + rnd(len) : 1);
                order(t); order("s");
                order(t); order("s");   /* twice, like programs of the time: the original loses records otherwise */
                snprintf(t, sizeof t, write ? "W 4 %d" : "r 4 %d", 1 + rnd(rnd(3) ? len : len + 5)); order(t); order("s");
            }
            order("c 4"); off_and_on(); break;
        }
        }
        order("s");
        if (rnd(5) == 0 && !second_drive) order("!cmp");
    }
    if (!second_drive) order("!cmp");
    else printf("seed %d ends early: the original looks for a second drive\n", seed);
    random_test = 0;
    (void)open;
}

int main(int argc, char **argv)
{
    uint8_t rom[16384];
    int a = 1, random = 0;
    const char *file = NULL;
    for (; a < argc && argv[a][0] == '-'; a++) {
        if (argv[a][1] == 'v') verbose = 1;
        if (argv[a][1] == 't') times = 1;
        if (argv[a][1] == 'm' && a + 1 < argc) { file = argv[++a]; after_atn = 600; }   /* it lets go of DATA later there */
        if (argv[a][1] == 'r') { random = 1; a++; break; }
        if ((argv[a][1] == 'c' || argv[a][1] == 'w') && a + 1 < argc) {
            first = 1;
            writing = argv[a][1] == 'w';
            sums = fopen(argv[++a], writing ? "w" : "r");
            if (!sums) { perror(argv[a]); return 1; }
        }
    }
    if (!first && drive1541_find_rom("roms", rom)) { printf("no ROM of the 1541 in roms/\n"); return 2; }
    for (int k = first; k < 2; k++) {
        drive1541_init(&S[k].d);
        if (k) dos_make_rom(rom);
        if (k && file) {
            FILE *in = fopen(file, "rb");
            if (!in || fread(rom, 1, sizeof rom, in) != sizeof rom) { perror(file); return 1; }
            fclose(in);
        }
        drive1541_load_rom(&S[k].d, rom, sizeof rom);
        switch_on(k);
    }
    if (random) {
        int seeds = a < argc ? atoi(argv[a]) : 1, n = a + 1 < argc ? atoi(argv[a + 1]) : 40, from = a + 2 < argc ? atoi(argv[a + 2]) : 1;
        for (int s = from; s < from + seeds; s++) {
            int before = bad;
            random_orders(s, n);
            if (bad != before) printf("^ seed %d\n", s);
        }
    } else for (; a < argc; a++) {
        FILE *in = fopen(argv[a], "r");
        char line[300];
        if (!in) { perror(argv[a]); return 1; }
        for (int k = first; k < 2; k++) switch_on(k);
        while (fgets(line, sizeof line, in)) {
            line[strcspn(line, "\n")] = 0;
            if (line[0] && line[0] != '#') order(line);
        }
        fclose(in);
    }
    printf("dos: %d orders, %d %s\n", orders, bad, first ? "wrong" : "different");
    return bad != 0;
}
