/*
 * d64.c – 1541 disk image, see d64.h.
 */
#include "d64.h"

#include <stdlib.h>
#include <string.h>

#define MAX_ENTRIES 144     /* 18 directory sectors × 8 */
#define MAX_CHAIN   800     /* guard against circular chains */

static int sectors_in(int t)
{
    return t <= 17 ? 21 : t <= 24 ? 19 : t <= 30 ? 18 : 17;
}

static uint8_t *sector(const d64 *d, int t, int s)
{
    if (!d->data || t < 1 || t > d->tracks || s < 0 || s >= sectors_in(t)) return NULL;
    long off = 0;
    for (int i = 1; i < t; i++) off += sectors_in(i);
    return d->data + (off + s) * 256;
}

int d64_sectors_in(int track)
{
    return sectors_in(track);
}

uint8_t *d64_sector(const d64 *d, int track, int s)
{
    return sector(d, track, s);
}

int d64_error_code(const d64 *d, int track, int s)
{
    uint8_t *p = sector(d, track, s);
    size_t total = d->tracks == 40 ? 768 : 683;
    if (!p || d->size != total * 257) return 1;
    return d->data[total * 256 + (size_t)(p - d->data) / 256];
}

int d64_open(d64 *d, const uint8_t *img, size_t len)
{
    int tracks;
    if (len == D64_SIZE_35 || len == D64_SIZE_35_ERR) tracks = 35;
    else if (len == D64_SIZE_40 || len == D64_SIZE_40_ERR) tracks = 40;
    else return -1;
    uint8_t *p = malloc(len);
    if (!p) return -1;
    memcpy(p, img, len);
    d->data = p;
    d->size = len;
    d->tracks = tracks;
    d->dirty = 0;
    memset(&d->drive, 0, sizeof d->drive);
    return 0;
}

void d64_free(d64 *d)
{
    for (int i = 0; i < 16; i++) free(d->drive.ch[i].buf);
    free(d->data);
    memset(d, 0, sizeof *d);
}

/* ---------- BAM ---------- */

static uint8_t *bam_entry(const d64 *d, int t)
{
    return sector(d, 18, 0) + 4 * t;            /* track 1 starts at byte 4 */
}

static int is_free(const d64 *d, int t, int s)
{
    return (bam_entry(d, t)[1 + s / 8] >> (s & 7)) & 1;
}

static void set_used(d64 *d, int t, int s, int used)
{
    if (t < 1 || t > 35) return;                /* BAM covers only 35 tracks */
    uint8_t *b = bam_entry(d, t);
    uint8_t bit = (uint8_t)(1 << (s & 7));
    int free_now = (b[1 + s / 8] & bit) != 0;
    if (used && free_now) {
        b[1 + s / 8] &= (uint8_t)~bit;
        b[0]--;
    } else if (!used && !free_now) {
        b[1 + s / 8] |= bit;
        b[0]++;
    }
}

int d64_blocks_free(const d64 *d)
{
    if (!sector(d, 18, 0)) return 0;
    int n = 0;
    for (int t = 1; t <= 35; t++)
        if (t != 18) n += bam_entry(d, t)[0];
    return n;
}

static uint8_t ascii_to_petscii(char c)
{
    if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 0x41);
    return (uint8_t)c;
}

static char petscii_to_ascii(uint8_t c)
{
    if (c >= 0x41 && c <= 0x5A) return (char)c;                  /* uppercase letters */
    if (c >= 0xC1 && c <= 0xDA) return (char)(c - 0xC1 + 'a');
    if (c >= 0x20 && c < 0x40) return (char)c;
    return '?';
}

void d64_disk_name(const d64 *d, char *out)
{
    const uint8_t *b = sector(d, 18, 0);
    int n = 0;
    if (b)
        for (int i = 0; i < 16 && b[0x90 + i] != 0xA0; i++) out[n++] = petscii_to_ascii(b[0x90 + i]);
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = 0;
}

void d64_disk_id(const d64 *d, char *out)
{
    const uint8_t *b = sector(d, 18, 0);
    out[0] = b ? petscii_to_ascii(b[0xA2]) : 0;
    out[1] = b ? petscii_to_ascii(b[0xA3]) : 0;
    out[2] = 0;
}

