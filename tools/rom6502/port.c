/* port.c - functions of our KERNAL that are different on a real 6502
 *
 * Here a function may simply wait. Tape: the pulses are counted in loops instead of
 * a function that is called again for each of them; STOP leaves all functions at once. */

/* ---------- Begin and end of a function that programs call ---------- */

/* Registers and flags into variables; the function's RTS leads to the second part */
#pragma noinline enter
void enter(void)
{
    asm("sta {A_}; stx {X_}; sty {Y_}; php; pla; sta {P_}; pla; tax; pla; tay; jsr back;"
        "ldx {X_}; ldy {Y_}; lda {P_}; pha; lda {A_}; plp; rts;"
        "back: tya; pha; txa; pha; tsx; stx {S_}");
}

/* back to the program from any depth */
#pragma noinline leave
static void leave(void) { asm("ldx {S_}; txs; pla; pla; rts"); }

#pragma noinline set_carry clear_carry allow_interrupts no_interrupts result
static void set_carry(void) { P_ |= CPU_FLAG_C; }
static void clear_carry(void) { P_ &= (uint8_t)~CPU_FLAG_C; }
static void allow_interrupts(void) { asm("cli"); P_ &= (uint8_t)~CPU_FLAG_I; }
static void no_interrupts(void) { asm("sei"); P_ |= CPU_FLAG_I; }

static void result(c64 *m, uint8_t a)
{
    A_ = a;
    asm("lda {a}; php; pla; and #$82; sta {a}; lda {P_}; and #$7D; ora {a}; sta {P_}");
}

/* about N * 5 us */
#pragma noinline pause
static void pause(uint8_t n) { asm("ldx {n}; a: dex; bne a"); }

/* 0.3 s */
#pragma noinline slow
static void slow(void) { asm("ldy #0; ldx #0; a: dex; bne a; dey; bne a"); }

/* ---------- Screen ---------- */

#define LINE AT(PNT)            /* the line with the cursor, its colors */
#define COLORS AT(USER)

static uint16_t row_address(c64 *m, uint8_t row) { return ((uint16_t)(uint8_t)(row * 10) << 2) + (V(HIBASE) << 8); }
static uint8_t cell(c64 *m, uint8_t pos) { return LINE[pos]; }
static uint8_t cell_color(c64 *m, uint8_t pos) { return COLORS[pos]; }

#pragma noinline set_cell
static void set_cell(c64 *m, uint8_t pos, uint8_t code, uint8_t color)
{
    LINE[pos] = code;
    COLORS[pos] = color;
}

static uint8_t column(c64 *m) { return V(PNTR) < COLS ? V(PNTR) : V(PNTR) - COLS; }

#pragma noinline move_cell
static void move_cell(uint8_t to, uint8_t from) { set_cell(m, to, cell(m, from), cell_color(m, from)); }

/* a row takes the text of the next or the last one */
static void copy_row(c64 *m, uint8_t to, uint8_t from)
{
    uint8_t get = 0, put = 0;
    if (to < from) get = COLS; else { to = from; put = COLS; }
    point_to(m, to);
    for (uint8_t i = COLS; i; i--, get++, put++) {   /* fast, a long LIST depends on it */
        COLORS[put] = COLORS[get];
        LINE[put] = LINE[get];
    }
}

static void clear_row(c64 *m, uint8_t row)
{
    point_to(m, row);
    for (uint8_t i = COLS; i--;) set_cell(m, i, SPACE, V(COLOR));
}

static void delete_char(c64 *m)
{
    if (!V(TBLX) && !V(PNTR)) return;
    cursor_left(m);
    uint8_t i = V(PNTR);
    for (; i < V(LNMX); i++) move_cell(i, i + 1);
    set_cell(m, i, SPACE, V(COLOR));
}

static void insert_char(c64 *m)
{
    uint8_t i = V(LNMX);
    if (cell(m, i) != SPACE || i == V(PNTR)) {
        if (i == 2 * COLS - 1) return;              /* the line is full */
        V(TBLX)++;
        continue_line(m, 1);
        row_up();
        i = V(LNMX);
    }
    for (; i != V(PNTR); i--) move_cell(i, i - 1);
    set_cell(m, i, SPACE, V(COLOR));
    V(INSRT)++;
}

#pragma noinline to_column in_next_row home row_up own_vectors
static void to_column(uint8_t col) { locate(m, V(TBLX), col); }
static void home(c64 *m) { locate(m, 0, 0); }
static void own_vectors(c64 *m) { vectors(m, 0xFD30, 0); }

