/*
 * test_demo.c – the built-in demo (demo/, core/demo_rom.c): runs without ROM
 * files, reads keys and joystick, plays music, starts the game, saves games.
 *
 *   test_demo [prefix]   also writes pictures prefix-title.png ... and the
 *                        music as prefix-music.f32 (44.1 kHz, mono, float)
 */
#include "c64host.h"
#include "png.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;

static void check(const char *what, int ok)
{
    printf("%-64s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) failed++;
}

static c64host *h;
static const char *prefix;
static char text[25 * 41 + 1];

/* Runs n frames (882 samples each); returns the loudness (RMS) */
static double frames(int n, FILE *wav)
{
    static float buf[882];
    double sum = 0;
    for (int i = 0; i < n; i++) {
        c64host_render(h, buf, 882);
        for (int k = 0; k < 882; k++) sum += (double)buf[k] * buf[k];
        if (wav) fwrite(buf, sizeof buf[0], 882, wav);
    }
    c64host_screen_text(h, text, sizeof text);
    return sqrt(sum / (882.0 * n));
}

static void picture(const char *name)
{
    if (!prefix) return;
    static uint8_t rgb[C64HOST_W * C64HOST_H * 3];
    uint64_t seq;
    const uint8_t *p = c64host_frame(h, &seq);
    for (int i = 0; i < C64HOST_W * C64HOST_H; i++) memcpy(rgb + 3 * i, p + 4 * i, 3);
    char path[512];
    snprintf(path, sizeof path, "%s-%s.png", prefix, name);
    png_write_rgb(path, C64HOST_W, C64HOST_H, rgb);
}

static int colors(void)
{
    uint64_t seq;
    const uint8_t *p = c64host_frame(h, &seq);
    uint32_t seen[64];
    int n = 0;
    for (int i = 0; i < C64HOST_W * C64HOST_H; i++) {
        uint32_t c;
        memcpy(&c, p + 4 * i, 4);
        int k = 0;
        while (k < n && seen[k] != c) k++;
        if (k == n && n < 64) seen[n++] = c;
    }
    return n;
}

static void key(int k)
{
    c64host_key(h, 1, k, 1);
    c64host_key(h, 1, k, 0);
    frames(6, NULL);
}

int main(int argc, char **argv)
{
    prefix = argc > 1 ? argv[1] : NULL;
    h = c64host_create();
    c64host_new_disk(h, "TEST");
    c64host_load_demo(h);
    char name[20];
    check("Demo: the disk is taken out", c64host_disk_name(h, name, sizeof name) == 0);
    frames(100, NULL);
    check("Demo: title without ROM files", strstr(text, "PRESS FIRE OR RETURN TO PLAY") != NULL);
    check("Demo: no part of the C64's start screen", !strstr(text, "READY.") && !strstr(text, "BASIC"));
    check("Demo: at least 10 colors (bars, sprites)", colors() >= 10);
    picture("title");

    FILE *wav = NULL;
    if (prefix) {
        char path[512];
        snprintf(path, sizeof path, "%s-music.f32", prefix);
        wav = fopen(path, "wb");
    }
    double loud = frames(prefix ? 1000 : 200, wav);
    if (wav) fclose(wav);
    printf("  loudness %.3f\n", loud);
    check("Demo: music plays", loud > 0.02 && loud < 0.5);

    key(C64K_H);
    key(C64K_I);
    key(C64K_1);
    check("Demo: keys show up on the screen", strstr(text, "TYPE HERE: HI1") != NULL);
    key(C64K_DEL);
    frames(20, NULL);
    check("Demo: DEL removes the last one", strstr(text, "TYPE HERE: HI") && !strstr(text, "HI1"));
    picture("typed");

    c64host_joystick(h, 2, C64_JOY_FIRE);
    frames(5, NULL);
    c64host_joystick(h, 2, 0);
    frames(60, NULL);
    check("Demo: fire starts the game", strstr(text, "SCORE 000") && strstr(text, "CATCH THE STARS"));
    picture("game");

    int x0 = c64host_ram(h, 0x28);
    c64host_joystick(h, 2, C64_JOY_LEFT);
    frames(20, NULL);
    c64host_joystick(h, 2, 0);
    int x1 = c64host_ram(h, 0x28);
    c64host_key(h, 2, C64K_D, 1);
    frames(30, NULL);
    c64host_key(h, 2, C64K_D, 0);
    frames(3, NULL);
    int x2 = c64host_ram(h, 0x28);
    printf("  ship x: %d, %d, %d\n", x0, x1, x2);
    check("Demo: joystick left, key D right", x1 < x0 && x2 > x1);

    size_t len;
    uint8_t *snap = c64host_snapshot_save(h, &len);
    int flags = c64host_snapshot_check(h, snap, len, NULL);
    check("Demo: its save game fits, no warnings", snap && flags == 0);
    int xs = c64host_ram(h, 0x28);
    c64host_joystick(h, 2, C64_JOY_LEFT);
    frames(15, NULL);
    c64host_joystick(h, 2, 0);
    int moved = c64host_ram(h, 0x28) != xs;
    check("Demo: save game brings the ship back",
          moved && c64host_snapshot_load(h, snap, len) == 0 && c64host_ram(h, 0x28) == xs);
    free(snap);

    /* a simple player: go to the lowest star, away from rocks */
    int best = 0, over = 0, pictured = 0;
    for (int f = 0; f < 12000 && !over; f++) {
        int ship = c64host_ram(h, 0x28), target = -1, low = 0, bits = 0;
        for (int i = 1; i < 6; i++) {
            int y = c64host_ram(h, (uint16_t)(0x30 + i));
            if (y < 230 && y > low) { low = y; target = c64host_ram(h, (uint16_t)(0x28 + i)); }
        }
        if (f < 9000 && target >= 0) {
            if (target < ship - 2) bits = C64_JOY_LEFT;
            if (target > ship + 2) bits = C64_JOY_RIGHT;
        }
        c64host_joystick(h, 2, bits);
        frames(1, NULL);
        int score = (c64host_ram(h, 0x1a) >> 4) * 1000 + (c64host_ram(h, 0x1a) & 15) * 100
                  + (c64host_ram(h, 0x19) >> 4) * 10 + (c64host_ram(h, 0x19) & 15);
        if (score > best) best = score;
        if (score >= 5 && !pictured) { picture("play"); pictured = 1; }
        over = strstr(text, "GAME OVER") != NULL;
    }
    c64host_joystick(h, 2, 0);
    frames(5, NULL);
    printf("  stars caught: %d\n%s", best, text);
    check("Demo: stars count, rocks end the game", best > 0 && over);
    picture("over");
    key(C64K_RETURN);
    frames(10, NULL);
    check("Demo: RETURN leads back to the title", strstr(text, "TO PLAY") != NULL);

    c64host_destroy(h);
    printf("Demo: %d failed\n", failed);
    return failed != 0;
}
