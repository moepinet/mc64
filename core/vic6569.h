/*
 * vic6569.h – VIC-II, one cycle per vic_tick(): MOS 6569 (PAL) or, with
 * ntsc = 1, MOS 6567R8 (NTSC, 65 cycles × 263 lines).
 *
 * After Christian Bauer, "The MOS 6567/6569 video controller (VIC-II) and
 * its application in the Commodore 64": 63 cycles × 312 lines, 8 pixels per
 * cycle. Badlines, border flip-flops, all graphics modes, sprites with DMA
 * following Bauer's rules, collisions, raster IRQ. BA (= halt the CPU) is
 * computed every cycle; the VIC gets the bus only 3 cycles after BA went
 * low, so a badline started in mid-line reads $FF in its first three
 * c accesses (the "FLI bug"). Light pen: a falling edge on LP (joystick 1
 * fire, CIA1 PB4) latches the beam position once per frame. Sprite crunch:
 * switching Y expansion off in cycle 15 while the flip-flop is clear makes
 * MCBASE a bitwise mix of MC and MCBASE (after Linus Åkesson).
 *
 * Frame buffer: 312 lines × 504 pixels in cycle order (column 0 =
 * cycle 1 = X coordinate $194). Visible area: VIC_VIEW_*. NTSC uses the same
 * buffer with the display window in the same place: column 0 is X $19C, the
 * last two cycles (blanked anyway) are left out, and since the picture ends
 * with the raster lines 0-12 there, the lines 0-24 follow after line 262.
 */
#ifndef VIC6569_H
#define VIC6569_H

#include <stdint.h>

#define VIC_LINES        312
#define VIC_CYCLES       63
#define VIC_LINE_PIXELS  504
#define VIC_NTSC_LINES   263
#define VIC_NTSC_CYCLES  65

/* usual visible area 384 × 272, display window at (32, 35) */
#define VIC_VIEW_X0      92
#define VIC_VIEW_Y0      16
#define VIC_VIEW_W       384
#define VIC_VIEW_H       272

/* VIC memory access: 14-bit address within the current bank */
typedef uint8_t (*vic_mem_fn)(void *ctx, uint16_t addr14);

typedef struct vic6569 {
    uint8_t reg[64];        /* registers as written */

    uint16_t raster;        /* raster line 0..311 */
    uint8_t cycle;          /* cycle within the line 1..63 */
    uint8_t ntsc;           /* 1 = 6567R8 (in a former gap: older snapshots have 0) */
    uint16_t raster_cmp;
    uint8_t raster_match;   /* comparison was already true (edge) */
    uint8_t irq_latch;      /* $D019 Bits 0-3 */
    uint8_t irq;            /* IRQ output */

    /* video logic */
    uint16_t vc, vcbase;
    uint8_t rc, vmli;
    uint8_t display;        /* 1 = display state, 0 = idle state */
    uint8_t badline;
    uint8_t den_latch;      /* DEN was set in line $30 */
    uint16_t matrix[40];    /* video matrix line: colour << 8 | character */
    uint8_t ba;             /* 1 = BA low, CPU halts on read accesses */
    uint8_t ba_count;       /* cycles BA has been low before this one (max. 3) */

    /* light pen */
    uint8_t lp_x, lp_y;     /* $D013, $D014 */
    uint8_t lp_low;         /* LP input is low */
    uint8_t lp_done;        /* already latched in this frame */

    /* border */
    uint8_t main_ff, vert_ff;

    /* Sprites */
    uint8_t mc[8], mcbase[8], ptr[8];
    uint8_t exp_ff;         /* bit masks, one bit per sprite */
    uint8_t crunch;         /* Y expansion switched off in cycle 15: sprite crunch */
    uint8_t dma;
    uint8_t disp;
    uint32_t sdata[8];      /* 24 bits from the s accesses */
    uint32_t shift[8];      /* shift register of the current output */
    int16_t spos[8];        /* output position in pixels, -1 = waiting */
    uint8_t ss_coll, sb_coll;

    /* graphics data of the line by X: colour 0-15 or 16+n = background n */
    uint8_t gfx_col[VIC_LINE_PIXELS];
    uint8_t gfx_fg[VIC_LINE_PIXELS];

    uint8_t fb[2][VIC_LINES * VIC_LINE_PIXELS];
    uint8_t cur;            /* buffer currently being drawn into */
    uint64_t frames;        /* completed frames */

    vic_mem_fn mem;
    void *ctx;
    const uint8_t *color_ram;
} vic6569;

void vic_init(vic6569 *v, vic_mem_fn mem, void *ctx, const uint8_t *color_ram);
void vic_reset(vic6569 *v);                         /* both keep the chip (ntsc) */

void vic_tick(vic6569 *v);  /* one cycle (phase 1: accesses, logic, 8 pixels) */

uint8_t vic_read(vic6569 *v, uint8_t reg);         /* with side effects */
uint8_t vic_peek(const vic6569 *v, uint8_t reg);
void vic_write(vic6569 *v, uint8_t reg, uint8_t val);

/* Light pen input (LP), low = 1 when pulled low: a falling edge latches
 * the beam position (once per frame) and sets IRQ bit 3 */
void vic_lightpen(vic6569 *v, int low);

/* most recently completed frame (VIC_LINES × VIC_LINE_PIXELS colour numbers) */
const uint8_t *vic_frame(const vic6569 *v);

/* column in the frame buffer for an X coordinate */
int vic_fb_column(int x);

/* Pepto palette, RGB */
extern const uint8_t vic_palette[16][3];

#endif