static void row_up(void)                            /* same column */
{
    V(TBLX)--;
    to_column(column(m));
}

static void in_next_row(uint8_t col)
{
    if (V(TBLX) >= ROWS) scroll(m);
    to_column(col);
}

static void advance(c64 *m)
{
    uint8_t pos = V(PNTR)++;
    if (pos == COLS - 1 || pos == 2 * COLS - 1) V(TBLX)++;
    if (pos < V(LNMX)) return;
    if (V(LNMX) == COLS - 1) continue_line(m, 0);
    else V(LXSP) >>= 1;
    in_next_row(0);
}

static void row_down(c64 *m, uint8_t col)
{
    uint8_t row = ++V(TBLX);
    if (row >= ROWS || begins_line(m, row)) V(LXSP) >>= 1;
    in_next_row(col);
}

static void next_line(c64 *m)
{
    V(INSRT) = V(RVS) = V(QTSW) = 0;
    do V(TBLX)++; while (V(TBLX) < ROWS && !begins_line(m, V(TBLX)));
    in_next_row(0);
}

static void screen_out(c64 *m, uint8_t c)
{
    V(LASTCH) = c;
    V(CRSW) = 0;
    if ((c & 0x7F) == CR) {
        next_line(m);
        return;
    }
    uint8_t shown = c & 0x60;
    if (!shown) {
        if (c != 0x94) shown = V(INSRT);
        if (c != 0x14) shown |= V(QTSW);
        if (!shown) {
            control(m, c);
            goto end;
        }
    }
    if (c == QUOTE) V(QTSW) ^= 1;
    uint8_t code = screen_code(c);
    if (c & 0x60 && V(RVS)) code |= 0x80;
    put(m, code);
    if (V(INSRT)) V(INSRT)--;
    advance(m);
end:
    if (V(INSRT)) V(QTSW) >>= 1;
}

/* the text at a place in the table of all texts, its last character has bit 7 set */
#pragma noinline say
static void say(uint8_t i)
{
    uint8_t c;
    allow_interrupts();
    do {
        c = TEXTS[i++];
        screen_out(m, c & 0x7F);
    } while (!(c & 0x80));
}

/* ---------- Keyboard and clock ---------- */

#pragma noinline take_key
static uint8_t take_key(void)
{
    uint8_t key = V(KEYD), i = 0;
    do {
        V(KEYD + i) = V(KEYD + 1 + i);
        i++;
    } while (i != V(NDX));
    V(NDX)--;
    allow_interrupts();
    return key;
}

static uint8_t key_from_buffer(c64 *m)
{
    X_ = V(NDX);
    clear_carry();
    return Y_ = take_key();
}

static void screen_in(c64 *m)
{
    uint8_t c, i, busy = V(CRSW);
    if (!busy) {                                    /* the user still types */
again:
        do {
            c = V(NDX);
            V(BLNSW) = V(AUTODN) = c;
        } while (!c);
        if (V(BLNON)) {                             /* take the cursor away */
            V(BLNON) = 0;
            put(m, V(GDBLN));
            COLORS[V(PNTR)] = V(GDCOL);
        }
        c = take_key();
        if (c == 0x83) {                            /* SHIFT + RUN/STOP */
            for (i = 9; i--;) V(KEYD + i) = "LOAD\rRUN\r"[i];
            V(NDX) = 9;
            goto again;
        }
        if (c != CR) {
            screen_out(m, c);
            goto again;
        }
        end_of_input(m);
    }
    c = CR;
    if (V(PNTR) < V(INDX)) {
        c = petscii(cell(m, V(PNTR)), V(QTSW));
        if (c == QUOTE) V(QTSW) ^= 1;
        V(PNTR)++;
    } else {
        if (busy) V(PNTR)++;
        V(CRSW) = 0;
        if (V(DFLTN) == 3 || V(DFLTO) != 3) screen_out(m, CR);
    }
    V(LASTCH) = c;
    if (c == 0xDE) c = 0xFF;                        /* pi */
    result(m, c);
    clear_carry();
}

static void blink(c64 *m)
{
    if (V(BLNSW) || --V(BLNCT)) return;
    V(BLNCT) = 20;
    color_pointer(m);
    uint8_t c = cell(m, V(PNTR)), color = V(GDCOL);
    if (!V(BLNON)) {
        V(GDBLN) = c;
        V(GDCOL) = cell_color(m, V(PNTR));
        color = V(COLOR);
    }
    set_cell(m, V(PNTR), c ^ 0x80, color);
    V(BLNON) ^= 1;
}

