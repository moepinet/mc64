/*
 * gcr.c – GCR bit streams of a disk (see gcr.h).
 */
#include "gcr.h"

#include <string.h>

static const uint8_t to_gcr[16] = {
    0x0A, 0x0B, 0x12, 0x13, 0x0E, 0x0F, 0x16, 0x17,
    0x09, 0x19, 0x1A, 0x1B, 0x0D, 0x1D, 0x1E, 0x15
};

static int from_gcr(int code)
{
    for (int i = 0; i < 16; i++)
        if (to_gcr[i] == code) return i;
    return -1;
}

int gcr_zone(int track)
{
    return track <= 17 ? 3 : track <= 24 ? 2 : track <= 30 ? 1 : 0;
}

int gcr_track_bytes(int track)
{
    static const int bytes[4] = { 6250, 6666, 7142, 7692 };
    return bytes[gcr_zone(track)];
}

void gcr_encode4(const uint8_t in[4], uint8_t out[5])
{
    uint64_t bits = 0;
    for (int i = 0; i < 4; i++)
        bits = bits << 10 | (uint64_t)to_gcr[in[i] >> 4] << 5 | to_gcr[in[i] & 15];
    for (int i = 4; i >= 0; i--, bits >>= 8) out[i] = (uint8_t)bits;
}

int gcr_decode5(const uint8_t in[5], uint8_t out[4])
{
    uint64_t bits = 0;
    for (int i = 0; i < 5; i++) bits = bits << 8 | in[i];
    int ok = 0;
    for (int i = 3; i >= 0; i--, bits >>= 10) {
        int lo = from_gcr((int)(bits & 31)), hi = from_gcr((int)((bits >> 5) & 31));
        if (lo < 0 || hi < 0) ok = -1;
        out[i] = (uint8_t)((hi < 0 ? 0 : hi) << 4 | (lo < 0 ? 0 : lo));
    }
    return ok;
}

/* plain bytes (a multiple of 4) as GCR at p */
static uint8_t *put_gcr(uint8_t *p, const uint8_t *in, int n)
{
    for (int i = 0; i < n; i += 4, p += 5) gcr_encode4(in + i, p);
    return p;
}

static uint8_t *put_fill(uint8_t *p, uint8_t v, int n)
{
    memset(p, v, (size_t)n);
    return p + n;
}

static void write_track(gcr_disk *g, const d64 *d, int t, const uint8_t id[2])
{
    int h = 2 * (t - 1);
    int ns = d64_sectors_in(t), cap = gcr_track_bytes(t);
    uint8_t *start = g->data[h], *p = start;
    int gap = (cap - ns * 354) / ns;
    int nosync = 0;
    for (int s = 0; s < ns; s++)
        if (d64_error_code(d, t, s) == 21) nosync = 1;
    for (int s = 0; s < ns; s++) {
        int err = d64_error_code(d, t, s);
        const uint8_t *src = d64_sector(d, t, s);
        uint8_t hdr[8] = { 0x08, 0, (uint8_t)s, (uint8_t)t, id[1], id[0], 0x0F, 0x0F };
        if (err == 29) hdr[4] ^= 0xFF;                      /* other disk ID */
        hdr[1] = (uint8_t)(hdr[2] ^ hdr[3] ^ hdr[4] ^ hdr[5]);
        if (err == 27) hdr[1] ^= 0xFF;                      /* header checksum */
        if (err == 20) hdr[0] = 0x00;                       /* no header mark */
        uint8_t blk[260];
        blk[0] = err == 22 ? 0x00 : 0x07;                   /* data block mark */
        uint8_t sum = 0;
        for (int i = 0; i < 256; i++) sum ^= (blk[1 + i] = src ? src[i] : 0);
        blk[257] = err == 23 ? (uint8_t)~sum : sum;         /* data checksum */
        blk[258] = blk[259] = 0;
        p = put_fill(p, nosync ? 0x55 : 0xFF, 5);
        p = put_gcr(p, hdr, 8);
        p = put_fill(p, 0x55, 9);
        p = put_fill(p, nosync ? 0x55 : 0xFF, 5);
        p = put_gcr(p, blk, 260);
        p = put_fill(p, 0x55, gap);
    }
    put_fill(p, 0x55, cap - (int)(p - start));
    g->len[h] = (uint16_t)cap;
    g->dirty[h] = 0;
}

