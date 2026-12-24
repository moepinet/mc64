/*
 * kernal.c - our own KERNAL, see kernal.h.
 *
 * What programs can see of the original is kept: entry points, registers, the
 * variables in pages 0 and 2, the logical lines of the screen editor, the
 * signals on the serial bus, the tape, and RS-232. How it gets done is our own;
 * tests/romdiff.c, tapediff.c and rs232diff.c compare both from outside.
 */
#include "kernal.h"

#include <stddef.h>
#include <string.h>

#include "c64.h"
#include "d64.h"

/* ---------- Variables of the C64 ---------- */

enum {
    ST = 0x90, STKEY = 0x91, VERCK = 0x93, C3PO = 0x94, BSOUR = 0x95, LDTND = 0x98, DFLTN = 0x99, DFLTO = 0x9A,
    MSGFLG = 0x9D, TIME = 0xA0, EOI = 0xA3, SHIFTIN = 0xA4, SAL = 0xAC, EAL = 0xAE, TAPEBUF = 0xB2, FNLEN = 0xB7,
    LA = 0xB8, SA = 0xB9, FA = 0xBA, FNADR = 0xBB, MOTOR = 0xC0, STAL = 0xC1, MEMUSS = 0xC3, LSTX = 0xC5,
    NDX = 0xC6, RVS = 0xC7, INDX = 0xC8, LXSP = 0xC9, SFDX = 0xCB, BLNSW = 0xCC, BLNCT = 0xCD, GDBLN = 0xCE,
    BLNON = 0xCF, CRSW = 0xD0, PNT = 0xD1, PNTR = 0xD3, QTSW = 0xD4, LNMX = 0xD5, TBLX = 0xD6, LASTCH = 0xD7,
    INSRT = 0xD8, LDTB1 = 0xD9, USER = 0xF3, KEYTAB = 0xF5,
    LAT = 0x0259, FAT = 0x0263, SAT = 0x026D, KEYD = 0x0277, MEMSTR = 0x0281, MEMSIZ = 0x0283, TIMOUT = 0x0285,
    COLOR = 0x0286, GDCOL = 0x0287, HIBASE = 0x0288, XMAX = 0x0289, RPTFLG = 0x028A, KOUNT = 0x028B,
    DELAY = 0x028C, SHFLAG = 0x028D, LSTSHF = 0x028E, KEYLOG = 0x028F, MODE = 0x0291, AUTODN = 0x0292,
    /* tape */
    PULSE = 0x92, FOUND = 0x96, SHORTS = 0x97, PARITY = 0x9B, HALF = 0x9C, WRONGS = 0x9E, NOTED = 0x9F, LEFT = 0xA5, BITS = 0xA5,
    BUFPT = 0xA6, COPY = 0xA7, AGAIN = 0xA8, SEEKING = 0xA9, KEPT = 0xAA, BEGUN = 0xAB, AVERAGE = 0xB0, COUNT = 0xB0,
    COMPARE = 0xB4, SUM = 0xB5, SUMKNOWN = 0xB6, TAPEBYTE = 0xBD, LONGFIRST = 0xBE,
    /* RS-232 */
    INBIT = 0xA7, BITCI = 0xA8, RIDATA = 0xAA, RIPRTY = 0xAB, BITTS = 0xB4, RODATA = 0xB6, ROPRTY = 0xBD, RIBUF = 0xF7, ROBUF = 0xF9,
    M51CTR = 0x0293, M51CDR = 0x0294, M51AJB = 0x0295, RSSTAT = 0x0297, BITNUM = 0x0298, BAUDOF = 0x0299,
    RIDBE = 0x029B, RIDBS = 0x029C, RODBS = 0x029D, RODBE = 0x029E, ENABL = 0x02A1,
    PALNTS = 0x02A6, IRQTMP = 0x029F, CINV = 0x0314, ICLRCH = 0x0322, ISTOP = 0x0328, ILOAD = 0x0330, ISAVE = 0x0332
};

enum { CR = 13, QUOTE = 0x22, SPACE = 32, ROWS = 25, COLS = 40, NOKEY = 64, FILES = 10 };
enum { ST_WRITE = 0x03, ST_READ = 0x02, ST_VERIFY = 0x10, ST_EOF = 0x40, ST_NODEV = 0x80 };
enum { E_TOOMANY = 1, E_OPEN, E_NOTOPEN, E_NOTFOUND, E_NODEV, E_NOTINPUT, E_NOTOUTPUT, E_NONAME, E_ILLEGAL };
enum { CIA1 = 0xDC00, CIA2 = 0xDD00 };
/* RS-232: bits of ENABL and RSSTAT */
enum { SENDING = 0x01, RECEIVING = 0x02, LISTENING = 0x10 };
enum { RS_PARITY = 0x01, RS_FRAME = 0x02, RS_OVERRUN = 0x04, RS_EMPTY = 0x08, RS_NOCTS = 0x10, RS_NODSR = 0x40,
       RS_BREAK = 0x80 };

#define V(a) (m->ram[(uint16_t)(a)])     /* also for addresses that programs have set */

/* How a function ends: the CPU goes on behind the call, comes back to it
 * after a NOP, or PC has been set */
enum { NEXT, WAIT, JUMP };

static uint8_t rd(c64 *m, int a) { return c64_read(m, (uint16_t)a); }
static void wr(c64 *m, int a, int v) { c64_poke(m, (uint16_t)a, (uint8_t)v); }
static uint16_t word(c64 *m, int a) { return (uint16_t)(rd(m, a) | rd(m, a + 1) << 8); }

static void set_word(c64 *m, int a, int v)
{
    V(a) = (uint8_t)v;
    V(a + 1) = (uint8_t)(v >> 8);
}

static void flag(c64 *m, uint8_t f, int on)
{
    if (on) m->cpu.p |= f; else m->cpu.p &= (uint8_t)~f;
}

static void carry(c64 *m, int on) { flag(m, CPU_FLAG_C, on); }
static void interrupts(c64 *m, int on) { flag(m, CPU_FLAG_I, !on); }

static void result(c64 *m, int a)
{
    m->cpu.a = (uint8_t)a;
    flag(m, CPU_FLAG_Z, (a & 0xFF) == 0);
    flag(m, CPU_FLAG_N, a & 0x80);
}

static int jump(c64 *m, int a)
{
    m->cpu.pc = (uint16_t)a;
    return JUMP;
}

static void push(c64 *m, uint8_t v) { V(0x100 + m->cpu.s--) = v; }

/* About as long as on the original, so that text does not appear at once */
static void takes(c64 *m, int cycles)
{
    if (m->k.until < m->cycle) m->k.until = m->cycle;
    m->k.until += (uint64_t)cycles;
}

static int still_busy(const c64 *m)
{
    return m->cycle < m->k.until && m->k.until - m->cycle < 4000000;
}

/* ---------- Screen ----------
 *
 * 25 rows, but lines of up to 80 characters: a table (LDTB1) has a byte for
 * each row, bit 7 set where a line begins, the rest from the row's address.
 * PNT points to the begin of the line with the cursor, PNTR is the position in
 * it, TBLX the row of the cursor on the screen. */

static int row_address(const c64 *m, int row) { return (m->ram[HIBASE] << 8) + row * COLS; }
static int begins_line(const c64 *m, int row) { return m->ram[LDTB1 + row] & 0x80; }

static void set_row(c64 *m, int row, int begins)
{
    V(LDTB1 + row) = (uint8_t)((row_address(m, row) >> 8 & 0x7F) | (begins ? 0x80 : 0));
}

static void color_pointer(c64 *m) { set_word(m, USER, 0xD800 | ((V(PNT) | V(PNT + 1) << 8) & 0x3FF)); }

static void point_to(c64 *m, int row)
{
    set_word(m, PNT, row_address(m, row));
    color_pointer(m);
}

static int cell(c64 *m, int pos) { return rd(m, (V(PNT) | V(PNT + 1) << 8) + pos); }
static int cell_color(c64 *m, int pos) { return rd(m, (V(USER) | V(USER + 1) << 8) + pos); }

static void set_cell(c64 *m, int pos, int code, int color)
{
    wr(m, (V(PNT) | V(PNT + 1) << 8) + pos, code);
    wr(m, (V(USER) | V(USER + 1) << 8) + pos, color);
}

/* cursor to a row and column of the screen */
static void locate(c64 *m, int row, int col)
{
    V(TBLX) = (uint8_t)row;
    while (row > 0 && !begins_line(m, row)) row--, col += COLS;
    V(PNTR) = (uint8_t)col;
    V(LNMX) = begins_line(m, row + 1) ? COLS - 1 : 2 * COLS - 1;
    point_to(m, row);
}

static int column(const c64 *m) { return m->ram[PNTR] % COLS; }

static void clear_row(c64 *m, int row)
{
    point_to(m, row);
    for (int i = 0; i < COLS; i++) set_cell(m, i, SPACE, V(COLOR));
}

static void copy_row(c64 *m, int to, int from)
{
    int a = row_address(m, to), b = row_address(m, from);
    for (int i = 0; i < COLS; i++) {
        wr(m, a + i, rd(m, b + i));
        wr(m, 0xD800 | ((a + i) & 0x3FF), rd(m, 0xD800 | ((b + i) & 0x3FF)));
    }
}

static void clear_screen(c64 *m)
{
    for (int row = 0; row <= ROWS; row++) set_row(m, row, 1);
    for (int row = ROWS - 1; row >= 0; row--) clear_row(m, row);
    locate(m, 0, 0);
    takes(m, 37800);
}

/* one line up; two rows if the first line has two */
static void scroll(c64 *m)
{
    do {
        for (int row = 0; row < ROWS - 1; row++) {
            copy_row(m, row, row + 1);
            set_row(m, row, begins_line(m, row + 1));
        }
        clear_row(m, ROWS - 1);
        set_row(m, ROWS - 1, 1);
        V(TBLX)--;
        V(LXSP)--;
        takes(m, 31300);
    } while (!begins_line(m, 0));
    wr(m, CIA1, 0x7F);                              /* the CTRL key slows it down */
    if (rd(m, CIA1 + 1) == 0xFB) {
        V(NDX) = 0;
        takes(m, 460000);
    }
}

static void insert_row(c64 *m, int at)
{
    for (int row = ROWS - 1; row > at; row--) {
        copy_row(m, row, row - 1);
        set_row(m, row, begins_line(m, row - 1));
    }
    clear_row(m, at);
    takes(m, 1250 * (ROWS - at));
}

/* The line above row TBLX is full, this row becomes its second half. When a
 * program prints it takes the row as it is (AUTODN = 0), otherwise the rows
 * below move down. */
static void continue_line(c64 *m, int always_insert)
{
    if (V(TBLX) >= ROWS) scroll(m);
    else if (always_insert || V(AUTODN)) insert_row(m, V(TBLX));
    set_row(m, V(TBLX), 0);
    set_row(m, V(TBLX) + 1, 1);
}

static void put(c64 *m, int code)
{
    V(BLNCT) = 2;
    color_pointer(m);
    set_cell(m, V(PNTR), code, V(COLOR));
}

/* cursor on after a character */
static void advance(c64 *m)
{
    int pos = V(PNTR) + 1;
    if (pos % COLS == 0) V(TBLX)++;
    V(PNTR) = (uint8_t)pos;
    if (pos <= V(LNMX)) return;
    if (V(LNMX) == COLS - 1) {
        continue_line(m, 0);
    } else {
        V(LXSP) >>= 1;
        if (V(TBLX) >= ROWS) scroll(m);
    }
    locate(m, V(TBLX), 0);
}

static void row_down(c64 *m, int col)
{
    int row = ++V(TBLX);
    if (row >= ROWS || begins_line(m, row)) V(LXSP) >>= 1;      /* input begins on another line */
    if (row >= ROWS) scroll(m);
    locate(m, V(TBLX), col);
}