static void clock_tick(c64 *m)
{
    if (!++V(TIME + 2) && !++V(TIME + 1)) V(TIME)++;
    if (V(TIME) >= 0x4F && V(TIME + 1) >= 0x1A && V(TIME + 2)) V(TIME) = V(TIME + 1) = V(TIME + 2) = 0;
    scan_stop(m);
}

static void key_table(c64 *m)
{
    uint8_t shift = V(SHFLAG);
    if (shift == 3) {
        if (V(LSTSHF) == 3) {
            keys_done(m);
            return;
        }
        if (!(V(MODE) & 0x80)) V(0xD018) ^= 2;
    } else {
        shift = shift > 3 ? 6 : shift << 1;
        V(KEYTAB) = V(0xEB79 + shift);
        V(KEYTAB + 1) = V(0xEB7A + shift);
    }
    key_decode(m);
}

static void key_decode(c64 *m)
{
    uint8_t key = V(SFDX), code = AT(KEYTAB)[key], plain;
    if (key != V(LSTX)) V(DELAY) = 16;
    else {
        if (!(V(RPTFLG) & 0x80)) {
            if (V(RPTFLG) & 0x40) goto done;
            plain = code & 0x7F;
            if (plain == 0x7F) goto pressed;
            if (plain != 0x14 && plain != SPACE && plain != 0x1D && plain != 0x11) goto done;
        }
        if (V(DELAY) && --V(DELAY)) goto done;
        if (--V(KOUNT)) goto done;
        V(KOUNT) = 4;
        if (V(NDX)) goto done;
    }
pressed:
    key_pressed(m, key, code);
done:
    keys_done(m);
}

/* ---------- Start ---------- */

static void start_timer(c64 *m)
{
    uint8_t low = 17045 & 0xFF, high = 17045 >> 8;
    if (V(PALNTS)) {
        low = 16421 & 0xFF;
        high = 16421 >> 8;
    }
    V(CIA1 + 4) = low;
    V(CIA1 + 5) = high;
    V(CIA1 + 13) = 0x81;
    V(CIA1 + 14) = (V(CIA1 + 14) & 0x80) | 0x11;
    pull(m, CLK);
}

/* the first n registers of the VIC-II */
static void init_vic(c64 *m, uint8_t n)
{
    static const uint8_t from11[] = { 0x9B, 0x37, 0, 0, 0, 0x08, 0, 0x14, 0x0F, 0, 0, 0, 0, 0, 0,
                                      14, 6, 1, 2, 3, 4, 0, 1, 2, 3, 4, 5, 6, 7, 12 };
    do {
        n--;
        V(0xD000 + n) = n < 0x11 ? 0 : from11[(uint8_t)(n - 0x11)];
    } while (n);
    X_ = 0;
}

/* 312 lines of the picture or 263? */
static uint8_t is_pal(void)
{
    uint8_t line = 0;
    while (!(V(0xD011) & 0x80)) {}
    do line |= V(0xD012); while (V(0xD011) & 0x80);
    return line & 0x20 ? 1 : 0;
}

static void vectors(c64 *m, uint16_t table, uint8_t read)
{
    set_word(m, MEMUSS, table);
    uint8_t i = 32;
    do {
        i--;
        if (read) AT(MEMUSS)[i] = V(CINV + i); else V(CINV + i) = AT(MEMUSS)[i];
    } while (i);
}

static void clear_memory(c64 *m)
{
    asm("lda #0; tay; a: sta $0002,y; sta $0200,y; sta $0300,y; iny; bne a");
    V(TAPEBUF) = 0x3C;
    V(TAPEBUF + 1) = 0x03;
    asm("ldy #$A0; lda $8000; inc $8000; cmp $8000; bne a; ldy #$80;"               /* a cartridge at $8000? */
        "a: dec $8000; sty $C2; ldx #0; jsr entry_memory");
}
/* X/Y = end of the memory for BASIC; cartridges call this */
void entry_memory(void) { asm("stx $0283; sty $0284; lda #8; sta $0282; lda #4; sta $0288"); }

#pragma noinline both_cias
static void both_cias(uint8_t reg, uint8_t v) { asm("ldx {reg}; lda {v}; sta $DC00,x; sta $DD00,x"); }

static void init_io(c64 *m)
{
    both_cias(13, 0x7F);
    both_cias(14, 0x08);
    both_cias(15, 0x08);
    both_cias(3, 0x00);
    V(CIA1) = 0x7F;
    V(CIA1 + 2) = 0xFF;
    V(CIA2) = 0x07;
    V(CIA2 + 2) = 0x3F;
    V(0xD418) = 0;
    V(1) = 0xE7;
    V(0) = 0x2F;
    start_timer(m);
}

