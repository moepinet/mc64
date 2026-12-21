/*
 * t64.c – T64 tape images (see t64.h).
 */
#include "t64.h"

#include <string.h>

static int is_t64(const uint8_t *img, size_t len)
{
    return img && len >= 64 && memcmp(img, "C64", 3) == 0;
}

static int padding(uint8_t c)
{
    return c == 0x20 || c == 0xA0 || c == 0x00;
}

int t64_dir(const uint8_t *img, size_t len, t64_entry *out, int max)
{
    if (!is_t64(img, len) || max <= 0) return -1;
    size_t entries = (size_t)(img[0x22] | img[0x23] << 8);
    if (entries == 0) entries = 1;                      /* some images say 0 */
    if (64 + 32 * entries > len) entries = (len - 64) / 32;
    int n = 0;
    for (size_t i = 0; i < entries && n < max; i++) {
        const uint8_t *d = img + 64 + 32 * i;
        if (d[0] == 0) continue;                        /* free slot */
        uint32_t off = (uint32_t)d[8] | (uint32_t)d[9] << 8 | (uint32_t)d[10] << 16 |
                       (uint32_t)d[11] << 24;
        if (off < 64 || off >= len) continue;
        t64_entry *e = &out[n++];
        uint16_t start = (uint16_t)(d[2] | d[3] << 8), end = (uint16_t)(d[4] | d[5] << 8);
        e->start = start;
        e->offset = off;
        e->size = end > start ? (uint32_t)(end - start) : 0;
        int nl = 16;
        while (nl > 0 && padding(d[16 + nl - 1])) nl--;
        memcpy(e->name, d + 16, 16);
        e->name_len = nl;
    }
    /* the data ends at the next entry's data or at the end of the image */
    for (int i = 0; i < n; i++) {
        uint32_t limit = (uint32_t)len;
        for (int j = 0; j < n; j++)
            if (out[j].offset > out[i].offset && out[j].offset < limit) limit = out[j].offset;
        uint32_t avail = limit - out[i].offset;
        if (out[i].size == 0 || out[i].size > avail) out[i].size = avail;
        if (out[i].start + out[i].size > 0x10000) out[i].size = 0x10000u - out[i].start;
    }
    return n > 0 ? n : -1;
}

int t64_tape_name(const uint8_t *img, size_t len, char *out, size_t outlen)
{
    if (!is_t64(img, len) || outlen == 0) return 0;
    int nl = 24;
    while (nl > 0 && padding(img[0x28 + nl - 1])) nl--;
    size_t k = 0;
    for (int i = 0; i < nl && k + 1 < outlen; i++) {
        uint8_t c = img[0x28 + i];
        out[k++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[k] = 0;
    return 1;
}

int t64_find(const t64_entry *dir, int n, const uint8_t *name, int len)
{
    if (n <= 0) return -1;
    if (len <= 0) return 0;
    for (int i = 0; i < n; i++) {
        int ok = 1;
        for (int k = 0; k < len && ok; k++) {
            if (name[k] == '*') return i;
            if (k >= dir[i].name_len || (name[k] != '?' && name[k] != dir[i].name[k])) ok = 0;
        }
        if (ok) return i;
    }
    return -1;
}