static void next_line(c64 *m)
{
    V(INSRT) = V(RVS) = V(QTSW) = 0;
    do V(TBLX)++; while (V(TBLX) < ROWS && !begins_line(m, V(TBLX)));
    if (V(TBLX) >= ROWS) scroll(m);
    locate(m, V(TBLX), 0);
}

static void cursor_left(c64 *m)
{
    if (column(m)) locate(m, V(TBLX), column(m) - 1);
    else if (V(TBLX)) locate(m, V(TBLX) - 1, COLS - 1);
}

static void delete_char(c64 *m)
{
    if (!V(TBLX) && !V(PNTR)) return;
    cursor_left(m);
    int last = V(LNMX);
    for (int i = V(PNTR); i < last; i++) set_cell(m, i, cell(m, i + 1), cell_color(m, i + 1));
    set_cell(m, last, SPACE, V(COLOR));
}

static void insert_char(c64 *m)
{
    int last = V(LNMX);
    if (cell(m, last) != SPACE || last == V(PNTR)) {
        if (last == 2 * COLS - 1) return;           /* the line is full */
        V(TBLX)++;
        continue_line(m, 1);
        locate(m, V(TBLX) - 1, column(m));
    }
    for (int i = V(LNMX); i > V(PNTR); i--) set_cell(m, i, cell(m, i - 1), cell_color(m, i - 1));
    set_cell(m, V(PNTR), SPACE, V(COLOR));
    V(INSRT)++;
}

/* PETSCII to screen code, control characters as in quotes */
static int screen_code(int c)
{
    if (c == 0xFF) return 0x5E;
    if ((c & 0x60) == 0) return 0x80 | (c & 0x80) >> 1 | c;
    if (c < 0x40) return c;
    if (c < 0x60) return c - 0x40;
    if (c < 0x80) return c - 0x20;
    return c < 0xC0 ? c - 0x40 : c - 0x80;
}

static void control(c64 *m, int c)
{
    static const uint8_t colors[16] = {             /* black, white, red, ... */
        0x90, 0x05, 0x1C, 0x9F, 0x9C, 0x1E, 0x1F, 0x9E, 0x81, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0x9B };
    switch (c) {
    case 0x08: V(MODE) |= 0x80; break;              /* SHIFT + Commodore key off */
    case 0x09: V(MODE) &= 0x7F; break;
    case 0x0E: wr(m, 0xD018, rd(m, 0xD018) | 0x02); break;      /* character set */
    case 0x8E: wr(m, 0xD018, rd(m, 0xD018) & 0xFD); break;
    case 0x11: row_down(m, column(m)); break;
    case 0x91: if (V(TBLX)) locate(m, V(TBLX) - 1, column(m)); break;
    case 0x1D: if (column(m) == COLS - 1) row_down(m, 0); else locate(m, V(TBLX), column(m) + 1); break;
    case 0x9D: cursor_left(m); break;
    case 0x12: V(RVS) = 0x12; break;
    case 0x92: V(RVS) = 0; break;
    case 0x13: locate(m, 0, 0); break;
    case 0x93: clear_screen(m); break;
    case 0x14: delete_char(m); takes(m, 2600); break;
    case 0x94: insert_char(m); takes(m, 2600); break;
    default:
        for (int i = 0; i < 16; i++) if (colors[i] == c) V(COLOR) = (uint8_t)i;
    }
}

static void screen_out(c64 *m, int c)
{
    takes(m, 330);
    V(LASTCH) = (uint8_t)c;
    V(CRSW) = 0;
    if ((c & 0x7F) == CR) {
        next_line(m);
        return;
    }
    /* after a quote and in inserted space, control characters get shown */
    int shown = (c & 0x60) != 0 || (c == 0x14 ? V(INSRT) : c == 0x94 ? V(QTSW) : V(QTSW) || V(INSRT));
    if (c == QUOTE) V(QTSW) ^= 1;
    if (shown) {
        put(m, screen_code(c) | (V(RVS) && (c & 0x60) ? 0x80 : 0));
        if (V(INSRT)) V(INSRT)--;
        advance(m);
    } else {
        control(m, c);
    }
    if (V(INSRT)) V(QTSW) >>= 1;
}

/* ---------- Input from the screen ---------- */

static int key_from_buffer(c64 *m)
{
    int key = V(KEYD);
    memmove(&V(KEYD), &V(KEYD + 1), V(NDX));
    V(NDX)--;
    interrupts(m, 1);
    carry(m, 0);
    m->cpu.x = V(NDX) + 1;
    m->cpu.y = (uint8_t)key;
    return key;
}

/* screen code to PETSCII; in quotes, reverse letters are control characters */
static int petscii(int code, int quoted)
{
    static const uint8_t base[4] = { 0x40, 0x20, 0xC0, 0xA0 };
    int part = code >> 5 & 3;
    int c = base[part] | (code & 0x1F);
    if (quoted && (code & 0x80) && !(part & 1)) c -= 0x40;
    return c;
}

/* the line is complete: which part of it does the program get? */
static void end_of_input(c64 *m)
{
    int end = V(LNMX);
    V(CRSW) = (uint8_t)end;
    while (end > 0 && cell(m, end) == SPACE) end--;
    V(INDX) = (uint8_t)(end + 1);
    V(AUTODN) = V(QTSW) = 0;
    int row = V(TBLX), begin = 0;
    if (row != V(LXSP)) while (row > 0 && !begins_line(m, row)) row--;
    if (row == V(LXSP)) begin = V(LXSP + 1);        /* still where the input began */
    V(PNTR) = (uint8_t)begin;
}

static int screen_in(c64 *m)
{
    int fresh = !V(CRSW);
    if (still_busy(m)) return WAIT;
    if (fresh) {                                    /* the user still types */
        V(BLNSW) = V(AUTODN) = V(NDX);
        if (!V(NDX)) return WAIT;
        if (V(BLNON)) {                             /* take the cursor away */
            V(BLNON) = 0;
            V(BLNCT) = 2;
            color_pointer(m);
            set_cell(m, V(PNTR), V(GDBLN), V(GDCOL));
        }
        uint8_t x = m->cpu.x, y = m->cpu.y;
        int key = key_from_buffer(m);
        m->cpu.x = x;
        m->cpu.y = y;
        if (key == 0x83) {                          /* SHIFT + RUN/STOP */
            memcpy(&V(KEYD), "LOAD\rRUN\r", 9);
            V(NDX) = 9;
            return WAIT;
        }
        if (key != CR) {
            screen_out(m, key);
            return WAIT;
        }
        end_of_input(m);
    }
    int c = CR;
    if (V(PNTR) < V(INDX)) {
        c = petscii(cell(m, V(PNTR)), V(QTSW));
        if (c == QUOTE) V(QTSW) ^= 1;
        V(PNTR)++;
    } else {
        if (!fresh) V(PNTR)++;
        V(CRSW) = 0;
        if (V(DFLTN) == 3 || V(DFLTO) != 3) screen_out(m, CR);
    }
    V(LASTCH) = (uint8_t)c;
    result(m, c == 0xDE ? 0xFF : c);                /* pi */
    carry(m, 0);
    return NEXT;
}

/* ---------- Keyboard ---------- */

static void keys_done(c64 *m) { wr(m, CIA1, 0x7F); }    /* the column with STOP, for the clock */

static void key_pressed(c64 *m, int key, int code)
{
    V(LSTX) = (uint8_t)key;
    V(LSTSHF) = V(SHFLAG);
    if (code != 0xFF && V(NDX) < V(XMAX)) V(KEYD + V(NDX)++) = (uint8_t)code;
}

/* the key SFDX with the table KEYTAB; held keys repeat */
static int key_decode(c64 *m)
{
    int key = V(SFDX), code = rd(m, word(m, KEYTAB) + key), plain = code & 0x7F;
    int all = V(RPTFLG) & 0x80, none = V(RPTFLG) & 0x40;
    if (key != V(LSTX)) {
        V(DELAY) = 16;
        key_pressed(m, key, code);
    } else if (!all && !none && plain == 0x7F) {
        key_pressed(m, key, code);
    } else if (all || (!none && (plain == 0x14 || plain == SPACE || plain == 0x1D || plain == 0x11))) {
        if ((!V(DELAY) || --V(DELAY) == 0) && --V(KOUNT) == 0) {
            V(KOUNT) = 4;
            if (!V(NDX)) key_pressed(m, key, code);
        }
    }
    keys_done(m);
    return NEXT;
}

/* choose the table: alone, SHIFT, Commodore key, CTRL */
static int key_table(c64 *m)
{
    int shift = V(SHFLAG);
    if (shift == 3) {                               /* SHIFT + Commodore key: other character set */
        if (V(LSTSHF) == 3) {
            keys_done(m);
            return NEXT;
        }
        if (!(V(MODE) & 0x80)) wr(m, 0xD018, rd(m, 0xD018) ^ 2);
    } else {
        set_word(m, KEYTAB, word(m, 0xEB79 + 2 * (shift > 3 ? 3 : shift)));
    }
    return key_decode(m);
}

static int scan_keys(c64 *m)
{
    V(SFDX) = NOKEY;
    V(SHFLAG) = 0;
    wr(m, CIA1, 0);
    if (rd(m, CIA1 + 1) == 0xFF) {
        key_pressed(m, NOKEY, 0xFF);
        keys_done(m);
        return NEXT;
    }
    set_word(m, KEYTAB, 0xEB81);
    for (int col = 7; col >= 0; col--) {
        wr(m, CIA1, ~(1 << col));
        int rows = rd(m, CIA1 + 1);
        for (int row = 7; row >= 0; row--) {
            if (rows >> row & 1) continue;
            int key = col * 8 + row, code = rd(m, 0xEB81 + key);
            if (code == 1 || code == 2 || code == 4) V(SHFLAG) |= (uint8_t)code;
            else if (V(SFDX) == NOKEY) V(SFDX) = (uint8_t)key;
        }
    }
    int hook = word(m, KEYLOG);                     /* programs put their own keys in here */
    return hook == 0xEB48 ? key_table(m) : jump(m, hook);
}

/* ---------- Clock, STOP key, interrupts ---------- */

static void scan_stop(c64 *m) { V(STKEY) = rd(m, CIA1 + 1); }
static int stop_pressed(c64 *m) { return V(STKEY) == 0x7F && word(m, ISTOP) == 0xF6ED; }

static void clock_tick(c64 *m)
{
    uint32_t t = ((uint32_t)V(TIME) << 16 | (uint32_t)V(TIME + 1) << 8 | V(TIME + 2)) + 1;
    if (t > 24u * 60 * 60 * 60) t = 0;
    V(TIME) = (uint8_t)(t >> 16);
    V(TIME + 1) = (uint8_t)(t >> 8);
    V(TIME + 2) = (uint8_t)t;
    scan_stop(m);
}

static void blink(c64 *m)
{
    if (V(BLNSW) || --V(BLNCT)) return;
    V(BLNCT) = 20;
    color_pointer(m);
    int c = cell(m, V(PNTR));
    if (V(BLNON)) {
        set_cell(m, V(PNTR), c ^ 0x80, V(GDCOL));
    } else {
        V(GDBLN) = (uint8_t)c;
        V(GDCOL) = (uint8_t)cell_color(m, V(PNTR));
        set_cell(m, V(PNTR), c ^ 0x80, V(COLOR));
    }
    V(BLNON) ^= 1;
}

/* the motor of the datasette runs while one of its keys is down */
static void tape_motor(c64 *m)
{
    int port = rd(m, 1);
    if (port & 0x10) {
        V(MOTOR) = 0;
        wr(m, 1, port | 0x20);
    } else if (!V(MOTOR)) {
        wr(m, 1, port & 0x1F);
    }
}

/* ---------- Start ---------- */

