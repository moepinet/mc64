/* port.c - functions of our KERNAL that are different on a real 6502
 *
 * Here a function may simply wait. Tape: the pulses are counted in loops instead of
 * a function that is called again for each of them; STOP leaves all functions at once. */

/* ---------- Begin and end of a function that programs call ---------- */

/* A, X and Y into variables; go_on() continues behind the call of enter(), and the RTS of that function leads
 * to results(). The flags C and I are those that the function leaves, nothing after it changes them, and Z and N
 * belong to A. */
#pragma noinline go_on results enter leave
void go_on(void) { asm("pha; tya; pha"); }
void results(void) { asm("ldx {X_}; ldy {Y_}; lda {A_}"); }
void enter(void)
{
    asm("sta {A_}; stx {X_}; sty {Y_}; pla; tay; pla; tsx; stx {S_}; jsr go_on");
    results();
}

/* back to the program from any depth */
void leave(void)
{
    asm("ldx {S_}; txs");
    results();
}

#pragma inline set_carry clear_carry carry_set allow_interrupts no_interrupts fine
static void set_carry(void) { asm("sec"); }
static void clear_carry(void) { asm("clc"); }
static uint8_t carry_set(void) { asm("lda #0; rol a"); }
static void allow_interrupts(void) { asm("cli"); }
static void no_interrupts(void) { asm("sei"); }
static void result(c64 *m, uint8_t a) { A_ = a; }

/* about N * 5 us. The functions of the serial bus leave X and Y alone. */
#pragma noinline pause
static void pause(uint8_t n) { asm("lda {n}; sec; a: sbc #1; bne a"); }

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
static void own_vectors(c64 *m)
{
    set_word(m, MEMUSS, 0xFD30);
    clear_carry();
    move_vectors();
}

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
    allow_interrupts();
    do screen_out(m, TEXTS[i] & 0x7F); while (!(TEXTS[i++] & 0x80));
}

/* ---------- Screen ---------- */

static uint8_t screen_code(uint8_t c)
{
    static const uint8_t add[8] = { 0x80, 0, 0xC0, 0xE0, 0x40, 0xC0, 0x80, 0x80 };
    if (c == 0xFF) c = 0xDE;                        /* pi */
    return c + add[c >> 5];
}

static uint8_t petscii(uint8_t code, uint8_t quoted)
{
    static const uint8_t change[16] = { 0x40, 0, 0x80, 0xC0, 0xC0, 0x80, 0, 0x40,
                                        0x40, 0, 0x80, 0xC0, 0x80, 0x80, 0x40, 0x40 };    /* reverse letters in quotes are control characters */
    uint8_t part = code >> 5;
    if (quoted) part |= 8;
    return code ^ change[part];
}

/* 40 * row + 256 * HIBASE; 10 * row fits into a byte */
static uint16_t row_address(uint8_t row)
{
    uint8_t ten;
    asm("lda {row}; sta {ten}; asl a; asl a; adc {ten}; asl a; sta {ten}; asl a; rol a; rol a; and #3; clc; adc $0288; tax; lda {ten}; asl a; asl a; clc");
}

/* BEGINS: 0x80 or 0 */
static void set_row(uint8_t row, uint8_t begins) { V(LDTB1 + row) = (row_address(m, row) >> 8 & 0x7F) | begins; }

/* a line with its colors to the next one or the one before; a long LIST depends on it */
#pragma noinline copy_row
#pragma scratch to
static uint8_t to;

static void copy_row(uint8_t from)
{
    uint8_t *line, *colors, i;
    set_row(m, to, V(LDTB1 + from) & 0x80);
    point_to(m, from);
    line = AT(PNT);
    colors = AT(USER);
    point_to(m, to);
    i = COLS - 1;
    do {
        LINE[i] = line[i];
        COLORS[i] = colors[i];
    } while (!(--i & 0x80));
}

static void scroll(c64 *m)
{
    do {
        for (to = 0; to != ROWS - 1; to++) copy_row(to + 1);
        clear_row(m, ROWS - 1);
        set_row(m, ROWS - 1, 0x80);
        V(TBLX)--;
        V(LXSP)--;
    } while (!begins_line(m, 0));
    keys_done(m);                                   /* the CTRL key slows it down */
    if (V(CIA1 + 1) == 0xFB) {
        V(NDX) = 0;
        slow();
    }
}

static void insert_row(void)
{
    for (to = ROWS - 1; to != V(TBLX); to--) copy_row(to - 1);
    clear_row(m, to);
}

static void clear_row(uint8_t row)
{
    uint8_t i;
    point_to(m, row);
    i = COLS - 1;
    do set_cell(m, i, SPACE, V(COLOR)); while (!(--i & 0x80));
}

static void in_next_row(uint8_t col)
{
    V(PNTR) = col;
    if (V(TBLX) >= ROWS) scroll(m);
    to_column(m, V(PNTR));
}

static void continue_line(uint8_t always_insert)
{
    if (V(TBLX) >= ROWS) scroll(m);
    else if (always_insert || V(AUTODN)) insert_row();
    set_row(m, V(TBLX), 0);
    set_row(m, V(TBLX) + 1, 0x80);
}

static void locate(uint8_t row, uint8_t col)
{
    V(TBLX) = row;
    while (row && !begins_line(m, row)) {
        row--;
        col += COLS;
    }
    V(PNTR) = col;
    V(LNMX) = V(LDTB1 + 1 + row) & 0x80 ? COLS - 1 : 2 * COLS - 1;
    point_to(m, row);
}

