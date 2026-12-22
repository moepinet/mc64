/*
 * vic6569.c – MOS 6569 (PAL) and 6567R8 (NTSC) VIC-II after Christian Bauer.
 *
 * Sequence of one cycle (vic_tick):
 *   1. Advance cycle/line, raster IRQ (line 0: only in cycle 2)
 *   2. Badline condition, display/idle, sprite rules 1-7. Deviation from
 *      Bauer's rule 7: in cycle 16 only the DMA ends; the display ends only
 *      in cycle 58 (otherwise the 21st sprite line right of cycle 16 would
 *      be missing).
 *   3. Memory accesses: p/s (sprites), g (graphics, cycles 16-55),
 *      c (video matrix, cycles 15-54, badlines only)
 *   4. Compute BA (badline: cycles 12-54; sprite n: 3 cycles before its
 *      p access until the end of its s accesses). The VIC owns the bus
 *      only after 3 cycles of BA low: until then a c access reads $FF
 *      (character $FF, colour $F; the "FLI bug" of a badline in mid-line).
 *   5. Output 8 pixels: border flip-flops, graphics, sprites, collisions
 *
 * The g accesses write their 8 pixels into a line buffer by X
 * (column c from X = 24 + 8c + XSCROLL). Background colours are resolved
 * only at output time, so register changes in mid-line take effect.
 *
 * The 6567R8 has two more cycles at the end of the line: sprites 0-2 are
 * fetched two cycles later, everything in the display window is the same.
 * X runs up to $1FF there and stands still for one cycle ($184) near the end.
 */
#include "vic6569.h"

#include <string.h>

const uint8_t vic_palette[16][3] = {
    { 0x00, 0x00, 0x00 }, { 0xFF, 0xFF, 0xFF }, { 0x68, 0x37, 0x2B }, { 0x70, 0xA4, 0xB2 },
    { 0x6F, 0x3D, 0x86 }, { 0x58, 0x8D, 0x43 }, { 0x35, 0x28, 0x79 }, { 0xB8, 0xC7, 0x6F },
    { 0x6F, 0x4F, 0x25 }, { 0x43, 0x39, 0x00 }, { 0x9A, 0x67, 0x59 }, { 0x44, 0x44, 0x44 },
    { 0x6C, 0x6C, 0x6C }, { 0x9A, 0xD2, 0x84 }, { 0x6C, 0x5E, 0xB5 }, { 0x95, 0x95, 0x95 },
};

/* What differs between the chips: [0] 6569, [1] 6567R8 */
static const uint8_t line_cycles[2] = { VIC_CYCLES, VIC_NTSC_CYCLES };
static const uint16_t frame_lines[2] = { VIC_LINES, VIC_NTSC_LINES };
/* cycle of the p access per sprite */
static const uint8_t sprite_pcycle[2][8] = {
    { 58, 60, 62, 1, 3, 5, 7, 9 }, { 60, 62, 64, 1, 3, 5, 7, 9 },
};
#define NTSC_BOTTOM 25              /* lines 0-24 are shown below line 262 */

static uint8_t ba_sprite[2][VIC_NTSC_CYCLES + 1];   /* sprites that need BA in cycle c */
static int8_t sp_first[2][VIC_NTSC_CYCLES + 1];     /* cycle with p and first s access */
static int8_t sp_second[2][VIC_NTSC_CYCLES + 1];    /* cycle with second and third s access */

static void init_tables(void)
{
    memset(ba_sprite, 0, sizeof ba_sprite);
    memset(sp_first, -1, sizeof sp_first);
    memset(sp_second, -1, sizeof sp_second);
    for (int t = 0; t < 2; t++) {
        const int cycles = line_cycles[t];
        for (int n = 0; n < 8; n++) {
            int p = sprite_pcycle[t][n];
            sp_first[t][p] = (int8_t)n;
            sp_second[t][p % cycles + 1] = (int8_t)n;
            for (int k = -3; k <= 1; k++) {
                int c = ((p - 1 + k) % cycles + cycles) % cycles + 1;
                ba_sprite[t][c] |= (uint8_t)(1 << n);
            }
        }
    }
}

