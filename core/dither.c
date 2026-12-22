/*
 * dither.c – see dither.h.
 *
 * A cell is one pixel or, in multicolor graphics, two pixels wide; comparing
 * pixels two apart finds those without knowing where the pairs start.
 *   1. Four cells in a row (or column) with alternating colors, ABAB, are
 *      dithered if the rows beside them do not repeat them: that would be
 *      stripes, such as the strokes of letters. Usual neighbors are BABA (a
 *      checkerboard) or A on one side and B on the other (a soft edge). With
 *      the same color on both sides it is a dotted line, dithered only if more
 *      of the kind follows two rows further.
 *   2. Only areas count, not single rows of four somewhere in a letter.
 *      Cells in the middle of an area belong to it (three colors meet).
 *   3. Such a cell gets the mix of the colors around it with the weights
 *      1 2 1 / 2 4 2 / 1 2 1, which makes a checkerboard perfectly even. The
 *      mix is one of light, not of pixel values, like the eye does it.
 */
#include "dither.h"
#include <math.h>
#include <string.h>

#define PAD 16                                  /* around the picture */
#define W (DITHER_MAX_W + 2 * PAD)
#define H (DITHER_MAX_H + 2 * PAD)

static uint16_t to_light[256];
static uint8_t to_value[4096 + 1];

static void tables(void)
{
    if (to_value[4096]) return;
    for (int i = 0; i < 256; i++) to_light[i] = (uint16_t)(pow(i / 255.0, 2.2) * 65535 + 0.5);
    for (int i = 0; i <= 4096; i++) to_value[i] = (uint8_t)(pow(i / 4096.0, 1 / 2.2) * 255 + 0.5);
}

/* Do the A or the B cells of ABAB go on in the row beside, with something else
 * between them? Then these are stripes. */
static inline int stripes(uint32_t a, uint32_t b, uint32_t n0, uint32_t n1, uint32_t n2, uint32_t n3)
{
    int as = (n0 == a) & (n2 == a) & (n1 != a) & (n3 != a);
    int bs = (n1 == b) & (n3 == b) & (n0 != b) & (n2 != b);
    return as | bs;
}

/* ABAB from each pixel on, in steps of `along`; across = the step to the
 * neighboring row. Marks the cells in area. */
static void find(const uint32_t *px, uint8_t *area, int w, int h, int along, int across)
{
    static _Thread_local uint8_t alt[H * W];    /* 1 = dithered, 2 = needs support */
    const int a1 = along, a2 = 2 * along, a3 = 3 * along;
    memset(alt, 0, sizeof alt);
    for (int y = PAD; y < h + PAD; y++) {
        const uint32_t *p = px + y * W, *u = p - across, *d = p + across;
        uint8_t *o = alt + y * W;
        for (int x = PAD; x < w + PAD; x++) {
            uint32_t a = p[x], b = p[x + a1];
            if (a == b || a != p[x + a2] || b != p[x + a3]) continue;
            int up = 0, down = 0, fu = 0, fd = 0;       /* cells that repeat the row, other colors */
            for (int k = 0; k < 4; k++) {
                uint32_t own = k & 1 ? b : a, cu = u[x + k * along], cd = d[x + k * along];
                up += cu == own;
                down += cd == own;
                fu += (cu != a) & (cu != b);
                fd += (cd != a) & (cd != b);
            }
            if (up > 2 || down > 2) continue;
            /* other colors on both sides: a grid or a drawing, not a mix of two */
            if (fu >= 2 && fd >= 2) continue;
            if (stripes(a, b, u[x], u[x + a1], u[x + a2], u[x + a3])
                || stripes(a, b, d[x], d[x + a1], d[x + a2], d[x + a3])) continue;
            int dotted = u[x + a1] == d[x + a1] && u[x + a2] == d[x + a2] && u[x + a1] == u[x + a2];
            o[x] = dotted ? 3 : 1;
        }
    }
    for (int y = PAD; y < h + PAD; y++)
        for (int x = PAD; x < w + PAD; x++) {
            int i = y * W + x;
            if (!alt[i]) continue;
            if (alt[i] & 2) {
                /* the same two colors alternating again two rows further? */
                int found = 0;
                for (int side = -2; side <= 2 && !found; side += 4)
                    for (int s = -1; s <= 1 && !found; s++) {
                        int j = i + side * across + s * along;
                        found = alt[j] && (px[j] == px[i] || px[j] == px[i + a1])
                                && (px[j + a1] == px[i] || px[j + a1] == px[i + a1]);
                    }
                if (!found) continue;
            }
            area[i] = area[i + a1] = area[i + a2] = area[i + a3] = 1;
        }
}

/* Drops marks that stand alone, as they happen in letters: of the 11 x 5 cells
 * around a cell at least 16 must be marked */