static int cartridge(c64 *m)
{
    static const uint8_t sign[5] = { 0xC3, 0xC2, 0xCD, '8', '0' };
    for (int i = 0; i < 5; i++) if (rd(m, 0x8004 + i) != sign[i]) return 0;
    return 1;
}

static void vectors(c64 *m, int table, int read)
{
    set_word(m, MEMUSS, table);
    for (int i = 0; i < 32; i++) {
        if (read) wr(m, table + i, V(CINV + i)); else V(CINV + i) = rd(m, table + i);
    }
}

/* Where the memory for BASIC begins and ends (X/Y), and the page of the screen */
static void set_memory(c64 *m)
{
    V(MEMSTR + 1) = 0x08;
    V(MEMSIZ) = m->cpu.x;
    V(MEMSIZ + 1) = m->cpu.y;
    result(m, V(HIBASE) = 0x04);
}

static void clear_memory(c64 *m)
{
    uint8_t old = rd(m, 0x8000);
    memset(&V(2), 0, 0xFE);
    memset(&V(0x200), 0, 0x200);
    set_word(m, TAPEBUF, 0x033C);
    wr(m, 0x8000, (uint8_t)~old);                   /* a cartridge there does not change */
    m->cpu.x = 0;
    m->cpu.y = rd(m, 0x8000) == old ? 0x80 : 0xA0;
    if (m->cpu.y == 0xA0) wr(m, 0x8000, old);
    set_word(m, STAL, m->cpu.y << 8);
    set_memory(m);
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

static void init_io(c64 *m)
{
    for (int cia = CIA1; cia <= CIA2; cia += CIA2 - CIA1) {
        wr(m, cia + 13, 0x7F);                      /* no interrupts, timers stopped */
        wr(m, cia + 14, 0x08);
        wr(m, cia + 15, 0x08);
        wr(m, cia + 3, 0x00);
    }
    wr(m, CIA1, 0x7F);
    wr(m, CIA1 + 2, 0xFF);
    wr(m, CIA2, 0x07);                              /* VIC sees the first 16 KB, bus lines free */
    wr(m, CIA2 + 2, 0x3F);
    wr(m, 0xD418, 0);
    wr(m, 1, 0xE7);
    wr(m, 0, 0x2F);
    start_timer(m);
}

/* the first n registers of the VIC-II: text screen at $0400, light blue on blue */
static void init_vic(c64 *m, int n)
{
    static const uint8_t from11[] = { 0x9B, 0x37, 0, 0, 0, 0x08, 0, 0x14, 0x0F, 0, 0, 0, 0, 0, 0,
                                      14, 6, 1, 2, 3, 4, 0, 1, 2, 3, 4, 5, 6, 7, 12 };
    if (n > 0x2F) n = 0x2F;                         /* programs may come here with any number */
    for (int r = n - 1; r >= 0; r--) wr(m, 0xD000 + r, r < 0x11 ? 0 : from11[r - 0x11]);
    m->cpu.x = 0;
}

static void default_devices(c64 *m)
{
    V(DFLTN) = 0;
    V(DFLTO) = 3;
}

static void init_color(c64 *m, int color)
{
    V(COLOR) = (uint8_t)color;
    V(KOUNT) = 4;
    V(BLNCT) = V(BLNSW) = 12;
    clear_screen(m);
}

static void init_screen(c64 *m)
{
    default_devices(m);
    init_vic(m, 47);
    V(MODE) = V(BLNON) = 0;
    set_word(m, KEYLOG, 0xEB48);
    V(XMAX) = V(DELAY) = 10;
    init_color(m, 14);
}

static void init_editor(c64 *m)
{
    init_screen(m);
    V(PALNTS) = !m->vic.ntsc;
    start_timer(m);
}

static int reset(c64 *m, int look_for_cartridge)
{
    m->k = m->k_outer = (kernal_state){ 0 };
    m->cpu.s = 0xFF;
    interrupts(m, 0);
    flag(m, CPU_FLAG_D, 0);
    if (look_for_cartridge && cartridge(m)) return jump(m, word(m, 0x8000));
    init_io(m);
    clear_memory(m);
    vectors(m, 0xFD30, 0);
    init_editor(m);
    /* a real drive needs its time to start, too */
    m->k.until = m->cycle + (m->drive ? 1900000 : 150000);
    return jump(m, KERNAL_AT_READY);
}

static int warm_start(c64 *m)
{
    m->k = m->k_outer = (kernal_state){ 0 };
    vectors(m, 0xFD30, 0);
    init_io(m);
    init_screen(m);
    return jump(m, word(m, 0xA002));
}

static void rs232_event(c64 *m, int what);

/* RESTORE key: with STOP held, back to BASIC. CIA 2: RS-232 */
static int nmi(c64 *m)
{
    push(m, m->cpu.a);
    push(m, m->cpu.x);
    push(m, m->cpu.y);
    wr(m, CIA2 + 13, 0x7F);
    int from = rd(m, CIA2 + 13);
    if (from & 0x80) {
        rs232_event(m, from);
        return jump(m, 0xFEBC);
    }
    wr(m, CIA2 + 13, V(ENABL));
    if (cartridge(m)) return jump(m, word(m, 0x8002));
    scan_stop(m);
    return jump(m, stop_pressed(m) ? 0xFE66 : 0xFEBC);
}

/* A, X and Y are on the stack: which kind of interrupt was it? */
static int interrupt(c64 *m)
{
    m->cpu.x = m->cpu.s;
    result(m, V(0x100 + (uint8_t)(m->cpu.s + 4)) & CPU_FLAG_B);
    return jump(m, m->cpu.a ? KERNAL_AT_BRK : KERNAL_AT_IRQ);
}

/* ---------- Waiting ----------
 *
 * The serial bus needs time, meanwhile the C64 runs on. Functions with BEGIN
 * and END therefore return WAIT, get called again two cycles later and then go
 * on at the same place: "at" keeps the line, one for each level of functions
 * that call each other with DO. */

enum { JOB, TRANSFER, COMMAND, BYTE, LEVELS };

#define BEGIN(level) int *const at = &m->k.at[level]; switch (*at) { default: case 0:
#define END } *at = 0; return NEXT
#define UNTIL(cond) do { *at = __LINE__; /* fall through */ case __LINE__: if (!(cond)) return WAIT; } while (0)
#define PAUSE(cycles) do { m->k.since = m->cycle; UNTIL(m->cycle - m->k.since >= (cycles)); } while (0)
#define DO(function) do { from_start(m, at + 1); *at = __LINE__; /* fall through */ case __LINE__: \
                          if ((function) == WAIT) return WAIT; } while (0)
#define LET_IRQ_IN do { *at = __LINE__; return WAIT; case __LINE__:; } while (0)

static void from_start(c64 *m, int *level)
{
    while (level < m->k.at + LEVELS) *level++ = 0;
}

/* ---------- Serial bus ----------
 *
 * Three lines that everybody can pull low: ATN (the C64 sends a command), CLK
 * and DATA. Sender: CLK free = "ready", then eight bits, lowest first, each
 * valid while CLK is free. Receiver: DATA free = "ready", DATA low = "got it".
 * If the sender waits for more than 200 us, the last byte follows (EOI). */

enum { ATN = 0x08, CLK = 0x10, DATA = 0x20 };

static void pull(c64 *m, int line) { wr(m, CIA2, rd(m, CIA2) | line); }
static void let_go(c64 *m, int line) { wr(m, CIA2, rd(m, CIA2) & ~line); }
static int clk_free(c64 *m) { return rd(m, CIA2) & 0x40; }
static void rs232_off(c64 *m);

static int data_free(c64 *m) { return rd(m, CIA2) & 0x80; }

static int send_failed(c64 *m, int status)
{
    V(ST) |= (uint8_t)status;
    let_go(m, ATN | CLK | DATA);
    interrupts(m, 1);
    return NEXT;
}

/* the byte in BSOUR; EOI (bit 7) = it is the last one */
static int send_byte(c64 *m)
{
    kernal_state *k = &m->k;
    BEGIN(BYTE)
    interrupts(m, 0);
    if (m->disk && c64_image_send(m)) {
        rd(m, CIA1 + 13);
        interrupts(m, 1);
        return NEXT;
    }
    let_go(m, DATA);
    PAUSE(60);                                      /* after ATN a drive needs time to let go */
    if (data_free(m)) return send_failed(m, ST_NODEV);          /* nobody listens */
    let_go(m, CLK);
    if (V(EOI) & 0x80) {
        UNTIL(data_free(m));
        UNTIL(!data_free(m));                       /* the listener has noticed the pause */
    }
    UNTIL(data_free(m));
    PAUSE(45);                                      /* "ready" has to be seen, too */
    pull(m, CLK);
    for (k->bit = 0; k->bit < 8; k->bit++) {
        if (!data_free(m)) return send_failed(m, ST_WRITE);
        if (!(V(BSOUR) >> k->bit & 1)) pull(m, DATA);
        PAUSE(70);                                  /* usual times of the bus */
        let_go(m, CLK);
        PAUSE(30);
        pull(m, CLK);
        let_go(m, DATA);
    }
    V(BITS) = 0;                                    /* the bits left: loaders look here whether the bus was used */
    V(BSOUR) = 0xFF;
    rd(m, CIA1 + 13);                               /* some programs (GEOS) rely on no interrupt waiting now */
    k->since = m->cycle;
    UNTIL(!data_free(m) || m->cycle - k->since > 1200);
    if (data_free(m)) return send_failed(m, ST_WRITE);
    interrupts(m, 1);
    END;
}

static int free_bus(c64 *m)
{
    BEGIN(BYTE)
    let_go(m, ATN);
    PAUSE(60);
    let_go(m, CLK | DATA);
    END;
}

/* a byte from the drive into k->in */
static int receive_byte(c64 *m)
{
    kernal_state *k = &m->k;
    BEGIN(COMMAND)
    interrupts(m, 0);
    if (m->disk && c64_image_receive(m, &k->in)) {
        rd(m, CIA1 + 13);
        interrupts(m, 1);
        return NEXT;
    }
    rd(m, CIA1 + 13);
    let_go(m, CLK);
    UNTIL(clk_free(m));
    let_go(m, DATA);
    k->since = m->cycle;
    UNTIL(!clk_free(m) || m->cycle - k->since > 250);
    if (clk_free(m)) {                              /* pause: the last byte comes now */
        pull(m, DATA);
        PAUSE(65);
        V(ST) |= ST_EOF;
        let_go(m, DATA);
        k->since = m->cycle;
        UNTIL(!clk_free(m) || m->cycle - k->since > 250);
        if (clk_free(m)) {
            V(ST) |= ST_READ;                       /* or nothing at all */
            DO(free_bus(m));
            k->in = (uint8_t)rd(m, CIA2);           /* the original leaves this in A, BASIC's GET# shows it */
            interrupts(m, 1);
            return NEXT;
        }
    }
    for (k->bit = 0; k->bit < 8; k->bit++) {
        UNTIL(clk_free(m));
        k->in = (uint8_t)(k->in >> 1 | (data_free(m) ? 0x80 : 0));
        UNTIL(!clk_free(m));
    }
    V(BITS) = 0;
    V(SHIFTIN) = k->in;
    pull(m, DATA);
    if (V(ST) & ST_EOF) DO(free_bus(m));
    interrupts(m, 1);
    END;
}

/* a byte under ATN. Before it, the last data byte that is still here. */
static int command(c64 *m, int byte)
{
    BEGIN(COMMAND)
    if (V(C3PO) & 0x80) {
        V(EOI) |= 0x80;
        DO(send_byte(m));
        V(C3PO) = V(EOI) = 0;
    }
    if (V(ENABL)) {                                 /* the NMIs of RS-232 would disturb */
        UNTIL(!(V(ENABL) & (SENDING | RECEIVING)));
        rs232_off(m);
    }
    V(BSOUR) = (uint8_t)byte;
    interrupts(m, 0);
    if (!m->disk) PAUSE(110);                       /* a drive that sends has to finish its byte */
    let_go(m, DATA);
    pull(m, ATN);
    pull(m, CLK);
    if (m->disk && c64_image_send(m)) {
        rd(m, CIA1 + 13);
        interrupts(m, 1);
        return NEXT;
    }
    PAUSE(1000);                                    /* so long everybody has time to answer */
    DO(send_byte(m));
    PAUSE(60);                                      /* the drive looks at it while ATN is low */
    END;
}