/* 0 (and Z) = there is one at $8000 */
static const uint8_t sign[6] = { 0, 0xC3, 0xC2, 0xCD, '8', '0' };
#pragma noinline entry_cartridge
uint8_t entry_cartridge(void) { asm("ldx #5; a: lda $8003,x; cmp {sign},x; bne b; dex; bne a; b: txa"); }

void entry_reset(void)
{
    asm("ldx #$FF; sei; txs; cld");
    if (!entry_cartridge()) asm("jmp ($8000)");
    asm("jmp $FCEF");
}

void entry_reset2(void)
{
    init_io(m);
    clear_memory(m);
    own_vectors(m);
    init_editor(m);
    slow();                                         /* a real drive needs its time to start, too */
    asm("cli; jmp ($A000)");
}

void entry_warm(void)
{
    own_vectors(m);
    init_io(m);
    init_screen(m);
    asm("jmp ($A002)");
}

void entry_nmi(void)
{
    V(CIA2 + 13) = 0x7F;
    if (V(CIA2 + 13) & 0x80) asm("jmp $FEBC");
    if (!entry_cartridge()) asm("jmp ($8002)");
    scan_stop(m);
    if (stop_pressed(m)) asm("jmp $FE66");
    asm("jmp $FEBC");
}

/* ---------- Interrupt ---------- */

void entry_fake(void) { asm("php; pla; and #$EF; pha; jmp $FF48"); }      /* a program calls it like an interrupt */
void entry_cursor(void) { blink(m); tape_motor(m); }

static void scan_keys(c64 *m)
{
    V(SFDX) = NOKEY;
    V(SHFLAG) = 0;
    V(CIA1) = 0;
    if (V(CIA1 + 1) == 0xFF) {
        key_pressed(m, NOKEY, 0xFF);
        keys_done(m);
        return;
    }
    uint8_t col = 0xFE;
    V(KEYTAB + 1) = 0;                              /* counts the keys; the pointer comes later */
    do {
        V(CIA1) = col;
        V(KEYTAB) = V(CIA1 + 1);
        do {
            if (!(V(KEYTAB) & 1)) {
                uint8_t code = V(0xEB81 + V(KEYTAB + 1));
                if (code < 5 && code != 3) V(SHFLAG) = code | V(SHFLAG);
                else V(SFDX) = V(KEYTAB + 1);       /* the last one in the table counts */
            }
            V(KEYTAB) >>= 1;
        } while (++V(KEYTAB + 1) & 7);
        col = (uint8_t)(col << 1 | 1);
    } while (col != 0xFF);
    set_word(m, KEYTAB, 0xEB81);
    asm("jmp ($028F)");
}

void entry_ramtas(void) { clear_memory(m); }
void entry_taken(void)
{
    enter();
    while (clk_free(m)) {}
    allow_interrupts();
}

/* ---------- Files ---------- */

static uint8_t find_file(c64 *m, uint8_t la)        /* 255: not open */
{
    uint8_t i = V(LDTND);
    do i--; while (!(i & 0x80) && V(LAT + i) != la);
    return i;
}

#pragma noinline fail                               /* it does not come back */
static void fail(c64 *m, uint8_t error)
{
    clear_channels(m);
    if (V(MSGFLG) & 0x40) {
        message(m, "\rI/O ERROR #");
        screen_out(m, '0' + error);
    }
    result(m, error);
    set_carry();
    leave();
}

static void channel(c64 *m, uint8_t la, uint8_t out)
{
    uint8_t i = find_file(m, la);
    if (i & 0x80) { fail(m, E_NOTOPEN); return; }
    use_file(m, i);
    V(ST) = 0;
    uint8_t fa = V(FA);
    if (fa > 3) {
        if (out) output_to_drive(m); else input_from_drive(m);
        return;
    }
    if (fa == 2) { fail(m, E_NODEV); return; }
    if (out) {
        if (!fa || fa == 1 && V(SA) == 0x60) { fail(m, E_NOTOUTPUT); return; }
    } else if (fa == 1 && V(SA) != 0x60) { fail(m, E_NOTINPUT); return; }
    V(DFLTN + out) = fa;
    result(m, fa);
    clear_carry();
}