int vic_fb_column(int x)
{
    return (x - 0x194 + VIC_LINE_PIXELS) % VIC_LINE_PIXELS;
}

/* X coordinate at the start of the current cycle */
static inline int cycle_x(const vic6569 *v)
{
    int p = 8 * (v->cycle - 1);
    if (!v->ntsc) return (0x194 + p) % VIC_LINE_PIXELS;
    return (0x19C + p - (v->cycle >= 63 ? 8 : 0)) & 0x1FF;
}

static void update_irq(vic6569 *v)
{
    v->irq = (v->irq_latch & v->reg[0x1A] & 0x0F) != 0;
}

/* Raster IRQ on the edge "line == compare value" */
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

static void sprite_dma_check(vic6569 *v)          /* rule 3, cycles 55 and 56 */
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

/* ---------- Graphics ---------- */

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
        addr = ecm ? 0x39FF : 0x3FFF;           /* idle: c data is 0 */
    }
    uint8_t g = v->mem(v->ctx, addr);
    uint8_t cc = (cdata >> 8) & 0x0F;           /* colour RAM */
    uint8_t hi = (cdata >> 4) & 0x0F, lo = cdata & 0x0F;
    int mode = ecm << 2 | bmm << 1 | mcm;
    int x0 = 24 + (v->cycle - 16) * 8 + (d016 & 0x07);

    for (int i = 0; i < 8; i++) {
        int bit = (g >> (7 - i)) & 1;
        int pair = (g >> (6 - (i & 6))) & 3;
        uint8_t col, fg;
        switch (mode) {
        case 0:  /* standard text */
            col = bit ? cc : 16; fg = (uint8_t)bit; break;
        case 1:  /* multicolour text */
            if (cc & 0x08) {
                col = pair == 0 ? 16 : pair == 1 ? 17 : pair == 2 ? 18 : (cc & 0x07);
                fg = pair >= 2;
            } else {
                col = bit ? (cc & 0x07) : 16; fg = (uint8_t)bit;
            }
            break;
        case 2:  /* standard bitmap */
            col = bit ? hi : lo; fg = (uint8_t)bit; break;
        case 3:  /* multicolour bitmap */
            col = pair == 0 ? 16 : pair == 1 ? hi : pair == 2 ? lo : cc;
            fg = pair >= 2; break;
        case 4:  /* ECM text */
            col = bit ? cc : (uint8_t)(16 + ((cdata >> 6) & 3)); fg = (uint8_t)bit; break;
        case 5:  /* invalid: black, foreground like multicolour text */
            col = 0; fg = (cc & 0x08) ? pair >= 2 : (uint8_t)bit; break;
        case 6:  /* invalid: black, like bitmap */
            col = 0; fg = (uint8_t)bit; break;
        default: /* invalid: black, like multicolour bitmap */
            col = 0; fg = pair >= 2; break;
        }
        v->gfx_col[x0 + i] = col;
        v->gfx_fg[x0 + i] = fg;
    }
}

static void c_access(vic6569 *v)
{
    if (v->ba_count < 3) {                      /* CPU still owns the bus: $FF */
        v->matrix[v->vmli] = 0x0FFF;
        return;
    }
    uint16_t vm = (uint16_t)((v->reg[0x18] & 0xF0) << 6);
    uint8_t ch = v->mem(v->ctx, (uint16_t)(vm | v->vc));
    v->matrix[v->vmli] = (uint16_t)((v->color_ram[v->vc] & 0x0F) << 8 | ch);
}

/* ---------- Light pen ---------- */

static void lightpen_latch(vic6569 *v)
{
    if (v->lp_done) return;
    v->lp_done = 1;
    v->lp_x = (uint8_t)(cycle_x(v) >> 1);
    v->lp_y = (uint8_t)(v->raster & 0xFF);
    v->irq_latch |= 0x08;
    update_irq(v);
}

void vic_lightpen(vic6569 *v, int low)
{
    if (low && !v->lp_low) lightpen_latch(v);
    v->lp_low = (uint8_t)(low != 0);
}