void gcr_from_d64(gcr_disk *g, const d64 *d)
{
    memset(g->len, 0, sizeof g->len);
    memset(g->dirty, 0, sizeof g->dirty);
    const uint8_t *bam = d64_sector(d, 18, 0);
    uint8_t id[2] = { bam ? bam[0xA2] : '0', bam ? bam[0xA3] : '0' };
    for (int t = 1; t <= d->tracks && 2 * (t - 1) < GCR_HALFTRACKS; t++) write_track(g, d, t, id);
}

/* --- decoding --- */

static int bit_at(const uint8_t *data, long nbits, long i)
{
    i %= nbits;
    return (data[i >> 3] >> (7 - (i & 7))) & 1;
}

/* reads n bytes starting at bit position pos (wrapping) */
static void read_bytes(const uint8_t *data, long nbits, long pos, uint8_t *out, int n)
{
    for (int k = 0; k < n; k++) {
        int v = 0;
        for (int b = 0; b < 8; b++) v = v << 1 | bit_at(data, nbits, pos++);
        out[k] = (uint8_t)v;
    }
}

/* position of the first bit after the next SYNC (>= 10 one-bits) from pos,
 * -1 if none within one revolution */
static long next_sync(const uint8_t *data, long nbits, long pos)
{
    int ones = 0;
    for (long i = 0; i < 2 * nbits; i++) {
        if (bit_at(data, nbits, pos + i)) ones++;
        else {
            if (ones >= 10) return (pos + i) % nbits;
            ones = 0;
        }
    }
    return -1;
}

int gcr_to_d64(const gcr_disk *g, d64 *d, int track)
{
    int h = 2 * (track - 1);
    if (h < 0 || h >= GCR_HALFTRACKS || !g->len[h]) return 0;
    const uint8_t *data = g->data[h];
    long nbits = (long)g->len[h] * 8;
    int ns = d64_sectors_in(track), found = 0;
    uint8_t seen[21] = { 0 };
    long pos = 0;
    for (long scanned = 0; scanned < nbits + 8 * 400;) {
        long s1 = next_sync(data, nbits, pos);
        if (s1 < 0) break;
        scanned += (s1 - pos + nbits) % nbits + 1;
        pos = s1;
        uint8_t raw[10], hdr[8];
        read_bytes(data, nbits, pos, raw, 10);
        if (gcr_decode5(raw, hdr) < 0 || gcr_decode5(raw + 5, hdr + 4) < 0 || hdr[0] != 0x08) continue;
        if ((hdr[1] ^ hdr[2] ^ hdr[3] ^ hdr[4] ^ hdr[5]) != 0 || hdr[3] != track || hdr[2] >= ns) continue;
        long s2 = next_sync(data, nbits, pos + 80);
        if (s2 < 0) break;
        uint8_t graw[325], blk[260];
        read_bytes(data, nbits, s2, graw, 325);
        /* The last two bytes say nothing, and the drive stops writing before
         * they are complete: put zeros there. */
        graw[322] = (uint8_t)((graw[322] & 0xF0) | 0x05);
        graw[323] = 0x29;
        graw[324] = 0x4A;
        int bad = 0;
        for (int i = 0; i < 65; i++) bad |= gcr_decode5(graw + 5 * i, blk + 4 * i) < 0;
        uint8_t sum = 0;
        for (int i = 1; i <= 256; i++) sum ^= blk[i];
        if (bad || blk[0] != 0x07 || sum != blk[257]) continue;
        uint8_t *dst = d64_sector(d, track, hdr[2]);
        if (dst && !seen[hdr[2]]) {
            memcpy(dst, blk + 1, 256);
            seen[hdr[2]] = 1;
            found++;
        }
        if (found == ns) break;
    }
    return found;
}