/* 0: a drive, 1: tape, no return if it is something else */
#pragma noinline device
static uint8_t device(void)
{
    uint8_t fa = V(FA), error = E_ILLEGAL;
    if (fa == 1) return 1;
    if (fa == 2) error = E_NODEV;
    else if (fa > 3) {
        if (V(FNLEN)) return 0;
        error = E_NONAME;
    }
    fail(m, error);
}

static void load(c64 *m, uint8_t verify)
{
    V(VERCK) = verify;
    V(ST) = 0;
    if (device()) {
        go_TAPELOAD(m);
        return;
    }
    say_searching(m);
    go_LOADFILE(m);
}

static void save(c64 *m)
{
    if (device()) {
        go_TAPESAVE(m);
        return;
    }
    V(SA) = 0x61;
    go_SAVEFILE(m);
}

#pragma noinline limit_of_memory
static void limit_of_memory(uint8_t i)
{
    if (P_ & CPU_FLAG_C) {
        X_ = V(MEMSTR + i);
        Y_ = V(MEMSTR + 1 + i);
    }
    V(MEMSTR + i) = X_;
    V(MEMSTR + 1 + i) = Y_;
}

void entry_memtop(void) { enter(); limit_of_memory(MEMSIZ - MEMSTR); }
void entry_membot(void) { enter(); limit_of_memory(0); }

/* CLK low within 0.25 ms? 11 cycles for each round */
#pragma noinline wait_for_clk
static void wait_for_clk(void) { WITHIN(!clk_free(m), uint8_t, 23); }

static void turn_around(c64 *m)
{
    no_interrupts();
    pull(m, DATA);
    let_go(m, ATN | CLK);
    if (!(V(ST) & ST_NODEV)) for (uint8_t i = 255; i && clk_free(m); i--) wait_for_clk();
    allow_interrupts();
}

/* ---------- Tape ----------
 *
 * See core/kernal.c. Interrupts are off meanwhile. */

enum { PROGRAM = 1, DATABLOCK, FIXEDPROGRAM, DATAFILE, ENDOFTAPE };
enum { TAPEBLOCK = 192, NAME_AT = 5 };
enum { ST_SHORT = 0x04, ST_LONG = 0x08, ST_WRONG = 0x10, ST_SUM = 0x20 };
enum { SENSE = 0x10, WRITE = 0x08, MOTOR_OFF = 0x20 };
enum { SHORT, MEDIUM, LONG, GAP };
enum { GOOD, WRONG, MARK };
enum { MARKED = 30, LEADER = 32, FIRSTCOPY = 0x80, USUAL = 96 };
enum { HALFSHORT = 71, HALFMEDIUM = 107, HALFLONG = 147 };      /* the instructions around need the rest */
#define BUF AT(TAPEBUF)
#define ICR V(CIA1 + 13)

static void tape_on(void)
{
    no_interrupts();
    keys_done(m);
    V(0xD011) &= 0x6F;
    V(MOTOR) = 1;
    V(1) &= (uint8_t)~(MOTOR_OFF | WRITE);
}

#pragma noinline tape_off
static void tape_off(void)
{
    V(1) = (V(1) | MOTOR_OFF) & (uint8_t)~WRITE;
    V(0xD011) = (V(0xD011) & 0x7F) | 0x10;
    allow_interrupts();
}

/* LOAD and SAVE before each byte: a program may have its own routine in the vector */
#pragma noinline stop_wanted
static uint8_t stop_wanted(void) { asm("jsr $FFE1; php; pla; and #2"); }     /* the Z flag counts */

/* the STOP key ends everything */
#pragma noinline look_for_stop scan_and_stop
static void look_for_stop(void)
{
    if (!stop_pressed(m)) return;
    tape_off();
    result(m, 0);
    set_carry();
    leave();
}

static void scan_and_stop(void) { scan_stop(m); look_for_stop(); }

#pragma noinline press_key
static void press_key(uint8_t record)
{
    if (!(V(1) & SENSE)) return;
    if (!record) screen_out(m, CR);
    message(m, "PRESS ");
    if (record) message(m, "RECORD & ");
    message(m, "PLAY ON TAPE");
    while (V(1) & SENSE) look_for_stop();
    message(m, "\rOK\r");
}

static void key_pressed(c64 *m, uint8_t key, uint8_t code)
{
    V(LSTX) = key;
    V(LSTSHF) = V(SHFLAG);
    key = V(NDX);
    if (code == 0xFF || key >= V(XMAX)) return;
    V(KEYD + key) = code;
    V(NDX) = key + 1;
}

static void set_timer(uint8_t low, uint8_t high)
{
    V(CIA1 + 6) = low;
    V(CIA1 + 7) = high;
    V(CIA1 + 15) = 0x19;
}

