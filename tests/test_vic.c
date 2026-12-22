/*
 * test_vic.c – VIC-II without ROMs: cycle stealing by badlines and sprites,
 * raster IRQ timing, pixels in text, bitmap and multicolor mode,
 * border, XSCROLL, sprites with expansion, priority and collisions, the
 * "FLI bug" of a badline started in mid-line, sprite crunch, light pen, NTSC.
 */
#include "c64.h"

#include <stdio.h>
#include <string.h>

static c64 m;
static int fails;

static void check(const char *what, int ok)
{
    printf("%-52s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) fails++;
}

/* Machine without ROMs: RAM + I/O only ($01 = $35), CPU in a NOP loop */
static void setup(void)
{
    c64_init(&m);
    c64_poke(&m, 0x0000, 0x2F);
    c64_poke(&m, 0x0001, 0x35);
    memset(&m.ram[0x1000], 0xEA, 0x200);                 /* NOP ... */
    m.ram[0x1200] = 0x4C; m.ram[0x1201] = 0x00; m.ram[0x1202] = 0x10;  /* JMP $1000 */
    m.cpu.p |= CPU_FLAG_I;
    cpu_set_pc(&m.cpu, 0x1000);
    memset(&m.ram[0x0400], 0x00, 1000);                  /* character 0 */
    memset(&m.ram[0x2000], 0x00, 0x800);                 /* character set in RAM $2000 */
    memset(m.color, 0, sizeof m.color);
    c64_poke(&m, 0xD018, 0x18);                          /* screen $0400, characters $2000 */
    c64_poke(&m, 0xD016, 0x08);                          /* CSEL, XSCROLL 0 */
    c64_poke(&m, 0xD011, 0x1B);                          /* DEN, RSEL, YSCROLL 3 */
    c64_poke(&m, 0xD020, 14);
    c64_poke(&m, 0xD021, 6);
}

static void to_frame_start(void)
{
    while (!(m.vic.raster == 0 && m.vic.cycle == VIC_CYCLES)) c64_tick(&m);
}

/* BA cycles in a whole frame */
static int ba_cycles_per_frame(uint64_t *instr)
{
    to_frame_start();
    uint64_t i0 = m.cpu.instructions;
    int ba = 0;
    for (int k = 0; k < VIC_LINES * VIC_CYCLES; k++) {
        c64_tick(&m);
        ba += m.vic.ba;
    }
    if (instr) *instr = m.cpu.instructions - i0;
    return ba;
}

static void run_frames(int n)
{
    uint64_t f = m.vic.frames + (uint64_t)n;
    while (m.vic.frames < f) c64_tick(&m);
}

static uint8_t px(int x, int line)
{
    return vic_frame(&m.vic)[line * VIC_LINE_PIXELS + vic_fb_column(x)];
}

int main(void)
{
    uint64_t on, off;

    /* ---- Cycle stealing ---- */
    setup();
    run_frames(1);
    int ba_on = ba_cycles_per_frame(&on);
    c64_poke(&m, 0xD011, 0x0B);                          /* DEN off */
    run_frames(1);
    int ba_off = ba_cycles_per_frame(&off);
    long diff = (long)off - (long)on;
    check("Badlines: 25 × 43 BA cycles per frame", ba_on == 25 * 43 && ba_off == 0);
    check("Badlines slow down the CPU (~537 fewer NOPs)", diff >= 530 && diff <= 545);

    m.ram[0x07F8] = 0x0F;
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(1);
    check("Sprite 0: 21 lines × 5 BA cycles", ba_cycles_per_frame(NULL) == 105);
    c64_poke(&m, 0xD015, 0x08);
    c64_poke(&m, 0xD007, 100);
    run_frames(1);
    check("Sprite 3: 21 lines × 5 BA cycles (across line end)", ba_cycles_per_frame(NULL) == 105);

    /* ---- Raster-IRQ ---- */
    setup();
    c64_poke(&m, 0xD012, 100);
    c64_poke(&m, 0xD01A, 0x01);
    to_frame_start();
    c64_poke(&m, 0xD019, 0x0F);                          /* acknowledge old events */
    while (!m.vic.irq) c64_tick(&m);
    check("Raster IRQ line 100 in cycle 1", m.vic.raster == 100 && m.vic.cycle == 1);
    c64_poke(&m, 0xD019, 0x01);
    check("Acknowledging via $D019 clears the IRQ", !m.vic.irq);
    c64_poke(&m, 0xD012, 0);
    while (!m.vic.irq) c64_tick(&m);
    check("Raster IRQ line 0 only in cycle 2", m.vic.raster == 0 && m.vic.cycle == 2);

    /* ---- Text, border, XSCROLL ---- */
    setup();
    for (int r = 0; r < 8; r++) m.ram[0x2008 + r] = 0x80;  /* character 1: left column */
    m.ram[0x0400] = 1;
    m.color[0] = 7;
    run_frames(2);
    check("Text: character pixel at X 24, line 51", px(24, 51) == 7 && px(24, 58) == 7);
    check("Text: background next to it", px(25, 51) == 6 && px(24, 59) == 6);
    check("Border left/top/bottom/right",
          px(23, 51) == 14 && px(24, 50) == 14 && px(24, 251) == 14 && px(344, 100) == 14
          && px(343, 100) == 6);
    c64_poke(&m, 0xD016, 0x0B);                          /* XSCROLL 3 */
    run_frames(2);
    check("XSCROLL 3 shifts by 3 pixels", px(27, 51) == 7 && px(24, 51) == 6);
    c64_poke(&m, 0xD016, 0x00);                          /* 38 columns */
    c64_poke(&m, 0xD011, 0x13);                          /* 24 rows */
    run_frames(2);
    check("38 columns / 24 rows: wider border",
          px(30, 100) == 14 && px(31, 100) == 6 && px(335, 100) == 14 && px(100, 54) == 14
          && px(100, 55) == 6);

    /* ---- Bitmap and multicolor ---- */
    setup();
    c64_poke(&m, 0xD011, 0x3B);                          /* BMM */
    m.ram[0x2000] = 0x80;
    m.ram[0x0400] = 0x25;
    run_frames(2);
    check("Bitmap: color from screen byte (hi/lo)", px(24, 51) == 2 && px(25, 51) == 5);
    c64_poke(&m, 0xD016, 0x18);                          /* MCM */
    m.ram[0x2000] = 0x1B;                                /* 00 01 10 11 */
    m.color[0] = 9;
    run_frames(2);
    check("Multicolor bitmap: 4 colors in double pixels",
          px(24, 51) == 6 && px(25, 51) == 6 && px(26, 51) == 2 && px(28, 51) == 5
          && px(30, 51) == 9 && px(31, 51) == 9);

    /* ---- Sprites ---- */
    setup();
    m.ram[0x07F8] = 0x0F;                                /* data at $03C0 */
    memset(&m.ram[0x03C0], 0, 63);
    for (int r = 0; r < 21; r++) m.ram[0x03C0 + 3 * r] = 0xC0;
    c64_poke(&m, 0xD000, 100);
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD027, 1);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(2);
    check("Sprite: first line one raster line below Y",
          px(100, 100) == 6 && px(100, 101) == 1 && px(101, 101) == 1 && px(102, 101) == 6);
    check("Sprite: 21 lines high", px(100, 121) == 1 && px(100, 122) == 6);
    c64_poke(&m, 0xD01D, 0x01);                          /* X doubled */
    c64_poke(&m, 0xD017, 0x01);                          /* Y doubled */
    run_frames(2);
    check("Sprite enlarged: 4 pixels wide, 42 lines high",
          px(103, 101) == 1 && px(104, 101) == 6 && px(100, 142) == 1 && px(100, 143) == 6);

    /* priority and collision with text */
    setup();
    for (int r = 0; r < 8; r++) m.ram[0x2008 + r] = 0xFF;  /* character 1: solid */
    m.ram[0x0400] = 1;
    m.color[0] = 7;
    m.ram[0x07F8] = 0x0F;
    for (int r = 0; r < 21; r++) m.ram[0x03C0 + 3 * r] = 0x80;
    c64_poke(&m, 0xD000, 24);
    c64_poke(&m, 0xD001, 50);                            /* first line 51 */
    c64_poke(&m, 0xD027, 1);
    c64_poke(&m, 0xD015, 0x01);
    run_frames(2);
    check("Sprite in front of the text", px(24, 51) == 1);
    check("Collision sprite-graphics: $D01F and IRQ bit 1",
          (vic_peek(&m.vic, 0x1F) & 1) && (vic_peek(&m.vic, 0x19) & 0x02));
    vic_read(&m.vic, 0x1F);
    check("Reading $D01F clears", vic_peek(&m.vic, 0x1F) == 0);
    c64_poke(&m, 0xD01B, 0x01);                          /* behind the text */
    run_frames(2);
    check("Sprite behind the text", px(24, 51) == 7);

    /* sprite-sprite collision */
    m.ram[0x07F9] = 0x0F;
    c64_poke(&m, 0xD002, 24);
    c64_poke(&m, 0xD003, 50);
    c64_poke(&m, 0xD015, 0x03);
    vic_read(&m.vic, 0x1E);
    run_frames(2);
    check("Collision sprite-sprite: $D01E = %00000011", vic_peek(&m.vic, 0x1E) == 0x03);

    /* Badline started in mid-line (YSCROLL written in cycle 20): the VIC gets
     * the bus only 3 cycles after BA, the first 3 c accesses read $FF */
    setup();
    to_frame_start();
    while (!(m.vic.raster == 0x3C && m.vic.cycle == 1)) c64_tick(&m);
    int normal = 0;
    for (int i = 0; i < 40; i++) normal += m.vic.matrix[i] == 0x0FFF;
    while (!(m.vic.raster == 0x40 && m.vic.cycle == 20)) c64_tick(&m);
    c64_poke(&m, 0xD011, 0x18);                          /* YSCROLL 0: line $40 becomes a badline */
    while (!(m.vic.raster == 0x41 && m.vic.cycle == 1)) c64_tick(&m);
    int ff = 0, first = -1;
    for (int i = 0; i < 40; i++) if (m.vic.matrix[i] == 0x0FFF) { ff++; if (first < 0) first = i; }
    check("Normal badline: no $FF in the video matrix", normal == 0);
    check("Badline in mid-line: first 3 c accesses read $FF",
          ff == 3 && m.vic.matrix[first + 1] == 0x0FFF && m.vic.matrix[first + 2] == 0x0FFF);

    /* Sprite crunch: Y expansion off in cycle 15 of a line with the flip-flop
     * clear; MCBASE 6, MC 9 -> ((9|6) & $15) | ((9&6) & $2A) = 5, not 7 */
    setup();
    m.ram[0x07F8] = 0x0D;
    c64_poke(&m, 0xD000, 100);
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD017, 0x01);
    c64_poke(&m, 0xD015, 0x01);
    to_frame_start();
    while (!(m.vic.raster == 105 && m.vic.cycle == 15)) c64_tick(&m);
    int base_before = m.vic.mcbase[0], ff_before = m.vic.exp_ff & 1;
    c64_poke(&m, 0xD017, 0x00);
    while (!(m.vic.raster == 105 && m.vic.cycle == 17)) c64_tick(&m);
    check("Sprite crunch: MCBASE = mix of MC and MCBASE",
          base_before == 6 && ff_before == 0 && m.vic.mcbase[0] == 5);
    setup();
    m.ram[0x07F8] = 0x0D;
    c64_poke(&m, 0xD000, 100);
    c64_poke(&m, 0xD001, 100);
    c64_poke(&m, 0xD017, 0x01);
    c64_poke(&m, 0xD015, 0x01);
    to_frame_start();
    while (!(m.vic.raster == 105 && m.vic.cycle == 20)) c64_tick(&m);
    c64_poke(&m, 0xD017, 0x00);
    while (!(m.vic.raster == 106 && m.vic.cycle == 17)) c64_tick(&m);
    check("Y expansion off outside cycle 15: no crunch", m.vic.mcbase[0] == 9);

    /* Light pen: joystick 1 fire latches the beam position once per frame */
    setup();
    to_frame_start();
    while (!(m.vic.raster == 100 && m.vic.cycle == 30)) c64_tick(&m);
    c64_joystick(&m, 1, 0x10);
    int lpx = vic_peek(&m.vic, 0x13), lpy = vic_peek(&m.vic, 0x14);
    check("Light pen: $D013/$D014 = beam position, IRQ bit 3",
          lpy == 100 && lpx == (0x194 + 8 * 29) % VIC_LINE_PIXELS / 2 && (vic_peek(&m.vic, 0x19) & 0x08));
    c64_joystick(&m, 1, 0x00);
    while (m.vic.raster != 150) c64_tick(&m);
    c64_joystick(&m, 1, 0x10);
    check("Light pen: only once per frame", vic_peek(&m.vic, 0x14) == 100);
    c64_joystick(&m, 1, 0x00);
    c64_poke(&m, 0xDC03, 0x10);                          /* PB4 as output ... */
    c64_poke(&m, 0xDC01, 0x00);                          /* ... low */
    run_frames(1);
    check("Light pen via CIA1 PB4 output: latched at frame start", vic_peek(&m.vic, 0x14) == 0);

    /* ---- 6567R8 (NTSC) ---- */
    setup();
    c64_set_ntsc(&m, 1);
    run_frames(3);
    {
        uint64_t c0 = m.cycle;
        int top = 0, last = 0, first_ba = 0, last_ba = 0;
        run_frames(1);
        check("NTSC: 65 cycles x 263 lines", m.cycle - c0 == 65 * 263);
        for (int k = 0; k < 65 * 263; k++) {
            c64_tick(&m);
            if (m.vic.raster > top) top = m.vic.raster;
            if (m.vic.cycle > last) last = m.vic.cycle;
        }
        check("NTSC: raster lines 0-262, cycles 1-65", top == 262 && last == 65);
        check("NTSC: display window in the same place",
              px(23, 100) == 14 && px(24, 100) == 6 && px(343, 100) == 6 && px(344, 100) == 14 &&
              px(100, 50) == 14 && px(100, 51) == 6 && px(100, 250) == 6 && px(100, 251) == 14);
        c64_poke(&m, 0xD020, 5);
        run_frames(2);
        check("NTSC: border above and below, also after line 262",
              px(100, VIC_VIEW_Y0) == 5 && px(100, 262) == 5 && px(100, 263) == 5 &&
              px(100, VIC_VIEW_Y0 + VIC_VIEW_H - 1) == 5);
        c64_poke(&m, 0xD001, 20);                       /* sprite 0 above the display window */
        c64_poke(&m, 0xD000, 100);
        c64_poke(&m, 0xD015, 1);
        run_frames(1);
        while (!(m.vic.raster == 30 && m.vic.cycle == 1)) c64_tick(&m);
        for (; m.vic.raster == 30; c64_tick(&m))
            if (m.vic.ba) { if (!first_ba) first_ba = m.vic.cycle; last_ba = m.vic.cycle; }
        check("NTSC: sprite 0 takes the bus in cycles 57-61", first_ba == 57 && last_ba == 61);
        c64_reset(&m);
        check("NTSC: stays after a reset, sound chip with the same clock",
              m.vic.ntsc == 1 && m.sid.clock_hz == C64_NTSC_HZ);
    }

    printf("VIC: %d failed\n", fails);
    return fails ? 1 : 0;
}
