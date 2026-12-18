/*
 * vic6569.c – MOS 6569 VIC-II (PAL) nach Christian Bauer.
 *
 * Ablauf eines Takts (vic_tick):
 *   1. Takt/Zeile weiterschalten, Raster-IRQ (Zeile 0: erst in Takt 2)
 *   2. Badline-Bedingung, Display/Idle, Sprite-Regeln 1-7. Abweichung von
 *      Bauers Regel 7: in Takt 16 endet nur die DMA; die Anzeige endet erst
 *      in Takt 58 (sonst fehlte die 21. Spritezeile rechts von Takt 16).
 *   3. Speicherzugriffe: p/s (Sprites), g (Grafik, Takt 16-55),
 *      c (Videomatrix, Takt 15-54 nur in Badlines)
 *   4. BA berechnen (Badline: Takt 12-54; Sprite n: 3 Takte vor seinem
 *      p-Zugriff bis zum Ende seiner s-Zugriffe)
 *   5. 8 Pixel ausgeben: Rand-Flipflops, Grafik, Sprites, Kollisionen
 *
 * Die g-Zugriffe schreiben ihre 8 Pixel in einen Zeilenpuffer nach X
 * (Spalte c ab X = 24 + 8c + XSCROLL). Hintergrundfarben werden erst bei
 * der Ausgabe aufgelöst, damit Registerwechsel mitten in der Zeile wirken.
 */
#include "vic6569.h"

#include <string.h>

const uint8_t vic_palette[16][3] = {
    { 0x00, 0x00, 0x00 }, { 0xFF, 0xFF, 0xFF }, { 0x68, 0x37, 0x2B }, { 0x70, 0xA4, 0xB2 },
    { 0x6F, 0x3D, 0x86 }, { 0x58, 0x8D, 0x43 }, { 0x35, 0x28, 0x79 }, { 0xB8, 0xC7, 0x6F },
    { 0x6F, 0x4F, 0x25 }, { 0x43, 0x39, 0x00 }, { 0x9A, 0x67, 0x59 }, { 0x44, 0x44, 0x44 },
    { 0x6C, 0x6C, 0x6C }, { 0x9A, 0xD2, 0x84 }, { 0x6C, 0x5E, 0xB5 }, { 0x95, 0x95, 0x95 },
};

/* Takt des p-Zugriffs je Sprite (6569) */
static const uint8_t sprite_pcycle[8] = { 58, 60, 62, 1, 3, 5, 7, 9 };

static uint8_t ba_sprite[VIC_CYCLES + 1];   /* Sprites, die in Takt c BA brauchen */
static int8_t sp_first[VIC_CYCLES + 1];     /* Takt mit p- und erstem s-Zugriff */
static int8_t sp_second[VIC_CYCLES + 1];    /* Takt mit zweitem und drittem s-Zugriff */

static void init_tables(void)
{
    memset(ba_sprite, 0, sizeof ba_sprite);
    memset(sp_first, -1, sizeof sp_first);
    memset(sp_second, -1, sizeof sp_second);
    for (int n = 0; n < 8; n++) {
        int p = sprite_pcycle[n];
        sp_first[p] = (int8_t)n;
        sp_second[p % VIC_CYCLES + 1] = (int8_t)n;
        for (int k = -3; k <= 1; k++) {
            int c = ((p - 1 + k) % VIC_CYCLES + VIC_CYCLES) % VIC_CYCLES + 1;
            ba_sprite[c] |= (uint8_t)(1 << n);
        }
    }
}

int vic_fb_column(int x)
{
    return (x - 0x194 + VIC_LINE_PIXELS) % VIC_LINE_PIXELS;
}

static inline int cycle_x(int cycle)
{
    return (0x194 + 8 * (cycle - 1)) % VIC_LINE_PIXELS;
}

static void update_irq(vic6569 *v)
{
    v->irq = (v->irq_latch & v->reg[0x1A] & 0x0F) != 0;
}