/* Recording. Half a pulse in units of two cycles. */
#pragma noinline half pulse write_byte write_block
static void half(uint8_t time)
{
    while (!(ICR & 0x02)) {}
    V(1) ^= WRITE;
    set_timer((uint8_t)(time << 1), time >> 7);
}

static void pulse(uint8_t time)
{
    half(time);
    half(time);
}

static void write_byte(uint8_t byte)
{
    uint8_t ones = 1;
    pulse(HALFLONG);
    pulse(HALFMEDIUM);
    for (uint8_t i = 9; i; i--) {
        uint8_t bit = byte & 1;
        if (bit) pulse(HALFMEDIUM);
        pulse(HALFSHORT);
        if (!bit) pulse(HALFMEDIUM);
        ones ^= bit;
        byte >>= 1;
        if (i == 2) byte = ones;
    }
    scan_and_stop();
}

#pragma noinline at_end next_address
static uint8_t at_end(void) { return word(m, SAL) >= word(m, EAL); }

static void next_address(void) { if (!++V(SAL)) V(SAL + 1)++; }
static void begin_block(void) { set_word(m, SAL, word(m, STAL)); }
#pragma noinline begin_block

/* from STAL to before EAL, first 256 * PAGES short pulses */
static void write_block(uint8_t pages)
{
    uint8_t copy = FIRSTCOPY, rest = 0, sum;
    tape_on();
    slow();                                         /* until the motor runs evenly */
    set_timer(0xFF, 0);
    for (;;) {
        do {
            do pulse(HALFSHORT); while (--rest);
            scan_and_stop();
        } while (--pages);
        for (uint8_t i = 9; i; i--) write_byte(i | copy);
        sum = 0;
        for (begin_block(); !at_end(); next_address()) {
            uint8_t b = *AT(SAL);
            sum ^= b;
            write_byte(b);
        }
        write_byte(sum);
        if (!copy) break;
        copy = 0;
        pulse(HALFLONG);
        rest = 80;
        pages = 1;
    }
    half(HALFSHORT);                                /* one more edge ends the last pulse */
}

/* Playing. SPEED: the usual short pulse, in units of four cycles */
#pragma scratch speed steps tape_byte begun compare
static uint8_t speed, steps, tape_byte, begun, compare;

/* the time until the next edge, 0 = too long */
#pragma noinline pulse_time next_pulse read_byte seek
static uint8_t pulse_time(void)
{
    uint8_t flags, low, high;
    while (!(flags = ICR & 0x12)) {}
    V(CIA1 + 15) = 0;
    low = ~V(CIA1 + 6);
    high = ~V(CIA1 + 7);
    V(CIA1 + 15) = 0x19;
    if (!(flags & 0x10) || high > 3) return 0;
    asm("lsr {high}; ror {low}; lsr {high}; ror {low}");
    return low + 6;                                 /* the timer stands still for 24 cycles */
}

static uint8_t next_pulse(void)
{
    uint8_t t = pulse_time(), s = speed >> 3;
    if (!t) {
        scan_and_stop();                            /* nothing comes: STOP has to work */
        return GAP;
    }
    s += speed;
    if (t < (uint8_t)(s + (speed >> 4))) return SHORT;
    return t < (uint8_t)(s + (speed >> 1)) ? MEDIUM : LONG;
}

/* The first long pulse after a leader of short ones. SPEED follows the tape in small steps, as one
 * pulse says little, and only after more pulses in a row than a byte has. */
static void seek(void)
{
    uint8_t left, t;
    do {
        left = LEADER;
        for (;;) {
            scan_and_stop();
            t = pulse_time();
            if (!t || t >= (uint8_t)(speed + (speed >> 1))) break;
            if (left) left--;
            if (left > 12) continue;
            if (t > speed) {
                steps += 64;
                if (steps < 64) speed++;
            } else {
                if (steps < 64) speed--;
                steps -= 64;
            }
        }
    } while (left);
    begun = 1;
}

static uint8_t read_byte(void)
{
    uint8_t found = GOOD, ones, first, second, i;
    scan_and_stop();
    if (!begun && next_pulse() != LONG) found = WRONG;
    begun = 0;
again:
    second = next_pulse();
    if (second == LONG) goto again;
    if (second == SHORT && found == GOOD) return MARK;
    if (second != MEDIUM) found = WRONG;
    ones = 1;
    for (i = 9; i; i--) {
        first = next_pulse();
        if (first != LONG) second = next_pulse();
        if (first == LONG || second == LONG) {      /* here a byte begins */
            if (i > 5) {
                found = GOOD;
                goto again;
            }
            begun = 1;
            return WRONG;
        }
        if ((first ^ second) != (SHORT ^ MEDIUM)) found = WRONG;
        ones ^= first;
        if (i > 1) asm("lsr {first}; ror {tape_byte}");
    }
    return ones ? WRONG : found;
}

