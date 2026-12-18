/*
 * test_host.c – Oberflächen-Schicht c64host ohne Fenster: Takt über die
 * Samples, Tasten mit Mindestdauer, SHIFT-Regeln, Einfügen, .prg, RESTORE,
 * Bild und Ton. Braucht die ROMs in roms/ (sonst übersprungen).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "c64.h"
#include "c64host.h"
#include "c64keys.h"

static int errors;
static c64host *h;
static char screen[25 * 41 + 1];

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FEHLER");
    if (!ok) {
        errors++;
        c64host_screen_text(h, screen, sizeof screen);
        fputs(screen, stdout);
    }
}

/* Sekunden emulieren, Ton in buf (falls angegeben) */
static void run(double seconds, float *buf)
{
    int n = (int)(seconds * C64_SAMPLE_RATE);
    static float tmp[1024];
    while (n > 0) {
        int k = n < 1024 ? n : 1024;
        c64host_render(h, buf ? buf : tmp, k);
        if (buf) buf += k;
        n -= k;
    }
}

static int on_screen(const char *s)
{
    c64host_screen_text(h, screen, sizeof screen);
    return strstr(screen, s) != NULL;
}

/* Taste mit Kennung id drücken und sofort loslassen (beides in der
 * Warteschlange, bevor die Emulation weiterläuft) */
static void tap(int id, int key)
{
    c64host_key(h, id, key, 1);
    c64host_key(h, id, key, 0);
}

/* wie die Fenster-Oberfläche: Zeichen -> Taste mit SHIFT-Regel */
static int key_for(char ch)
{
    int k = c64_ascii_key((unsigned char)ch);
    if ((ch >= 'a' && ch <= 'z') || ch == ' ' || ch == '\r') return k;
    return (k & C64_SHIFTED) ? k : k | C64HOST_NOSHIFT;
}

static void type_fast(const char *s)
{
    for (; *s; s++) tap(100 + *s, key_for(*s));
}