/* Raster-IRQ bei der Flanke "Zeile == Vergleichswert" */
static void raster_compare(vic6569 *v)
{
    int match = v->raster == v->raster_cmp;
    if (match && !v->raster_match) {
        v->irq_latch |= 0x01;
        update_irq(v);
    }
    v->raster_match = (uint8_t)match;
}

/* ---------- Sprites ---------- */

static void sprite_dma_check(vic6569 *v)          /* Regel 3, Takt 55 und 56 */
{
    for (int n = 0; n < 8; n++) {
        uint8_t bit = (uint8_t)(1 << n);
        if ((v->reg[0x15] & bit) && v->reg[1 + 2 * n] == (v->raster & 0xFF) && !(v->dma & bit)) {
            v->dma |= bit;
            v->mcbase[n] = 0;
            if (v->reg[0x17] & bit) v->exp_ff &= (uint8_t)~bit;
        }
    }
}

static uint8_t s_access(vic6569 *v, int n)
{
    uint8_t d = v->mem(v->ctx, (uint16_t)(v->ptr[n] << 6 | v->mc[n]));
    v->mc[n] = (v->mc[n] + 1) & 0x3F;
    return d;
}

/* ---------- Grafik ---------- */

static void g_access(vic6569 *v)
{
    uint8_t d011 = v->reg[0x11], d016 = v->reg[0x16], d018 = v->reg[0x18];
    int ecm = (d011 >> 6) & 1, bmm = (d011 >> 5) & 1, mcm = (d016 >> 4) & 1;
    uint16_t cdata = 0, addr;
    if (v->display) {
        cdata = v->matrix[v->vmli];
        if (bmm) addr = (uint16_t)(((d018 & 0x08) << 10) | (v->vc << 3) | v->rc);
        else     addr = (uint16_t)(((d018 & 0x0E) << 10) | ((cdata & 0xFF) << 3) | v->rc);
        if (ecm) addr &= 0x39FF;
        v->vc = (v->vc + 1) & 0x3FF;
        v->vmli = (v->vmli + 1) & 0x3F;
    } else {
        addr = ecm ? 0x39FF : 0x3FFF;           /* Idle: c-Daten sind 0 */
    }
    uint8_t g = v->mem(v->ctx, addr);
    uint8_t cc = (cdata >> 8) & 0x0F;           /* Farb-RAM */
    uint8_t hi = (cdata >> 4) & 0x0F, lo = cdata & 0x0F;
    int mode = ecm << 2 | bmm << 1 | mcm;
    int x0 = 24 + (v->cycle - 16) * 8 + (d016 & 0x07);

    for (int i = 0; i < 8; i++) {
        int bit = (g >> (7 - i)) & 1;
        int pair = (g >> (6 - (i & 6))) & 3;
        uint8_t col, fg;
        switch (mode) {
        case 0:  /* Standard-Text */
            col = bit ? cc : 16; fg = (uint8_t)bit; break;
        case 1:  /* Multicolor-Text */
            if (cc & 0x08) {
                col = pair == 0 ? 16 : pair == 1 ? 17 : pair == 2 ? 18 : (cc & 0x07);
                fg = pair >= 2;
            } else {
                col = bit ? (cc & 0x07) : 16; fg = (uint8_t)bit;
            }
            break;
        case 2:  /* Standard-Bitmap */
            col = bit ? hi : lo; fg = (uint8_t)bit; break;
        case 3:  /* Multicolor-Bitmap */
            col = pair == 0 ? 16 : pair == 1 ? hi : pair == 2 ? lo : cc;
            fg = pair >= 2; break;
        case 4:  /* ECM-Text */
            col = bit ? cc : (uint8_t)(16 + ((cdata >> 6) & 3)); fg = (uint8_t)bit; break;
        case 5:  /* ungültig: schwarz, Vordergrund wie Multicolor-Text */
            col = 0; fg = (cc & 0x08) ? pair >= 2 : (uint8_t)bit; break;
        case 6:  /* ungültig: schwarz, wie Bitmap */
            col = 0; fg = (uint8_t)bit; break;
        default: /* ungültig: schwarz, wie Multicolor-Bitmap */
            col = 0; fg = pair >= 2; break;
        }
        v->gfx_col[x0 + i] = col;
        v->gfx_fg[x0 + i] = fg;
    }
}