static uint8_t byte_taken(uint8_t found)
{
    if (found) return 0;
    if (compare) return *AT(SAL) == tape_byte;
    *AT(SAL) = tape_byte;
    return 1;
}

/* Both copies of a block. A sum that nobody could read counts as 0. */
#pragma noinline read_block
static void read_block(uint8_t comparing)
{
    uint8_t wrongs, noted, kept, again = 0, copy, left, found, sum = 0;
    compare = comparing;
    V(IRQTMP + 1) = V(CINV + 1);
    tape_on();
    set_timer(0xFF, 0xFF);
    speed = USUAL;
    do {
        do seek();
        while (read_byte() || (left = (tape_byte & 0x7F) - 1) >= 9);
        copy = tape_byte & FIRSTCOPY;
        for (; left; left--) read_byte();
        if (!again) V(ST) = wrongs = 0;
        noted = kept = 0;
        for (begin_block(); !at_end(); next_address()) {
            found = read_byte();
            if (found == MARK) {
                V(ST) |= ST_SHORT;
                break;
            }
            if (!((V(SAL + 1) ^ (CINV >> 8)) | (V(SAL) ^ ((CINV + 1) & 0xFF)) | compare | found)) {
                *AT(SAL) = tape_byte;               /* the high byte of the vector, see core/kernal.c */
                return;
            }
            if (!again) {
                if (byte_taken(found) || wrongs > MARKED) continue;
                V(0x100 + wrongs) = V(SAL);
                V(0x101 + MARKED + wrongs) = V(SAL + 1);
                wrongs++;
            } else if (noted < wrongs && V(0x100 + noted) == V(SAL) && V(0x101 + MARKED + noted) == V(SAL + 1)) {
                noted++;
                if (!byte_taken(found)) kept++;
            }
        }
        if (again) wrongs = kept;
        if (found != MARK) {
            if (!read_byte()) sum = tape_byte;
            if (copy && !read_byte()) V(ST) |= ST_LONG;
        }
        again = !(V(ST) & ST_SHORT) && wrongs <= MARKED;
    } while (copy);
    if (wrongs) V(ST) |= ST_WRONG;
    for (begin_block(); !at_end(); next_address()) sum ^= *AT(SAL);
    if (sum) V(ST) |= ST_SUM;
}

/* Files on tape */

static void need_buffer(void) { if (V(TAPEBUF + 1) < 2) fail(m, E_ILLEGAL); }
#pragma noinline need_buffer

#pragma noinline block_is_buffer write_header write_buffer find_header
static void block_is_buffer(void)
{
    V(STAL) = V(TAPEBUF);
    V(STAL + 1) = V(TAPEBUF + 1);
    set_word(m, EAL, word(m, STAL) + TAPEBLOCK);
}

#pragma noinline into_buffer from_buffer addresses_from_header
static void into_buffer(uint8_t byte) 
{
    uint8_t i = V(BUFPT)++;
    BUF[i] = byte;
}

static uint8_t from_buffer(void) 
{
    uint8_t i = ++V(BUFPT);
    return BUF[i];
}

static void addresses_from_header(void)
{
    V(BUFPT) = 0;
    V(STAL) = from_buffer();
    V(STAL + 1) = from_buffer();
    V(EAL) = from_buffer();
    V(EAL + 1) = from_buffer();
}

static void write_header(uint8_t kind)
{
    V(BUFPT) = 0;
    into_buffer(kind);
    into_buffer(V(STAL));
    into_buffer(V(STAL + 1));
    into_buffer(V(EAL));
    into_buffer(V(EAL + 1));
    for (uint8_t i = 0; V(BUFPT) < TAPEBLOCK; i++) into_buffer(i < V(FNLEN) ? AT(FNADR)[i] : SPACE);
    block_is_buffer();
    write_block(27136 >> 8);
}

static void write_buffer(void)
{
    press_key(1);
    BUF[0] = DATABLOCK;
    block_is_buffer();
    write_block(5376 >> 8);
    tape_off();
    V(BUFPT) = 1;
}