static int second(c64 *m, int sa)                   /* after LISTEN: secondary address */
{
    if (command(m, sa) == WAIT) return WAIT;
    let_go(m, ATN);
    return NEXT;
}

/* the drive talks now: it takes over CLK */
static int turn_around(c64 *m)
{
    BEGIN(BYTE)
    interrupts(m, 0);
    pull(m, DATA);
    let_go(m, ATN | CLK);
    /* A drive that has nothing to say may be gone again before we look: the
     * original waits forever then, so give up after 0.1 s. */
    m->k.since = m->cycle;
    if (!(m->disk && m->disk->drive.talking))
        UNTIL(!clk_free(m) || (V(ST) & ST_NODEV) || m->cycle - m->k.since > 100000);
    interrupts(m, 1);
    END;
}

static int unlisten(c64 *m)
{
    BEGIN(TRANSFER)
    DO(command(m, 0x3F));
    DO(free_bus(m));
    END;
}

static int untalk(c64 *m)
{
    BEGIN(TRANSFER)
    DO(command(m, 0x5F));
    DO(free_bus(m));
    END;
}

static int talk_second(c64 *m, int sa)
{
    BEGIN(TRANSFER)
    DO(command(m, sa));
    DO(turn_around(m));
    END;
}

/* a data byte; one always stays here, to mark the last one */
static int data_out(c64 *m, int byte)
{
    BEGIN(COMMAND)
    if (V(C3PO) & 0x80) DO(send_byte(m));
    V(C3PO) = 0x80;
    V(BSOUR) = (uint8_t)byte;
    END;
}

/* ---------- Files ---------- */

static void message(c64 *m, const char *text)
{
    interrupts(m, 1);
    while (*text) screen_out(m, *text++);
}

static void print_name(c64 *m)
{
    for (int i = 0; i < V(FNLEN); i++) screen_out(m, rd(m, word(m, FNADR) + i));
}

/* messages only in direct mode */
static int talkative(const c64 *m) { return m->ram[MSGFLG] & 0x80; }

static void say_searching(c64 *m)
{
    if (!talkative(m)) return;
    message(m, "\rSEARCHING");
    if (!V(FNLEN)) return;
    message(m, " FOR ");
    print_name(m);
}

static void say_loading(c64 *m)
{
    if (talkative(m)) message(m, V(VERCK) ? "\rVERIFYING" : "\rLOADING");
}

static void say_saving(c64 *m)
{
    if (!talkative(m)) return;
    message(m, "\rSAVING ");
    print_name(m);
}

static int find_file(const c64 *m, int la)
{
    int i = m->ram[LDTND];
    while (--i >= 0 && m->ram[LAT + i] != la) {}
    return i;
}

static void use_file(c64 *m, int i)
{
    V(LA) = V(LAT + i);
    V(FA) = V(FAT + i);
    V(SA) = V(SAT + i);
}

static int start(c64 *m, int job, int a);

static int fail(c64 *m, int error) { return start(m, KC_ERROR, error); }

static int fine(c64 *m)
{
    carry(m, 0);
    return NEXT;
}

static int clear_channels(c64 *m)
{
    BEGIN(JOB)
    if (V(DFLTO) > 3) DO(unlisten(m));
    if (V(DFLTN) > 3) DO(untalk(m));
    default_devices(m);
    m->cpu.x = 3;
    result(m, 0);
    END;
}

static int report_error(c64 *m)
{
    if (clear_channels(m) == WAIT) return WAIT;
    if (V(MSGFLG) & 0x40) {
        message(m, "\rI/O ERROR #");
        screen_out(m, '0' + m->k.a);
    }
    result(m, m->k.a);
    carry(m, 1);
    return NEXT;
}

static int stop(c64 *m)
{
    if (clear_channels(m) == WAIT) return WAIT;
    V(NDX) = 0;
    flag(m, CPU_FLAG_Z, 1);
    carry(m, 1);
    return NEXT;
}

/* tell the drive the name of a file: LISTEN, $Fx, name, UNLISTEN */
static int send_name(c64 *m)
{
    kernal_state *k = &m->k;
    BEGIN(TRANSFER)
    if ((V(SA) & 0x80) || !V(FNLEN)) return NEXT;
    V(ST) = 0;
    DO(command(m, 0x20 | V(FA)));
    DO(second(m, 0xF0 | V(SA)));
    if (V(ST) & ST_NODEV) {
        return NEXT;
    }
    for (k->pos = 0; k->pos < V(FNLEN); k->pos++) DO(data_out(m, rd(m, word(m, FNADR) + k->pos)));
    DO(command(m, 0x3F));
    DO(free_bus(m));
    END;
}

static int close_file(c64 *m)
{
    BEGIN(TRANSFER)
    if (V(SA) & 0x80) return NEXT;
    DO(command(m, 0x20 | V(FA)));
    DO(second(m, 0xE0 | (V(SA) & 0x0F)));
    DO(command(m, 0x3F));
    DO(free_bus(m));
    END;
}

/* ---------- RS-232 ----------
 *
 * Device 2: a serial interface at the user port, made of two timers of CIA 2.
 * Every bit has its own NMI: timer A sends (PA2), timer B receives (PB0), and
 * FLAG reports the falling edge at the beginning of a byte. ENABL has the NMIs
 * that are switched on. Each direction has a buffer of 256 bytes, they lie at
 * the top of the memory while a file is open. */

static void start_timer2(c64 *m, int n, int cycles)     /* of CIA 2: 0 = timer A, 1 = timer B */
{
    wr(m, CIA2 + 4 + 2 * n, cycles);
    wr(m, CIA2 + 5 + 2 * n, cycles >> 8);
    wr(m, CIA2 + 14 + n, 0x11);
}

static void rs232_nmi(c64 *m, int more)
{
    wr(m, CIA2 + 13, 0x7F);                         /* none of them may come in between */
    V(ENABL) |= (uint8_t)(0x80 | more);
    wr(m, CIA2 + 13, V(ENABL));
}

static void rs232_off(c64 *m)
{
    wr(m, CIA2 + 13, 0x7F);
    V(ENABL) = 0;
}

static void rs232_status(c64 *m, int bits) { V(RSSTAT) |= (uint8_t)bits; }
static int has_parity(c64 *m) { return V(M51CDR) & 0x20; }

/* The next bit that goes out. BITTS is its number, 0 is the start bit, BITNUM the first one after the data.
 * Parity: bits 7 and 6 of M51CDR, 0 odd, 1 even, 2 always 1, 3 always 0. ROPRTY begins with them and counts ones. */
static void send_bit(c64 *m)
{
    int n = V(BITTS), port = rd(m, CIA2) & ~4;
    if (!n) {
        if (V(M51CDR) & 1) {                        /* only with handshake */
            int lines = rd(m, CIA2 + 1);
            if (!(lines & 0x80)) { rs232_status(m, RS_NODSR); goto off; }
            if (!(lines & 0x40)) { rs232_status(m, RS_NOCTS); goto off; }
        }
        if (V(RODBS) == V(RODBE)) {
off:
            wr(m, CIA2 + 14, 0x08);
            V(ENABL) &= (uint8_t)~SENDING;
            return;
        }
        V(RODATA) = V(word(m, ROBUF) + V(RODBS));
        V(RODBS)++;
        V(ROPRTY) = V(M51CDR) >> 6;
    } else if (n < V(BITNUM)) {
        if (V(RODATA) & 1) {
            port |= 4;
            if (!(V(M51CDR) & 0x80)) V(ROPRTY)++;
        }
        V(RODATA) >>= 1;
    } else {
        n -= V(BITNUM);
        if (!has_parity(m)) n++;
        if (n) {
            port |= 4;
            if (n > V(M51CTR) >> 7) V(BITTS) = 0xFF;    /* one or two stop bits */
        } else if (!(V(ROPRTY) & 1)) port |= 4;
    }
    V(BITTS)++;
    wr(m, CIA2, port);
}

/* in the middle of a bit that comes in; BITCI is its number */
static void receive_bit(c64 *m)
{
    int n = V(BITCI), bit = rd(m, CIA2 + 1) & 1;
    if (!n) {
        start_timer2(m, 1, word(m, BAUDOF));
        V(RIPRTY) = V(M51CDR) >> 6;
        if (bit) goto end;                          /* it was no start bit */
    } else if (n < V(BITNUM)) {
        V(RIDATA) = (uint8_t)(V(RIDATA) >> 1 | bit << 7);
        V(RIPRTY) ^= (uint8_t)bit;
    } else if (n == V(BITNUM) && has_parity(m)) {
        V(RIPRTY) ^= (uint8_t)bit;
    } else {
        for (n = V(BITNUM); n < 9; n++) V(RIDATA) >>= 1;
        if ((V(M51CDR) & 0xA0) == 0x20 && !(V(RIPRTY) & 1)) rs232_status(m, RS_PARITY);
        else if (!bit) rs232_status(m, V(RIDATA) ? RS_FRAME : RS_BREAK);
        if ((uint8_t)(V(RIDBE) + 1) == V(RIDBS)) {
            rs232_status(m, RS_OVERRUN);
        } else {
            V(word(m, RIBUF) + V(RIDBE)) = V(RIDATA);
            V(RIDBE)++;
        }
        goto end;
    }
    V(BITCI)++;
    return;
end:
    wr(m, CIA2 + 15, 0x08);
    V(ENABL) ^= RECEIVING | LISTENING;
}

static void rs232_event(c64 *m, int what)
{
    what &= V(ENABL);
    if (what & SENDING) send_bit(m);
    if (what & RECEIVING) receive_bit(m);
    if (what & LISTENING) {                         /* a start bit: look at its middle */
        V(BITCI) = 0;
        start_timer2(m, 1, word(m, BAUDOF) >> 1);
        V(ENABL) ^= RECEIVING | LISTENING;
    }
    wr(m, CIA2 + 13, V(ENABL));
}

/* BASIC gets the new top of the memory and clears its variables */
static int new_memory(c64 *m, int change)
{
    V(MEMSIZ + 1) = (uint8_t)(V(MEMSIZ + 1) + change);
    m->cpu.x = V(MEMSIZ);
    m->cpu.y = V(MEMSIZ + 1);
    result(m, 0xF0);
    carry(m, 1);
    return NEXT;
}

static void rs232_lines(c64 *m)
{
    wr(m, CIA2 + 14, 0x08);
    wr(m, CIA2 + 15, 0x08);
    rs232_off(m);
    wr(m, CIA2 + 3, 0x06);                          /* RTS and DTR */
    wr(m, CIA2 + 1, 0x06);
    wr(m, CIA2, rd(m, CIA2) | 4);
}