/* ---------- Output ---------- */

static void output_pixels(vic6569 *v)
{
    uint8_t d011 = v->reg[0x11], d016 = v->reg[0x16];
    int top = (d011 & 0x08) ? 51 : 55, bottom = (d011 & 0x08) ? 251 : 247;
    int left = (d016 & 0x08) ? 24 : 31, right = (d016 & 0x08) ? 344 : 335;
    int x = cycle_x(v), wrap = v->ntsc ? 0x200 : VIC_LINE_PIXELS;
    int row = v->ntsc && v->raster < NTSC_BOTTOM ? v->raster + VIC_NTSC_LINES : v->raster;
    uint8_t blanked[8];
    uint8_t *out = v->cycle > VIC_CYCLES ? blanked
                   : &v->fb[v->cur][row * VIC_LINE_PIXELS + (v->cycle - 1) * 8];
    uint8_t shifting = 0;
    for (int n = 0; n < 8; n++) if (v->spos[n] >= 0) shifting |= (uint8_t)(1 << n);

    for (int i = 0; i < 8; i++, x = x + 1 == wrap ? 0 : x + 1) {
        /* border flip-flops (Bauer 3.9, rules 1, 4, 5, 6) */
        if (x == right) v->main_ff = 1;
        if (x == left) {
            if (v->raster == bottom) v->vert_ff = 1;
            else if (v->raster == top && (d011 & 0x10)) v->vert_ff = 0;
            if (!v->vert_ff) v->main_ff = 0;
        }

        uint8_t gc = 16, fg = 0;
        if (x < VIC_LINE_PIXELS) {
            gc = v->gfx_col[x];
            fg = v->gfx_fg[x];
            v->gfx_col[x] = 16;                 /* free for the next line */
            v->gfx_fg[x] = 0;
        }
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
                if (hit & (hit - 1)) {                      /* sprite-sprite */
                    if (!v->ss_coll) { v->irq_latch |= 0x04; update_irq(v); }
                    v->ss_coll |= hit;
                }
                if (fg) {                                   /* sprite-graphics */
                    if (!v->sb_coll) { v->irq_latch |= 0x02; update_irq(v); }
                    v->sb_coll |= hit;
                }
                if (!(fg && (v->reg[0x1B] & (1 << first)))) col = (uint8_t)scol;
            }
        }
        out[i] = v->main_ff ? (v->reg[0x20] & 0x0F) : col;
    }
}

/* ---------- Cycle ---------- */

/* Frame completed: from now on into the other buffer. NTSC: its topmost lines
 * (above the visible picture, border colour) are the last ones of this one. */
static void frame_done(vic6569 *v)
{
    const uint8_t *done = v->fb[v->cur];
    v->cur ^= 1;
    v->frames++;
    if (v->ntsc)
        memcpy(v->fb[v->cur], done + VIC_NTSC_LINES * VIC_LINE_PIXELS, NTSC_BOTTOM * VIC_LINE_PIXELS);
}