/* the header of the file into the buffer */
static void find_header(uint8_t wanted)          /* DATAFILE or 0 for programs */
{
    press_key(0);
    say_searching(m);
    for (;;) {
        block_is_buffer();
        read_block(0);
        uint8_t kind = BUF[0], i;
        if (V(ST) & (ST_SHORT | ST_LONG)) continue;
        if (kind == ENDOFTAPE) {
            tape_off();
            fail(m, E_NODEV);
        }
        if (kind != PROGRAM && kind != FIXEDPROGRAM && kind != DATAFILE) continue;
        if (talkative(m)) {
            tape_off();
            message(m, "\rFOUND ");
            for (i = NAME_AT; i < NAME_AT + 16; i++) screen_out(m, BUF[i]);
            i = V(TIME + 1);
            while ((uint8_t)(V(TIME + 1) - i) < 2 && V(STKEY) == 0xFF) {}
            look_for_stop();
        }
        if ((kind & DATAFILE) != wanted) continue;
        V(BUFPT) = NAME_AT - 1;
        i = 0;
        for (;;) {
            if (i == V(FNLEN)) return;
            if (AT(FNADR)[i++] != from_buffer()) break;
        }
    }
}

/* the vector was loaded, see core/kernal.c */
#pragma noinline tape_runs_on
static void tape_runs_on(void)
{
    V(CIA1 + 13) = 0x90;
    allow_interrupts();
    while (V(CINV + 1) != V(IRQTMP + 1)) scan_and_stop();
}

static void load_from_tape(void)
{
    need_buffer();
    find_header(0);
    addresses_from_header();
    if (BUF[0] == PROGRAM && !V(SA)) {
        set_word(m, EAL, word(m, EAL) - word(m, STAL) + word(m, MEMUSS));
        set_word(m, STAL, word(m, MEMUSS));
    }
    say_loading(m);
    read_block(V(VERCK));
    if (at_end()) tape_off(); else tape_runs_on();
    loaded(m);
}

static void save_to_tape(void)
{
    need_buffer();
    press_key(1);
    say_saving(m);
    write_header(V(SA) & 1 ? FIXEDPROGRAM : PROGRAM);
    addresses_from_header();
    write_block(5376 >> 8);
    end_mark();
}

/* what comes after a file */
#pragma noinline end_mark
static void end_mark(void)
{
    if (V(SA) & 2) write_header(ENDOFTAPE);
    tape_off();
    clear_carry();
}

static void open_on_tape(void)
{
    need_buffer();
    if (V(SA) & 0x0F) {
        press_key(1);
        write_header(DATAFILE);
        V(BUFPT) = 1;
    } else {
        find_header(DATAFILE);
        V(BUFPT) = TAPEBLOCK - 1;
    }
    tape_off();
    clear_carry();
}

#pragma noinline put_byte
static void put_byte(uint8_t byte)
{
    if (V(BUFPT) >= TAPEBLOCK) write_buffer();
    into_buffer(byte);
    clear_carry();
}

static void close_on_tape(void)
{
    put_byte(0);
    write_buffer();
    end_mark();
}

#pragma noinline next_from_tape
static uint8_t next_from_tape(void)
{
    if (++V(BUFPT) >= TAPEBLOCK) {
        press_key(0);
        block_is_buffer();
        read_block(0);
        tape_off();
        V(BUFPT) = 1;
    }
    return BUF[V(BUFPT)];
}

static void get_from_tape(void)
{
    uint8_t byte = next_from_tape();
    if (!next_from_tape()) V(ST) |= ST_EOF;
    V(BUFPT)--;
    result(m, byte);
    clear_carry();
}

/* ---------- Functions that programs call, without the other registers ---------- */

void entry_plot(void) { asm("ldx $D6; ldy $D3"); }
void stop_key(void) { enter(); stop(m); }
void entry_stop(void) { asm("cmp #$7F; bne a; ldx {S_}; jsr stop_key; stx {S_}; a: rts"); }     /* perhaps from stop_wanted() */
void entry_nostop(void) { asm("php; pla; and #$FD; pha; plp"); }
void entry_save(void) { asm("stx $AE; sty $AF; tax; lda $00,x; sta $C1; lda $01,x; sta $C2; jmp ($0332)"); }
void entry_wait(void) { asm("txa; ldx #200; a: dex; bne a; tax"); }
void entry_error(void)                              /* nine entries of three bytes lead here */
{
    asm("pla; tax; pla; txa");
    enter();
    uint8_t n = 1;
    for (uint8_t i = A_; i != 0xFD; i -= 3) n++;
    fail(m, n);
}