int main(void)
{
    h = c64host_create();
    char err[512];
    if (c64host_load_roms(h, "roms", err, sizeof err) != 0) {
        printf("ROMs fehlen (%s): Test übersprungen\n", err);
        c64host_destroy(h);
        return 0;
    }

    /* Start bis READY. über den Ton-Takt */
    int tenths = 0;
    while (!c64host_ready(h) && tenths < 100) { run(0.1, NULL); tenths++; }
    check(c64host_ready(h), "READY. nach dem Start");
    uint64_t f0 = c64host_frames(h);
    run(1.0, NULL);
    uint64_t df = c64host_frames(h) - f0;
    char what[80];
    snprintf(what, sizeof what, "1 s Ton = 50 Bilder (%llu)", (unsigned long long)df);
    check(df >= 49 && df <= 51, what);

    /* Bild: Rand hellblau (14), Hintergrund blau (6) */
    uint64_t seq = 0;
    const uint8_t *px = c64host_frame(h, &seq);
    check(seq > 0 && memcmp(px, vic_palette[14], 3) == 0, "Bild: Rand hellblau");
    const uint8_t *bg = px + ((35 + 100) * C64HOST_W + 32 + 300) * 4;
    check(memcmp(bg, vic_palette[6], 3) == 0, "Bild: Hintergrund blau");
    uint64_t seq2 = 0;
    run(0.1, NULL);
    c64host_frame(h, &seq2);
    check(seq2 >= seq + 4, "Bild: neue Bilder kommen nach");

    /* alle Tasten auf einmal in die Warteschlange, mit doppelter 1 */
    type_fast("print 11*11\r");
    run(1.5, NULL);
    check(on_screen(" 121"), "schnelles Tippen, doppelte Taste (11*11 = 121)");

    /* SHIFT gehalten, "/" unterdrückt SHIFT (deutsche Tastatur) */
    type_fast("print 8");
    c64host_shift(h, 1);
    tap(200, C64K_SLASH | C64HOST_NOSHIFT);
    c64host_shift(h, 0);
    type_fast("2\r");
    run(1.5, NULL);
    check(on_screen(" 4 "), "SHIFT + / ergibt / (8/2 = 4)");

    /* erzwungenes SHIFT: Anführungszeichen */
    type_fast("print \"ok\"\r");
    run(1.5, NULL);
    check(on_screen("\nOK "), "\" mit erzwungenem SHIFT");

    /* SHIFT des Rechners bei Buchstaben: in Großschrift ein Grafikzeichen */
    type_fast("print \"");
    c64host_shift(h, 1);
    tap(201, C64K_A);
    c64host_shift(h, 0);
    type_fast("\"\r");
    run(1.5, NULL);
    check(on_screen("\n~ "), "SHIFT + A ergibt Grafikzeichen");

    /* Einfügen */
    check(c64host_paste(h, "print 6*7\r\n") == 10, "Einfügen nimmt 10 Tasten an");
    run(1.5, NULL);
    check(on_screen(" 42 "), "Einfügen tippt (6*7 = 42)");

    /* RUN/STOP über eine Taste */
    c64host_paste(h, "10 goto 10\nrun\n");
    run(1.5, NULL);
    tap(300, C64K_RUNSTOP);
    run(0.5, NULL);
    check(on_screen("BREAK IN 10"), "RUN/STOP hält das Programm an");

    /* RUN/STOP + RESTORE: Warmstart, Bildschirm leer */
    c64host_paste(h, "run\n");
    run(1.0, NULL);
    c64host_key(h, 301, C64K_RUNSTOP, 1);
    run(0.1, NULL);
    c64host_restore(h, 1);
    c64host_restore(h, 0);
    run(0.1, NULL);
    c64host_key(h, 301, C64K_RUNSTOP, 0);
    run(0.5, NULL);
    check(on_screen("READY.") && !on_screen("BREAK"), "RUN/STOP + RESTORE: Warmstart");

    /* .prg mit RUN: 10 PRINT "PRG OK" */
    static const uint8_t prg[] = {
        0x01, 0x08, 0x10, 0x08, 0x0A, 0x00, 0x99, 0x20, 0x22,
        'P', 'R', 'G', ' ', 'O', 'K', 0x22, 0x00, 0x00, 0x00
    };
    check(c64host_load_prg(h, prg, 2, 1) == -1, ".prg zu kurz abgelehnt");
    check(c64host_load_prg(h, prg, sizeof prg, 1) == 0, ".prg angenommen");
    run(1.5, NULL);
    check(on_screen("\nPRG OK"), ".prg geladen und gestartet");

    /* Ton: Rechteck 440 Hz aus BASIC */
    c64host_paste(h, "s=54272:poke s+24,15:poke s+5,0:poke s+6,240\n"
                     "poke s+1,29:poke s,69:poke s+3,8:poke s+4,65\n");
    run(7.0, NULL);             /* 91 Tasten à 60 ms */
    static float snd[C64_SAMPLE_RATE / 2];
    run(0.5, snd);
    double sum = 0;
    int cross = 0;
    for (int i = 0; i < C64_SAMPLE_RATE / 2; i++) {
        sum += snd[i] * snd[i];
        if (i > 0 && (snd[i - 1] < 0) != (snd[i] < 0)) cross++;
    }
    double rms = sqrt(sum / (C64_SAMPLE_RATE / 2));
    snprintf(what, sizeof what, "Ton: RMS %.3f, %d Hz", rms, cross);
    check(rms > 0.05 && cross >= 420 && cross <= 460, what);

    /* Fokusverlust: alle Tasten los */
    c64host_key(h, 400, C64K_A, 1);
    c64host_shift(h, 1);
    run(0.1, NULL);
    c64host_release_all(h);
    run(0.1, NULL);
    type_fast("\rprint 5+4\r");
    run(1.5, NULL);
    check(on_screen("\n 9 "), "nach Fokusverlust hängt keine Taste");

    /* Reset */
    c64host_reset(h);
    run(0.1, NULL);
    check(!c64host_ready(h), "Reset löscht den Schirm");
    tenths = 0;
    while (!c64host_ready(h) && tenths < 100) { run(0.1, NULL); tenths++; }
    check(c64host_ready(h) && on_screen("BYTES FREE"), "nach Reset wieder READY.");

    c64host_destroy(h);
    printf("%d Fehler\n", errors);
    return errors != 0;
}
