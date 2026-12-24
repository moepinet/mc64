/*
 * tapediff.c - the tape functions of our own KERNAL against the original one.
 *
 * Two C64 get the same orders, each has a datasette of its own. The text on the
 * screen, the memory, the end addresses and the bytes on the tapes have to be
 * the same afterwards; the times are shown.
 *
 *   tapediff [-v] [-k kernal.rom] script ...    -k: a KERNAL ROM file as ours
 *
 * Script, one order per line:
 *   type TEXT       type it, \n = RETURN, \c = CLR; play, record, stop: key of the datasette
 *   ready [S]       until READY. (S seconds)    rewind               the tapes
 *   wait S          seconds                     until TEXT           until it is on the screen
 *   press KEY MS    hold a key: STOP, C=, SPACE poke A B ...         into the RAM
 *   screen          compare the text            mem A E              compare the memory
 *   tape            compare the bytes on tape   swap                 the machines swap their tapes
 *   new             empty tapes                 reset                both C64
 *   load FILE       a TAP file for both         damage P N           N pulses with a wrong length from pulse P on
 *   copy            both get the tape of ours, at its start
 *   speed P J       the tape runs with P percent of its speed, each pulse up to J * 8 cycles off
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"
#include "c64keys.h"
#include "datasette.h"

typedef struct { c64 m; datasette tape; char text[25 * 41 + 1]; double took; } side;

static side S[2];
static int verbose, bad, orders;
static const char *names[2] = { "original", "ours" };

static void run(side *s, double seconds) { c64_run(&s->m, (uint64_t)(seconds * c64_hz(&s->m))); }

static void look(side *s)
{
    char *p = s->text;
    int base = s->m.ram[0x0288] << 8;
    for (int y = 0; y < 25; y++) {
        char *end = p;
        for (int x = 0; x < 40; x++) {
            int c = s->m.ram[base + y * 40 + x] & 0x7F;
            *p++ = (char)(c < 32 ? c + 64 : c < 64 ? c : '.');
            if (p[-1] != ' ') end = p;
        }
        p = end;
        *p++ = '\n';
    }
    while (p > s->text && p[-1] == '\n') p--;
    *p = 0;
}

static void type(side *s, const char *t)
{
    for (; *t; t++) {
        for (int n = 0; s->m.ram[0xC6]; n++) {
            if (n > 50000) return;              /* ten seconds: it does not listen */
            c64_run(&s->m, 200);
        }
        int c = *t;
        if (c == '\\' && t[1] == 'n') { c = 13; t++; }
        if (c == '\\' && t[1] == 'c') { c = 147; t++; }
        s->m.ram[0x0277] = (uint8_t)c;
        s->m.ram[0xC6] = 1;
    }
    for (int n = 0; s->m.ram[0xC6] && n < 50000; n++) c64_run(&s->m, 200);
}

/* the cursor blinks and waits for a line; for input of a program, too */
static int is_ready(const side *s) { return s->m.ram[0xCC] == 0 && s->m.ram[0xC6] == 0; }

static int until(side *s, const char *text, double seconds)
{
    uint64_t begin = s->m.cycle, end = begin + (uint64_t)(seconds * c64_hz(&s->m));
    int there = 0;
    if (!text) run(s, 0.1);
    while (!there && s->m.cycle < end) {
        run(s, 0.02);
        if (text) { look(s); there = strstr(s->text, text) != NULL; }
        else there = is_ready(s);
    }
    s->took = (double)(s->m.cycle - begin) / c64_hz(&s->m);
    return there;
}

/* ---------- What is on a tape ---------- */

/* short, medium, long; bytes between marks (long, medium); a leader is a number of short ones */
static size_t decode(datasette *t, char *out, size_t max)
{
    size_t n, w = 0;
    const uint8_t *d = datasette_file(t, &n);
    static char s[4000000];
    size_t count = 0;
    for (size_t i = 20; i < n; i++) {
        unsigned p = d[i] * 8u;
        if (!d[i]) { p = d[i + 1] | d[i + 2] << 8 | d[i + 3] << 16; i += 3; }
        s[count++] = p < 456 ? 'S' : p < 612 ? 'M' : p < 1000 ? 'L' : '-';
    }
    s[count] = 0;
    for (size_t i = 0; i < count && w + 100 < max;) {
        size_t lead = strspn(s + i, "S");
        if (lead > 1) { w += (size_t)sprintf(out + w, "\n%zu short", lead); i += lead; continue; }
        if (s[i] == 'L' && s[i + 1] == 'M' && i + 20 <= count) {
            int b = 0, odd = 0, fine = 1;
            for (int k = 0; k < 9; k++) {
                int one = s[i + 2 + 2 * (size_t)k] == 'M' && s[i + 3 + 2 * (size_t)k] == 'S';
                if (!one && (s[i + 2 + 2 * (size_t)k] != 'S' || s[i + 3 + 2 * (size_t)k] != 'M')) fine = 0;
                odd ^= one;
                if (k < 8) b |= one << k;
            }
            w += (size_t)sprintf(out + w, fine && odd ? " %02X" : " %02X?", b);
            i += 20;
        } else if (s[i] == 'L' && s[i + 1] == 'S') { w += (size_t)sprintf(out + w, " end"); i += 2; }
        else { w += (size_t)sprintf(out + w, " %c", s[i]); i++; }
    }
    out[w] = 0;
    return w;
}