static void drop(uint8_t *area, int w, int h, int cell)
{
    static _Thread_local uint8_t sum[H * W];    /* marks in 11 cells side by side */
    for (int y = PAD - 2; y < h + PAD + 2; y++) {
        const uint8_t *a = area + y * W;
        uint8_t *o = sum + y * W;
        memset(o, 0, PAD);
        for (int x = PAD - 2; x < PAD; x++)
            for (int i = 1; i <= 5; i++) o[x] = (uint8_t)(o[x] + a[x + i * cell]);
        for (int x = PAD; x < w + PAD; x++) o[x] = (uint8_t)(o[x - cell] + a[x + 5 * cell] - a[x - 6 * cell]);
    }
    for (int y = PAD; y < h + PAD; y++) {
        const uint8_t *o = sum + y * W;
        for (int x = PAD; x < w + PAD; x++)
            area[y * W + x] &= o[x - 2 * W] + o[x - W] + o[x] + o[x + W] + o[x + 2 * W] >= 16;
    }
}

/* Unmarked cells between marked ones */
static void fill(const uint32_t *px, uint8_t *area, int w, int h, int cell)
{
    static _Thread_local uint8_t old[H * W];
    memcpy(old, area, sizeof old);
    for (int y = PAD; y < h + PAD; y++)
        for (int x = PAD; x < w + PAD; x++) {
            int i = y * W + x;
            if (!old[i] && old[i - cell] + old[i + cell] + old[i - W] + old[i + W] >= 3
                && px[i] != px[i - cell] && px[i] != px[i + cell]) area[i] = 1;
        }
}

/* The first cells of a plain area that has one of the mixed colors belong to
 * the transition, too: no hard edge there */
static void soften(const uint32_t *px, uint8_t *area, int w, int h, int cell)
{
    static _Thread_local uint8_t old[H * W];
    const int step[4] = { cell, -cell, W, -W };
    memcpy(old, area, sizeof old);
    for (int y = PAD; y < h + PAD; y++)
        for (int x = PAD; x < w + PAD; x++) {
            int i = y * W + x;
            if (!old[i]) continue;
            for (int k = 0; k < 4; k++) {
                int j = i + step[k];
                uint32_t c = px[j];
                if (old[j] || !c) continue;
                if (c != px[j + step[k]]) {
                    /* or a single dot in a plain area */
                    int s = k < 2 ? W : cell;
                    uint32_t around = px[j + step[k]];
                    if (px[j + s] != around || px[j - s] != around) continue;
                }
                int mixes = c == px[i];
                for (int m = 0; m < 4; m++) mixes |= old[i + step[m]] && px[i + step[m]] == c;
                if (mixes) area[j] = 1;
            }
        }
}

/* Mixed color of the cell at i */
static uint32_t mixed(const uint32_t *px, const uint8_t *area, int cell, int i)
{
    uint32_t sum[3] = { 0, 0, 0 }, n = 0, out;
    uint8_t c[4];
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            int j = i + y * W + x * cell;
            uint32_t weight = (uint32_t)((2 - (x & 1)) * (2 - (y & 1)));
            /* besides the area itself only what has one of its colors here */
            if (!area[j] && px[j] != px[i] && px[j] != px[i - cell] && px[j] != px[i + cell]
                && px[j] != px[i - W] && px[j] != px[i + W]) continue;
            if (!px[j]) continue;                               /* outside the picture */
            memcpy(c, &px[j], 4);
            for (int k = 0; k < 3; k++) sum[k] += weight * to_light[c[k]];
            n += weight;
        }
    for (int k = 0; k < 3; k++) c[k] = to_value[(sum[k] / n + 8) >> 4];
    c[3] = 0;
    memcpy(&out, c, 4);
    return out;
}

int dither_mix(const uint8_t *in, uint8_t *out, int w, int h)
{
    static _Thread_local uint32_t px[H * W];
    static _Thread_local uint8_t area[H * W];
    int count = 0;
    if (w < 1 || h < 1 || w > DITHER_MAX_W || h > DITHER_MAX_H) return 0;
    tables();
    memset(px, 0, sizeof px);
    for (int y = 0; y < h; y++) {
        uint8_t *line = (uint8_t *)&px[(y + PAD) * W + PAD];
        memcpy(line, in + y * w * 4, (size_t)w * 4);
        for (int x = 0; x < w; x++) line[x * 4 + 3] = 255;
        memcpy(out + y * w * 4, line, (size_t)w * 4);
    }
    for (int cell = 2; cell >= 1; cell--) {
        memset(area, 0, sizeof area);
        find(px, area, w, h, cell, W);
        find(px, area, w, h, W, cell);
        drop(area, w, h, cell);
        fill(px, area, w, h, cell);
        soften(px, area, w, h, cell);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                int i = (y + PAD) * W + x + PAD;
                uint8_t *o = out + (y * w + x) * 4;
                if (!area[i] || !px[i] || !o[3]) continue;
                uint32_t c = mixed(px, area, cell, i);
                memcpy(o, &c, 4);
                count++;
            }
    }
    return count;
}
