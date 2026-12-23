/*
 * test_gcr.c – GCR bit streams: encoding, track layout, back to the image,
 * error bytes.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "d64.h"
#include "gcr.h"

static int errors;

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) errors++;
}

/* SYNC marks (>= 10 one-bits) on a half track */
static int count_syncs(const gcr_disk *g, int h)
{
    long n = (long)g->len[h] * 8;
    int ones = 0, syncs = 0;
    for (long i = 0; i < n + 16; i++) {
        long k = i % n;
        if ((g->data[h][k >> 3] >> (7 - (k & 7))) & 1) ones++;
        else {
            if (ones >= 10) syncs++;
            ones = 0;
        }
    }
    return syncs;
}

static void fill(d64 *d)
{
    for (int t = 1; t <= 35; t++)
        for (int s = 0; s < d64_sectors_in(t); s++) {
            if (t == 18) continue;                  /* keep BAM and directory */
            uint8_t *p = d64_sector(d, t, s);
            for (int i = 0; i < 256; i++) p[i] = (uint8_t)(t * 7 + s * 13 + i);
        }
}

int main(void)
{
    /* 4 bytes <-> 5 GCR bytes */
    int ok = 1;
    for (int v = 0; v < 256 && ok; v++) {
        uint8_t in[4] = { (uint8_t)v, (uint8_t)(255 - v), (uint8_t)(v * 3), (uint8_t)(v ^ 0x5A) }, g5[5], out[4];
        gcr_encode4(in, g5);
        ok = gcr_decode5(g5, out) == 0 && memcmp(in, out, 4) == 0;
    }
    check(ok, "GCR: 4 bytes -> 5 -> 4 for all values");
    uint8_t zeros[4] = { 0, 0, 0, 0 }, g0[5];
    gcr_encode4(zeros, g0);
    check(g0[0] == 0x52 && g0[1] == 0x94 && g0[2] == 0xA5 && g0[3] == 0x29 && g0[4] == 0x4A,
          "GCR of 00 00 00 00 = 52 94 A5 29 4A");
    uint8_t badg[5] = { 0, 0, 0, 0, 0 }, tmp[4];
    check(gcr_decode5(badg, tmp) < 0, "invalid GCR code detected");

    d64 d = { 0 };
    d64_format(&d, "GCR TEST", "AB");
    fill(&d);
    gcr_disk *g = calloc(1, sizeof *g);
    gcr_from_d64(g, &d);
    check(g->len[0] == 7692 && g->len[2 * 17] == 7142 && g->len[2 * 24] == 6666 && g->len[2 * 34] == 6250,
          "track lengths per speed zone (7692/7142/6666/6250)");
    check(g->len[1] == 0 && g->len[2 * 35] == 0, "half tracks and track 36 empty");
    check(count_syncs(g, 0) == 42 && count_syncs(g, 2 * 34) == 34, "two SYNC marks per sector");
    uint8_t raw[10], hdr[8];
    memcpy(raw, g->data[2 * 17] + 5, 10);
    gcr_decode5(raw, hdr);
    gcr_decode5(raw + 5, hdr + 4);
    check(hdr[0] == 0x08 && hdr[2] == 0 && hdr[3] == 18 && hdr[4] == 'B' && hdr[5] == 'A' &&
          hdr[1] == (hdr[2] ^ hdr[3] ^ hdr[4] ^ hdr[5]), "header of track 18 sector 0: mark, ID, checksum");

    /* back into an image with wiped sectors */
    d64 e = { 0 };
    d64_open(&e, d.data, d.size);
    memset(e.data, 0, e.size);
    int all = 1;
    for (int t = 1; t <= 35; t++) all &= gcr_to_d64(g, &e, t) == d64_sectors_in(t);
    check(all && memcmp(d.data, e.data, d.size) == 0, "all 683 sectors decoded back, identical");

    /* the drive stops writing within the two bytes after the checksum */
    memset(e.data, 0, 256);
    memset(g->data[0] + 5 + 10 + 9 + 5 + 323, 0, 2);
    check(gcr_to_d64(g, &e, 1) == 21 && memcmp(d.data, e.data, d.size) == 0, "cut end of a written sector does not matter");

    /* image with error bytes: 23 on 1/0, 21 on track 2, 29 on 3/5 */
    size_t elen = D64_SIZE_35_ERR;
    uint8_t *img = malloc(elen);
    memcpy(img, d.data, D64_SIZE_35);
    memset(img + D64_SIZE_35, 1, 683);
    img[D64_SIZE_35 + 0] = 23;
    img[D64_SIZE_35 + 21] = 21;
    img[D64_SIZE_35 + 42 + 5] = 29;
    d64 x = { 0 };
    d64_open(&x, img, elen);
    gcr_from_d64(g, &x);
    check(gcr_to_d64(g, &x, 1) == 20, "error 23: data checksum wrong, sector not read");
    check(count_syncs(g, 2) == 0 && gcr_to_d64(g, &x, 2) == 0, "error 21: track without SYNC");
    uint8_t *p = g->data[4] + 5 + 5 * 354 + 12 * 5;     /* sector 5 header */
    memcpy(raw, p, 10);
    gcr_decode5(raw, hdr);
    gcr_decode5(raw + 5, hdr + 4);
    check(hdr[2] == 5 && hdr[4] != 'B', "error 29: header carries another ID");

    free(img);
    free(g);
    d64_free(&d);
    d64_free(&e);
    d64_free(&x);
    printf("GCR: %d failed\n", errors);
    return errors != 0;
}
