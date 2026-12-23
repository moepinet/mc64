/*
 * test_host.c – host layer c64host without a window: clock via the
 * samples, keys with minimum duration, SHIFT rules, paste, .prg, RESTORE,
 * picture and sound. With the ROMs in roms/ (skipped without them) or, as
 * "test_host builtin", with our own ROMs.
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
    printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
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

/* Runs n frames and counts those with one of these directions on port 2 */
static int joy_frames(int n, int bits)
{
    int count = 0;
    for (int i = 0; i < n; i++) {
        uint64_t f = c64host_frames(h);
        while (c64host_frames(h) == f) c64host_render(h, NULL, 8);
        if (c64host_joystick_bits(h, 2) & bits) count++;
    }
    return count;
}

/* ---------- mouse ---------- */

/* SYS 49152: a small 1351 driver, once per frame like that of a real program. $FB/$FC
 * and $FD/$FE grow with the movement, $FA is port 1, $02 counts frames with the left
 * button. */
static const uint8_t driver[] = {
    0x78,                           /* SEI */
    0xA9, 0xFF, 0x8D, 0x02, 0xDC,   /* LDA #$FF, STA $DC02 */
    0xA9, 0x40, 0x8D, 0x00, 0xDC,   /* LDA #$40, STA $DC00: paddles of port 1 */
    0xA9, 0x00, 0x8D, 0x03, 0xDC,   /* LDA #0, STA $DC03 */
    0xAD, 0x12, 0xD0, 0xC9, 0xF8, 0xD0, 0xF9,           /* loop: wait for line 248 */
    0xA2, 0x01,                     /* LDX #1 */
    0xBD, 0x19, 0xD4,               /* axis: LDA $D419,X */
    0xA8, 0x38, 0xFD, 0x50, 0xC0,   /* TAY, SEC, SBC old,X */
    0x29, 0x7F, 0xC9, 0x40, 0x90, 0x02, 0x09, 0x80,     /* AND #$7F, CMP #$40, BCC +2, ORA #$80 */
    0x4A,                           /* LSR: half steps are noise */
    0x9D, 0x54, 0xC0,               /* STA step,X */
    0x98, 0x9D, 0x50, 0xC0,         /* TYA, STA old,X */
    0xCA, 0x10, 0xE5,               /* DEX, BPL axis */
    0x4C, 0x60, 0xC0,               /* JMP $C060 */
};
/* $C060: adds the steps (7 bits with sign) */
static const uint8_t adder[] = {
    0xA2, 0x02, 0xA0, 0x01,         /* LDX #2, LDY #1 */
    0xB9, 0x54, 0xC0,               /* next: LDA step,Y */
    0x18, 0x29, 0x7F,               /* CLC, AND #$7F */
    0xC9, 0x40, 0x90, 0x04,         /* CMP #$40, BCC plus */
    0x09, 0xC0, 0xD6, 0xFC,         /* ORA #$C0, DEC $FC,X */
    0x18, 0x75, 0xFB, 0x95, 0xFB,   /* plus: CLC, ADC $FB,X, STA $FB,X */
    0x90, 0x02, 0xF6, 0xFC,         /* BCC +2, INC $FC,X */
    0xCA, 0xCA, 0x88, 0x10, 0xE4,   /* DEX, DEX, DEY, BPL next */
    0xAD, 0x01, 0xDC, 0x85, 0xFA,   /* LDA $DC01, STA $FA */
    0x29, 0x10, 0xD0, 0x02, 0xE6, 0x02,     /* fire: INC $02 */
    0xAD, 0x12, 0xD0, 0xC9, 0xF8, 0xF0, 0xF9,           /* until the line is over */
    0x4C, 0x10, 0xC0,               /* JMP loop */
};

static int ram16(int a) { return (int16_t)(c64host_ram(h, (uint16_t)a) | c64host_ram(h, (uint16_t)(a + 1)) << 8); }

static void run_code(const uint8_t *code, size_t len, const uint8_t *more, size_t morelen)
{
    static uint8_t p[256];
    c64host_reset(h);
    run(3.0, NULL);
    memset(p, 0, sizeof p);
    p[1] = 0xC0;                    /* load address $C000 */
    memcpy(p + 2, code, len);
    memcpy(p + 2 + 0x60, more, morelen);
    c64host_load_prg(h, p, sizeof p, 0);
    run(0.5, NULL);
    typed("poke2,0:fori=251to254:pokei,0:next:sys49152\n");
}

