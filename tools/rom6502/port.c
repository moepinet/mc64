/* port.c - functions that differ on a real 6502: no 32-bit numbers, no view into the emulator */

static void clock_tick(c64 *m)
{
    if (!++V(TIME + 2) && !++V(TIME + 1)) V(TIME)++;
    if (V(TIME) >= 0x4F && V(TIME + 1) >= 0x1A && V(TIME + 2)) V(TIME) = V(TIME + 1) = V(TIME + 2) = 0;
    scan_stop(m);
}

static void copy40(c64 *m, int a, int b) { for (int i = COLS - 1; i >= 0; i--) wr(m, a + i, rd(m, b + i)); }

static void copy_row(c64 *m, int to, int from)
{
    int a = row_address(m, to), b = row_address(m, from);
    copy40(m, a, b);
    copy40(m, 0xD800 | (a & 0x3FF), 0xD800 | (b & 0x3FF));
}

static void clear_row(c64 *m, int row)
{
    point_to(m, row);
    for (int i = COLS - 1; i >= 0; i--) set_cell(m, i, SPACE, V(COLOR));
}

static void message(c64 *m, const char *text)
{
    interrupts(m, 1);
    for (int i = 0; rd(m, text + i); i++) screen_out(m, rd(m, text + i));
}

/* 312 lines of the picture or 263? */
static int is_pal(c64 *m)
{
    int line = 0;
    while (!(rd(m, 0xD011) & 0x80)) {}
    do line |= rd(m, 0xD012); while (rd(m, 0xD011) & 0x80);
    return (line & 0x20) != 0;
}

/* keyboard interrupt 60 times a second */
static void start_timer(c64 *m)
{
    int cycles = V(PALNTS) ? 16421 : 17045;
    wr(m, CIA1 + 4, cycles & 0xFF);
    wr(m, CIA1 + 5, cycles >> 8);
    wr(m, CIA1 + 13, 0x81);
    wr(m, CIA1 + 14, (rd(m, CIA1 + 14) & 0x80) | 0x11);
    wr(m, CIA2, rd(m, CIA2) | 0x10);
}

static void both_cias(c64 *m, int reg, int v) { wr(m, CIA1 + reg, v); wr(m, CIA2 + reg, v); }

static void init_io(c64 *m)
{
    both_cias(m, 13, 0x7F);
    both_cias(m, 14, 0x08);
    both_cias(m, 15, 0x08);
    both_cias(m, 3, 0x00);
    wr(m, CIA1, 0x7F);
    wr(m, CIA1 + 2, 0xFF);
    wr(m, CIA2, 0x07);
    wr(m, CIA2 + 2, 0x3F);
    wr(m, 0xD418, 0);
    wr(m, 1, 0xE7);
    wr(m, 0, 0x2F);
    start_timer(m);
}

/* no state that waits: the function runs to its end */
static int start(c64 *m, int job, int a)
{
    m->k.a = (uint8_t)a;
    return go_on(m, job);
}

static int channel(c64 *m, int la, int out)
{
    int i = find_file(m, la);
    if (i < 0) return fail(m, E_NOTOPEN);
    use_file(m, i);
    V(ST) = 0;
    int fa = V(FA);
    if (fa == 0 && out) return fail(m, E_NOTOUTPUT);
    if (fa == 1 || fa == 2) return fail(m, E_NODEV);
    if (fa > 3) {
        if (out) return start(m, KC_CHKOUT, 0);
        return start(m, KC_CHKIN, 0);
    }
    V(DFLTN + out) = (uint8_t)fa;
    result(m, fa);
    return fine(m);
}

static int port_KC_PLOT(c64 *m)                     /* carry clear: goes to PLOTSET, see frame */
{
    c->x = V(TBLX);
    c->y = V(PNTR);
    return NEXT;
}

static int port_KC_STOP(c64 *m)                     /* A = STKEY */
{
    if (c->a == 0x7F) return start(m, KC_STOP, 0);
    result(m, c->a);
    carry(m, c->a > 0x7F);
    flag(m, CPU_FLAG_Z, 0);
    return NEXT;
}

static int port_KC_ERROR(c64 *m)                    /* A = low byte of the entry's address + 2 */
{
    int n = 1;
    for (int i = c->a; i != 0xFD; i -= 3) n++;
    return fail(m, n);
}

static int port_KC_WAIT1MS(c64 *m) { delay(1000); return NEXT; }

static int port_KC_CTRL(c64 *m) { return NEXT; }