void vic_tick(vic6569 *v)
{
    const int t = v->ntsc != 0;
    if (++v->cycle > line_cycles[t]) {
        v->cycle = 1;
        if (++v->raster == NTSC_BOTTOM && t) frame_done(v);
        if (v->raster >= frame_lines[t]) {
            v->raster = 0;
            if (!t) frame_done(v);
            v->den_latch = 0;
            v->vcbase = 0;                      /* Bauer: in line 0 */
            v->lp_done = 0;                     /* light pen: again in this frame */
            if (v->lp_low) lightpen_latch(v);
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

    v->exp_ff |= (uint8_t)~v->reg[0x17];         /* sprite rule 1 */

    switch (c) {
    case 14:
        v->vc = v->vcbase;
        v->vmli = 0;
        if (v->badline) v->rc = 0;
        break;
    case 15:                                     /* rule 6 */
        for (int n = 0; n < 8; n++)
            if ((v->dma & v->exp_ff) & (1 << n)) v->mcbase[n] = (v->mcbase[n] + 2) & 0x3F;
        break;
    case 16:                                     /* rule 7 */
        for (int n = 0; n < 8; n++) {
            uint8_t bit = (uint8_t)(1 << n);
            if (!(v->dma & bit)) continue;
            if (v->crunch & bit) {
                /* sprite crunch: the choice between MC and MCBASE gets mixed
                 * up bit by bit, alternately AND and OR (Åkesson) */
                uint8_t mc = v->mc[n], base = v->mcbase[n];
                v->mcbase[n] = (uint8_t)(((mc | base) & 0x15) | ((mc & base) & 0x2A));
            } else if (v->exp_ff & bit) {
                v->mcbase[n] = (v->mcbase[n] + 1) & 0x3F;
            }
            if (v->mcbase[n] == 63) v->dma &= (uint8_t)~bit;
        }
        v->crunch = 0;
        break;
    case 55:
        v->exp_ff ^= v->reg[0x17];               /* rule 2 */
        sprite_dma_check(v);                     /* rule 3 */
        break;
    case 56:
        sprite_dma_check(v);
        break;
    case 58:
        for (int n = 0; n < 8; n++) {            /* rule 4 */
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
    case 63: {                                   /* border rules 2 and 3 */
        int top = (d011 & 0x08) ? 51 : 55, bottom = (d011 & 0x08) ? 251 : 247;
        if (v->raster == bottom) v->vert_ff = 1;
        else if (v->raster == top && (d011 & 0x10)) v->vert_ff = 0;
        break;
    }
    default:
        break;
    }

    /* sprite memory accesses */
    int n = sp_first[t][c];
    if (n >= 0) {
        uint16_t vm = (uint16_t)((v->reg[0x18] & 0xF0) << 6);
        v->ptr[n] = v->mem(v->ctx, (uint16_t)(vm | 0x3F8 | n));
        if (v->dma & (1 << n)) v->sdata[n] = (uint32_t)s_access(v, n) << 16;
    }
    n = sp_second[t][c];
    if (n >= 0 && (v->dma & (1 << n))) {
        v->sdata[n] |= (uint32_t)s_access(v, n) << 8;
        v->sdata[n] |= s_access(v, n);
    }

    /* graphics and video matrix */
    if (c >= 16 && c <= 55) g_access(v);
    if (v->badline && c >= 15 && c <= 54) c_access(v);

    v->ba = (v->badline && c >= 12 && c <= 54) || (v->dma & ba_sprite[t][c]);
    v->ba_count = v->ba ? (uint8_t)(v->ba_count < 3 ? v->ba_count + 1 : 3) : 0;

    output_pixels(v);
}

/* ---------- Registers ---------- */

uint8_t vic_peek(const vic6569 *v, uint8_t r)
{
    r &= 0x3F;
    switch (r) {
    case 0x11: return (uint8_t)((v->reg[0x11] & 0x7F) | ((v->raster & 0x100) >> 1));
    case 0x12: return (uint8_t)(v->raster & 0xFF);
    case 0x13: return v->lp_x;                  /* light pen */
    case 0x14: return v->lp_y;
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
    case 0x17:
        /* Y expansion off in cycle 15 while the flip-flop is clear: crunch */
        if (v->cycle == 15) v->crunch |= (uint8_t)(v->reg[0x17] & ~val & ~v->exp_ff & v->dma);
        v->reg[0x17] = val;
        break;
    case 0x1E: case 0x1F:
        break;
    default:
        if (r < 0x2F) v->reg[r] = val;
        break;
    }
}

/* ---------- Management ---------- */

void vic_init(vic6569 *v, vic_mem_fn mem, void *ctx, const uint8_t *color_ram)
{
    uint8_t ntsc = v->ntsc;
    init_tables();
    memset(v, 0, sizeof *v);
    v->ntsc = ntsc;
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
    v->ba_count = 0;
    v->lp_x = v->lp_y = v->lp_low = v->lp_done = 0;
    v->main_ff = v->vert_ff = 1;
    v->exp_ff = 0xFF;
    v->crunch = 0;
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