static void cursor_left(void)
{
    uint8_t col = column(m), row = V(TBLX);
    if (col) to_column(m, --col);
    else if (row) locate(m, --row, COLS - 1);
}

static void insert_char(void)
{
    uint8_t i;
    if (cell(m, V(LNMX)) != SPACE || V(LNMX) == V(PNTR)) {
        if (V(LNMX) == 2 * COLS - 1) return;        /* the line is full */
        V(TBLX)++;
        continue_line(1);
        row_up(m);
    }
    for (i = V(LNMX); i != V(PNTR); i--) move_cell(m, i, i - 1);
    set_cell(m, i, SPACE, V(COLOR));
    V(INSRT)++;
}

static void delete_char(void)
{
    uint8_t i;
    if (!(V(TBLX) | V(PNTR))) return;
    cursor_left();
    for (i = V(PNTR); i < V(LNMX); i++) move_cell(m, i, i + 1);
    set_cell(m, i, SPACE, V(COLOR));
}

static void clear_screen(void)
{
    uint8_t row = ROWS;
    do set_row(m, row, 0x80); while (!(--row & 0x80));
    row = ROWS - 1;
    do clear_row(m, row); while (!(--row & 0x80));
    home(m);
}

/* control characters */
static void shift_off(void) { V(MODE) |= 0x80; }        /* SHIFT + Commodore key */
static void shift_on(void) { V(MODE) &= 0x7F; }
static void lower_case(void) { V(0xD018) |= 0x02; }
static void upper_case(void) { V(0xD018) &= 0xFD; }
static void reverse_on(void) { V(RVS) = 0x12; }
static void reverse_off(void) { V(RVS) = 0; }
static void cursor_down(void) { row_down(m, column(m)); }
static void cursor_up(void) { if (V(TBLX)) row_up(m); }

static void cursor_right(void)
{
    uint8_t col = column(m) + 1;
    if (col == COLS) row_down(m, 0); else to_column(m, col);
}

#pragma noinline control
static void control(uint8_t c)
{
    static const uint8_t codes[30] = {              /* the colors black, white, red, ..., then the jobs */
        0x90, 0x05, 0x1C, 0x9F, 0x9C, 0x1E, 0x1F, 0x9E, 0x81, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9A, 0x9B,
        0x08, 0x09, 0x0E, 0x8E, 0x11, 0x91, 0x1D, 0x9D, 0x12, 0x92, 0x13, 0x93, 0x14, 0x94 };
    static void (*const jobs[14])(void) = {
        shift_off, shift_on, lower_case, upper_case, cursor_down, cursor_up, cursor_right, cursor_left,
        reverse_on, reverse_off, home, clear_screen, delete_char, insert_char };
    uint8_t i = 30;
    do if (--i & 0x80) return; while (codes[i] != c);
    if (i < 16) {
        V(COLOR) = i;
        return;
    }
    asm("ldx {i}; lda {jobs}-2,x; pha; lda {jobs}-16,x; pha; php; rti");
}