static void c_access(vic6569 *v)
{
    uint16_t vm = (uint16_t)((v->reg[0x18] & 0xF0) << 6);
    uint8_t ch = v->mem(v->ctx, (uint16_t)(vm | v->vc));
    v->matrix[v->vmli] = (uint16_t)((v->color_ram[v->vc] & 0x0F) << 8 | ch);
}

/* ---------- Ausgabe ---------- */

static void output_pixels(vic6569 *v)
{
    uint8_t d011 = v->reg[0x11], d016 = v->reg[0x16];
    int top = (d011 & 0x08) ? 51 : 55, bottom = (d011 & 0x08) ? 251 : 247;
    int left = (d016 & 0x08) ? 24 : 31, right = (d016 & 0x08) ? 344 : 335;
    int x = cycle_x(v->cycle);
    uint8_t *out = &v->fb[v->cur][v->raster * VIC_LINE_PIXELS + (v->cycle - 1) * 8];
    uint8_t shifting = 0;
    for (int n = 0; n < 8; n++) if (v->spos[n] >= 0) shifting |= (uint8_t)(1 << n);

    for (int i = 0; i < 8; i++, x = (x + 1) % VIC_LINE_PIXELS) {
        /* Rand-Flipflops (Bauer 3.9, Regeln 1, 4, 5, 6) */
        if (x == right) v->main_ff = 1;
        if (x == left) {
            if (v->raster == bottom) v->vert_ff = 1;
            else if (v->raster == top && (d011 & 0x10)) v->vert_ff = 0;
            if (!v->vert_ff) v->main_ff = 0;
        }

        uint8_t gc = v->gfx_col[x], fg = v->gfx_fg[x];
        v->gfx_col[x] = 16;                     /* frei für die nächste Zeile */
        v->gfx_fg[x] = 0;
        uint8_t col = gc >= 16 ? (v->reg[0x21 + gc - 16] & 0x0F) : gc;

        if (v->disp | shifting) {
            uint8_t hit = 0;
            int first = -1, scol = 0;
            for (int n = 0; n < 8; n++) {
                uint8_t bit = (uint8_t)(1 << n);
                int p = v->spos[n];
                if (p < 0) {
                    if (!(v->disp & bit)) continue;
                    int sx = v->reg[2 * n] | ((v->reg[0x10] & bit) ? 0x100 : 0);
                    if (x != sx) continue;
                    p = 0;
                    v->shift[n] = v->sdata[n];
                    shifting |= bit;
                }
                int xe = (v->reg[0x1D] & bit) != 0;
                int bp = xe ? p >> 1 : p;
                int c = -1;
                if (v->reg[0x1C] & bit) {
                    int b2 = (int)(v->shift[n] >> (22 - 2 * (bp >> 1))) & 3;
                    if (b2 == 1) c = v->reg[0x25];
                    else if (b2 == 2) c = v->reg[0x27 + n];
                    else if (b2 == 3) c = v->reg[0x26];
                } else if ((v->shift[n] >> (23 - bp)) & 1) {
                    c = v->reg[0x27 + n];
                }
                p++;
                if (p >= (xe ? 48 : 24)) { p = -1; shifting &= (uint8_t)~bit; }
                v->spos[n] = (int16_t)p;
                if (c >= 0) {
                    hit |= bit;
                    if (first < 0) { first = n; scol = c & 0x0F; }
                }
            }
            if (hit) {
                if (hit & (hit - 1)) {                      /* Sprite-Sprite */
                    if (!v->ss_coll) { v->irq_latch |= 0x04; update_irq(v); }
                    v->ss_coll |= hit;
                }
                if (fg) {                                   /* Sprite-Grafik */
                    if (!v->sb_coll) { v->irq_latch |= 0x02; update_irq(v); }
                    v->sb_coll |= hit;
                }
                if (!(fg && (v->reg[0x1B] & (1 << first)))) col = (uint8_t)scol;
            }
        }
        out[i] = v->main_ff ? (v->reg[0x20] & 0x0F) : col;
    }
}