static void differ(const char *what)
{
    bad++;
    printf("DIFFERENT: %s\n", what);
}

static void compare_screens(void)
{
    look(&S[0]);
    look(&S[1]);
    if (!strcmp(S[0].text, S[1].text)) { if (verbose) printf("%s\n", S[0].text); return; }
    differ("screen");
    /* the first lines that differ */
    const char *t[2] = { S[0].text, S[1].text };
    int k = 0;
    while (t[0][k] == t[1][k]) k++;
    while (k && t[0][k - 1] != '\n') k--;
    for (int i = 0; i < 2; i++) printf("--- %s\n%.200s\n", names[i], t[i] + k);
}

static void compare_tapes(void)
{
    static char t[2][4000000];
    for (int i = 0; i < 2; i++) decode(&S[i].tape, t[i], sizeof t[i]);
    size_t k = 0;
    while (t[0][k] && t[0][k] == t[1][k]) k++;
    if (!t[0][k] && !t[1][k]) { if (verbose) printf("  %.1500s\n", t[0]); return; }
    differ("tape");
    for (int i = 0; i < 2; i++) printf("--- %s from %zu: %.300s\n", names[i], k, t[i] + (k > 60 ? k - 60 : 0));
}

static void compare_memory(int a, int e)
{
    int n = 0, first = 0;
    for (int i = a; i < e; i++) if (S[0].m.ram[i] != S[1].m.ram[i] && !n++) first = i;
    if (!n) return;
    differ("memory");
    printf("%d bytes, first %04X:", n, first);
    for (int s = 0; s < 2; s++) { printf(" %s", names[s]); for (int i = first; i < first + 8; i++) printf(" %02X", S[s].m.ram[i]); }
    puts("");
}

static void damage(datasette *t, size_t at, int n)
{
    size_t len;
    uint8_t *d = (uint8_t *)datasette_file(t, &len);
    for (size_t i = 20; i < len; i++) {
        if (at) at--; else if (n-- > 0 && d[i]) d[i] = d[i] < 57 || d[i] > 76 ? 66 : 48; else if (n <= 0) return;
        if (!d[i]) i += 3;
    }
}

static int key_of(const char *k)
{
    return !strcmp(k, "STOP") ? C64K_RUNSTOP : !strcmp(k, "C=") ? C64K_CBM : C64K_SPACE;
}

static void reset(side *s)
{
    c64_reset(&s->m);
    c64_run(&s->m, 3000000);
    memset(s->m.ram + 0x0400 + 40, ' ', 3 * 40);    /* the start messages differ */
}

/* both tapes get the same irregularities */
static void change_speed(datasette *t, int percent, int jitter)
{
    size_t n;
    uint8_t *d = (uint8_t *)datasette_file(t, &n);
    uint32_t x = 1;
    for (size_t i = 20; i < n; i++) {
        if (!d[i]) { i += 3; continue; }
        x = x * 1103515245u + 12345;
        int v = d[i] * 100 / percent + (jitter ? (int)(x >> 16) % (2 * jitter + 1) - jitter : 0);
        d[i] = (uint8_t)(v < 1 ? 1 : v > 255 ? 255 : v);
    }
}

/* what one of the two has to do; they work at the same time */
typedef struct { side *s; const char *l, *arg; int there; } job;