int d64_format(d64 *d, const char *name, const char *id)
{
    uint8_t *p = calloc(1, D64_SIZE_35);
    if (!p) return -1;
    d->data = p;
    d->size = D64_SIZE_35;
    d->tracks = 35;
    d->dirty = 0;
    memset(&d->drive, 0, sizeof d->drive);

    uint8_t *b = sector(d, 18, 0);
    b[0] = 18; b[1] = 1;                        /* first directory sector */
    b[2] = 0x41;                                /* DOS version 'A' */
    for (int t = 1; t <= 35; t++) {
        uint8_t *e = bam_entry(d, t);
        int n = sectors_in(t);
        e[0] = (uint8_t)n;
        for (int s = 0; s < n; s++) e[1 + s / 8] |= (uint8_t)(1 << (s & 7));
    }
    set_used(d, 18, 0, 1);
    set_used(d, 18, 1, 1);
    memset(b + 0x90, 0xA0, 0x1B);               /* name, ID, DOS type, padding */
    for (int i = 0; i < 16 && name && name[i]; i++) b[0x90 + i] = ascii_to_petscii(name[i]);
    b[0xA2] = ascii_to_petscii(id && id[0] ? id[0] : '0');
    b[0xA3] = ascii_to_petscii(id && id[0] && id[1] ? id[1] : '1');
    b[0xA5] = '2';
    b[0xA6] = 'A';
    uint8_t *dir = sector(d, 18, 1);
    dir[0] = 0;
    dir[1] = 0xFF;
    return 0;
}

/* ---------- Directory ---------- */

static void fill_entry(d64_entry *e, const uint8_t *raw, int t, int s, int i)
{
    e->type = raw[2];
    e->track = raw[3];
    e->sector = raw[4];
    e->namelen = 0;
    for (int k = 0; k < 16 && raw[5 + k] != 0xA0; k++) e->name[e->namelen++] = raw[5 + k];
    e->blocks = (uint16_t)(raw[30] | raw[31] << 8);
    e->dir_track = (uint8_t)t;
    e->dir_sector = (uint8_t)s;
    e->dir_index = (uint8_t)i;
}

int d64_dir(const d64 *d, d64_entry *out, int max)
{
    int n = 0, t = 18, s = 1;
    for (int guard = 0; t != 0 && guard < 40; guard++) {
        const uint8_t *sec = sector(d, t, s);
        if (!sec) break;
        for (int i = 0; i < 8 && n < max; i++)
            if (sec[i * 32 + 2] != 0) fill_entry(&out[n++], sec + i * 32, t, s, i);
        t = sec[0];
        s = sec[1];
    }
    return n;
}

/* "0:NAME,P" -> "NAME"; returns the length */
static int plain_name(const uint8_t *in, int len, uint8_t *out)
{
    int start = 0;
    for (int k = 0; k < len && k < 3; k++)
        if (in[k] == ':') { start = k + 1; break; }
    int n = 0;
    for (int k = start; k < len && in[k] != ',' && n < 16; k++) out[n++] = in[k];
    return n;
}

static int name_matches(const uint8_t *pat, int plen, const uint8_t *name, int nlen)
{
    for (int i = 0;; i++) {
        if (i < plen && pat[i] == '*') return 1;
        if (i == plen) return i == nlen;
        if (i == nlen) return 0;
        if (pat[i] != '?' && pat[i] != name[i]) return 0;
    }
}

static int usable(const d64_entry *e)
{
    return (e->type & 0x80) && (e->type & 0x07) != D64_DEL;
}

int d64_find(const d64 *d, const uint8_t *pattern, int len, d64_entry *e)
{
    uint8_t pat[16];
    int plen = plain_name(pattern, len, pat);
    if (plen == 0) return -1;
    d64_entry list[MAX_ENTRIES];
    int n = d64_dir(d, list, MAX_ENTRIES);
    for (int pass = 0; pass < 2; pass++)        /* PRG first, then any type */
        for (int i = 0; i < n; i++) {
            if (!usable(&list[i])) continue;
            if (pass == 0 && (list[i].type & 0x07) != D64_PRG) continue;
            if (name_matches(pat, plen, list[i].name, list[i].namelen)) {
                *e = list[i];
                return 0;
            }
        }
    return -1;
}

uint8_t *d64_read_file(const d64 *d, const d64_entry *e, size_t *len)
{
    size_t cap = 4096, n = 0;
    uint8_t *buf = malloc(cap);
    if (!buf) return NULL;
    int t = e->track, s = e->sector;
    for (int guard = 0; t != 0; guard++) {
        const uint8_t *sec = sector(d, t, s);
        if (!sec || guard > MAX_CHAIN) {
            free(buf);
            return NULL;
        }
        size_t used = sec[0] ? 254 : (sec[1] >= 2 ? (size_t)sec[1] - 1 : 0);
        if (n + used > cap) {
            uint8_t *nb = realloc(buf, cap *= 2);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
        }
        memcpy(buf + n, sec + 2, used);
        n += used;
        t = sec[0];
        s = sec[1];
    }
    *len = n;
    return buf;
}