/* the name has the control and the command register, and the time of a bit for other rates */
static int open_rs232(c64 *m)
{
    /* half a bit, less the 100 cycles until an NMI starts the timer: 50 to 2400 baud, PAL and NTSC */
    static const uint16_t times[] = { 9752, 6468, 4378, 3560, 3184, 1542, 721, 311, 174, 105,
                                      10127, 6718, 4549, 3700, 3309, 1605, 752, 326, 184, 113 };
    for (int i = 0; i < 4; i++) if (i < V(FNLEN)) V(M51CTR + i) = rd(m, word(m, FNADR) + i);
    int rate = V(M51CTR) & 0x0F;
    if (rate >= 1 && rate <= 10) set_word(m, M51AJB, times[rate - 1 + (m->vic.ntsc ? 10 : 0)]);
    set_word(m, BAUDOF, word(m, M51AJB) * 2 + 200);
    rs232_lines(m);
    V(BITNUM) = (uint8_t)(9 - (V(M51CTR) >> 5 & 3));
    V(RSSTAT) = V(BITTS) = V(RIDBS) = V(RIDBE) = V(RODBS) = V(RODBE) = 0;
    if (V(RIBUF + 1)) return fine(m);               /* there are buffers already */
    set_word(m, RIBUF, word(m, MEMSIZ) - 0x100);
    set_word(m, ROBUF, word(m, MEMSIZ) - 0x200);
    return new_memory(m, -2);
}

static int close_rs232(c64 *m)
{
    rs232_lines(m);
    if (!V(RIBUF + 1)) return fine(m);
    V(RIBUF + 1) = V(ROBUF + 1) = 0;
    return new_memory(m, 2);
}

static void listen_to_rs232(c64 *m)
{
    if (!(V(ENABL) & (RECEIVING | LISTENING))) rs232_nmi(m, LISTENING);
}

static int from_rs232(c64 *m)
{
    if (V(RIDBS) == V(RIDBE)) {
        V(RSSTAT) |= RS_EMPTY;
        return 0;
    }
    V(RSSTAT) &= (uint8_t)~RS_EMPTY;
    int byte = V(word(m, RIBUF) + V(RIDBS));
    V(RIDBS)++;
    return byte;
}

static int wait_for_rs232(c64 *m)
{
    int byte;
    BEGIN(JOB)
    UNTIL((byte = from_rs232(m), !(V(RSSTAT) & RS_EMPTY)));
    result(m, byte);
    carry(m, 0);
    END;
}

static int put_on_rs232(c64 *m)
{
    BEGIN(JOB)
    UNTIL((uint8_t)(V(RODBE) + 1) != V(RODBS));     /* the buffer is full */
    V(word(m, ROBUF) + V(RODBE)) = m->k.a;
    V(RODBE)++;
    if (!(V(ENABL) & SENDING)) {
        start_timer2(m, 0, word(m, BAUDOF));
        rs232_nmi(m, SENDING);
    }
    carry(m, 0);
    END;
}

static int open_file(c64 *m)
{
    int n = V(LDTND);
    if (!V(LA)) return fail(m, E_NOTINPUT);
    V(ST) = 0;
    if (find_file(m, V(LA)) >= 0) return fail(m, E_OPEN);
    if (n >= FILES) return fail(m, E_TOOMANY);
    V(LDTND)++;
    V(SA) |= 0x60;
    V(LAT + n) = V(LA);
    V(FAT + n) = V(FA);
    V(SAT + n) = V(SA);
    if (V(FA) == 0 || V(FA) == 3) return fine(m);
    if (V(FA) == 1) return start(m, KC_TAPEOPEN, 0);
    return V(FA) == 2 ? open_rs232(m) : start(m, KC_SENDNAME, 0);
}

static void remove_file(c64 *m, int i)              /* the last one fills the gap */
{
    int last = --V(LDTND);
    V(LAT + i) = V(LAT + last);
    V(FAT + i) = V(FAT + last);
    V(SAT + i) = V(SAT + last);
}

static int close_channel(c64 *m, int la)
{
    int i = find_file(m, la);
    if (i < 0) return fine(m);
    use_file(m, i);
    remove_file(m, i);
    if (V(FA) == 1 && (V(SA) & 0x0F)) return start(m, KC_TAPECLOSE, 0);
    if (V(FA) == 2) return close_rs232(m);
    return V(FA) > 3 ? start(m, KC_CLOSEFILE, 0) : fine(m);
}

static int channel(c64 *m, int la, int job)
{
    V(ST) = 0;
    int i = find_file(m, la);
    if (i < 0) return fail(m, E_NOTOPEN);
    use_file(m, i);
    int fa = V(FA);
    if (fa == 0 && job == KC_CHKOUT) return fail(m, E_NOTOUTPUT);
    if (fa == 1 && (V(SA) == 0x60) != (job == KC_CHKIN)) return fail(m, job == KC_CHKIN ? E_NOTINPUT : E_NOTOUTPUT);
    if (fa == 2 && job == KC_CHKIN) listen_to_rs232(m);
    if (fa > 3) return start(m, job, 0);
    V(job == KC_CHKIN ? DFLTN : DFLTO) = (uint8_t)fa;
    result(m, fa);
    return fine(m);
}

static int input_from_drive(c64 *m)
{
    BEGIN(JOB)
    DO(command(m, 0x40 | V(FA)));
    if (V(SA) & 0x80) {
        DO(turn_around(m));
    } else {
        DO(talk_second(m, V(SA)));
    }
    if (V(ST) & ST_NODEV) return fail(m, E_NODEV);
    V(DFLTN) = V(FA);
    result(m, V(FA));
    carry(m, 0);
    END;
}

static int output_to_drive(c64 *m)
{
    BEGIN(JOB)
    DO(command(m, 0x20 | V(FA)));
    if (V(SA) & 0x80) {
        let_go(m, ATN);
    } else {
        DO(second(m, V(SA)));
    }
    if (V(ST) & ST_NODEV) return fail(m, E_NODEV);
    V(DFLTO) = V(FA);
    result(m, V(FA));
    carry(m, 0);
    END;
}

/* ---------- LOAD and SAVE ---------- */

static int loaded(c64 *m)
{
    m->cpu.x = V(EAL);
    m->cpu.y = V(EAL + 1);
    return fine(m);
}

static int load(c64 *m)
{
    V(ST) = 0;
    if (V(FA) == 1) return jump(m, KERNAL_AT_TAPE);     /* c64_tape_trap() waits at $F533 */
    if (V(FA) < 4) return fail(m, E_ILLEGAL);
    if (!V(FNLEN)) return fail(m, E_NONAME);
    say_searching(m);
    if (m->disk && V(FA) == 8) {
        c64_image_load(m);
        return JUMP;
    }
    return start(m, KC_LOADFILE, 0);
}

/* Calls the STOP routine of a program that has put its own one into the vector.
 * LOAD and SAVE do it before each byte: some programs show there that something
 * happens, others move the address (EAL) from there. Its RTS leads back to BUSY. */
static int own_stop(c64 *m)
{
    push(m, (KERNAL_AT_BUSY - 1) >> 8);
    push(m, (KERNAL_AT_BUSY - 1) & 0xFF);
    return jump(m, word(m, ISTOP));
}

#define ASK_STOP(stopped) do { if (word(m, ISTOP) == 0xF6ED) stopped = stop_pressed(m); \
                               else { *at = __LINE__; return own_stop(m); case __LINE__: \
                                      stopped = m->cpu.p & CPU_FLAG_Z; } } while (0)

static int load_file(c64 *m)
{
    kernal_state *k = &m->k;
    int stopped;
    BEGIN(JOB)
    k->sa = V(SA);
    V(SA) = 0x60;
    DO(send_name(m));
    if (V(ST) & ST_NODEV) return fail(m, E_NODEV);
    DO(command(m, 0x40 | V(FA)));
    DO(talk_second(m, V(SA)));
    DO(receive_byte(m));
    V(EAL) = k->in;
    if (V(ST) & ST_READ) return fail(m, E_NOTFOUND);
    DO(receive_byte(m));
    V(EAL + 1) = k->in;
    if (!k->sa) memcpy(&V(EAL), &V(MEMUSS), 2);     /* not to its own address */
    say_loading(m);
    UNTIL(!still_busy(m));
    while (!(V(ST) & ST_EOF)) {
        LET_IRQ_IN;
        V(ST) &= (uint8_t)~ST_READ;
        ASK_STOP(stopped);
        if (stopped) {
            DO(untalk(m));
            DO(close_file(m));
            result(m, 0);
            carry(m, 1);
            return NEXT;
        }
        DO(receive_byte(m));
        if (V(ST) & ST_READ) {
            V(ST) &= (uint8_t)~(ST_READ | ST_EOF);
            continue;
        }
        int a = word(m, EAL);
        if (!V(VERCK)) wr(m, a, k->in);
        else if (rd(m, a) != k->in) V(ST) |= ST_VERIFY;
        set_word(m, EAL, a + 1);
    }
    DO(untalk(m));
    DO(close_file(m));
    loaded(m);
    END;
}

static int save(c64 *m)
{
    if (V(FA) == 1) return start(m, KC_TAPESAVE, 0);
    if (V(FA) < 4) return fail(m, E_ILLEGAL);
    if (!V(FNLEN)) return fail(m, E_NONAME);
    V(SA) = 0x61;
    if (m->disk && V(FA) == 8) {
        c64_image_save(m);
        return JUMP;
    }
    return start(m, KC_SAVEFILE, 0);
}

static int save_file(c64 *m)
{
    int stopped;
    BEGIN(JOB)
    DO(send_name(m));
    if (V(ST) & ST_NODEV) return fail(m, E_NODEV);
    say_saving(m);
    UNTIL(!still_busy(m));
    DO(command(m, 0x20 | V(FA)));
    DO(second(m, V(SA)));
    memcpy(&V(SAL), &V(STAL), 2);
    DO(data_out(m, V(SAL)));
    DO(data_out(m, V(SAL + 1)));
    while (word(m, SAL) < word(m, EAL)) {
        LET_IRQ_IN;
        ASK_STOP(stopped);
        if (stopped) {
            DO(unlisten(m));
            DO(close_file(m));
            result(m, 0);
            carry(m, 1);
            return NEXT;
        }
        DO(data_out(m, rd(m, word(m, SAL))));
        set_word(m, SAL, word(m, SAL) + 1);
    }
    DO(unlisten(m));
    DO(close_file(m));
    carry(m, 0);
    END;
}

/* ---------- Tape ----------
 *
 * Only the time between two falling edges counts: a short, a medium or a long
 * pulse. A byte is a long and a medium one, eight bits, lowest first (short +
 * medium = 0, medium + short = 1), and one more bit that makes the number of
 * ones odd. A block: thousands of short pulses, the bytes $89 to $81, the data,
 * all of them combined with exclusive or, a long and a short pulse. Then
 * everything again, with $09 to $01 before the data: what was wrong in the first
 * copy may be right in the second. A file begins with a block of 192 bytes: its
 * kind, first address, end, name. The content of a program is one block, that of
 * a data file blocks of 192 bytes, too, with the kind DATABLOCK. */

enum { PROGRAM = 1, DATABLOCK, FIXEDPROGRAM, DATAFILE, ENDOFTAPE };
enum { TAPEBLOCK = 192, NAME_AT = 5 };
enum { ST_SHORT = 0x04, ST_LONG = 0x08, ST_WRONG = 0x10, ST_SUM = 0x20 };
enum { SENSE = 0x10, WRITE = 0x08, MOTOR_OFF = 0x20 };             /* in $01 */
enum { SHORT, MEDIUM, LONG, GAP };
enum { SEEK, FIRST, SECOND, BIT0, PARITYBIT = 19, LASTPULSE };     /* PULSE: where in the byte */
enum { GOOD, WRONG, MARK };                                        /* FOUND: what came in */
enum { MARKED = 30, LEADER = 32, FIRSTCOPY = 0x80 };

/* A pulse in units of four cycles: 8 bits are enough, even for a slow tape. */
enum { USUAL = 96 };

static void tape_on(c64 *m)
{
    if (V(ENABL)) rs232_off(m);
    interrupts(m, 0);
    keys_done(m);
    wr(m, 0xD011, rd(m, 0xD011) & 0x6F);            /* the VIC would steal too much time */
    V(MOTOR) = 1;
    wr(m, 1, rd(m, 1) & ~(MOTOR_OFF | WRITE));
}