static void mouse(void)
{
    int x = -1, y = -1;
    c64host_mouse(h, C64HOST_MOUSE_AUTO);
    check(c64host_mouse_state(h, NULL, NULL) == C64HOST_MOUSE_NONE, "mouse: none without GEOS");
    c64host_mouse(h, 1);
    run_code(driver, sizeof driver, adder, sizeof adder);
    int x0 = ram16(0xFB), y0 = ram16(0xFD);
    check(c64host_mouse_state(h, NULL, NULL) == C64HOST_MOUSE_MOVES, "mouse in port 1: the program gets the movement");
    c64host_mouse_move(h, 100, -60);
    run(0.3, NULL);
    check(ram16(0xFB) - x0 == 100 && ram16(0xFD) - y0 == 60, "1351: a driver sees 100 to the right, 60 up");
    for (int i = 0; i < 40; i++) {                                  /* faster than 31 steps per frame */
        c64host_mouse_move(h, -5.25, 2.5);
        run(0.02, NULL);
    }
    run(0.2, NULL);
    check(ram16(0xFB) - x0 == 100 - 210 && ram16(0xFD) - y0 == 60 - 100, "1351: fractions add up");
    int before = c64host_ram(h, 2);
    c64host_mouse_button(h, C64_MOUSE_LEFT, 1);
    c64host_mouse_button(h, C64_MOUSE_LEFT, 0);
    run(0.3, NULL);
    int frames = c64host_ram(h, 2) - before;
    check(before == 0 && frames >= 2 && frames <= 4, "a short click lasts a few frames");
    if (frames < 2 || frames > 4) printf("%d, %d\n", before, frames);
    c64host_mouse_button(h, C64_MOUSE_RIGHT, 1);
    run(0.1, NULL);
    check(c64host_joystick_bits(h, 1) == 0 && !(c64host_ram(h, 0xFA) & C64_JOY_UP), "right button = up");
    c64host_mouse_button(h, C64_MOUSE_RIGHT, 0);
    size_t len = 0;
    uint8_t *snap = c64host_snapshot_save(h, &len);
    run(0.1, NULL);
    c64host_snapshot_load(h, snap, len);
    run(0.1, NULL);                             /* the driver sees the mouse where it is now */
    x0 = ram16(0xFB);
    c64host_mouse_move(h, 20, 0);
    run(0.1, NULL);
    check(ram16(0xFB) - x0 == 20, "it stays plugged in after a snapshot");
    free(snap);
    c64host_mouse(h, 2);
    run(0.1, NULL);
    x0 = ram16(0xFB);
    c64host_mouse_move(h, 20, 0);
    run(0.1, NULL);
    check(ram16(0xFB) == x0, "port 2 is another one");

    /* what geos.h knows of GEOS 2: name, version, the pointer's places */
    static const uint8_t geos[] = {
        0x78, 0xA9, 0x7F, 0x8D, 0x0D, 0xDC, 0xAD, 0x0D, 0xDC,   /* SEI, no interrupts */
        0xA2, 0x09, 0xBD, 0x60, 0xC0, 0x9D, 0x06, 0xC0,         /* (the name comes later) */
        0xCA, 0x10, 0xF7,
        0xA9, 0x80, 0x85, 0x30, 0xA9, 0x00, 0x85, 0x3B, 0x85, 0x3C, 0x8D, 0xB8, 0x84,
        0xA9, 0xC7, 0x8D, 0xB9, 0x84, 0xA9, 0x05, 0x85, 0x3A,
        0xA9, 0x35, 0x85, 0x01, 0x58,                           /* ROMs off, CLI */
        0xAD, 0x01, 0xDC, 0x85, 0xFA, 0x4C, 0x3F, 0xC0,         /* loop: LDA $DC01, STA $FA */
    };
    uint8_t code[0x60] = { 0x4C, 0x10, 0xC0 };                  /* runs from $C010 on */
    memcpy(code + 0x10, geos, sizeof geos);
    c64host_mouse(h, C64HOST_MOUSE_AUTO);
    run_code(code, sizeof code, (const uint8_t *)"GEOS BOOT\x20", 10);
    int found = c64host_mouse_state(h, &x, &y);
    check(found == C64HOST_MOUSE_POINTER && x == 5 && y == 0, "GEOS is recognized, its pointer known");
    c64host_mouse_to(h, 300, 150);
    c64host_mouse_button(h, C64_MOUSE_LEFT, 1);
    run(0.1, NULL);
    c64host_mouse_state(h, &x, &y);
    check(x == 300 && y == 150 && !(c64host_ram(h, 0xFA) & C64_JOY_FIRE), "pointer goes there, then the button");
    c64host_mouse_button(h, C64_MOUSE_LEFT, 0);
    c64host_mouse_move(h, -10.5, 100);
    run(0.1, NULL);
    c64host_mouse_state(h, &x, &y);
    check(x == 290 && y == 199 && (c64host_ram(h, 0xFA) & C64_JOY_FIRE), "movement up to the edge");
    c64host_reset(h);
    run(3.0, NULL);
    check(c64host_mouse_state(h, NULL, NULL) == C64HOST_MOUSE_NONE, "no mouse any more after a restart");
}