/* ---------- Takt ---------- */

void vic_tick(vic6569 *v)
{
    if (++v->cycle > VIC_CYCLES) {
        v->cycle = 1;
        if (++v->raster >= VIC_LINES) {
            v->raster = 0;
            v->cur ^= 1;                        /* fertiges Bild umschalten */
            v->frames++;
            v->den_latch = 0;
            v->vcbase = 0;                      /* Bauer: in Zeile 0 */
        }
        if (v->raster != 0) raster_compare(v);
    } else if (v->cycle == 2 && v->raster == 0) {
        raster_compare(v);
    }

    int c = v->cycle;
    uint8_t d011 = v->reg[0x11];
    if (v->raster == 0x30 && (d011 & 0x10)) v->den_latch = 1;
    v->badline = v->raster >= 0x30 && v->raster <= 0xF7
                 && (v->raster & 7) == (d011 & 7) && v->den_latch;
    if (v->badline) v->display = 1;

    v->exp_ff |= (uint8_t)~v->reg[0x17];         /* Sprite-Regel 1 */

    switch (c) {
    case 14:
        v->vc = v->vcbase;
        v->vmli = 0;
        if (v->badline) v->rc = 0;
        break;
    case 15:                                     /* Regel 6 */
        for (int n = 0; n < 8; n++)
            if ((v->dma & v->exp_ff) & (1 << n)) v->mcbase[n] = (v->mcbase[n] + 2) & 0x3F;
        break;
    case 16:                                     /* Regel 7 */
        for (int n = 0; n < 8; n++) {
            uint8_t bit = (uint8_t)(1 << n);
            if (!(v->dma & bit)) continue;
            if (v->exp_ff & bit) v->mcbase[n] = (v->mcbase[n] + 1) & 0x3F;
            if (v->mcbase[n] == 63) v->dma &= (uint8_t)~bit;
        }
        break;
    case 55:
        v->exp_ff ^= v->reg[0x17];               /* Regel 2 */
        sprite_dma_check(v);                     /* Regel 3 */
        break;
    case 56:
        sprite_dma_check(v);
        break;
    case 58:
        for (int n = 0; n < 8; n++) {            /* Regel 4 */
            uint8_t bit = (uint8_t)(1 << n);
            v->mc[n] = v->mcbase[n];
            if (!(v->dma & bit)) v->disp &= (uint8_t)~bit;
            else if (v->reg[1 + 2 * n] == (v->raster & 0xFF)) v->disp |= bit;
        }
        if (v->rc == 7) {
            v->vcbase = v->vc;
            if (!v->badline) v->display = 0;
        }
        if (v->display) v->rc = (v->rc + 1) & 7;
        break;
    case 63: {                                   /* Rand-Regeln 2 und 3 */
        int top = (d011 & 0x08) ? 51 : 55, bottom = (d011 & 0x08) ? 251 : 247;
        if (v->raster == bottom) v->vert_ff = 1;
        else if (v->raster == top && (d011 & 0x10)) v->vert_ff = 0;
        break;
    }
    default:
        break;
    }

    /* Speicherzugriffe der Sprites */
    int n = sp_first[c];
    if (n >= 0) {
        uint16_t vm = (uint16_t)((v->reg[0x18] & 0xF0) << 6);
        v->ptr[n] = v->mem(v->ctx, (uint16_t)(vm | 0x3F8 | n));
        if (v->dma & (1 << n)) v->sdata[n] = (uint32_t)s_access(v, n) << 16;
    }
    n = sp_second[c];
    if (n >= 0 && (v->dma & (1 << n))) {
        v->sdata[n] |= (uint32_t)s_access(v, n) << 8;
        v->sdata[n] |= s_access(v, n);
    }

    /* Grafik und Videomatrix */
    if (c >= 16 && c <= 55) g_access(v);
    if (v->badline && c >= 15 && c <= 54) c_access(v);

    v->ba = (v->badline && c >= 12 && c <= 54) || (v->dma & ba_sprite[c]);

    output_pixels(v);
}