static void tape_off(c64 *m)
{
    wr(m, 1, (rd(m, 1) | MOTOR_OFF) & ~WRITE);
    wr(m, 0xD011, (rd(m, 0xD011) & 0x7F) | 0x10);
    interrupts(m, 1);
}

/* timer B once, from now on */
static void set_timer(c64 *m, int cycles)
{
    wr(m, CIA1 + 6, cycles);
    wr(m, CIA1 + 7, cycles >> 8);
    wr(m, CIA1 + 15, 0x19);
}

static int broken_off(c64 *m)
{
    tape_off(m);
    result(m, 0);
    carry(m, 1);
    return NEXT;
}

static int press_key(c64 *m, int record)
{
    BEGIN(COMMAND)
    if (!(rd(m, 1) & SENSE)) return NEXT;
    message(m, record ? "PRESS RECORD & PLAY ON TAPE" : "\rPRESS PLAY ON TAPE");
    UNTIL(!(rd(m, 1) & SENSE) || stop_pressed(m));
    if (!stop_pressed(m)) message(m, "\rOK\r");
    END;
}

/* Recording. A pulse is half low, half high: how long is half a pulse, in units
 * of two cycles? */
enum { HALFSHORT = 94, HALFMEDIUM = 130, HALFLONG = 170 };

static int half_pulse(c64 *m)
{
    int i = V(PULSE);
    if (i == FIRST) return HALFLONG;
    if (i == SECOND) return HALFMEDIUM;
    int bit = i < PARITYBIT ? V(TAPEBYTE) & 1 : V(PARITY);
    if (i & 1) return bit ? HALFMEDIUM : HALFSHORT;
    V(TAPEBYTE) >>= 1;
    V(PARITY) ^= (uint8_t)bit;
    return bit ? HALFSHORT : HALFMEDIUM;
}

static int time_over(c64 *m) { return rd(m, CIA1 + 13) & 0x02; }

static int write_byte(c64 *m)
{
    BEGIN(BYTE)
    V(PARITY) = 1;
    for (V(PULSE) = FIRST; V(PULSE) <= LASTPULSE; V(PULSE)++) {
        V(HALF) = (uint8_t)half_pulse(m);
        UNTIL(time_over(m));
        wr(m, 1, rd(m, 1) | WRITE);
        set_timer(m, 2 * V(HALF));
        UNTIL(time_over(m));
        wr(m, 1, rd(m, 1) & ~WRITE);
        set_timer(m, 2 * V(HALF));
    }
    scan_stop(m);
    END;
}

/* COUNT short pulses, with LONGFIRST the first one is long */
static int write_shorts(c64 *m)
{
    BEGIN(BYTE)
    for (; word(m, COUNT); set_word(m, COUNT, word(m, COUNT) - 1)) {
        V(HALF) = V(LONGFIRST) ? HALFLONG : HALFSHORT;
        V(LONGFIRST) = 0;
        UNTIL(time_over(m));
        wr(m, 1, rd(m, 1) | WRITE);
        set_timer(m, 2 * V(HALF));
        UNTIL(time_over(m));
        wr(m, 1, rd(m, 1) & ~WRITE);
        set_timer(m, 2 * V(HALF));
        scan_stop(m);
        if (stop_pressed(m)) return NEXT;
    }
    END;
}

/* from STAL to before EAL, COUNT short pulses first */
static int write_block(c64 *m)
{
    BEGIN(COMMAND)
    tape_on(m);
    for (V(LEFT) = 5; V(LEFT); V(LEFT)--) {         /* until the motor runs evenly */
        set_timer(m, 0xFFFF);
        UNTIL(time_over(m));
    }
    set_timer(m, 2 * HALFSHORT);
    V(LONGFIRST) = 0;
    V(COPY) = FIRSTCOPY;
    for (;;) {
        DO(write_shorts(m));
        for (V(LEFT) = 9; V(LEFT) && !stop_pressed(m); V(LEFT)--) {
            V(TAPEBYTE) = V(LEFT) | V(COPY);
            DO(write_byte(m));
        }
        V(SUM) = 0;
        for (memcpy(&V(SAL), &V(STAL), 2); word(m, SAL) < word(m, EAL); set_word(m, SAL, word(m, SAL) + 1)) {
            if (stop_pressed(m)) return NEXT;
            V(TAPEBYTE) = rd(m, word(m, SAL));
            V(SUM) ^= V(TAPEBYTE);
            DO(write_byte(m));
        }
        V(TAPEBYTE) = V(SUM);
        DO(write_byte(m));
        if (stop_pressed(m)) return NEXT;
        if (!V(COPY)) break;
        V(COPY) = 0;
        V(LONGFIRST) = 1;
        set_word(m, COUNT, 81);
    }
    UNTIL(time_over(m));                 /* one more edge ends the last pulse */
    wr(m, 1, rd(m, 1) | WRITE);
    set_timer(m, 2 * HALFSHORT);
    UNTIL(time_over(m));
    END;
}

/* Playing. While it looks for a byte (SEEK) every pulse that is not long counts
 * as a short one, and AVERAGE follows the speed of the tape in small steps.
 * Within the bytes the number of pulses says where the next one begins, so that
 * a wrong pulse spoils only one of them. */

static int next_pulse(c64 *m)
{
    wr(m, CIA1 + 15, 0);
    int time = (0xFFFF - word(m, CIA1 + 6)) >> 2, average = V(AVERAGE);
    set_timer(m, 0xFFFF);
    if (!time || time > 0xFF) return GAP;           /* 0: the timer has stopped */
    if (V(PULSE) == SEEK && time < average + (average >> 1)) {
        if (time > average) V(AVERAGE)++;
        if (time < average) V(AVERAGE)--;
        return SHORT;
    }
    if (time < average + (average >> 3) + (average >> 4)) return SHORT;
    return time < average + (average >> 1) + (average >> 3) ? MEDIUM : LONG;
}

/* takes a pulse, 1 = that was the last one of the byte */
static int byte_complete(c64 *m, int kind)
{
    int i = V(PULSE);
    if (i == SEEK) {
        if (kind == LONG) V(PULSE) = SECOND;
        else if (kind != SHORT) V(SHORTS) = 0;
        else if (V(SHORTS) < 0xFF) V(SHORTS)++;
        return 0;
    }
    if (kind == LONG && i != FIRST) {               /* here a byte begins */
        V(PULSE) = SECOND;
        if (i > 10) {
            V(BEGUN) = 1;
            V(FOUND) = WRONG;
            return 1;
        }
        V(FOUND) = GOOD;
        return 0;
    }
    if (i == FIRST) {
        if (kind != LONG) V(FOUND) = WRONG;
    } else if (i == SECOND) {
        V(PARITY) = 1;
        if (kind == SHORT && V(FOUND) == GOOD) {
            V(FOUND) = MARK;
            return 1;
        }
        if (kind != MEDIUM) V(FOUND) = WRONG;
    } else if (i & 1) {                             /* first half of a bit */
        V(HALF) = (uint8_t)kind;
    } else {
        if (kind + V(HALF) != SHORT + MEDIUM) V(FOUND) = WRONG;
        if (V(HALF)) V(PARITY) ^= 1;
        if (i < PARITYBIT) V(TAPEBYTE) = (uint8_t)(V(TAPEBYTE) >> 1 | (V(HALF) ? 0x80 : 0));
    }
    V(PULSE)++;
    if (i < LASTPULSE) return 0;
    if (V(PARITY)) V(FOUND) = WRONG;
    return 1;
}

/* the next byte into TAPEBYTE; the pulses between the bytes are counted if it
 * looks for them (SEEKING) */
static int read_byte(c64 *m)
{
    BEGIN(BYTE)
    V(PULSE) = V(BEGUN) ? SECOND : V(SEEKING) ? SEEK : FIRST;
    if (V(SEEKING)) V(SHORTS) = 0;
    V(BEGUN) = 0;
    V(FOUND) = GOOD;
    do {
        UNTIL(rd(m, CIA1 + 13) & 0x10 || (scan_stop(m), stop_pressed(m)));
        if (stop_pressed(m)) return NEXT;
    } while (!byte_complete(m, next_pulse(m)));
    END;
}

/* 1 if the byte is right now, in the memory or compared with it */
static int byte_taken(c64 *m)
{
    int a = word(m, SAL);
    if (V(FOUND) != GOOD) return 0;
    if (V(COMPARE)) return rd(m, a) == V(TAPEBYTE);
    wr(m, a, V(TAPEBYTE));
    return 1;
}

/* A block to STAL up to before EAL. Bytes that were wrong in the first copy are
 * noted at the bottom of the stack (WRONGS: how many). If there are too many or
 * the copy was too short, only the second one counts.
 *
 * If the block contains the vector CINV, the program on the tape has the interrupt
 * from then on, and LOAD has to end there: some fast loaders start like this. Found
 * with the tape of C64anabalt, which works only that way. SAL is before EAL then. */
static int read_block(c64 *m)
{
    BEGIN(COMMAND)
    V(IRQTMP + 1) = V(CINV + 1);
    tape_on(m);
    set_timer(m, 0xFFFF);
    rd(m, CIA1 + 13);
    V(AVERAGE) = USUAL;
    V(BEGUN) = 0;
    V(AGAIN) = 0;
    do {
        V(LEFT) = 0;
        do {                                        /* many short pulses, then $x9 to $x1 */
            V(SEEKING) = !V(LEFT);
            DO(read_byte(m));
            if (stop_pressed(m)) return NEXT;
            if (V(LEFT)) V(LEFT)--;
            else if (V(SHORTS) >= LEADER && V(FOUND) == WRONG) V(LEFT) = 8;
        } while (V(SHORTS) < LEADER || V(FOUND) != GOOD || !(V(TAPEBYTE) & 0x7F) || (V(TAPEBYTE) & 0x7F) > 9);
        V(SEEKING) = 0;
        V(COPY) = V(TAPEBYTE) & FIRSTCOPY;
        for (V(LEFT) = V(TAPEBYTE) & 0x7F; V(LEFT) > 1; V(LEFT)--) {
            DO(read_byte(m));
            if (stop_pressed(m)) return NEXT;
        }
        if (!V(AGAIN)) {
            V(ST) = 0;
            V(WRONGS) = 0;
            V(SUMKNOWN) = 0;
        }
        V(NOTED) = 0;
        V(KEPT) = 0;
        for (memcpy(&V(SAL), &V(STAL), 2); word(m, SAL) < word(m, EAL); set_word(m, SAL, word(m, SAL) + 1)) {
            DO(read_byte(m));
            if (stop_pressed(m)) return NEXT;
            if (V(FOUND) == MARK) {
                V(ST) |= ST_SHORT;
                break;
            }
            if (word(m, SAL) == CINV + 1 && !V(COMPARE) && byte_taken(m)) return NEXT;
            if (!V(AGAIN)) {
                if (byte_taken(m)) continue;
                if (V(WRONGS) < MARKED) memcpy(&V(0x100 + 2 * V(WRONGS)), &V(SAL), 2);
                if (V(WRONGS) <= MARKED) V(WRONGS)++;
            } else if (V(NOTED) < V(WRONGS) && word(m, 0x100 + 2 * V(NOTED)) == word(m, SAL)) {
                V(NOTED)++;
                if (!byte_taken(m)) V(KEPT)++;
            }
        }
        if (V(AGAIN)) V(WRONGS) = V(KEPT);
        if (V(FOUND) != MARK) {
            DO(read_byte(m));
            if (stop_pressed(m)) return NEXT;
            if (V(FOUND) == GOOD) {
                V(SUM) = V(TAPEBYTE);
                V(SUMKNOWN) = 1;
            }
            if (V(COPY)) {
                DO(read_byte(m));
                if (stop_pressed(m)) return NEXT;
                if (V(FOUND) == GOOD) V(ST) |= ST_LONG;
            }
        }
        V(AGAIN) = !(V(ST) & ST_SHORT) && V(WRONGS) <= MARKED;
    } while (V(COPY));
    if (V(WRONGS)) V(ST) |= ST_WRONG;
    for (memcpy(&V(SAL), &V(STAL), 2); word(m, SAL) < word(m, EAL); set_word(m, SAL, word(m, SAL) + 1))
        V(SUM) ^= rd(m, word(m, SAL));
    if (V(SUM) || !V(SUMKNOWN)) V(ST) |= ST_SUM;
    END;
}

