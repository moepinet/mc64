/*
 * test_host.c – Oberflächen-Schicht c64host ohne Fenster: Takt über die
 * Samples, Tasten mit Mindestdauer, SHIFT-Regeln, Einfügen, .prg, RESTORE,
 * Bild und Ton. Braucht die ROMs in roms/ (sonst übersprungen).
 */
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"
#include "c64host.h"
#include "c64keys.h"
#include "d64.h"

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

/* Text einfügen und so lange laufen lassen, bis er getippt ist */
static void typed(const char *s)
{
    c64host_paste(h, s);
    run(strlen(s) * 0.065 + 1.0, NULL);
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

    /* Diskette: SAVE, LOAD, VERIFY, Verzeichnis, Fehler */
    typed("\r");
    check(c64host_new_disk(h, "test") == 0, "leere Diskette eingelegt");
    char dname[20];
    check(c64host_disk_name(h, dname, sizeof dname) == 1 && strcmp(dname, "TEST") == 0, "Diskname TEST");
    typed("new\n10 print \"vom laufwerk\"\nsave \"prog\",8\n");
    check(on_screen("SAVING PROG") && c64host_disk_event(h) == 1, "SAVE \"PROG\",8 schreibt aufs Abbild");
    size_t dlen = 0;
    uint8_t *img = c64host_take_dirty_disk(h, &dlen);
    check(img && dlen == D64_SIZE_35 && c64host_take_dirty_disk(h, &dlen) == NULL,
          "geändertes Abbild einmal abholen");
    typed("new\nload \"prog\",8\n");
    check(on_screen("SEARCHING FOR PROG") && on_screen("LOADING"), "LOAD: SEARCHING FOR, LOADING");
    typed("run\n");
    check(on_screen("\nVOM LAUFWERK"), "geladenes Programm läuft");
    typed("verify \"prog\",8\n");
    check(on_screen("VERIFYING") && on_screen("\nOK"), "VERIFY meldet OK");
    typed("load \"$\",8\n");
    typed("list\n");
    check(on_screen("\"TEST            \" 01 2A") && on_screen("\"PROG\"") && on_screen("663 BLOCKS FREE."),
          "LOAD \"$\",8 + LIST zeigt das Verzeichnis");
    typed("load \"fehlt\",8\n");
    check(on_screen("?FILE NOT FOUND"), "fehlende Datei: ?FILE NOT FOUND");

    /* Autostart von Diskette: LOAD"*",8,1 und RUN */
    d64 disk = { 0 };
    d64_format(&disk, "AUTO", "42");
    d64_save(&disk, (const uint8_t *)"START", 5, prg, sizeof prg);
    check(c64host_insert_disk(h, prg, sizeof prg, 1) == -1, "kein .d64: abgelehnt");
    check(c64host_insert_disk(h, disk.data, disk.size, 1) == 0, ".d64 eingelegt");
    d64_free(&disk);
    free(img);
    run(3.0, NULL);
    check(on_screen("LOAD\"*\",8,1") && on_screen("\nPRG OK"), "Autostart: LOAD\"*\",8,1 und RUN");

    c64host_eject_disk(h);
    check(c64host_disk_name(h, dname, sizeof dname) == 0, "Diskette ausgeworfen");
    typed("load \"x\",8\n");
    check(on_screen("?DEVICE NOT PRESENT"), "ohne Diskette: ?DEVICE NOT PRESENT");

    /* Joystick in Port 2 ($DC00). Wie am echten C64 stört ein gedrückter
     * Joystick 2 das Tippen; daher erst das Programm, dann der Joystick. */
    typed("new\n10 j=peek(56320) and 31:if j=31 goto 10\n20 print j\nrun\n");
    c64host_joystick(h, 2, C64_JOY_FIRE | C64_JOY_LEFT);
    run(0.5, NULL);
    c64host_joystick(h, 2, 0);
    run(0.2, NULL);
    check(on_screen("\n 11 "), "Joystick 2 Feuer + links: PEEK(56320) AND 31 = 11");
    typed("print peek(56320) and 31\n");
    check(on_screen("\n 31 "), "Joystick 2 los: 31");

    /* Spielstand */
    typed("a=42\n");
    size_t slen = 0;
    uint8_t *snap = c64host_snapshot_save(h, &slen);
    int no_rom = snap != NULL;
    for (size_t i = 0; no_rom && i < 8192; i++) no_rom = snap[16 + offsetof(c64, kernal) + i] == 0;
    for (size_t i = 0; no_rom && i < 8192; i++) no_rom = snap[16 + offsetof(c64, basic) + i] == 0;
    for (size_t i = 0; no_rom && i < 4096; i++) no_rom = snap[16 + offsetof(c64, chargen) + i] == 0;
    check(no_rom, "Spielstand enthält keine ROMs");
    typed("a=7:print \"vorher\"\n");
    check(c64host_snapshot_load(h, snap, slen - 1) == -1, "abgeschnittener Spielstand abgelehnt");
    check(c64host_snapshot_load(h, snap, slen) == 0, "Spielstand geladen");
    run(0.2, NULL);
    check(!on_screen("VORHER"), "Bildschirm wie beim Speichern");
    typed("print a\n");
    check(on_screen("\n 42 "), "Variable wie beim Speichern (A = 42)");
    free(snap);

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
