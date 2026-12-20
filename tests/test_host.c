/*
 * test_host.c – host layer c64host without a window: clock via the
 * samples, keys with minimum duration, SHIFT rules, paste, .prg, RESTORE,
 * picture and sound. Needs the ROMs in roms/ (otherwise skipped).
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

/* Emulate seconds, sound into buf (if given) */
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

/* Press the key with id and release it right away (both in the queue
 * before the emulation continues) */
static void tap(int id, int key)
{
    c64host_key(h, id, key, 1);
    c64host_key(h, id, key, 0);
}

/* like the window host layer: character -> key with SHIFT rule */
static int key_for(char ch)
{
    int k = c64_ascii_key((unsigned char)ch);
    if ((ch >= 'a' && ch <= 'z') || ch == ' ' || ch == '\r') return k;
    return (k & C64_SHIFTED) ? k : k | C64HOST_NOSHIFT;
}

/* Paste text and run until it has been typed */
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

    /* ROM kind by content */
    {
        static const struct { const char *file; int kind; } roms[] = {
            { "roms/basic.rom", C64_ROM_BASIC }, { "roms/kernal.rom", C64_ROM_KERNAL },
            { "roms/chargen.rom", C64_ROM_CHARGEN }, { "roms/basic-kernal-16k.bin", C64_ROM_BASIC_KERNAL },
        };
        int ok = 1, tested = 0;
        static uint8_t buf[16385];
        for (size_t i = 0; i < sizeof roms / sizeof roms[0]; i++) {
            FILE *f = fopen(roms[i].file, "rb");
            if (!f) continue;
            size_t n = fread(buf, 1, sizeof buf, f);
            fclose(f);
            ok &= c64_rom_kind(buf, n) == roms[i].kind;
            tested++;
        }
        ok &= c64_rom_kind(buf, 100) == C64_ROM_UNKNOWN;
        check(ok && tested >= 3, "ROM-Art nach Inhalt erkannt");
    }

    /* Start up to READY. via the audio clock */
    int tenths = 0;
    while (!c64host_ready(h) && tenths < 100) { run(0.1, NULL); tenths++; }
    check(c64host_ready(h), "READY. nach dem Start");
    uint64_t f0 = c64host_frames(h);
    run(1.0, NULL);
    uint64_t df = c64host_frames(h) - f0;
    char what[80];
    snprintf(what, sizeof what, "1 s Ton = 50 Bilder (%llu)", (unsigned long long)df);
    check(df >= 49 && df <= 51, what);

    /* Frame: border light blue (14), background blue (6) */
    uint64_t seq = 0;
    const uint8_t *px = c64host_frame(h, &seq);
    check(seq > 0 && memcmp(px, vic_palette[14], 3) == 0, "Bild: Rand hellblau");
    const uint8_t *bg = px + ((35 + 100) * C64HOST_W + 32 + 300) * 4;
    check(memcmp(bg, vic_palette[6], 3) == 0, "Bild: Hintergrund blau");
    uint64_t seq2 = 0;
    run(0.1, NULL);
    c64host_frame(h, &seq2);
    check(seq2 >= seq + 4, "Bild: neue Bilder kommen nach");

    /* all keys at once into the queue, with a doubled 1 */
    type_fast("print 11*11\r");
    run(1.5, NULL);
    check(on_screen(" 121"), "schnelles Tippen, doppelte Taste (11*11 = 121)");

    /* SHIFT held, "/" suppresses SHIFT (German keyboard) */
    type_fast("print 8");
    c64host_shift(h, 1);
    tap(200, C64K_SLASH | C64HOST_NOSHIFT);
    c64host_shift(h, 0);
    type_fast("2\r");
    run(1.5, NULL);
    check(on_screen(" 4 "), "SHIFT + / ergibt / (8/2 = 4)");

    /* forced SHIFT: quotation marks */
    type_fast("print \"ok\"\r");
    run(1.5, NULL);
    check(on_screen("\nOK "), "\" mit erzwungenem SHIFT");

    /* an unshifted key released and a shifted one pressed in the same instant:
     * SHIFT needs a frame of its own, or a keyboard scan running then reads
     * "2" instead of '"' (pasting has a gap between keys and is not affected) */
    type_fast("print \"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"\r");
    run(4.0, NULL);
    check(on_screen("\nPRINT \"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\""),
          "16-mal A und \" getippt: SHIFT kommt immer an");
    typed("print \"a\"b\"c\"d\"e\"f\"g\"h\"i\"j\"k\"l\"m\"n\"o\"p\"\n");
    check(on_screen("\nPRINT \"A\"B\"C\"D\"E\"F\"G\"H\"I\"J\"K\"L\"M\"N\"O\"P\""),
          "16-mal Buchstabe und \" eingefügt: SHIFT kommt immer an");

    /* the computer's SHIFT with letters: a graphics character in uppercase mode */
    type_fast("print \"");
    c64host_shift(h, 1);
    tap(201, C64K_A);
    c64host_shift(h, 0);
    type_fast("\"\r");
    run(1.5, NULL);
    check(on_screen("\n~ "), "SHIFT + A ergibt Grafikzeichen");

    /* Paste */
    check(c64host_paste(h, "print 6*7\r\n") == 10, "Einfügen nimmt 10 Tasten an");
    run(1.5, NULL);
    check(on_screen(" 42 "), "Einfügen tippt (6*7 = 42)");

    /* RUN/STOP via a key */
    c64host_paste(h, "10 goto 10\nrun\n");
    run(1.5, NULL);
    tap(300, C64K_RUNSTOP);
    run(0.5, NULL);
    check(on_screen("BREAK IN 10"), "RUN/STOP hält das Programm an");

    /* RUN/STOP + RESTORE: warm start, screen empty */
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

    /* .prg with RUN: 10 PRINT "PRG OK" */
    static const uint8_t prg[] = {
        0x01, 0x08, 0x10, 0x08, 0x0A, 0x00, 0x99, 0x20, 0x22,
        'P', 'R', 'G', ' ', 'O', 'K', 0x22, 0x00, 0x00, 0x00
    };
    check(c64host_load_prg(h, prg, 2, 1) == -1, ".prg zu kurz abgelehnt");
    check(c64host_load_prg(h, prg, sizeof prg, 1) == 0, ".prg angenommen");
    run(1.5, NULL);
    check(on_screen("\nPRG OK"), ".prg geladen und gestartet");

    /* Sound: 440 Hz square wave from BASIC */
    c64host_paste(h, "s=54272:poke s+24,15:poke s+5,0:poke s+6,240\n"
                     "poke s+1,29:poke s,69:poke s+3,8:poke s+4,65\n");
    run(7.0, NULL);             /* 91 keys at 60 ms each */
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

    /* Focus loss: all keys released */
    c64host_key(h, 400, C64K_A, 1);
    c64host_shift(h, 1);
    run(0.1, NULL);
    c64host_release_all(h);
    run(0.1, NULL);
    type_fast("\rprint 5+4\r");
    run(1.5, NULL);
    check(on_screen("\n 9 "), "nach Fokusverlust hängt keine Taste");

    /* Disk: SAVE, LOAD, VERIFY, directory, errors */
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

    /* Autostart from disk: LOAD"*",8,1 and RUN */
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

    /* Joystick in port 2 ($DC00). As on a real C64, a pressed joystick 2
     * disturbs typing; so first the program, then the joystick. */
    typed("new\n10 j=peek(56320) and 31:if j=31 goto 10\n20 print j\nrun\n");
    c64host_joystick(h, 2, C64_JOY_FIRE | C64_JOY_LEFT);
    run(0.5, NULL);
    c64host_joystick(h, 2, 0);
    run(0.2, NULL);
    check(on_screen("\n 11 "), "Joystick 2 Feuer + links: PEEK(56320) AND 31 = 11");
    typed("print peek(56320) and 31\n");
    check(on_screen("\n 31 "), "Joystick 2 los: 31");

    /* Snapshot */
    typed("a=42\n");
    size_t slen = 0;
    uint8_t *snap = c64host_snapshot_save(h, &slen);
    int no_rom = snap != NULL;
    for (size_t i = 0; no_rom && i < 8192; i++) no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, kernal) + i] == 0;
    for (size_t i = 0; no_rom && i < 8192; i++) no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, basic) + i] == 0;
    for (size_t i = 0; no_rom && i < 4096; i++) no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, chargen) + i] == 0;
    check(no_rom, "Spielstand enthält keine ROMs");
    typed("a=7:print \"vorher\"\n");
    check(c64host_snapshot_load(h, snap, slen - 1) == -1, "abgeschnittener Spielstand abgelehnt");
    check(c64host_snapshot_load(h, snap, slen) == 0, "Spielstand geladen");
    run(0.2, NULL);
    check(!on_screen("VORHER"), "Bildschirm wie beim Speichern");
    typed("print a\n");
    check(on_screen("\n 42 "), "Variable wie beim Speichern (A = 42)");

    /* snapshot details and checks before loading */
    {
        c64_snapinfo info;
        int flags = c64host_snapshot_check(h, snap, slen, &info);
        check(flags == 0 && info.version == 2 && info.compatible && info.time > 0 &&
              info.rom_crc[1] != 0 && !info.has_disk, "Spielstand: Kopf mit Angaben, passt ohne Warnung");

        /* version 1 (16-byte header) still loads if the size fits */
        size_t v1len = 16 + (slen - C64_SNAPSHOT_HEADER);
        uint8_t *v1 = malloc(v1len);
        memcpy(v1, snap, 12);
        v1[12] = 1; v1[13] = v1[14] = v1[15] = 0;
        memcpy(v1 + 16, snap + C64_SNAPSHOT_HEADER, slen - C64_SNAPSHOT_HEADER);
        check(c64host_snapshot_check(h, v1, v1len, NULL) == 0 && c64host_snapshot_load(h, v1, v1len) == 0,
              "Spielstand im alten Format 1 lädt");
        free(v1);

        uint8_t *bad = malloc(slen);
        memcpy(bad, snap, slen);
        bad[16] ^= 1;                                   /* other layout */
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_INCOMPATIBLE &&
              c64host_snapshot_load(h, bad, slen) == -1, "anderer Aufbau: unpassend, wird nicht geladen");
        memcpy(bad, snap, slen);
        bad[24] ^= 1;                                   /* other KERNAL CRC */
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_OTHER_ROMS, "andere ROMs: Warnung");
        memcpy(bad, snap, slen);
        bad[32] = SID_8580;
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_OTHER_SID, "anderer SID-Chip: Hinweis");
        check(c64host_snapshot_check(h, (const uint8_t *)"PSID", 4, NULL) == C64SNAP_NOT_SNAPSHOT,
              "kein Spielstand erkannt");
        free(bad);

        /* with a disk: missing or another disk gives a warning */
        c64host_new_disk(h, "spieldisk");
        uint8_t *dsnap = c64host_snapshot_save(h, &slen);
        c64host_snapshot_check(h, dsnap, slen, &info);
        int same = c64host_snapshot_check(h, dsnap, slen, NULL) == 0;
        c64host_eject_disk(h);
        int missing = c64host_snapshot_check(h, dsnap, slen, NULL) == C64SNAP_DISK_MISSING;
        c64host_new_disk(h, "andere");
        int other = c64host_snapshot_check(h, dsnap, slen, NULL) == C64SNAP_DISK_MISSING;
        c64host_eject_disk(h);
        check(info.has_disk && strcmp(info.disk_name, "SPIELDISK") == 0 && strcmp(info.disk_id, "01") == 0 &&
              same && missing && other, "Diskette des Spielstands: fehlt oder andere gibt Warnung");
        free(dsnap);
    }

    /* Changing the structs makes old snapshots unloadable. If this check fails
     * after such a change, that is intended: enter the new value here and say
     * in the commit that older snapshots no longer load. */
    {
        const uint32_t expected = 0x599a928au;
        char what[160];
        snprintf(what, sizeof what, "Spielstand-Aufbau unverändert (%08x%s)", c64_snapshot_layout(),
                 c64_snapshot_layout() == expected ? "" : ": ÄNDERUNG, alte Spielstände laden nicht mehr");
        check(c64_snapshot_layout() == expected, what);
    }
    free(snap);

    /* SID music file: init with song number, play 50 times per second, sound */
    {
        static uint8_t sidf[0x7C + 0x50];
        int ok = 1;
        for (int pass = 0; pass < 2; pass++) {
            unsigned base = pass == 0 ? 0x1000 : 0xE000;    /* second song under the KERNAL */
            memset(sidf, 0, sizeof sidf);
            memcpy(sidf, "PSID", 4);
            sidf[5] = 2; sidf[7] = 0x7C;                    /* version 2, data from $7C */
            sidf[8] = (uint8_t)(base >> 8);                 /* load address */
            sidf[10] = (uint8_t)(base >> 8);                /* init = load address */
            sidf[12] = (uint8_t)(base >> 8); sidf[13] = 0x40;   /* Play = +$40 */
            sidf[15] = 3; sidf[17] = 2;                     /* 3 songs, start with 2 */
            memcpy(sidf + 0x16, "Testlied", 8);
            uint8_t hi = (uint8_t)(base >> 8);
            const uint8_t init[] = {
                0x8D, 0x01, (uint8_t)(hi + 1),              /* STA base+$101 (song) */
                0xA9, 0x0F, 0x8D, 0x18, 0xD4,               /* volume 15 */
                0xA9, 0x45, 0x8D, 0x00, 0xD4, 0xA9, 0x1D, 0x8D, 0x01, 0xD4,   /* 440 Hz */
                0xA9, 0x00, 0x8D, 0x05, 0xD4, 0xA9, 0xF0, 0x8D, 0x06, 0xD4,
                0xA9, 0x08, 0x8D, 0x03, 0xD4, 0xA9, 0x41, 0x8D, 0x04, 0xD4,   /* square wave, gate */
                0xA9, 0x00, 0x8D, 0x00, (uint8_t)(hi + 1),  /* counter = 0 */
                0x60
            };
            memcpy(sidf + 0x7C, init, sizeof init);
            sidf[0x7C + 0x40] = 0xEE; sidf[0x7C + 0x41] = 0x00; sidf[0x7C + 0x42] = (uint8_t)(hi + 1); /* INC counter */
            sidf[0x7C + 0x43] = 0x60;
            ok &= c64host_play_sid(h, sidf, 0x7C + 0x44, 0) == 0;
            int tenths = 0;
            while (c64host_ram(h, (uint16_t)(base + 0x101)) != 1 && tenths < 60) { run(0.1, NULL); tenths++; }
            ok &= c64host_ram(h, (uint16_t)(base + 0x101)) == 1;        /* start song 2 -> A = 1 */
            uint8_t c0 = c64host_ram(h, (uint16_t)(base + 0x100));
            run(1.5, NULL);
            run(0.5, snd);                                          /* 2 s in total */
            int calls = (uint8_t)(c64host_ram(h, (uint16_t)(base + 0x100)) - c0);
            int cr = 0;                                             /* zero crossings in 0.5 s = Hz */
            for (int i = 1; i < C64_SAMPLE_RATE / 2; i++) if ((snd[i - 1] < 0) != (snd[i] < 0)) cr++;
            snprintf(what, sizeof what, "SID-Datei bei $%04X: Play %d-mal in 2 s, %d Hz", base, calls, cr);
            check(calls >= 98 && calls <= 102 && cr >= 420 && cr <= 460, what);
            c64host_play_sid(h, sidf, 0x7C + 0x44, 3);              /* song change immediately */
            run(0.1, NULL);
            ok &= c64host_ram(h, (uint16_t)(base + 0x101)) == 2;
        }
        check(ok, "SID-Datei: Liednummer an Init, Liedwechsel");
        check(c64host_play_sid(h, prg, sizeof prg, 0) == -1, "keine SID-Datei: abgelehnt");
    }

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