/* ---------- Register ---------- */

uint8_t vic_peek(const vic6569 *v, uint8_t r)
{
    r &= 0x3F;
    switch (r) {
    case 0x11: return (uint8_t)((v->reg[0x11] & 0x7F) | ((v->raster & 0x100) >> 1));
    case 0x12: return (uint8_t)(v->raster & 0xFF);
    case 0x13: case 0x14: return 0x00;          /* Lightpen: nicht angeschlossen */
    case 0x16: return (uint8_t)(v->reg[0x16] | 0xC0);
    case 0x18: return (uint8_t)(v->reg[0x18] | 0x01);
    case 0x19: return (uint8_t)(v->irq_latch | 0x70 | (v->irq ? 0x80 : 0));
    case 0x1A: return (uint8_t)(v->reg[0x1A] | 0xF0);
    case 0x1E: return v->ss_coll;
    case 0x1F: return v->sb_coll;
    default:
        if (r >= 0x2F) return 0xFF;
        if (r >= 0x20) return (uint8_t)(v->reg[r] | 0xF0);
        return v->reg[r];
    }
}

uint8_t vic_read(vic6569 *v, uint8_t r)
{
    uint8_t val = vic_peek(v, r);
    r &= 0x3F;
    if (r == 0x1E) v->ss_coll = 0;
    if (r == 0x1F) v->sb_coll = 0;
    return val;
}

void vic_write(vic6569 *v, uint8_t r, uint8_t val)
{
    r &= 0x3F;
    switch (r) {
    case 0x11:
        v->reg[0x11] = val;
        v->raster_cmp = (uint16_t)((v->raster_cmp & 0xFF) | ((val & 0x80) << 1));
        raster_compare(v);
        break;
    case 0x12:
        v->raster_cmp = (uint16_t)((v->raster_cmp & 0x100) | val);
        raster_compare(v);
        break;
    case 0x19:
        v->irq_latch &= (uint8_t)~(val & 0x0F);
        update_irq(v);
        break;
    case 0x1A:
        v->reg[0x1A] = val & 0x0F;
        update_irq(v);
        break;
    case 0x1E: case 0x1F:
        break;
    default:
        if (r < 0x2F) v->reg[r] = val;
        break;
    }
}

/* ---------- Verwaltung ---------- */

void vic_init(vic6569 *v, vic_mem_fn mem, void *ctx, const uint8_t *color_ram)
{
    init_tables();
    memset(v, 0, sizeof *v);
    v->mem = mem;
    v->ctx = ctx;
    v->color_ram = color_ram;
    vic_reset(v);
}

void vic_reset(vic6569 *v)
{
    memset(v->reg, 0, sizeof v->reg);
    v->raster = 0;
    v->cycle = 0;
    v->raster_cmp = 0;
    v->raster_match = 0;
    v->irq_latch = 0;
    v->irq = 0;
    v->vc = v->vcbase = 0;
    v->rc = v->vmli = 0;
    v->display = v->badline = v->den_latch = 0;
    v->ba = 0;
    v->main_ff = v->vert_ff = 1;
    v->exp_ff = 0xFF;
    v->dma = v->disp = 0;
    v->ss_coll = v->sb_coll = 0;
    for (int n = 0; n < 8; n++) {
        v->spos[n] = -1;
        v->mc[n] = v->mcbase[n] = 0;
        v->sdata[n] = 0;
    }
    memset(v->gfx_col, 16, sizeof v->gfx_col);
    memset(v->gfx_fg, 0, sizeof v->gfx_fg);
}

const uint8_t *vic_frame(const vic6569 *v)
{
    return v->fb[v->cur ^ 1];
}