static void screen_out(uint8_t c)
{
    uint8_t shown, code;
    V(LASTCH) = c;
    V(CRSW) = 0;
    if ((c & 0x7F) == CR) {
        next_line(m);
        return;
    }
    shown = c & 0x60;                               /* after a quote and in inserted space, control characters are shown */
    if (!shown) {
        if (c != 0x94) shown = V(INSRT);
        if (c != 0x14) shown |= V(QTSW);
    }
    if (shown) {
        if (c == QUOTE) V(QTSW) ^= 1;
        code = screen_code(c);
        if (V(RVS)) code |= 0x80;                   /* control characters have it anyway */
        put(m, code);
        if (V(INSRT)) V(INSRT)--;
        advance(m);
    } else control(c);
    if (V(INSRT)) V(QTSW) >>= 1;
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
            i = 8;
            do V(KEYD + i) = "LOAD\rRUN\r"[i]; while (!(--i & 0x80));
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
    uint8_t v;
    do {
        n--;
        asm("ldx {n}; lda #0; cpx #17; bcc a; lda {from11}-17,x; a: sta {v}");
        V(0xD000 + n) = v;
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

#pragma noinline move_vectors
static void move_vectors(uint8_t read)
{
    uint8_t i = 32;
    do {
        i--;
        if (read) AT(MEMUSS)[i] = V(CINV + i); else V(CINV + i) = AT(MEMUSS)[i];
    } while (i);
}

static void clear_memory(c64 *m)
{
    asm("ldy #0; tya; a: sta $0300,y; sta $0200,y; sta $0002,y; iny; bne a");
    V(TAPEBUF) = 0x3C;
    V(TAPEBUF + 1) = 0x03;
    asm("ldy #$A0; lda $8000; inc $8000; cmp $8000; bne a; ldy #$80;"               /* a cartridge at $8000? */
        "a: dec $8000; sty $C2; ldx #0; jsr entry_memory");
}
/* X/Y = end of the memory for BASIC; cartridges call this */
void entry_memory(void) { asm("stx $0283; sty $0284; lda #8; sta $0282; lsr a; sta $0288"); }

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
    asm("sei; cld; ldx #$FF; txs");
    asm("jsr entry_cartridge; bne a; jmp ($8000); a: jmp $FCEF");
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

/* ---------- RS-232 ----------
 *
 * See core/kernal.c. The NMI may come at any time: its functions only have the registers and the cells of RS-232. */

#pragma noinline rs232_status send_bit parity
static void rs232_status(uint8_t bits) { V(RSSTAT) |= bits; }

/* bits 7 and 6 of M51CDR: 0 odd, 1 even, 2 always 1, 3 always 0 */
static uint8_t parity(uint8_t ones) { asm("lda {ones}; bit $0294; bpl a; lda #0; a: bvs b; eor #1; b: and #1"); }

static void send_bit(c64 *m)
{
    uint8_t n = V(BITTS);
    if (!n) {
        V(ROPRTY) = n;
        if (V(M51CDR) & 1) {
            n = RS_NODSR;
            if (!(V(CIA2 + 1) & 0x80)) goto off;
            n = RS_NOCTS;
            if (!(V(CIA2 + 1) & 0x40)) goto off;
        }
        n = V(RODBS);
        if (n == V(RODBE)) {
            n = 0;
off:
            rs232_status(m, n);
            V(CIA2 + 14) = 0x08;
            V(ENABL) ^= SENDING;
            return;
        }
        V(RODATA) = AT(ROBUF)[n];
        V(RODBS)++;
        goto zero;
    }
    if (n < V(BITNUM)) {
        asm("lsr $B6");
        if (!carry_set()) goto zero;
        V(ROPRTY)++;
        goto one;
    }
    if (n == V(BITNUM) && has_parity(m)) {
        if (parity(V(ROPRTY))) goto one;
        goto zero;
    }
    if (++n) {
        n = 0xFF;
        if (V(M51CTR) & 0x80) n--;
        V(BITTS) = n;
    }
one:
    n = V(CIA2) | 4;
    goto out;
zero:
    n = V(CIA2) & (uint8_t)~4;
out:
    V(CIA2) = n;
    V(BITTS)++;
}

/* in the middle of a bit that comes in; BITCI is its number */
static void receive_bit(c64 *m)
{
    uint8_t n, i, end, error;
    V(INBIT) = V(CIA2 + 1);
    n = V(BITCI);
    if (!n) {
        V(RIPRTY) = n;
        if (!(V(INBIT) & 1)) goto more;
    } else {
        if (n < V(BITNUM)) {
            asm("lsr $A7; ror $AA");
            if (V(RIDATA) & 0x80) V(RIPRTY)++;
            goto more;
        }
        if (n == V(BITNUM) && has_parity(m)) {
            if (V(INBIT) & 1) V(RIPRTY)++;
            goto more;
        }
        for (i = V(BITNUM); i != 9; i++) V(RIDATA) >>= 1;
        if ((V(M51CDR) & 0xA0) == 0x20 && parity(V(RIPRTY))) {
            error = RS_PARITY;
            goto bad;
        }
        if (!(V(INBIT) & 1)) {
            error = RS_FRAME;
            if (!V(RIDATA)) error = RS_BREAK;
bad:
            rs232_status(m, error);
        }
        end = V(RIDBE);
        AT(RIBUF)[end] = V(RIDATA);
        end++;
        if (end != V(RIDBS)) V(RIDBE) = end;
        else rs232_status(m, RS_OVERRUN);
    }
    V(CIA2 + 15) = 0x08;
    V(ENABL) ^= RECEIVING | LISTENING;
    return;
more:
    V(BITCI)++;
}

void entry_nmi(void)
{
    V(CIA2 + 13) = 0x7F;
    uint8_t what = V(CIA2 + 13);
    if (what & 0x80) {
        what &= V(ENABL);
        asm("pha");
        if (what & SENDING) send_bit(m);
        asm("pla; sta {what}");
        if (what & RECEIVING) receive_bit(m);
        else if (what & LISTENING) {                /* a start bit: look at its middle */
            V(BITCI) = 0;
            set_word(m, CIA2 + 6, word(m, M51AJB)); /* from the edge until here it took the rest of half a bit */
            V(CIA2 + 15) = 0x11;
            set_word(m, CIA2 + 6, word(m, BAUDOF)); /* from the second time on */
            V(ENABL) ^= RECEIVING | LISTENING;
        }
    } else {                                        /* RESTORE */
        asm("jsr entry_cartridge; bne a; jmp ($8002); a:");
        scan_stop(m);
        if (!no_stop()) asm("jmp $FE66");
    }
    V(CIA2 + 13) = V(ENABL);
    asm("jmp $FEBC");
}

/* ---------- Interrupt ---------- */

void entry_fake(void) { asm("php; pla; and #$EF; pha; jmp $FF48"); }      /* a program calls it like an interrupt */
void entry_cursor(void) { blink(m); tape_motor(m); }

static void scan_keys(void)
{
    uint8_t column, key, code;
    V(SFDX) = NOKEY;
    V(SHFLAG) = 0;
    V(CIA1) = 0;
    if (V(CIA1 + 1) == 0xFF) {
        key_pressed(NOKEY, 0xFF);
        keys_done(m);
        return;
    }
    column = 0xFE;
    key = 0;
    do {
        V(CIA1) = column;
        V(KEYTAB) = V(CIA1 + 1);
        do {
            asm("lsr $F5");
            if (!carry_set()) {
                code = V(0xEB81 + key);
                if (code < 5 && code != 3) V(SHFLAG) |= code;
                else V(SFDX) = key;                 /* the last one in the table counts */
            }
        } while (++key & 7);
        asm("sec; rol {column}");
    } while (carry_set());
    set_word(m, KEYTAB, 0xEB81);
    asm("jmp ($028F)");
}

void entry_ramtas(void) { clear_memory(m); }
void entry_taken(void)
{
    while (clk_free(m)) {}
    allow_interrupts();
}

/* ---------- Files ---------- */

#pragma noinline find_file check_drive choose talk listen_sa send_name close_file from_rs232 rs232_nmi rs232_lines new_memory
static uint8_t find_file(c64 *m, uint8_t la)        /* 255: not open */
{
    uint8_t i = V(LDTND);
    do i--; while (!(i & 0x80) && la != V(LAT + i));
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

static void check_drive(void) { if (V(ST) & ST_NODEV) fail(m, E_NODEV); }

/* before the serial bus or the tape is used: RS-232 sends and receives the byte it is at, and ends */
#pragma noinline rs232_end
static void rs232_end(void)
{
    if (!V(ENABL)) return;
    while (V(ENABL) & (SENDING | RECEIVING)) {}
    rs232_off(m);
}

static void talk(void)
{
    command(m, 0x40 | V(FA));
    if (!(V(SA) & 0x80)) command(m, V(SA));
    turn_around(m);
}

static void listen_sa(void)
{
    command(m, 0x20 | V(FA));
    if (!(V(SA) & 0x80)) command(m, V(SA));
    let_go(m, ATN);
}

/* LISTEN, $Fx, name, UNLISTEN */
static void send_name(c64 *m)
{
    uint8_t i;
    if (V(SA) & 0x80 || !V(FNLEN)) return;
    V(ST) = 0;
    command(m, 0x20 | V(FA));
    second(m, 0xF0 | V(SA));
    check_drive();
    for (i = 0; i != V(FNLEN); i++) data_out(m, AT(FNADR)[i]);
    unlisten(m);
    check_drive();
}

static void close_file(c64 *m)
{
    if (V(SA) & 0x80) return;
    command(m, 0x20 | V(FA));
    second(m, 0xE0 | (V(SA) & 0x0F));
    unlisten(m);
}

/* ---------- RS-232, the part outside of the NMI ---------- */

static void rs232_nmi(c64 *m, uint8_t more)
{
    V(CIA2 + 13) = 0x7F;                            /* none of them may come in between */
    more |= V(ENABL);
    more |= 0x80;
    V(ENABL) = more;
    V(CIA2 + 13) = more;
}

static void rs232_lines(c64 *m)
{
    V(CIA2 + 14) = V(CIA2 + 15) = 0x08;
    rs232_off(m);
    V(CIA2 + 3) = V(CIA2 + 1) = 0x06;               /* RTS and DTR */
    V(CIA2) |= 4;
}

/* BASIC gets the new top of the memory and clears its variables */
static void new_memory(uint8_t page)
{
    V(MEMSIZ + 1) = page;
    Y_ = page;
    X_ = V(MEMSIZ);
    A_ = 0xF0;
    set_carry();
}

#define L(t) ((uint8_t)(t))
#define H(t) ((t) >> 8)

/* the name has the control and the command register, and the time of a bit for other rates */
static void open_rs232(void)
{
    /* half a bit, less the 100 cycles until the NMI has started the timer: 50 to 2400 baud, PAL and NTSC */
    static const uint8_t low[] = { L(9752), L(6468), L(4378), L(3560), L(3184), L(1542), L(721), L(311), L(174), L(105),
                                   L(10127), L(6718), L(4549), L(3700), L(3309), L(1605), L(752), L(326), L(184), L(113) };
    static const uint8_t high[] = { H(9752), H(6468), H(4378), H(3560), H(3184), H(1542), H(721), H(311), H(174), H(105),
                                    H(10127), H(6718), H(4549), H(3700), H(3309), H(1605), H(752), H(326), H(184), H(113) };
    uint8_t i, rate, page;
    i = V(FNLEN);
    if (i > 4) i = 4;
    while (i--) V(M51CTR + i) = AT(FNADR)[i];
    rs232_lines(m);
    rate = (V(M51CTR) & 0x0F) - 1;
    if (rate < 10) {
        if (!V(PALNTS)) rate += 10;
        V(M51AJB) = low[rate];
        V(M51AJB + 1) = high[rate];
    }
    asm("lda $0295; clc; adc #100; sta $0299; lda $0296; adc #0; asl $0299; rol a; sta $029A");     /* 2 * M51AJB + 200 */
    V(BITNUM) = ((V(M51CTR) >> 5 & 3) ^ 3) + 6;     /* data bits + 1 */
    V(RIDBE) = V(RIDBS) = V(RODBS) = V(RODBE) = V(RSSTAT) = V(BITTS) = 0;
    clear_carry();
    if (V(RIBUF + 1)) return;                       /* there are buffers already */
    V(RIBUF) = V(ROBUF) = V(MEMSIZ);
    page = V(MEMSIZ + 1);
    page--;
    V(RIBUF + 1) = page;
    page--;
    V(ROBUF + 1) = page;
    new_memory(page);
}

static void close_rs232(c64 *m)
{
    rs232_lines(m);
    clear_carry();
    if (!V(RIBUF + 1)) return;
    V(RIBUF + 1) = V(ROBUF + 1) = 0;
    new_memory(V(MEMSIZ + 1) + 2);
}

static uint8_t from_rs232(c64 *m)
{
    uint8_t i = V(RIDBS);
    if (i == V(RIDBE)) {
        rs232_status(m, RS_EMPTY);
        return 0;
    }
    V(RSSTAT) &= (uint8_t)~RS_EMPTY;
    V(RIDBS)++;
    return AT(RIBUF)[i];
}

static void put_on_rs232(uint8_t byte)
{
    uint8_t next;
    do next = V(RODBE) + 1; while (next == V(RODBS));       /* the buffer is full */
    AT(ROBUF)[V(RODBE)] = byte;
    V(RODBE) = next;
    if (V(ENABL) & SENDING) return;
    V(CIA2 + 4) = V(BAUDOF);
    V(CIA2 + 5) = V(BAUDOF + 1);
    V(CIA2 + 14) = 0x11;
    rs232_nmi(m, SENDING);
}

/* ---------- OPEN, CLOSE, CHKIN, CHKOUT ---------- */

static void open_file(c64 *m)
{
    uint8_t n, fa;
    if (!V(LA)) { fail(m, E_NOTINPUT); return; }
    V(ST) = 0;
    if (!(find_file(m, V(LA)) & 0x80)) { fail(m, E_OPEN); return; }
    n = V(LDTND);
    if (n >= FILES) { fail(m, E_TOOMANY); return; }
    V(LDTND)++;
    V(SA) |= 0x60;
    V(SAT + n) = V(SA);
    V(LAT + n) = V(LA);
    fa = V(FA);
    V(FAT + n) = fa;
    if (fa > 3) go_SENDNAME(m);
    else if (fa == 1) go_TAPEOPEN(m);
    else if (fa == 2) {
        open_rs232();
        return;
    }
    clear_carry();
}

static void close_channel(c64 *m, uint8_t la)
{
    uint8_t i = find_file(m, la), last, fa;
    if (!(i & 0x80)) {
        use_file(m, i);
        last = --V(LDTND);                          /* the last one fills the gap */
        V(LAT + i) = V(LAT + last);
        V(FAT + i) = V(FAT + last);
        V(SAT + i) = V(SAT + last);
        fa = V(FA);
        if (fa > 3) close_file(m);
        else if (fa == 2) {
            close_rs232(m);
            return;
        } else if (fa == 1 && V(SA) & 0x0F) go_TAPECLOSE(m);
    }
    clear_carry();
}

/* CHKIN and CHKOUT: the file with the number X_; its device */
static uint8_t choose(void)
{
    uint8_t i;
    V(ST) = 0;
    i = find_file(m, X_);
    if (i & 0x80) fail(m, E_NOTOPEN);
    use_file(m, i);
    return V(FA);
}

static void do_CHKIN(void)
{
    uint8_t fa = choose();
    if (fa > 3) {
        talk();
        check_drive();
    } else if (fa == 1) {
        if (V(SA) != 0x60) { fail(m, E_NOTINPUT); return; }
    } else if (fa == 2) {
        if (!(V(ENABL) & (RECEIVING | LISTENING))) rs232_nmi(m, LISTENING);
    }
    fa = V(FA);
    V(DFLTN) = fa;
    A_ = fa;
    clear_carry();
}

static void do_CHKOUT(void)
{
    uint8_t fa = choose();
    if (fa > 3) {
        listen_sa();
        check_drive();
    } else if (!fa || fa == 1 && V(SA) == 0x60) { fail(m, E_NOTOUTPUT); return; }
    fa = V(FA);
    V(DFLTO) = fa;
    A_ = fa;
    clear_carry();
}

/* ---------- Bytes from and to a file ---------- */

static void do_CHRIN(void)
{
    uint8_t from = V(DFLTN), byte;
    if (!from) {
        V(LXSP) = V(TBLX);
        V(LXSP + 1) = V(PNTR);
        screen_in(m);
        return;
    }
    if (from == 3) {                                /* the screen as a file */
        V(CRSW) = from;
        V(INDX) = V(LNMX);
        screen_in(m);
        return;
    }
    if (from == 2) do byte = from_rs232(m); while (V(RSSTAT) & RS_EMPTY);
    else if (from == 1) {
        byte = next_from_tape();
        if (!next_from_tape()) entry_orst(ST_EOF);
        V(BUFPT)--;
    } else {
        byte = CR;
        if (!V(ST)) byte = entry_acptr();
    }
    A_ = byte;
    clear_carry();
}

static void do_GETIN(void)
{
    uint8_t key = V(DFLTN);
    if (key) {
        if (key != 2) {
            do_CHRIN();
            return;
        }
        key = from_rs232(m);
    } else if (V(NDX)) key = key_from_buffer(m);
    A_ = key;
    clear_carry();
}

static void do_CHROUT(void)
{
    uint8_t to = V(DFLTO);
    if (to == 3) {
        do_SCREENOUT();
        return;
    }
    if (to > 3) data_out(m, A_);
    else if (to == 1) put_byte(A_);
    else if (to) put_on_rs232(A_);
    clear_carry();
}

/* X and Y stay as they are */
void entry_KC_READST(void)
{
    uint8_t status;
    asm("lda $BA; cmp #2; bne a; lda $0297; sta {status}; lda #0; sta $0297; lda {status}; rts; a: lda $90");
}

/* ---------- LOAD and SAVE ---------- */

static void stopped(void)
{
    A_ = 0;
    set_carry();
    leave();
}

/* the end of LOAD: X/Y = the address behind the program */
#pragma noinline entry_KC_LOADED
void entry_KC_LOADED(void) { asm("ldx $AE; ldy $AF; clc"); }

/* Some programs are loaded over the stack: the RTS at the end of LOAD starts them, and they expect the
 * registers and the stack pointer that LOAD leaves. So nothing of ours may be on the stack in the meantime. */
#pragma inline own_level
static void own_level(void) { asm("ldx {S_}; txs"); }

/* 0: a drive, 1: tape, no return if it is something else */
#pragma noinline device
static uint8_t device(void)
{
    uint8_t fa = V(FA), error = E_ILLEGAL;
    if (fa == 1) return 1;
    if (fa > 3) {
        if (V(FNLEN)) return 0;
        error = E_NONAME;
    }
    fail(m, error);
}

static void load(c64 *m)
{
    V(ST) = 0;
    if (device()) {
        go_TAPELOAD(m);
        return;
    }
    say_searching(m);
    go_LOADFILE(m);
}

static void load_file(c64 *m)
{
    uint8_t own;
    own_level();
    own = V(SA);                                    /* the secondary address: 0 = not to the address of the file */
    V(SA) = 0x60;
    send_name(m);
    talk();
    V(EAL) = entry_acptr();
    if (V(ST) & ST_READ) { fail(m, E_NOTFOUND); return; }
    V(EAL + 1) = entry_acptr();
    if (!own) set_word(m, EAL, word(m, MEMUSS));
    say_loading(m);
    while (!(V(ST) & ST_EOF)) {
again:
        V(ST) &= (uint8_t)~(ST_READ | ST_EOF);
        if (stop_wanted()) {
            untalk(m);
            close_file(m);
            stopped();
            return;
        }
        receive_byte(m);
        if (V(ST) & ST_READ) goto again;
        if (!V(VERCK)) *AT(EAL) = V(SHIFTIN);
        else if (*AT(EAL) != V(SHIFTIN)) entry_orst(ST_VERIFY);
        if (!++V(EAL)) V(EAL + 1)++;
    }
    untalk(m);
    close_file(m);
    entry_KC_LOADED();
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

static void save_file(c64 *m)
{
    send_name(m);
    say_saving(m);
    listen_sa();
    data_out(m, V(STAL));
    data_out(m, V(STAL + 1));
    for (begin_block(); !carry_set(); next_address()) {
        if (stop_wanted()) {
            unlisten(m);
            close_file(m);
            stopped();
            return;
        }
        data_out(m, *AT(SAL));
    }
    unlisten(m);
    close_file(m);
    clear_carry();
}

/* C = 1: read, C = 0: change; C and X stay as they are */
static void move_vectors(void)
{
    asm("ldy #31; a: bcc b; lda $0314,y; sta ($C3),y; bcs c; b: lda ($C3),y; sta $0314,y; c: dey; bpl a");
}

/* C = 1: read, C = 0: change */
void entry_memtop(void) { asm("bcs a; stx $0283; sty $0284; rts; a: ldx $0283; ldy $0284"); }
void entry_membot(void) { asm("bcs a; stx $0281; sty $0282; rts; a: ldx $0281; ldy $0282"); }

/* CLK low within 0.25 ms? DATA low within 1.2 ms? 11 cycles for each round */
#pragma noinline wait_for_clk
static void wait_for_clk(void) { asm("lda #23; sec; a: bit $DD00; bvc b; sbc #1; bne a; b:"); }
static void wait_for_data(void) { asm("lda #110; sec; a: bit $DD00; bpl b; sbc #1; bne a; b:"); }

static void turn_around(c64 *m)
{
    no_interrupts();
    pull(m, DATA);
    let_go(m, ATN | CLK);
    if (!(V(ST) & ST_NODEV)) for (V(BITS) = 255; V(BITS) && clk_free(m); V(BITS)--) wait_for_clk();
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
enum { MARK = 0x80 };
enum { MARKED = 30, LEADER = 32, FIRSTCOPY = 0x80, USUAL = 96 };
enum { HALFSHORT = 71, HALFMEDIUM = 107, HALFLONG = 147 };      /* the instructions around need the rest */
#define BUF AT(TAPEBUF)
#define ICR V(CIA1 + 13)

static void tape_on(void)
{
    rs232_end();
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
    if (no_stop()) return;
    tape_off();
    stopped();
}

/* 0: STOP is pressed, and no program has its own routine in the vector */
#pragma noinline no_stop
static uint8_t no_stop(void) { asm("lda $91; eor #$7F; bne a; lda $0328; eor #$ED; bne a; lda $0329; eor #$F6; a:"); }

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
    V(NDX)++;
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
    time <<= 1;
    set_timer(time, carry_set());
}

static void pulse(uint8_t time)
{
    half(time);
    half(time);
}

static void write_byte(uint8_t byte)
{
    uint8_t ones = 1, i, time;
    pulse(HALFLONG);
    pulse(HALFMEDIUM);
    for (i = 9; i; i--) {
        asm("lsr {byte}; lda #71; bcc a; inc {ones}; lda #107; a: sta {time}");       /* HALFSHORT, HALFMEDIUM */
        pulse(time);
        pulse(time ^ (HALFSHORT ^ HALFMEDIUM));
        if (i == 2) byte = ones;
    }
    scan_and_stop();
}

/* C = 1: the end of the block */
#pragma noinline next_address begin_block
void entry_atend(void) { asm("lda $AC; cmp $AE; lda $AD; sbc $AF"); }
static void next_address(void)
{
    if (!++V(SAL)) V(SAL + 1)++;
    entry_atend();
}

static void begin_block(void)
{
    set_word(m, SAL, word(m, STAL));
    entry_atend();
}

/* from STAL to before EAL, first 256 * PAGES short pulses */
static void write_block(uint8_t pages)
{
    uint8_t copy, rest, sum, i;
    tape_on();
    copy = FIRSTCOPY;
    rest = 0;
    slow();                                         /* until the motor runs evenly */
    set_timer(0xFF, 0);
    for (;;) {
        do {
            do pulse(HALFSHORT); while (--rest);
            scan_and_stop();
        } while (--pages);
        for (i = 9; i; i--) write_byte(i | copy);
        sum = 0;
        for (begin_block(); !carry_set(); next_address()) {
            sum ^= *AT(SAL);
            write_byte(*AT(SAL));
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

/* Playing. SPEED: the usual short pulse, in units of four cycles. A pulse below SHORT_END is a short one,
 * below MEDIUM_END a medium one. */
#pragma scratch speed steps tape_byte compare short_end medium_end
static uint8_t speed, steps, tape_byte, compare, short_end, medium_end;
#define begun steps         /* seek() counts quarter steps of SPEED, read_byte() has the long pulse already: never at the same time */

/* the time until the next edge, 0 = too long */
#pragma noinline pulse_time next_pulse read_byte seek
static uint8_t pulse_time(void)
{
    uint8_t flags, low, high;
    while (!(flags = ICR & 0x12)) {}
    V(CIA1 + 15) = 0;
    low = V(CIA1 + 6);                              /* it counts down from $FFFF */
    high = V(CIA1 + 7);
    V(CIA1 + 15) = 0x19;
    if (!(flags & 0x10) || high < 0xFC) return 0;
    asm("lda {high}; lsr a; ror {low}; lsr a; ror {low}");
    return 5 - low;                                 /* the timer stands still for 24 cycles */
}

static uint8_t next_pulse(void)
{
    uint8_t t = pulse_time(), kind;
    if (!t) {
        scan_and_stop();                            /* nothing comes: STOP has to work */
        return GAP;
    }
    kind = SHORT;
    if (t >= short_end) kind++;
    if (t >= medium_end) kind++;
    return kind;
}

/* The first long pulse after a leader of short ones. SPEED follows the tape in small steps, as one
 * pulse says little, and only after more pulses in a row than a byte has. */
static void seek(void)
{
    uint8_t left, t, again;
    do {
        left = LEADER;
        for (;;) {
            scan_and_stop();
            t = pulse_time();
            if (!t || t >= (uint8_t)(speed + (speed >> 1))) break;
            again = left;
            if (again) {
                left--;
                if (again > 13) continue;
            }
            if (t > speed) asm("lda {steps}; clc; adc #64; sta {steps}; bcc a; inc {speed}; a:");
            else asm("lda {steps}; sec; sbc #64; sta {steps}; bcs a; dec {speed}; a:");
        }
    } while (left);
    begun = 1;
    t = speed >> 3;
    short_end = (t >> 1) + t + speed;
    medium_end = (speed >> 1) + t + speed;
}

/* 0: a good byte, it is in TAPE_BYTE, MARK: the end of the block, otherwise a wrong byte */
static uint8_t read_byte(void)
{
    uint8_t wrong = 0, ones, first, second, i;
    scan_and_stop();
    if (!begun && next_pulse() != LONG) wrong++;
again:
    begun = 0;
    do second = next_pulse(); while (second == LONG);
    if (!(second | wrong)) return MARK;
    if (second != MEDIUM) wrong++;
    ones = 1;
    for (i = 9; i; i--) {
        first = next_pulse();
        if (first == LONG) goto early;
        second = next_pulse();
        if (second == LONG) goto early;
        if ((first ^ second) != (SHORT ^ MEDIUM)) wrong++;
        ones ^= first;
        asm("lsr {first}; ror {tape_byte}");
    }
    asm("rol {tape_byte}");                         /* the ninth bit goes out again */
    return ones | wrong;
early:                                              /* here a byte begins */
    if (i > 5) {
        wrong = 0;
        goto again;
    }
    begun = 1;
    return i;
}

/* 0: the byte is in memory now, or it is the same there */
#pragma noinline byte_wrong note
static uint8_t byte_wrong(uint8_t found)
{
    if (found) return found;
    if (compare) return *AT(SAL) ^ tape_byte;
    *AT(SAL) = tape_byte;
    if (V(SAL) == ((CINV + 1) & 0xFF) && V(SAL + 1) == CINV >> 8) asm("pla; pla");    /* the vector, see core/kernal.c: read_block() ends */
    return 0;
}

/* the address of a wrong byte into the list */
static void note(uint8_t i)
{
    V(0x100 + i) = V(SAL);
    V(0x101 + MARKED + i) = V(SAL + 1);
}

/* Both copies of a block. A sum that nobody could read counts as 0. FRESH: this copy counts as the first one. */
#pragma noinline read_block
static void read_block(uint8_t comparing)
{
    uint8_t wrongs, noted, fresh, copy, left, found, sum;
    V(IRQTMP + 1) = V(CINV + 1);
    tape_on();
    compare = comparing;
    sum = 0;
    set_timer(0xFF, 0xFF);
    speed = fresh = USUAL;
    do {
        do {
            do seek(); while (read_byte());
            left = tape_byte & 0x7F;
        } while (!left || left > 9);
        copy = tape_byte;
        while (--left) read_byte();
        if (fresh) V(ST) = wrongs = 0;
        noted = found = 0;
        for (begin_block(); !carry_set(); next_address()) {
            found = read_byte();
            if (found & MARK) {
                entry_orst(ST_SHORT);
                break;
            }
            if (fresh) {
                if (byte_wrong(found) && wrongs <= MARKED) {
                    note(wrongs);
                    wrongs++;
                }
            } else if (V(0x100 + noted) == V(SAL) && V(0x101 + MARKED + noted) == V(SAL + 1)) {
                noted++;
                if (!byte_wrong(found)) wrongs--;
            }
        }
        if (fresh) note(wrongs);                    /* the end of the list */
        if (!(found & MARK)) {
            if (!read_byte()) sum = tape_byte;
            if (copy & FIRSTCOPY && !read_byte()) entry_orst(ST_LONG);
        }
        fresh = V(ST) & ST_SHORT;
        if (wrongs > MARKED) fresh = wrongs;
    } while (copy & FIRSTCOPY);
    if (wrongs) entry_orst(ST_WRONG);
    for (begin_block(); !carry_set(); next_address()) sum ^= *AT(SAL);
    if (sum) entry_orst(ST_SUM);
}

/* Files on tape */

static void need_buffer(void) { if (V(TAPEBUF + 1) < 2) fail(m, E_ILLEGAL); }
#pragma noinline need_buffer

#pragma noinline block_is_buffer write_header write_buffer find_header
static void block_is_buffer(void)
{
    asm("lda $B3; sta $C2; sta $AF; lda $B2; sta $C1; clc; adc #192; sta $AE; bcc a; inc $AF; a:");
}

#pragma noinline read_buffer
static void read_buffer(void)
{
    block_is_buffer();
    read_block(0);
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
    uint8_t i = 0;
    do {
        into_buffer(i < V(FNLEN) ? AT(FNADR)[i] : SPACE);
        i++;
    } while (V(BUFPT) < TAPEBLOCK);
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
    uint8_t kind, i, c;
    press_key(0);
    say_searching(m);
    for (;;) {
        read_buffer();
        if (V(ST) & (ST_SHORT | ST_LONG)) continue;
        kind = BUF[0];
        if (!kind || kind == DATABLOCK || kind > ENDOFTAPE) continue;
        if (kind == ENDOFTAPE) {
            tape_off();
            fail(m, E_NODEV);
        }
        if (talkative(m)) {
            tape_off();
            message(m, "\rFOUND ");
            V(BUFPT) = NAME_AT - 1;
            do screen_out(m, from_buffer()); while (V(BUFPT) != NAME_AT + 15);
            i = V(TIME + 1) + 2;
            while (V(TIME + 1) != i && V(STKEY) == 0xFF) {}
            look_for_stop();
        }
        if ((BUF[0] & DATAFILE) != wanted) continue;
        V(BUFPT) = NAME_AT - 1;
        for (;;) {
            i = V(BUFPT) - (NAME_AT - 1);
            if (i == V(FNLEN)) return;
            c = AT(FNADR)[i];
            if (c != from_buffer()) break;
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
    own_level();
    need_buffer();
    find_header(0);
    addresses_from_header();
    if (BUF[0] == PROGRAM && !V(SA)) {              /* from MEMUSS on, wherever it was before */
        asm("sec; lda $C3; sbc $C1; tax; lda $C4; sbc $C2; tay; clc; txa; adc $AE; sta $AE; tya; adc $AF; sta $AF");
        set_word(m, STAL, word(m, MEMUSS));
    }
    say_loading(m);
    read_block(V(VERCK));
    entry_atend();
    if (carry_set()) tape_off(); else tape_runs_on();
    entry_KC_LOADED();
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
        read_buffer();
        tape_off();
        V(BUFPT) = 1;
    }
    return BUF[V(BUFPT)];
}

/* ---------- Functions that programs call, without the other registers ---------- */

void entry_busin(void) { asm("lda $DD00; asl a"); }
uint8_t entry_orst(uint8_t bits) { return V(ST) |= bits; }
void entry_vector(void) { asm("stx $C3; sty $C4; jmp move_vectors"); }
uint8_t entry_acptr(void) { receive_byte(m); clear_carry(); return V(SHIFTIN); }
void entry_plot(void) { asm("ldx $D6; ldy $D3"); }
void stop_key(void) { enter(); stop(m); }
void entry_stop(void) { asm("cmp #$7F; bne a; jsr stop_key; a:"); }
void entry_nostop(void) { asm("php; pla; and #$FD; pha; plp"); }
void entry_save(void) { asm("stx $AE; sty $AF; tax; lda $01,x; sta $C2; lda $00,x; sta $C1; jmp ($0332)"); }
void entry_wait(void) { asm("txa; ldx #200; a: dex; bne a; tax"); }
void entry_error(void)                              /* nine entries of three bytes lead here */
{
    asm("pla; tax; pla; txa");
    enter();
    uint8_t n = 1;
    for (uint8_t i = A_; i != 0xFD; i -= 3) n++;
    fail(m, n);
}
