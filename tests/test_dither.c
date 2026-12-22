/* test_dither.c – mixed colors: checkerboards are mixed, everything else stays */
#include "dither.h"
#include <stdio.h>
#include <string.h>

enum { W = 64, H = 48 };
static uint8_t in[H][W][4], out[H][W][4];
static int failed;

static void check(int ok, const char *what)
{
    printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) failed = 1;
}

static void put(int x, int y, int value)
{
    memset(in[y][x], value, 3);
    in[y][x][3] = 255;
}

static void clear(void)
{
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) put(x, y, 40);
}

static int unchanged(void) { return !memcmp(in, out, sizeof in); }

int main(void)
{
    /* checkerboard of single and of double-width pixels, 24 x 20 pixels */
    for (int cell = 1; cell <= 2; cell++) {
        clear();
        for (int y = 10; y < 30; y++)
            for (int x = 20; x < 44; x++) put(x, y, (x / cell + y) & 1 ? 200 : 40);
        dither_mix(in[0][0], out[0][0], W, H);
        int even = 1, alpha = 1;
        for (int y = 13; y < 27; y++)
            for (int x = 26; x < 38; x++) {
                even &= !memcmp(out[y][x], out[20][30], 4);
                alpha &= out[y][x][3] == 0;
            }
        check(even && alpha, cell == 1 ? "checkerboard becomes one color" : "double-width checkerboard, too");
        /* half the light of 200 and 40: (0.5 * (200^2.2 + 40^2.2))^(1/2.2) = 148 */
        check(out[20][30][0] >= 146 && out[20][30][0] <= 150, "the mix is one of light");
        check(!memcmp(out[2][2], in[2][2], 4) && out[2][2][3] == 255, "outside nothing changes");
    }

    clear();
    check(dither_mix(in[0][0], out[0][0], W, H) == 0 && unchanged(), "plain area stays");

    clear();
    for (int y = 10; y < 30; y++) for (int x = 20; x < 44; x += 2) put(x, y, 200);
    check(dither_mix(in[0][0], out[0][0], W, H) == 0 && unchanged(), "upright stripes stay");

    clear();
    for (int y = 10; y < 30; y += 2) for (int x = 20; x < 44; x++) put(x, y, 200);
    check(dither_mix(in[0][0], out[0][0], W, H) == 0 && unchanged(), "level stripes stay");

    /* the letters M, W and X, 8 x 8 */
    static const uint8_t letters[3][8] = {
        { 0x63, 0x77, 0x7f, 0x6b, 0x63, 0x63, 0x63, 0 }, { 0x63, 0x63, 0x63, 0x6b, 0x7f, 0x77, 0x63, 0 },
        { 0x66, 0x66, 0x3c, 0x18, 0x3c, 0x66, 0x66, 0 } };
    clear();
    for (int i = 0; i < 24; i++)
        for (int x = 0; x < 8; x++)
            if (letters[i / 8][i % 8] >> (7 - x) & 1) put(16 + i / 8 * 8 + x, 20 + i % 8, 200);
    check(dither_mix(in[0][0], out[0][0], W, H) == 0 && unchanged(), "letters stay");

    check(dither_mix(in[0][0], out[0][0], DITHER_MAX_W + 1, H) == 0, "too large a picture is refused");
    return failed;
}