/* ---------- Directory as a BASIC program ---------- */

typedef struct { uint8_t *p; size_t pos, line; } prog;

static void line_begin(prog *g, unsigned number)
{
    g->line = g->pos;
    g->pos += 2;                                /* pointer to the next line */
    g->p[g->pos++] = (uint8_t)(number & 0xFF);
    g->p[g->pos++] = (uint8_t)(number >> 8);
}

static void line_end(prog *g)
{
    g->p[g->pos++] = 0;
    unsigned next = 0x0401 + (unsigned)(g->pos - 2);
    g->p[g->line] = (uint8_t)(next & 0xFF);
    g->p[g->line + 1] = (uint8_t)(next >> 8);
}

static void put(prog *g, const char *s)
{
    while (*s) g->p[g->pos++] = (uint8_t)*s++;
}

uint8_t *d64_dir_program(const d64 *d, size_t *len)
{
    static const char *types[8] = { "DEL", "SEQ", "PRG", "USR", "REL", "???", "???", "???" };
    d64_entry list[MAX_ENTRIES];
    const uint8_t *b = sector(d, 18, 0);
    if (!b) return NULL;
    int n = d64_dir(d, list, MAX_ENTRIES);
    prog g = { malloc(2 + 40 * (size_t)(n + 2) + 2), 0, 0 };
    if (!g.p) return NULL;
    g.p[g.pos++] = 0x01;                        /* load address $0401 */
    g.p[g.pos++] = 0x04;

    line_begin(&g, 0);                          /* header: RVS "NAME" ID 2A */
    g.p[g.pos++] = 0x12;
    g.p[g.pos++] = '"';
    for (int i = 0; i < 16; i++) g.p[g.pos++] = b[0x90 + i] == 0xA0 ? ' ' : b[0x90 + i];
    g.p[g.pos++] = '"';
    g.p[g.pos++] = ' ';
    for (int i = 0xA2; i <= 0xA6; i++) g.p[g.pos++] = b[i] == 0xA0 ? ' ' : b[i];
    line_end(&g);

    for (int i = 0; i < n; i++) {
        const d64_entry *e = &list[i];
        line_begin(&g, e->blocks);
        put(&g, e->blocks < 10 ? "   " : e->blocks < 100 ? "  " : e->blocks < 1000 ? " " : "");
        g.p[g.pos++] = '"';
        memcpy(g.p + g.pos, e->name, (size_t)e->namelen);
        g.pos += (size_t)e->namelen;
        g.p[g.pos++] = '"';
        for (int k = e->namelen; k < 16; k++) g.p[g.pos++] = ' ';
        g.p[g.pos++] = (e->type & 0x80) ? ' ' : '*';
        put(&g, types[e->type & 0x07]);
        g.p[g.pos++] = (e->type & 0x40) ? '<' : ' ';
        line_end(&g);
    }

    line_begin(&g, (unsigned)d64_blocks_free(d));
    put(&g, "BLOCKS FREE.             ");
    line_end(&g);
    g.p[g.pos++] = 0;
    g.p[g.pos++] = 0;
    *len = g.pos;
    return g.p;
}

/* ---------- Saving ---------- */

static int chain_length(const d64 *d, int t, int s)
{
    int n = 0;
    while (t != 0 && n <= MAX_CHAIN) {
        const uint8_t *sec = sector(d, t, s);
        if (!sec) break;
        n++;
        t = sec[0];
        s = sec[1];
    }
    return n;
}

static void free_chain(d64 *d, int t, int s)
{
    for (int guard = 0; t != 0 && guard <= MAX_CHAIN; guard++) {
        const uint8_t *sec = sector(d, t, s);
        if (!sec) break;
        set_used(d, t, s, 0);
        t = sec[0];
        s = sec[1];
    }
}

/* next free sector: tracks from the middle (18) outwards,
 * within a track with an interleave of 10 like the 1541 */