static void *carry_out(void *p)
{
    job *j = p;
    side *s = j->s;
    const char *l = j->l, *arg = j->arg;
    int there = 1;
    if (!strcmp(l, "type")) type(s, arg);
    else if (!strcmp(l, "ready")) there = until(s, NULL, *arg ? atof(arg) : 60);
    else if (!strcmp(l, "until")) there = until(s, arg, 100);
    else if (!strcmp(l, "wait")) run(s, atof(arg));
    else if (!strcmp(l, "play")) datasette_button(&s->tape, TAPE_PLAY);
    else if (!strcmp(l, "record")) datasette_button(&s->tape, TAPE_RECORD);
    else if (!strcmp(l, "stop")) datasette_button(&s->tape, TAPE_STOP);
    else if (!strcmp(l, "rewind")) datasette_rewind(&s->tape);
    else if (!strcmp(l, "new")) datasette_insert(&s->tape, NULL, 0);
    else if (!strcmp(l, "reset")) reset(s);
    else if (!strcmp(l, "speed")) { char *e; int p = (int)strtol(arg, &e, 10); change_speed(&s->tape, p, atoi(e)); }
    else if (!strcmp(l, "damage")) { char *e; size_t at = strtoul(arg, &e, 10); damage(&s->tape, at, atoi(e)); }
    else if (!strcmp(l, "press")) {
        int k = key_of(strtok(strdup(arg), " "));
        c64_key(&s->m, k, 1);
        run(s, atof(strrchr(arg, ' ')) / 1000);
        c64_key(&s->m, k, 0);
    } else if (!strcmp(l, "poke")) {
        char *e;
        int a = (int)strtol(arg, &e, 16);
        for (char *f = e; ; e = f) { long v = strtol(e, &f, 16); if (f == e) break; s->m.ram[a++] = (uint8_t)v; }
    } else if (!strcmp(l, "load")) {
        uint8_t *b = malloc(4000000);
        FILE *f = fopen(arg, "rb");
        size_t n = f ? fread(b, 1, 4000000, f) : 0;
        if (f) fclose(f);
        if (datasette_insert(&s->tape, b, n)) { printf("%s: no TAP file\n", arg); exit(2); }
    } else { printf("unknown order %s\n", l); exit(2); }
    j->there = there;
    return NULL;
}

static void order(char *l)
{
    char *arg = strchr(l, ' ');
    if (arg) *arg++ = 0; else arg = l + strlen(l);
    orders++;
    if (verbose) printf("%s %s\n", l, arg);
    if (!strcmp(l, "screen")) { compare_screens(); return; }
    if (!strcmp(l, "tape")) { compare_tapes(); return; }
    if (!strcmp(l, "mem")) {
        int a = (int)strtol(arg, &arg, 16);
        compare_memory(a, (int)strtol(arg, NULL, 16));
        return;
    }
    if (!strcmp(l, "swap")) {
        datasette t = S[0].tape;
        S[0].tape = S[1].tape;
        S[1].tape = t;
        return;
    }
    if (!strcmp(l, "copy")) {
        size_t n;
        const uint8_t *f = datasette_file(&S[1].tape, &n);
        uint8_t *b = malloc(n);
        memcpy(b, f, n);
        for (int i = 0; i < 2; i++) datasette_insert(&S[i].tape, b, n);
        free(b);
        return;
    }
    job jobs[2];
    pthread_t t[2];
    for (int i = 0; i < 2; i++) {
        jobs[i] = (job){ &S[i], l, arg, 0 };
        pthread_create(&t[i], NULL, carry_out, &jobs[i]);
    }
    for (int i = 0; i < 2; i++) {
        pthread_join(t[i], NULL);
        if (jobs[i].there) continue;
        look(&S[i]);
        bad++;
        printf("%s: not there after \"%s %s\"\n%s\n", names[i], l, arg, S[i].text);
    }
    if (!strcmp(l, "ready") || !strcmp(l, "until")) {
        if (verbose) printf("  %.2f s, %.2f s\n", S[0].took, S[1].took);
        if (*l == 'u') for (int i = 0; i < 2; i++) run(&S[i], 0.05);     /* not in the middle of a line */
        compare_screens();
        for (int i = 0; i < 2; i++) S[i].tape.moved = 0;
    }
}

int main(int argc, char **argv)
{
    char err[300], info[800];
    const char *file = NULL;
    int a = 1;
    for (; a < argc && argv[a][0] == '-'; a++) {
        if (argv[a][1] == 'v') verbose = 1;
        if (argv[a][1] == 'k' && a + 1 < argc) file = argv[++a];
    }
    for (int i = 0; i < 2; i++) {
        c64_init(&S[i].m);
        if (c64_load_roms(&S[i].m, "roms", err, sizeof err, info, sizeof info)) { printf("%s\n", err); return 2; }
    }
    if (file) {
        FILE *f = fopen(file, "rb");
        if (!f || fread(S[1].m.kernal, 1, 8192, f) != 8192) { perror(file); return 2; }
        fclose(f);
    } else {                                    /* our KERNAL with the original BASIC */
        static c64 b;
        c64_init(&b);
        c64_load_builtin_roms(&b);
        memcpy(S[1].m.kernal, b.kernal, 8192);
    }
    for (int i = 0; i < 2; i++) {
        datasette_insert(&S[i].tape, NULL, 0);
        S[i].m.tape = &S[i].tape;
    }
    for (; a < argc; a++) {
        FILE *f = fopen(argv[a], "r");
        char l[500];
        if (!f) { perror(argv[a]); return 2; }
        for (int i = 0; i < 2; i++) { reset(&S[i]); datasette_insert(&S[i].tape, NULL, 0); }
        while (fgets(l, sizeof l, f)) {
            l[strcspn(l, "\n")] = 0;
            if (*l && *l != '#') order(l);
        }
        fclose(f);
    }
    printf("tape: %d orders, %d different\n", orders, bad);
    return bad != 0;
}