/* ---------- Files on tape ---------- */

static int buffer(c64 *m) { return word(m, TAPEBUF); }
static int no_buffer(const c64 *m) { return m->ram[TAPEBUF + 1] < 2; }

static void block_is_buffer(c64 *m)
{
    set_word(m, STAL, buffer(m));
    set_word(m, EAL, buffer(m) + TAPEBLOCK);
}

static int write_header(c64 *m, int kind)
{
    int b = buffer(m);
    BEGIN(TRANSFER)
    for (int i = 0; i < TAPEBLOCK; i++) V(b + i) = SPACE;
    V(b) = (uint8_t)kind;
    set_word(m, b + 1, word(m, STAL));
    set_word(m, b + 3, word(m, EAL));
    for (int i = 0; i < V(FNLEN) && i < TAPEBLOCK - NAME_AT; i++) V(b + NAME_AT + i) = rd(m, word(m, FNADR) + i);
    block_is_buffer(m);
    set_word(m, COUNT, 27136);
    DO(write_block(m));
    END;
}

static int write_buffer(c64 *m)
{
    BEGIN(TRANSFER)
    DO(press_key(m, 1));
    if (stop_pressed(m)) return NEXT;
    V(buffer(m)) = DATABLOCK;
    block_is_buffer(m);
    set_word(m, COUNT, 5376);
    DO(write_block(m));
    tape_off(m);
    V(BUFPT) = 1;
    END;
}

static int is_wanted(c64 *m, int data)
{
    int b = buffer(m);
    if (data ? V(b) != DATAFILE : V(b) != PROGRAM && V(b) != FIXEDPROGRAM) return 0;
    for (int i = 0; i < V(FNLEN); i++) if (rd(m, word(m, FNADR) + i) != V(b + NAME_AT + i)) return 0;
    return 1;
}

/* the header of the file into the buffer, or that of the end of the tape */
static int find_header(c64 *m, int data)
{
    int kind;
    BEGIN(TRANSFER)
    say_searching(m);
    UNTIL(!still_busy(m));
    do {
        block_is_buffer(m);
        V(COMPARE) = 0;
        DO(read_block(m));
        if (stop_pressed(m)) return NEXT;
        kind = V(buffer(m));
        if (V(ST) & (ST_SHORT | ST_LONG) || !kind || kind == DATABLOCK || kind > ENDOFTAPE) continue;
        if (kind == ENDOFTAPE) return NEXT;
        if (talkative(m)) {
            tape_off(m);
            message(m, "\rFOUND ");
            for (int i = 0; i < 16; i++) screen_out(m, V(buffer(m) + NAME_AT + i));
            V(LEFT) = V(TIME + 1);                  /* time to read it, or a key next to STOP */
            UNTIL((uint8_t)(V(TIME + 1) - V(LEFT)) >= 2 || V(STKEY) != 0xFF);
            if (stop_pressed(m)) return NEXT;
        }
    } while (V(ST) & (ST_SHORT | ST_LONG) || !is_wanted(m, data));
    END;
}

static int load_from_tape(c64 *m)
{
    int b = buffer(m), from = word(m, b + 1), end = word(m, b + 3);
    BEGIN(JOB)
    if (no_buffer(m)) return fail(m, E_ILLEGAL);
    DO(press_key(m, 0));
    if (stop_pressed(m)) return broken_off(m);
    DO(find_header(m, 0));
    if (stop_pressed(m)) return broken_off(m);
    if (V(b) == ENDOFTAPE) {
        tape_off(m);
        return fail(m, E_NODEV);
    }
    if (V(b) == PROGRAM && !V(SA)) {                /* not to its own address */
        end += word(m, MEMUSS) - from;
        from = word(m, MEMUSS);
    }
    set_word(m, STAL, from);
    set_word(m, EAL, end);
    say_loading(m);
    UNTIL(!still_busy(m));
    V(COMPARE) = V(VERCK);
    DO(read_block(m));
    if (stop_pressed(m)) return broken_off(m);
    if (word(m, SAL) < word(m, EAL)) {              /* the tape runs on, each pulse is an interrupt */
        wr(m, CIA1 + 13, 0x90);
        interrupts(m, 1);
        UNTIL(V(CINV + 1) == V(IRQTMP + 1) || (scan_stop(m), stop_pressed(m)));
        if (stop_pressed(m)) return broken_off(m);
    } else tape_off(m);
    loaded(m);
    END;
}

static int save_to_tape(c64 *m)
{
    int b = buffer(m);
    BEGIN(JOB)
    if (no_buffer(m)) return fail(m, E_ILLEGAL);
    DO(press_key(m, 1));
    if (stop_pressed(m)) return broken_off(m);
    say_saving(m);
    UNTIL(!still_busy(m));
    DO(write_header(m, V(SA) & 1 ? FIXEDPROGRAM : PROGRAM));
    if (stop_pressed(m)) return broken_off(m);
    set_word(m, STAL, word(m, b + 1));
    set_word(m, EAL, word(m, b + 3));
    set_word(m, COUNT, 5376);
    DO(write_block(m));
    if (V(SA) & 2 && !stop_pressed(m)) DO(write_header(m, ENDOFTAPE));
    if (stop_pressed(m)) return broken_off(m);
    tape_off(m);
    carry(m, 0);
    END;
}

static int open_on_tape(c64 *m)
{
    int write = V(SA) & 0x0F;
    BEGIN(JOB)
    if (no_buffer(m)) return fail(m, E_ILLEGAL);
    DO(press_key(m, write));
    if (stop_pressed(m)) return broken_off(m);
    if (write) DO(write_header(m, DATAFILE));
    if (!write) DO(find_header(m, 1));
    if (stop_pressed(m)) return broken_off(m);
    tape_off(m);
    if (!write && V(buffer(m)) == ENDOFTAPE) return fail(m, E_NODEV);
    V(BUFPT) = write ? 1 : TAPEBLOCK - 1;           /* the next free one, the last one read */
    carry(m, 0);
    END;
}

static int put_on_tape(c64 *m)
{
    BEGIN(JOB)
    if (V(BUFPT) >= TAPEBLOCK) DO(write_buffer(m));
    if (stop_pressed(m)) return broken_off(m);
    V(buffer(m) + V(BUFPT)) = m->k.a;
    V(BUFPT)++;
    result(m, m->k.a);
    carry(m, 0);
    END;
}

/* the byte 0 ends the file */
static int close_on_tape(c64 *m)
{
    BEGIN(JOB)
    if (V(BUFPT) >= TAPEBLOCK) DO(write_buffer(m));
    V(buffer(m) + V(BUFPT)) = 0;
    if (!stop_pressed(m)) DO(write_buffer(m));
    if (V(SA) & 2 && !stop_pressed(m)) DO(write_header(m, ENDOFTAPE));
    if (stop_pressed(m)) return broken_off(m);
    tape_off(m);
    carry(m, 0);
    END;
}

/* the next byte of the file into k->in */
static int next_from_tape(c64 *m)
{
    BEGIN(TRANSFER)
    if (++V(BUFPT) >= TAPEBLOCK) {
        DO(press_key(m, 0));
        if (stop_pressed(m)) return NEXT;
        block_is_buffer(m);
        V(COMPARE) = 0;
        DO(read_block(m));
        if (stop_pressed(m)) return NEXT;
        tape_off(m);
        V(BUFPT) = 1;
    }
    m->k.in = V(buffer(m) + V(BUFPT));
    END;
}

static int get_from_tape(c64 *m)
{
    BEGIN(JOB)
    DO(next_from_tape(m));
    if (stop_pressed(m)) return broken_off(m);
    m->k.a = m->k.in;
    DO(next_from_tape(m));                          /* was that the last one? */
    if (stop_pressed(m)) return broken_off(m);
    if (!m->k.in) V(ST) |= ST_EOF;
    V(BUFPT)--;
    result(m, m->k.a);
    carry(m, 0);
    END;
}

/* ---------- Functions that wait ---------- */

static int go_on(c64 *m)
{
    kernal_state *k = &m->k;
    switch (k->job) {
    case KC_LISTEN: return command(m, 0x20 | k->a);
    case KC_TALK: return command(m, 0x40 | k->a);
    case KC_ATTENTION: return command(m, k->a);
    case KC_SECOND: return second(m, k->a);
    case KC_TKSA: return talk_second(m, k->a);
    case KC_TURN: return turn_around(m);
    case KC_SENDBYTE: return send_byte(m);
    case KC_CIOUT:
        if (data_out(m, k->a) == WAIT) return WAIT;
        return fine(m);
    case KC_UNLSN: return unlisten(m);
    case KC_UNTLK: return untalk(m);
    case KC_ACPTR:
        if (receive_byte(m) == WAIT) return WAIT;
        result(m, k->in);
        return fine(m);
    case KC_SENDNAME:
        if (send_name(m) == WAIT) return WAIT;
        return V(ST) & ST_NODEV ? fail(m, E_NODEV) : fine(m);
    case KC_CLOSEFILE:
        if (close_file(m) == WAIT) return WAIT;
        return fine(m);
    case KC_CHKIN: return input_from_drive(m);
    case KC_CHKOUT: return output_to_drive(m);
    case KC_CLRCHN: return clear_channels(m);
    case KC_STOP: return stop(m);
    case KC_ERROR: return report_error(m);
    case KC_LOADFILE: return load_file(m);
    case KC_SAVEFILE: return save_file(m);
    case KC_TAPELOAD: return load_from_tape(m);
    case KC_TAPESAVE: return save_to_tape(m);
    case KC_TAPEOPEN: return open_on_tape(m);
    case KC_TAPECLOSE: return close_on_tape(m);
    case KC_TAPEGET: return get_from_tape(m);
    case KC_TAPEPUT: return put_on_tape(m);
    case KC_RS232GET: return wait_for_rs232(m);
    case KC_RS232PUT: return put_on_rs232(m);
    default:                                        /* e.g. a snapshot from the middle of LOAD */
        result(m, E_NODEV);
        carry(m, 1);
        return NEXT;
    }
}

/* An interrupt (or a program's own STOP routine) may call a function while another
 * one waits, which then waits further below on the stack. That one goes on later. */
static void job_done(c64 *m)
{
    int inside = m->k_outer.job && m->k.stack < m->k_outer.stack;
    m->k.job = KC_NONE;
    if (inside) m->k = m->k_outer;
    m->k_outer.job = KC_NONE;
}

/* Begins a job; if it has to wait, the CPU goes on in the loop with BUSY.
 * The caller's RTS follows the call in the ROM, so NEXT ends the function. */
static int start(c64 *m, int job, int a)
{
    if (m->k.job && m->cpu.s < m->k.stack) m->k_outer = m->k;
    m->k.job = job;
    m->k.a = (uint8_t)a;
    m->k.stack = m->cpu.s;
    from_start(m, m->k.at);
    int r = go_on(m);
    if (r == WAIT) return jump(m, KERNAL_AT_BUSY);
    if (r == NEXT) job_done(m);
    return r;                                       /* JUMP: an error, still waiting */
}

static int busy(c64 *m)
{
    int r = go_on(m);
    if (r == NEXT) job_done(m);
    return r;
}

/* ---------- All functions ---------- */