static int alloc_sector(d64 *d, int *ti, int *last, int *t_out, int *s_out)
{
    static const int order[34] = {
        17, 19, 16, 20, 15, 21, 14, 22, 13, 23, 12, 24, 11, 25, 10, 26, 9, 27,
        8, 28, 7, 29, 6, 30, 5, 31, 4, 32, 3, 33, 2, 34, 1, 35
    };
    for (; *ti < 34; (*ti)++, *last = -10) {
        int t = order[*ti], n = sectors_in(t);
        if (bam_entry(d, t)[0] == 0) continue;
        for (int k = 0; k < n; k++) {
            int s = ((*last + 10) % n + n + k) % n;
            if (is_free(d, t, s)) {
                set_used(d, t, s, 1);
                *last = s;
                *t_out = t;
                *s_out = s;
                return 0;
            }
        }
    }
    return -1;
}

/* free directory entry; creates a new sector on track 18 if needed */
static uint8_t *dir_slot(d64 *d, int create)
{
    int t = 18, s = 1;
    uint8_t *sec = NULL;
    for (int guard = 0; t != 0 && guard < 40; guard++) {
        sec = sector(d, t, s);
        if (!sec) return NULL;
        for (int i = 0; i < 8; i++)
            if (sec[i * 32 + 2] == 0) return sec + i * 32;
        if (sec[0] == 0) break;
        t = sec[0];
        s = sec[1];
    }
    if (!sec) return NULL;
    for (int k = 1; k <= 19; k++) {                /* interleave 3 like the 1541 */
        int ns = (s + 3 * k) % 19;
        if (ns == 0 || !is_free(d, 18, ns)) continue;
        if (!create) return sec;                   /* check only: there would be room */
        set_used(d, 18, ns, 1);
        uint8_t *nsec = sector(d, 18, ns);
        memset(nsec, 0, 256);
        nsec[1] = 0xFF;
        sec[0] = 18;
        sec[1] = (uint8_t)ns;
        return nsec;
    }
    return NULL;
}

int d64_save(d64 *d, const uint8_t *name_in, int len_in, const uint8_t *data, size_t len)
{
    if (!sector(d, 18, 0)) return -1;
    if (len_in > 0 && name_in[0] == '@') { name_in++; len_in--; }
    uint8_t name[16];
    int nlen = plain_name(name_in, len_in, name);
    if (nlen == 0 || len < 2) return -2;
    for (int i = 0; i < nlen; i++)
        if (name[i] == '*' || name[i] == '?' || name[i] == ':' || name[i] == 0xA0) return -2;

    int need = (int)((len + 253) / 254);
    d64_entry old;
    int have_old = 0;
    {
        d64_entry list[MAX_ENTRIES];
        int n = d64_dir(d, list, MAX_ENTRIES);
        for (int i = 0; i < n; i++)
            if (usable(&list[i]) && list[i].namelen == nlen && !memcmp(list[i].name, name, (size_t)nlen)) {
                old = list[i];
                have_old = 1;
                break;
            }
    }
    int avail = d64_blocks_free(d) + (have_old ? chain_length(d, old.track, old.sector) : 0);
    if (avail < need) return -1;
    if (!have_old && !dir_slot(d, 0)) return -1;

    uint8_t *entry;
    if (have_old) {
        free_chain(d, old.track, old.sector);
        entry = sector(d, old.dir_track, old.dir_sector) + old.dir_index * 32;
    } else {
        entry = dir_slot(d, 1);
    }

    int ti = 0, last = -10, t0 = 0, s0 = 0;
    uint8_t *prev = NULL;
    for (int b = 0; b < need; b++) {
        int t, s;
        if (alloc_sector(d, &ti, &last, &t, &s) != 0) return -1;   /* cannot happen after the check */
        uint8_t *sec = sector(d, t, s);
        size_t off = (size_t)b * 254, chunk = len - off < 254 ? len - off : 254;
        memset(sec, 0, 256);
        memcpy(sec + 2, data + off, chunk);
        sec[0] = 0;
        sec[1] = (uint8_t)(chunk + 1);          /* last sector: index of the last byte */
        if (prev) { prev[0] = (uint8_t)t; prev[1] = (uint8_t)s; }
        else { t0 = t; s0 = s; }
        prev = sec;
    }

    memset(entry + 2, 0, 30);
    entry[2] = 0x82;                            /* PRG, closed */
    entry[3] = (uint8_t)t0;
    entry[4] = (uint8_t)s0;
    memset(entry + 5, 0xA0, 16);
    memcpy(entry + 5, name, (size_t)nlen);
    entry[30] = (uint8_t)(need & 0xFF);
    entry[31] = (uint8_t)(need >> 8);
    d->dirty = 1;
    return 0;
}