int main(int argc, char **argv)
{
    h = c64host_create();
    char err[512];
    int builtin = argc > 1 && !strcmp(argv[1], "builtin");
    if (builtin) {
        c64host_use_roms(h, C64HOST_ROMS_BUILTIN);
        check(c64host_roms(h) == C64HOST_ROMS_BUILTIN && c64host_use_roms(h, C64HOST_ROMS_FILES) == -1,
              "built-in ROMs in use, no files yet");
    } else if (c64host_load_roms(h, "roms", err, sizeof err) != 0) {
        printf("ROMs missing (%s): test skipped\n", err);
        c64host_destroy(h);
        return 0;
    }

    /* ROM kind by content */
    if (!builtin) {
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
        check(ok && tested >= 3, "ROM kind detected by content");
    }

    /* Start up to READY. via the audio clock */
    int tenths = 0;
    while (!c64host_ready(h) && tenths < 100) { run(0.1, NULL); tenths++; }
    check(c64host_ready(h), "READY. after startup");
    uint64_t f0 = c64host_frames(h);
    run(1.0, NULL);
    uint64_t df = c64host_frames(h) - f0;
    char what[80];
    snprintf(what, sizeof what, "1 s of sound = 50 frames (%llu)", (unsigned long long)df);
    check(df >= 49 && df <= 51, what);

    /* Frame: border light blue (14), background blue (6) */
    uint64_t seq = 0;
    const uint8_t *px = c64host_frame(h, &seq);
    check(seq > 0 && memcmp(px, vic_palette[14], 3) == 0, "Frame: border light blue");
    const uint8_t *bg = px + ((35 + 100) * C64HOST_W + 32 + 300) * 4;
    check(memcmp(bg, vic_palette[6], 3) == 0, "Frame: background blue");
    uint64_t seq2 = 0;
    run(0.1, NULL);
    c64host_frame(h, &seq2);
    check(seq2 >= seq + 4, "Frame: new frames keep coming");

    /* all keys at once into the queue, with a doubled 1 */
    type_fast("print 11*11\r");
    run(1.5, NULL);
    check(on_screen(" 121"), "fast typing, repeated key (11*11 = 121)");

    /* SHIFT held, "/" suppresses SHIFT (German keyboard) */
    type_fast("print 8");
    c64host_shift(h, 1);
    tap(200, C64K_SLASH | C64HOST_NOSHIFT);
    c64host_shift(h, 0);
    type_fast("2\r");
    run(1.5, NULL);
    check(on_screen(" 4 "), "SHIFT + / yields / (8/2 = 4)");

    /* forced SHIFT: quotation marks */
    type_fast("print \"ok\"\r");
    run(1.5, NULL);
    check(on_screen("\nOK "), "\" with forced SHIFT");

    /* an unshifted key released and a shifted one pressed in the same instant:
     * SHIFT needs a frame of its own, or a keyboard scan running then reads
     * "2" instead of '"' (pasting has a gap between keys and is not affected) */
    type_fast("print \"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"a\"\r");
    run(4.0, NULL);
    check(on_screen("\nPRINT \"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\"A\""),
          "typed A and \" 16 times: SHIFT always arrives");
    typed("print \"a\"b\"c\"d\"e\"f\"g\"h\"i\"j\"k\"l\"m\"n\"o\"p\"\n");
    check(on_screen("\nPRINT \"A\"B\"C\"D\"E\"F\"G\"H\"I\"J\"K\"L\"M\"N\"O\"P\""),
          "pasted letter and \" 16 times: SHIFT always arrives");

    /* the computer's SHIFT with letters: a graphics character in uppercase mode */
    type_fast("print \"");
    c64host_shift(h, 1);
    tap(201, C64K_A);
    c64host_shift(h, 0);
    type_fast("\"\r");
    run(1.5, NULL);
    check(on_screen("\n~ "), "SHIFT + A yields graphics character");

    /* Paste */
    check(c64host_paste(h, "print 6*7\r\n") == 10, "paste accepts 10 keys");
    run(1.5, NULL);
    check(on_screen(" 42 "), "paste types (6*7 = 42)");

    /* RUN/STOP via a key */
    c64host_paste(h, "10 goto 10\nrun\n");
    run(1.5, NULL);
    tap(300, C64K_RUNSTOP);
    run(0.5, NULL);
    check(on_screen("BREAK IN 10"), "RUN/STOP halts the program");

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
    check(on_screen("READY.") && !on_screen("BREAK"), "RUN/STOP + RESTORE: warm start");

    /* .prg with RUN: 10 PRINT "PRG OK" */
    static const uint8_t prg[] = {
        0x01, 0x08, 0x10, 0x08, 0x0A, 0x00, 0x99, 0x20, 0x22,
        'P', 'R', 'G', ' ', 'O', 'K', 0x22, 0x00, 0x00, 0x00
    };
    check(c64host_load_prg(h, prg, 2, 1) == -1, ".prg too short: rejected");
    check(c64host_load_prg(h, prg, sizeof prg, 1) == 0, ".prg accepted");
    run(4.0, NULL);             /* with power off and on first */
    check(on_screen("\nPRG OK"), ".prg loaded and started");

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
    snprintf(what, sizeof what, "Sound: RMS %.3f, %d Hz", rms, cross);
    check(rms > 0.05 && cross >= 420 && cross <= 460, what);

    /* Focus loss: all keys released */
    c64host_key(h, 400, C64K_A, 1);
    c64host_shift(h, 1);
    run(0.1, NULL);
    c64host_release_all(h);
    run(0.1, NULL);
    type_fast("\rprint 5+4\r");
    run(1.5, NULL);
    check(on_screen("\n 9 "), "no key stuck after focus loss");

    /* Disk: SAVE, LOAD, VERIFY, directory, errors */
    typed("\r");
    check(c64host_new_disk(h, "test") == 0, "empty disk inserted");
    char dname[20];
    check(c64host_disk_name(h, dname, sizeof dname) == 1 && strcmp(dname, "TEST") == 0, "disk name TEST");
    typed("new\n10 print \"vom laufwerk\"\nsave \"prog\",8\n");
    check(on_screen("SAVING PROG") && c64host_disk_event(h) == 1, "SAVE \"PROG\",8 writes to the image");
    size_t dlen = 0;
    uint8_t *img = c64host_take_dirty_disk(h, &dlen);
    check(img && dlen == D64_SIZE_35 && c64host_take_dirty_disk(h, &dlen) == NULL,
          "fetch modified image once");
    typed("new\nload \"prog\",8\n");
    check(on_screen("SEARCHING FOR PROG") && on_screen("LOADING"), "LOAD: SEARCHING FOR, LOADING");
    typed("run\n");
    check(on_screen("\nVOM LAUFWERK"), "loaded program runs");
    typed("verify \"prog\",8\n");
    check(on_screen("VERIFYING") && on_screen("\nOK"), "VERIFY reports OK");
    typed("load \"$\",8\n");
    typed("list\n");
    check(on_screen("\"TEST            \" 01 2A") && on_screen("\"PROG\"") && on_screen("663 BLOCKS FREE."),
          "LOAD \"$\",8 + LIST shows the directory");
    typed("load \"missing\",8\n");
    check(on_screen("?FILE NOT FOUND"), "missing file: ?FILE NOT FOUND");

    /* Drive over the serial bus: error channel, commands, OPEN + GET#
     * (INPUT# and GET# only work in a program) */
    typed("new\n10 open15,8,15:input#15,a,b$:printa;b$:close15\nrun\n");
    check(on_screen("\n 62 FILE NOT FOUND"), "error channel after failed LOAD: 62,FILE NOT FOUND");
    typed("run\n");
    check(on_screen("\n 0 OK"), "error channel read once, then 00, OK");
    typed("10 open15,8,15,\"ui\":input#15,a,b$:printa;b$:close15\nrun\n");
    check(on_screen("\n 73 CBM DOS V2.6 1541"), "command UI: 73,CBM DOS V2.6 1541");
    typed("10 open2,8,2,\"prog\":get#2,a$,b$:printasc(a$);asc(b$):close2\nrun\n");
    check(on_screen("\n 1  8 "), "OPEN + GET#: file starts with load address $0801");
    typed("10 open2,8,2,\"0:prog,p,r\":fori=1to99:get#2,a$:n=n+1:ifst=0thennext\n"
          "20 printn;st:close2\nrun\n");
    check(on_screen("\n 25  64 "), "GET# to the end: 25 bytes, then ST=64 (EOI)");
    typed("20\n10 open1,8,0,\"$\":get#1,a$,b$:printasc(a$);asc(b$):close1\nrun\n");
    check(on_screen("\n 1  4 "), "OPEN \"$\": directory with load address $0401");
    typed("10 open2,8,2,\"missing\":close2:open15,8,15:input#15,a,b$:printa;b$:close15\nrun\n");
    check(on_screen("\n 62 FILE NOT FOUND"), "OPEN of a missing file: 62,FILE NOT FOUND");
    typed("10 open3,8,3,\"neu,s,w\":close3:open15,8,15:input#15,a,b$:printa;b$:close15\nrun\n");
    for (int i = 0; i < 40 && !on_screen("\n 0 OK"); i++) run(0.25, NULL);
    check(on_screen("\n 0 OK") && c64host_true_drive(h), "OPEN for writing: the real 1541 takes over");

    /* Autostart from disk: LOAD"*",8,1 and RUN */
    d64 disk = { 0 };
    d64_format(&disk, "AUTO", "42");
    d64_save(&disk, (const uint8_t *)"START", 5, prg, sizeof prg);
    check(c64host_insert_disk(h, prg, sizeof prg, 1) == -1, "not a .d64: rejected");
    check(c64host_insert_disk(h, disk.data, disk.size, 1) == 0, ".d64 inserted");
    d64 start = disk;                       /* once more below */
    free(img);
    run(5.0, NULL);                         /* with power off and on first */
    check(on_screen("LOAD\"*\",8,1") && on_screen("\nPRG OK"), "autostart: LOAD\"*\",8,1 and RUN");

    c64host_eject_disk(h);
    check(c64host_disk_name(h, dname, sizeof dname) == 0, "disk ejected");
    typed("load \"x\",8\n");
    check(on_screen("?DEVICE NOT PRESENT"), "without disk: ?DEVICE NOT PRESENT");

    typed("poke 49152,42\n");
    c64host_reset(h);
    run(3.0, NULL);
    check(on_screen("READY.") && c64host_ram(h, 0xC000) != 42, "reset: memory is new");

    /* A start needs a clean machine: after RUN/STOP + RESTORE a game's remains
     * can leave no memory for BASIC although READY. is on the screen */
    typed("poke 55,0:poke 56,8:clr\n");
    typed("dim a(9)\n");
    check(on_screen("?OUT OF MEMORY"), "no memory left for BASIC");
    c64host_insert_disk(h, start.data, start.size, 1);
    run(5.0, NULL);
    check(on_screen("\nPRG OK") && !on_screen("ERROR"), "disk started from there: memory is new");
    typed("10 goto 10\nrun\n");
    check(c64host_ready(h) == 0 || !on_screen("BREAK"), "a program is running");
    c64host_load_prg(h, prg, sizeof prg, 1);
    run(5.0, NULL);
    check(on_screen("\nPRG OK"), ".prg started while a program is running");
    c64host_eject_disk(h);
    d64_free(&start);

    /* Tape (T64) in the datasette: autostart with LOAD and RUN, LOAD "name",1 */
    {
        static uint8_t tape[64 + 32 + sizeof prg - 2];
        memcpy(tape, "C64 tape image file", 19);
        tape[0x21] = 1;
        tape[0x22] = 1;
        tape[0x24] = 1;
        memcpy(tape + 0x28, "TESTBAND                ", 24);
        uint8_t *d = tape + 64;
        uint16_t end = (uint16_t)(0x0801 + sizeof prg - 2);
        d[0] = 1; d[1] = 0x82; d[2] = 0x01; d[3] = 0x08;
        d[4] = (uint8_t)(end & 0xFF); d[5] = (uint8_t)(end >> 8); d[8] = 96;
        memcpy(d + 16, "BANDPROG        ", 16);
        memcpy(tape + 96, prg + 2, sizeof prg - 2);
        c64host_reset(h);
        run(2.5, NULL);
        check(c64host_insert_tape(h, prg, sizeof prg, 1) == -1, "not a .t64: rejected");
        check(c64host_insert_tape(h, tape, sizeof tape, 1) == 0, ".t64 inserted");
        char tname[32];
        check(c64host_tape_name(h, tname, sizeof tname) == 1 && strcmp(tname, "TESTBAND") == 0,
              "tape name TESTBAND");
        run(3.0, NULL);
        check(on_screen("SEARCHING") && on_screen("LOADING") && on_screen("\nPRG OK"),
              "tape autostart: LOAD and RUN");
        typed("new\nload \"band\",1\n");
        check(on_screen("SEARCHING FOR BAND"), "LOAD \"BAND\",1 finds BANDPROG");
        typed("list\n");
        check(on_screen("10 PRINT \"PRG OK\""), "program from tape is in memory");
        typed("load \"missing\",1\n");
        check(on_screen("?FILE NOT FOUND"), "missing program on tape: ?FILE NOT FOUND");
        /* snapshot with tape: header names it, the check wants it back */
        size_t slen = 0;
        uint8_t *snap = c64host_snapshot_save(h, &slen);
        c64_snapinfo info;
        uint32_t tcrc = 0;
        check(snap && c64_snapshot_info(snap, slen, &info) == 0 && info.has_tape &&
              strcmp(info.tape_name, "TESTBAND") == 0 && strcmp(info.tape_program, "BANDPROG") == 0 &&
              c64host_tape_ident(tape, sizeof tape, &tcrc) == 0 && info.tape_crc == tcrc,
              "snapshot notes the tape: name, program, CRC32");
        check(c64host_tape_ident(prg, sizeof prg, &tcrc) == -1, "tape ident: not a .t64");
        check(snap && c64host_snapshot_check(h, snap, slen, NULL) == 0, "same tape in: no warning");
        c64host_eject_tape(h);
        check(c64host_tape_name(h, tname, sizeof tname) == 0, "tape ejected");
        check(snap && (c64host_snapshot_check(h, snap, slen, NULL) & C64SNAP_TAPE_MISSING),
              "tape missing: warning");
        tape[96 + 3] ^= 0x01;                       /* another tape */
        c64host_insert_tape(h, tape, sizeof tape, 0);
        int other = snap ? c64host_snapshot_check(h, snap, slen, NULL) : 0;
        tape[96 + 3] ^= 0x01;
        c64host_insert_tape(h, tape, sizeof tape, 0);
        int back = snap ? c64host_snapshot_check(h, snap, slen, NULL) : -1;
        check((other & C64SNAP_TAPE_MISSING) && back == 0, "other tape warns, the right one not");
        check(snap && c64host_snapshot_load(h, snap, slen) == 0 && c64host_tape_name(h, tname, sizeof tname) == 1,
              "snapshot loads, tape stays in");
        free(snap);
        c64host_eject_tape(h);
    }

    /* Joystick in port 2 ($DC00). As on a real C64, a pressed joystick 2
     * disturbs typing; so first the program, then the joystick. */
    typed("new\n10 j=peek(56320) and 31:if j=31 goto 10\n20 print j\nrun\n");
    c64host_joystick(h, 2, C64_JOY_FIRE | C64_JOY_LEFT);
    run(0.5, NULL);
    c64host_joystick(h, 2, 0);
    run(0.2, NULL);
    check(on_screen("\n 11 "), "joystick 2 fire + left: PEEK(56320) AND 31 = 11");
    typed("print peek(56320) and 31\n");
    check(on_screen("\n 31 "), "joystick 2 released: 31");

    /* Stick and slide: count the frames in which a direction is pressed */
    {
        c64host_joystick_slide(h, 2, 0, 5 * 256 + 128);
        int five = joy_frames(40, C64_JOY_DOWN) == 5;
        c64host_joystick_slide(h, 2, 0, 128);           /* the two halves make one step */
        check(five && joy_frames(10, C64_JOY_DOWN) == 1, "slide down: exactly 5 frames, then 1");
        c64host_joystick_slide(h, 2, 8 * 256, 0);
        c64host_joystick_slide(h, 2, -11 * 256, 0);
        check(joy_frames(20, C64_JOY_LEFT) == 3 && joy_frames(20, C64_JOY_RIGHT) == 0,
              "slide back: only the difference");
        c64host_joystick_slide(h, 2, 0, -100000);
        check(joy_frames(60, C64_JOY_UP) == C64HOST_SLIDE_MAX / 256, "slide: limit");
        c64host_joystick_stick(h, 2, 64, 0);
        int quarter = joy_frames(80, C64_JOY_RIGHT);
        c64host_joystick_stick(h, 2, -256, 128);
        joy_frames(4, 0);
        int all = joy_frames(80, C64_JOY_LEFT), half = joy_frames(80, C64_JOY_DOWN);
        check(quarter >= 20 && quarter <= 22 && all == 80 && half == 40,
              "stick: a quarter, half and all of the time");
        c64host_joystick_slide(h, 2, 0, 2560);
        c64host_joystick_stop(h);
        check(c64host_joystick_bits(h, 2) == 0 && joy_frames(20, 0x1F) == 0, "stop: all released");
    }

    /* Snapshot */
    typed("a=42\n");
    size_t slen = 0;
    uint8_t *snap = c64host_snapshot_save(h, &slen);
    int no_rom = snap != NULL;
    /* what our own KERNAL is waiting for has its place at the beginning */
    for (size_t i = builtin ? 8 + sizeof(kernal_state) : 0; no_rom && i < 8192; i++)
        no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, kernal) + i] == 0;
    for (size_t i = 0; no_rom && i < 8192; i++) no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, basic) + i] == 0;
    for (size_t i = 0; no_rom && i < 4096; i++) no_rom = snap[C64_SNAPSHOT_HEADER + offsetof(c64, chargen) + i] == 0;
    check(no_rom, "snapshot contains no ROMs");
    typed("a=7:print \"vorher\"\n");
    check(c64host_snapshot_load(h, snap, slen - 1) == -1, "truncated snapshot rejected");
    check(c64host_snapshot_load(h, snap, slen) == 0, "snapshot loaded");
    run(0.2, NULL);
    check(!on_screen("VORHER"), "screen as when saved");
    typed("print a\n");
    check(on_screen("\n 42 "), "variable as when saved (A = 42)");

    /* snapshot details and checks before loading */
    {
        c64_snapinfo info;
        int flags = c64host_snapshot_check(h, snap, slen, &info);
        check(flags == 0 && info.version == 2 && info.compatible && info.time > 0 &&
              info.rom_crc[1] != 0 && !info.has_disk, "snapshot: header with details, fits without warning");

        /* version 1 (16-byte header) still loads if the size fits */
        size_t v1len = 16 + (slen - C64_SNAPSHOT_HEADER);
        uint8_t *v1 = malloc(v1len);
        memcpy(v1, snap, 12);
        v1[12] = 1; v1[13] = v1[14] = v1[15] = 0;
        memcpy(v1 + 16, snap + C64_SNAPSHOT_HEADER, slen - C64_SNAPSHOT_HEADER);
        check(c64host_snapshot_check(h, v1, v1len, NULL) == 0 && c64host_snapshot_load(h, v1, v1len) == 0,
              "snapshot in old format 1 loads");
        free(v1);

        uint8_t *bad = malloc(slen);
        memcpy(bad, snap, slen);
        bad[16] ^= 1;                                   /* other layout */
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_INCOMPATIBLE &&
              c64host_snapshot_load(h, bad, slen) == -1, "different layout: incompatible, not loaded");
        memcpy(bad, snap, slen);
        bad[24] ^= 1;                                   /* other KERNAL CRC */
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_OTHER_ROMS, "other ROMs: warning");
        memcpy(bad, snap, slen);
        bad[32] = SID_8580;
        check(c64host_snapshot_check(h, bad, slen, NULL) == C64SNAP_OTHER_SID, "other SID chip: notice");
        check(c64host_snapshot_check(h, (const uint8_t *)"PSID", 4, NULL) == C64SNAP_NOT_SNAPSHOT,
              "not recognized as snapshot");
        free(bad);

        /* half a line is typed, save and load: the KERNAL still knows its beginning */
        c64host_paste(h, "print 6*");
        run(1.5, NULL);
        size_t hlen = 0;
        uint8_t *half = c64host_snapshot_save(h, &hlen);
        typed("\n");
        c64host_snapshot_load(h, half, hlen);
        typed("111\n");
        check(on_screen("\n 666 "), "snapshot in the middle of a line that is typed");
        free(half);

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
              same && missing && other, "disk of snapshot: missing or different one warns");
        free(dsnap);
    }

    /* The American C64: the KERNAL recognizes it, 60 frames per second, a
     * save game brings its own standard with it */
    {
        size_t plen, nlen;
        uint8_t *pal = c64host_snapshot_save(h, &plen);
        uint64_t f0 = c64host_frames(h);
        run(2.0, NULL);
        int fpal = (int)(c64host_frames(h) - f0);
        c64host_set_ntsc(h, 1);
        run(3.0, NULL);
        check(on_screen("READY.") && c64host_ntsc(h) == 1 && c64host_ram(h, 0x02A6) == 0,
              "NTSC: starts, the KERNAL recognizes it");
        f0 = c64host_frames(h);
        run(2.0, NULL);
        int fntsc = (int)(c64host_frames(h) - f0);
        snprintf(what, sizeof what, "frames in 2 seconds: PAL %d, NTSC %d", fpal, fntsc);
        check(fpal >= 99 && fpal <= 101 && fntsc >= 119 && fntsc <= 120, what);
        c64host_load_prg(h, prg, sizeof prg, 1);
        run(4.0, NULL);
        check(on_screen("\nPRG OK") && c64host_ntsc(h) == 1, "NTSC: stays when a program is started");
        uint8_t *us = c64host_snapshot_save(h, &nlen);
        c64_snapinfo a, b;
        c64host_snapshot_check(h, pal, plen, &a);
        c64host_snapshot_check(h, us, nlen, &b);
        int to_pal = c64host_snapshot_load(h, pal, plen) == 0 && c64host_ntsc(h) == 0;
        int to_us = c64host_snapshot_load(h, us, nlen) == 0 && c64host_ntsc(h) == 1;
        run(0.5, NULL);
        check(!a.ntsc && b.ntsc && to_pal && to_us && on_screen("\nPRG OK"), "save games switch PAL and NTSC");
        c64host_set_ntsc(h, 0);
        run(3.0, NULL);
        check(on_screen("READY.") && c64host_ram(h, 0x02A6) == 1, "back to PAL");
        free(pal);
        free(us);
    }

    /* Changing the structs makes old snapshots unloadable. If this check fails
     * after such a change, that is intended: enter the new value here and say
     * in the commit that older snapshots no longer load. */
    {
        const uint32_t expected = 0x393243f7u;
        char what[160];
        snprintf(what, sizeof what, "Snapshot layout unchanged (%08x%s)", c64_snapshot_layout(),
                 c64_snapshot_layout() == expected ? "" : ": CHANGED, old snapshots no longer load");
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
            snprintf(what, sizeof what, "SID file at $%04X: play called %d times in 2 s, %d Hz", base, calls, cr);
            check(calls >= 98 && calls <= 102 && cr >= 420 && cr <= 460, what);
            c64host_play_sid(h, sidf, 0x7C + 0x44, 3);              /* song change immediately */
            run(0.1, NULL);
            ok &= c64host_ram(h, (uint16_t)(base + 0x101)) == 2;
        }
        check(ok, "SID file: song number passed to init, song change");
        check(c64host_play_sid(h, prg, sizeof prg, 0) == -1, "not a SID file: rejected");
    }

    /* Reset */
    c64host_reset(h);
    run(0.1, NULL);
    check(!c64host_ready(h), "reset clears the screen");
    tenths = 0;
    while (!c64host_ready(h) && tenths < 100) { run(0.1, NULL); tenths++; }
    check(c64host_ready(h) && on_screen("BYTES FREE"), "READY. again after reset");

    /* two sets of ROMs: a snapshot brings the one it was saved with */
    if (c64host_find_roms(h, "roms", err, sizeof err) == 0) {
        size_t len[2];
        uint8_t *s[2];
        for (int k = 0; k < 2; k++) {
            c64host_use_roms(h, k);
            run(3.0, NULL);
            typed(k ? "a=1\n" : "a=2\n");
            s[k] = c64host_snapshot_save(h, &len[k]);
        }
        int ok = 1;
        for (int i = 0; i < 4; i++) {
            int k = i % 2;
            ok &= c64host_snapshot_check(h, s[k], len[k], NULL) == 0 && c64host_snapshot_load(h, s[k], len[k]) == 0 &&
                  c64host_roms(h) == k;
            typed("print 40+a\n");
            ok &= on_screen(k ? "\n 41 " : "\n 42 ");
        }
        check(ok, "snapshot switches to its ROMs");
        c64host_use_roms(h, C64HOST_ROMS_BUILTIN);
        c64host_snapshot_load(h, s[1], len[1]);
        ok = c64host_roms(h) == C64HOST_ROMS_FILES;
        c64host_load_prg(h, prg, sizeof prg, 1);
        run(4.0, NULL);
        check(ok && c64host_roms(h) == C64HOST_ROMS_BUILTIN && on_screen("\nPRG OK"), "the next program has the chosen ROMs again");
        c64host_load_demo(h);
        ok = c64host_roms(h) == -1 && (c64host_snapshot_check(h, s[0], len[0], NULL) & C64SNAP_OTHER_ROMS);
        check(ok && c64host_use_roms(h, C64HOST_ROMS_BUILTIN) == 0 && c64host_roms(h) == 0, "demo and back");
        free(s[0]);
        free(s[1]);
    }

    mouse();

    c64host_destroy(h);
    printf("%d failed\n", errors);
    return errors != 0;
}