static int call(c64 *m, int function)
{
    cpu6510 *c = &m->cpu;
    switch (function) {
    case KC_PAUSE: return still_busy(m) ? WAIT : NEXT;
    case KC_BUSY: return busy(m);
    case KC_READY:
        if (still_busy(m)) return WAIT;
        interrupts(m, 1);
        return jump(m, word(m, 0xA000));

    case KC_RESET: return reset(m, 1);
    case KC_RESET2: return reset(m, 0);
    case KC_WARM: return warm_start(m);
    case KC_CARTRIDGE: flag(m, CPU_FLAG_Z, cartridge(m)); return NEXT;
    case KC_RESTOR: vectors(m, 0xFD30, 0); return NEXT;
    case KC_VECTOR: vectors(m, c->x | c->y << 8, c->p & CPU_FLAG_C); return NEXT;
    case KC_RAMTAS: clear_memory(m); return NEXT;
    case KC_MEMORY: set_memory(m); return NEXT;
    case KC_IOINIT: init_io(m); return NEXT;
    case KC_CINT: init_editor(m); return NEXT;
    case KC_TIMER: start_timer(m); return NEXT;
    case KC_INTERRUPT: return interrupt(m);
    case KC_FAKE: V(0x100 + (uint8_t)(c->s + 1)) &= (uint8_t)~CPU_FLAG_B; return NEXT;
    case KC_NMI: return nmi(m);
    case KC_CLOCK: clock_tick(m); return NEXT;
    case KC_CURSOR: blink(m); tape_motor(m); return NEXT;

    case KC_SCREENINIT: init_screen(m); return NEXT;
    case KC_COLORINIT: init_color(m, c->a); return NEXT;
    case KC_CLEAR: clear_screen(m); return NEXT;
    case KC_HOME: locate(m, 0, 0); return NEXT;
    case KC_LOCATE: locate(m, V(TBLX), V(PNTR)); return NEXT;
    case KC_DEVICES: default_devices(m); init_vic(m, 47); return NEXT;
    case KC_VICREGS: init_vic(m, c->x); return NEXT;
    case KC_PLOT:
        if (!(c->p & CPU_FLAG_C)) locate(m, c->x, c->y);
        c->x = V(TBLX);
        c->y = V(PNTR);
        return jump(m, KERNAL_AT_RTS);
    case KC_PLOTSET:
        locate(m, c->x, c->y);
        c->x = V(TBLX);
        c->y = V(PNTR);
        return NEXT;
    case KC_SCREEN: c->x = COLS; c->y = ROWS; return NEXT;
    case KC_IOBASE: c->x = 0; c->y = CIA1 >> 8; return NEXT;
    case KC_QUOTE: if (c->a == QUOTE) V(QTSW) ^= 1; return NEXT;
    case KC_SCREENOUT:
        screen_out(m, c->a);
        interrupts(m, 1);
        result(m, c->a);
        return fine(m);
    case KC_SCREENIN: return screen_in(m);
    case KC_SCROLL: scroll(m); return NEXT;
    case KC_CLEARROW: clear_row(m, c->x); takes(m, 600); return NEXT;
    case KC_DISPLAY: V(BLNCT) = 2; color_pointer(m); set_cell(m, V(PNTR), c->a, c->x); return NEXT;
    case KC_DISPLAY1: set_cell(m, V(PNTR), c->a, c->x); return NEXT;
    case KC_COLORPTR: color_pointer(m); return NEXT;

    case KC_SCNKEY: return scan_keys(m);
    case KC_KEYTABLE: return key_table(m);
    case KC_KEYDECODE: return key_decode(m);
    case KC_KEYGET: result(m, key_from_buffer(m)); return NEXT;
    case KC_UDTIM: clock_tick(m); return NEXT;
    case KC_STOPSCAN: scan_stop(m); return NEXT;
    case KC_STOP:                                   /* no RTS behind this one, see rom/kernal.asm */
        if (V(STKEY) == 0x7F && (m->k.job == KC_LOADFILE || m->k.job == KC_SAVEFILE)) {
            V(NDX) = 0;                             /* from own_stop(): they end by themselves */
            result(m, 0);
            carry(m, 1);
            return jump(m, KERNAL_AT_RTS);
        }
        if (V(STKEY) == 0x7F) return start(m, KC_STOP, 0) == JUMP ? JUMP : jump(m, KERNAL_AT_RTS);
        result(m, V(STKEY));
        carry(m, c->a > 0x7F);
        flag(m, CPU_FLAG_Z, 0);
        return jump(m, KERNAL_AT_RTS);
    case KC_NOSTOP: flag(m, CPU_FLAG_Z, 0); return NEXT;
    case KC_RDTIM:
        c->y = V(TIME);
        c->x = V(TIME + 1);
        result(m, V(TIME + 2));
        interrupts(m, 1);
        return NEXT;
    case KC_SETTIM:
        V(TIME) = c->y;
        V(TIME + 1) = c->x;
        V(TIME + 2) = c->a;
        interrupts(m, 1);
        return NEXT;

    case KC_LISTEN: case KC_TALK: case KC_SECOND: case KC_TKSA: case KC_CIOUT: case KC_ACPTR:
    case KC_UNTLK: case KC_UNLSN: case KC_SENDBYTE: case KC_TURN:
        return start(m, function, c->a);
    case KC_ATTENTION: return start(m, function, V(BSOUR));
    case KC_TAKEN:
        if (!clk_free(m) || (m->disk && m->disk->drive.talking)) {
            interrupts(m, 1);
            return NEXT;
        }
        return WAIT;
    case KC_ATNHI: let_go(m, ATN); return NEXT;
    case KC_CLKHI: let_go(m, CLK); return NEXT;
    case KC_CLKLO: pull(m, CLK); return NEXT;
    case KC_DATHI: let_go(m, DATA); return NEXT;
    case KC_DATLO: pull(m, DATA); return NEXT;
    case KC_BUSIN: {
        int v = rd(m, CIA2);
        result(m, v << 1);
        carry(m, v & 0x80);
        return NEXT;
    }
    case KC_WAIT1MS: takes(m, 1000); return NEXT;

    case KC_GETIN:
        if (!V(DFLTN)) {
            result(m, V(NDX) ? key_from_buffer(m) : 0);
            return fine(m);
        }
        if (V(DFLTN) == 2) {
            result(m, from_rs232(m));
            return fine(m);
        }
        /* fall through */
    case KC_CHRIN:
        if (V(DFLTN) == 2) return start(m, KC_RS232GET, 0);
        if (V(DFLTN) > 3) {
            if (!V(ST)) return start(m, KC_ACPTR, 0);
            result(m, CR);
            return fine(m);
        }
        if (V(DFLTN) == 1) return start(m, KC_TAPEGET, 0);
        if (V(DFLTN) == 3) {                        /* the screen as a file */
            V(CRSW) = 3;
            V(INDX) = V(LNMX);
        } else if (!V(DFLTN)) {
            V(LXSP) = V(TBLX);
            V(LXSP + 1) = V(PNTR);
        } else {
            result(m, 0);
            return fine(m);
        }
        return jump(m, 0xE632);
    case KC_CHROUT:
        if (V(DFLTO) == 3) return call(m, KC_SCREENOUT);
        if (V(DFLTO) == 1) return start(m, KC_TAPEPUT, c->a);
        if (V(DFLTO) == 2) return start(m, KC_RS232PUT, c->a);
        return V(DFLTO) > 3 ? start(m, KC_CIOUT, c->a) : fine(m);
    case KC_CHKIN: case KC_CHKOUT: return channel(m, c->x, function);
    case KC_CLALL: V(LDTND) = 0; return start(m, KC_CLRCHN, 0);
    case KC_CLRCHN: return start(m, function, 0);
    case KC_CLOSE: return close_channel(m, c->a);
    case KC_OPEN: return open_file(m);
    case KC_SENDNAME: case KC_CLOSEFILE: return start(m, function, 0);
    case KC_LOAD: V(MEMUSS) = c->x; V(MEMUSS + 1) = c->y; return jump(m, word(m, ILOAD));
    case KC_LOAD2: return load(m);
    case KC_LOADFILE:
        if (m->disk && V(FA) == 8) {
            c64_image_load(m);
            return JUMP;
        }
        return start(m, function, 0);
    case KC_TAPELOAD: return start(m, function, 0);
    case KC_LOADED: return loaded(m);
    case KC_SAVE:
        V(EAL) = c->x;
        V(EAL + 1) = c->y;
        set_word(m, STAL, word(m, c->a));
        return jump(m, word(m, ISAVE));
    case KC_SAVE2: return save(m);
    case KC_SAVEFILE: return start(m, function, 0);
    case KC_SEARCHING: say_searching(m); return NEXT;
    case KC_FILENAME: print_name(m); return NEXT;
    case KC_LOADING: say_loading(m); return NEXT;
    case KC_SAVING: say_saving(m); return NEXT;
    case KC_ERROR: return fail(m, (c->pc - 0xF6FB) / 3 + 1);    /* nine entries, 3 bytes each */

    case KC_SETNAM: V(FNLEN) = c->a; V(FNADR) = c->x; V(FNADR + 1) = c->y; return NEXT;
    case KC_SETLFS: V(LA) = c->a; V(FA) = c->x; V(SA) = c->y; return NEXT;
    case KC_READST:
        result(m, V(FA) == 2 ? V(RSSTAT) : V(ST));
        if (V(FA) == 2) V(RSSTAT) = 0;
        return NEXT;
    case KC_SETMSG: V(MSGFLG) = c->a; result(m, V(ST)); return NEXT;
    case KC_ORST: V(ST) |= c->a; result(m, V(ST)); return NEXT;
    case KC_SETTMO: V(TIMOUT) = c->a; return NEXT;
    case KC_MEMTOP: case KC_MEMBOT: case KC_MEMTOPSET: {
        int a = function == KC_MEMBOT ? MEMSTR : MEMSIZ;
        if (function != KC_MEMTOPSET && (c->p & CPU_FLAG_C)) {
            c->x = V(a);
            c->y = V(a + 1);
        }
        V(a) = c->x;
        V(a + 1) = c->y;
        return NEXT;
    }
    case KC_COPYPTR: memcpy(&V(SAL), &V(STAL), 2); return NEXT;
    case KC_ATEND: carry(m, word(m, SAL) >= word(m, EAL)); return NEXT;
    case KC_INCPTR: set_word(m, SAL, word(m, SAL) + 1); return NEXT;
    default: return NEXT;
    }
}

int kernal_is_own(const uint8_t *rom)
{
    return memcmp(rom + 0x04F0, KERNAL_SIGNATURE, 16) == 0;
}

/* Lines above that come or go change it. If only their meaning changes, count STATE up. */
uint32_t kernal_state_id(void)
{
    enum { STATE = 2 };
    return (uint32_t)(__LINE__ * 65599u + sizeof(kernal_state) * 251u + offsetof(kernal_state, at) + STATE * 7919u);
}

void kernal_run(c64 *m)
{
    cpu6510 *c = &m->cpu;
    /* one function may lead straight to the next; a pending interrupt goes first */
    for (int n = 0; n < 8 && !c->int_pending; n++) {
        uint16_t pc = c->pc, at = pc & 0x1FFF;
        if (pc < 0xE000 || m->kernal[at] != KERNAL_OPCODE) return;
        /* also from a copy of the ROM in the RAM below it */
        if (c64_peek(m, pc) != KERNAL_OPCODE || c64_peek(m, (uint16_t)(pc + 1)) != m->kernal[(at + 1) & 0x1FFF]) return;
        int function = m->kernal[(at + 1) & 0x1FFF], r = call(m, function);
        if (r == WAIT) c->pc = (uint16_t)(pc - 1);
        else if (r == NEXT) c->pc = (uint16_t)(pc + 2);
        if (r == NEXT && function != KC_PAUSE && still_busy(m) && m->kernal[(at + 2) & 0x1FFF] == 0x60)
            c->pc = KERNAL_AT_PAUSE;
    }
}
