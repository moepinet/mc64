/* port.c - the parts of our DOS that are different when it runs on the 6502 of the
 * drive: whatever has to do with the hardware, and what needs less RAM this way.
 * A function here replaces the one with the same name in core/dos.c. */

/* ---------- Controller ----------
 *
 * GCR bytes come every 26 to 32 us, with the V flag. A block is read into its
 * buffer and into $01BA, for writing it is encoded in the buffer and in $01BB,
 * and decoded again afterwards. */

enum {
    FOUND = 0x16, THISJOB = 0x45, MARK = 0x38, DATASUM = 0x3A, GCRPAGE = 0x2F, POINTER = 0x30, WANTED = 0x32, GCRPLACE = 0x34, NEXTPAGE = 0x4E, NEXTPLACE = 0x4F,
    BYTES = 0x52, GCR = 0x56, JOBNUMBER = 0xF9, LASTJOB = 0x025B
};

static uint8_t *page;                           /* the block of the job */
static uint8_t raw[10], expected[5];            /* GCR of a header */
static uint8_t hidx, gap, left;

static const uint8_t to_gcr[16] = { 0x0A, 0x0B, 0x12, 0x13, 0x0E, 0x0F, 0x16, 0x17, 0x09, 0x19, 0x1A, 0x1B, 0x0D, 0x1D, 0x1E, 0x15 };
static const uint8_t from_gcr[32] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 0, 1, 0, 12, 4, 5, 0, 0, 2, 3, 0, 15, 6, 7, 0, 9, 10, 11, 0, 13, 14, 0 };
static const uint8_t from_high[32] = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0, 0x10, 0, 0xC0, 0x40, 0x50, 0, 0, 0x20, 0x30, 0, 0xF0, 0x60, 0x70, 0, 0x90, 0xA0, 0xB0, 0, 0xD0, 0xE0, 0 };
static const uint8_t zones[4] = { 17, 18, 19, 21 };
static const uint8_t gaps[4] = { 13, 16, 21, 12 };              /* behind each block when formatting */
static const uint8_t rest[4] = { 11, 6, 17, 6 };                /* and behind the last one */
static const uint16_t bytes_in[4] = { 6250, 6666, 7142, 7692 };

static uint8_t zone(uint8_t t) { return t <= 17 ? 3 : t <= 24 ? 2 : t <= 30 ? 1 : 0; }
static int sectors_on(int t) { return zones[zone((uint8_t)t)]; }
static uint8_t *contents(drive1541 *d, int b) { return (uint8_t *)((uint16_t)(uint8_t)(b + 3) << 8); }

static void head_port(drive1541 *d, int clear, int set) { IO(VIA2 + PRB) = (uint8_t)((IO(VIA2 + PRB) & ~clear) | set); }
static void byte_line(uint8_t on) { IO(VIA2 + PCR) = on ? IO(VIA2 + PCR) | 0x0E : IO(VIA2 + PCR) & ~2; }

/* four bytes to five in GCR, and back */
static void encode4(void)
{
    uint8_t h, l;
    h = to_gcr[V(BYTES) >> 4];
    l = to_gcr[V(BYTES) & 15];
    V(GCR) = (uint8_t)(h << 3 | l >> 2);
    h = to_gcr[V(BYTES + 1) >> 4];
    V(GCR + 1) = (uint8_t)(l << 6 | h << 1);
    l = to_gcr[V(BYTES + 1) & 15];
    V(GCR + 1) |= l >> 4;
    h = to_gcr[V(BYTES + 2) >> 4];
    V(GCR + 2) = (uint8_t)(l << 4 | h >> 1);
    l = to_gcr[V(BYTES + 2) & 15];
    V(GCR + 3) = (uint8_t)((h & 1) << 7 | l << 2);
    h = to_gcr[V(BYTES + 3) >> 4];
    V(GCR + 3) |= h >> 3;
    V(GCR + 4) = (uint8_t)(h << 5) | to_gcr[V(BYTES + 3) & 15];
}

static void decode5(void)
{
    uint8_t a = V(GCR), b = V(GCR + 1);
    V(BYTES) = from_high[a >> 3] | from_gcr[(a & 7) << 2 | b >> 6];
    a = V(GCR + 2);
    V(BYTES + 1) = from_high[b >> 1 & 31] | from_gcr[(b & 1) << 4 | a >> 4];
    b = V(GCR + 3);
    V(BYTES + 2) = from_high[(a & 15) << 1 | b >> 7] | from_gcr[b >> 2 & 31];
    a = V(GCR + 4);
    V(BYTES + 3) = from_high[(b & 3) << 3 | a >> 5] | from_gcr[a & 31];
}

static uint8_t *side;                           /* where the GCR bytes of a block are: "at" in "side" */
static uint8_t at;

static uint8_t checksum(void)
{
    uint8_t sum = 0, i = 0;
    do sum ^= page[i]; while (++i);
    return sum;
}

static void next5(void)
{
    for (uint8_t i = 0; i < 5; i++) {
        V(GCR + i) = side[at];
        if (++at == 0) { side = (uint8_t *)0x0100; at = 0xBA; }
    }
    decode5();
}

/* a block that has been read: 256 GCR bytes are in its page, the others from $01BA on */
static void decode_block(void)
{
    uint8_t out = 3;
    side = page;
    at = 0;
    next5();
    V(MARK) = V(BYTES);
    page[0] = V(BYTES + 1);
    page[1] = V(BYTES + 2);
    page[2] = V(BYTES + 3);
    do {
        next5();
        page[out++] = V(BYTES);
        page[out++] = V(BYTES + 1);
        page[out++] = V(BYTES + 2);
        page[out++] = V(BYTES + 3);
    } while (out != 255);
    next5();
    page[255] = V(BYTES);
    V(DATASUM) = V(BYTES + 1);
}

static void put5(void)
{
    encode4();
    for (uint8_t i = 0; i < 5; i++) {
        side[at] = V(GCR + i);
        if (++at == 0) side = page;
    }
}

/* the page to GCR in $01BB-$01FF and the page, with the checksum in DATASUM */
static void encode_block(void)
{
    uint8_t in = 3;
    side = (uint8_t *)0x0100;
    at = 0xBB;
    V(BYTES) = V(DATAMARK);
    V(BYTES + 1) = page[0];
    V(BYTES + 2) = page[1];
    V(BYTES + 3) = page[2];
    put5();
    do {
        V(BYTES) = page[in++];
        V(BYTES + 1) = page[in++];
        V(BYTES + 2) = page[in++];
        V(BYTES + 3) = page[in++];
        put5();
    } while (in != 255);
    V(BYTES) = page[255];
    V(BYTES + 1) = V(DATASUM);
    V(BYTES + 2) = V(BYTES + 3) = 0;
    put5();
}

/* and back, from its end to the start */
static void last5(void)
{
    for (uint8_t i = 5; i--; ) {
        V(GCR + i) = side[at];
        if (at-- == 0) side = (uint8_t *)0x0100;
    }
    decode5();
}

static void restore_block(void)
{
    uint8_t out = 255;
    side = page;
    at = 255;
    last5();
    page[255] = V(BYTES);
    do {
        last5();
        page[--out] = V(BYTES + 3);
        page[--out] = V(BYTES + 2);
        page[--out] = V(BYTES + 1);
        page[--out] = V(BYTES);
    } while (out != 3);
    last5();
    page[2] = V(BYTES + 3);
    page[1] = V(BYTES + 2);
    page[0] = V(BYTES + 1);
}

/* the next SYNC, or an error after 20 ms */
static uint8_t sync_mark(void)
{
    uint8_t n = 8, k = 0;
    while (IO(VIA2 + PRB) & NOSYNC)
        if (--k == 0 && --n == 0) return X.error = NOSYNCMARK;
    asm("lda $1C01; clv");                      /* no byte comes before the SYNC has ended */
    return X.error = OK;
}

/* any header, decoded */
static void any_header(void)
{
    for (X.tries = 90; X.tries; X.tries--) {
        if (sync_mark() != OK) return;
        asm("ldy #0; w: bvc w; clv; lda $1C01; sta {raw},y; iny; cpy #10; bne w");
        for (uint8_t i = 0; i < 5; i++) V(GCR + i) = raw[i];
        decode5();
        for (uint8_t i = 0; i < 4; i++) X.header[i] = V(BYTES + i);
        if (X.header[0] != 8) continue;
        for (uint8_t i = 0; i < 5; i++) V(GCR + i) = raw[i + 5];
        decode5();
        X.header[4] = V(BYTES);
        X.header[5] = V(BYTES + 1);
        if (X.header[1] ^ X.header[2] ^ X.header[3] ^ X.header[4] ^ X.header[5]) X.error = BADHEADER;
        return;
    }
    X.error = NOHEADER;
}

/* what the header of a sector looks like, on the disk with the ID in X.header */
static void expect(uint8_t t, uint8_t s)
{
    V(BYTES) = 8;
    V(BYTES + 1) = t ^ s ^ X.header[4] ^ X.header[5];
    V(BYTES + 2) = s;
    V(BYTES + 3) = t;
    encode4();
    for (uint8_t i = 0; i < 5; i++) expected[i] = V(GCR + i);
}

/* waits for this header: there is no time to decode them all */
static void find_header(void)
{
    for (X.tries = 90; X.tries; X.tries--) {
        if (sync_mark() != OK) return;
        asm("ldy #0; w: bvc w; clv; lda $1C01; sta {raw},y; iny; cpy #5; bne w");
        if (raw[0] != 0x52 || raw[4] != expected[4] || raw[3] != expected[3] || (raw[2] ^ expected[2]) & 15) continue;
        if (raw[2] != expected[2] || raw[1] != expected[1]) X.error = BADHEADER;
        return;
    }
    X.error = NOHEADER;
}

static void read_mode(void) { IO(VIA2 + PCR) = IO(VIA2 + PCR) | 0xE0; IO(VIA2 + DDRA) = 0; }

static void read_block(void)
{
    if (sync_mark() != OK) return;
    asm("ldy #0; a: bvc a; clv; lda $1C01; sta ({page}),y; iny; bne a;"
        "ldy #$BA; b: bvc b; clv; lda $1C01; sta $0100,y; iny; cpy #$FF; bne b");
    decode_block();
    if (V(MARK) != V(DATAMARK)) X.error = NODATA;
    else if (V(DATASUM) != checksum()) X.error = BADDATA;
}

/* the GCR bytes on the disk behind this header: are they the same? */
static void compare(void)
{
    find_header();
    if (X.error != OK || sync_mark() != OK) return;
    asm("ldy #$BB; a: bvc a; clv; lda $1C01; cmp $0100,y; bne bad; iny; bne a;"
        "b: bvc b; clv; lda $1C01; cmp ({page}),y; bne bad; iny; cpy #254; bne b; beq good;"
        "bad: lda #7; sta {dos_x.error}; good: nop");
}

static void write_block(void)
{
    if (!(IO(VIA2 + PRB) & PROTECT)) { X.error = PROTECTED; return; }
    V(DATASUM) = checksum();
    encode_block();
    find_header();
    if (X.error == OK) {
        asm("ldx #10; a: bvc a; clv; dex; bne a;"               /* the rest of the header and a gap, some of it is over */
            "lda #$FF; sta $1C03; sta $1C01; lda $1C0C; and #$1F; ora #$C0; sta $1C0C; clv; lda #$FF;"
            "ldx #4; b: bvc b; clv; sta $1C01; dex; bne b;"
            "ldy #$BB; c: lda $0100,y; d: bvc d; clv; sta $1C01; iny; bne c;"
            "e: lda ({page}),y; f: bvc f; clv; sta $1C01; iny; bne e;"
            "g: bvc g; clv; h: bvc h; clv");
        read_mode();
        compare();
    }
    restore_block();
}

static void verify_block(void)
{
    V(DATASUM) = checksum();
    encode_block();
    compare();
    restore_block();
}

/* A track with empty blocks. The headers are in $0300, the GCR bytes of a block in
 * $01BB and $0400. */
static void format_track(void)
{
    uint8_t s, z = zone(X.want_track), i, *to;
    uint16_t n;
    if (!(IO(VIA2 + PRB) & PROTECT)) { X.error = PROTECTED; return; }
    X.header[4] = V(DISKID + 1);
    X.header[5] = V(DISKID);
    to = (uint8_t *)0x0300;
    for (s = 0; s < V(SECTORS); s++) {
        expect(X.want_track, s);
        for (i = 0; i < 5; i++) to[i] = V(GCR + i);
        V(BYTES) = X.header[4];
        V(BYTES + 1) = X.header[5];
        V(BYTES + 2) = V(BYTES + 3) = 15;
        encode4();
        for (i = 0; i < 5; i++) to[5 + i] = V(GCR + i);
        to += 10;
    }
    page = (uint8_t *)0x0400;
    memset(page, 1, 256);
    page[0] = X.want_track == 1 ? 1 : 0x4B;
    V(DATASUM) = checksum();
    encode_block();
    gap = gaps[z];
    left = V(SECTORS);
    hidx = 0;
    n = bytes_in[z];
    asm("lda #$FF; sta $1C03; lda #$55; sta $1C01; lda $1C0C; and #$1F; ora #$C0; sta $1C0C; clv");
    do {                                        /* the old one goes first */
        asm("w: bvc w; clv; lda #$55; sta $1C01");
    } while (--n);
    asm("s: ldx #5; lda #$FF; a: bvc a; clv; sta $1C01; dex; bne a;"
        "ldx #10; ldy {hidx}; b: lda $0300,y; c: bvc c; clv; sta $1C01; iny; dex; bne b; sty {hidx};"
        "ldx #9; lda #$55; d: bvc d; clv; sta $1C01; dex; bne d;"
        "ldx #5; lda #$FF; e: bvc e; clv; sta $1C01; dex; bne e;"
        "ldy #$BB; f: lda $0100,y; g: bvc g; clv; sta $1C01; iny; bne f;"
        "h: lda $0400,y; i: bvc i; clv; sta $1C01; iny; bne h;"
        "ldx {gap}; lda #$55; k: bvc k; clv; sta $1C01; dex; bne k;"
        "dec {left}; bne s");
    i = rest[z];
    asm("ldx {i}; lda #$55; k: bvc k; clv; sta $1C01; dex; bne k; g: bvc g; clv; h: bvc h; clv");
    read_mode();
    to = (uint8_t *)0x0300;
    for (s = V(SECTORS); s; s--) {
        for (i = 0; i < 5; i++) expected[i] = to[i];
        compare();
        if (X.error != OK) return;
        to += 10;
    }
}

static void half_step(uint8_t in) { head_port(d, 3, (IO(VIA2 + PRB) + (in ? 1 : 3)) & 3); }
static void head_is_at(uint8_t t) { V(HEAD) = t; head_port(d, 3, 2 * (t - 1) & 3); }

/* a program in the buffer of the job: it ends with a jump to $F969 */
static void run_job(void)
{
    V(JOBBUFFER) = X.job;
    page = (uint8_t *)((uint16_t)(uint8_t)(X.job + 3) << 8);
    asm("tsx; stx $49; jmp ({page})");
}

#define JOB V(JOBS + X.job)

/* One interrupt; as long as the head reads or writes nothing else goes on */
static void controller(void)
{
    uint8_t w = IO(VIA2 + PRB) & PROTECT;
    if (w != X.sensor) {
        X.sensor = w;
        V(CHANGED) = 1;
    }
    X.job = 5;
    while (!(JOB & 0x80)) {
        if (X.job) { X.job--; continue; }
        if (V(STATUS) & 0x20 && --V(TIMER) == 0) {      /* the motor stops after a while */
            head_port(d, MOTOR, 0);
            V(STATUS) = 0;
        }
        return;
    }
    byte_line(1);
    if (JOB & 1) { JOB = NODRIVE; return; }
    X.what = JOB & 0xF0;
    if (X.what == EXECUTE) { run_job(); return; }
    if (!(V(STATUS) & 0x20)) {                  /* motor on, it needs a second */
        head_port(d, 0, MOTOR);
        V(STATUS) = 0xA0;
        V(TIMER) = 60;
        return;
    }
    if (V(STATUS) & 0x80) {
        if (--V(TIMER)) return;
        V(STATUS) = 0x20;
    }
    if (X.what == BUMP) {
        if (!V(STEPS)) V(STEPS) = 0xFF - 92;
        half_step(0);
        if (++V(STEPS)) { IO(VIA2 + T1CH) = TICK >> 9; return; }
        head_is_at(1);
        V(TIMER) = 0xFF;
        JOB = OK;
        return;
    }
    X.want_track = V(HEADERS + 2 * X.job);
    X.want_sector = V(HEADERS + 1 + 2 * X.job);
    if (V(HEAD) && V(HEAD) != X.want_track) {   /* to another track, a half one each time */
        if (!V(STEPS)) V(STEPS) = 2;
        half_step(X.want_track > V(HEAD));
        if (--V(STEPS) == 0) V(HEAD) += X.want_track > V(HEAD) ? 1 : -1;
        X.settle = 4;
        return;
    }
    V(STEPS) = 0;
    if (X.settle) { X.settle--; return; }
    V(SECTORS) = (uint8_t)sectors_on(X.want_track);
    head_port(d, DENSITY, zone(X.want_track) << 5);
    X.error = OK;
    V(TIMER) = 0xFF;
    page = (uint8_t *)((uint16_t)(uint8_t)(X.job + 3) << 8);
    if (X.what == FORMAT) format_track();
    else {
        any_header();
        if (X.error == OK && X.header[3] != X.want_track && X.header[3] >= 1 && X.header[3] <= 42) {
            if (X.idle++ < 3) { head_is_at(X.header[3]); return; }      /* not where we thought */
            X.error = NOHEADER;
        } else if (X.error == OK) head_is_at(X.want_track);
        X.idle = 0;
        if (X.what == SEEK && X.error == OK) {
            V(DISKID) = X.header[5];
            V(DISKID + 1) = X.header[4];
        }
        if (X.error == OK || X.error == BADHEADER) {
            if (X.what != SEEK) X.error = OK;
            if (X.error == OK && (X.header[5] != V(DISKID) || X.header[4] != V(DISKID + 1)) && X.what != RUN) X.error = OTHERID;
        }
        if (X.error == OK && X.what != SEEK) {
            if (X.what == RUN) { run_job(); return; }
            /* The sector is still far away: meanwhile the main program goes on. At least 9.5 ms from one to the next */
            uint8_t far = X.want_sector - X.header[2];
            if (far & 0x80) far += V(SECTORS);
            if (X.what == READ && far >= 4 && far < 22) {
                IO(VIA2 + T1CH) = far < 9 ? (uint8_t)((far - 2) * 37) : 250;
                return;
            }
            expect(X.want_track, X.want_sector);
            if (X.what == READ) {
                find_header();
                if (X.error == OK) read_block();
            }
            if (X.what == VERIFY) verify_block();
            if (X.what == WRITE) write_block();
        }
    }
    V(FOUND) = X.header[5];                     /* disk ID, track, sector, checksum */
    V(FOUND + 1) = X.header[4];
    V(FOUND + 2) = X.header[3];
    V(FOUND + 3) = X.header[2];
    V(FOUND + 4) = X.header[1];
    JOB = X.error;
}

void interrupt(void)
{
    if (IO(VIA1 + IFR) & 2) {
        (void)IO(VIA1 + PRA);
        V(ATNFLAG) = 1;
    }
    if (IO(VIA2 + IFR) & 0x40) {
        IO(VIA2 + T1LH) = TICK >> 8;
        IO(VIA2 + T1CH) = TICK >> 8;
        controller();
        byte_line(0);
    }
}

/* ---------- Functions for programs in the drive's RAM (see calls[] in core/dos.c) ----------
 *
 * They may run in a job, so they belong to the interrupt. */

static void job_failed(uint8_t error) { asm("lda {error}; jmp $F969"); }

void job_end(uint8_t result)
{
    V(JOBS + (V(JOBBUFFER) & 7)) = result;
    byte_line(0);
    asm("ldx $49; txs");
}

void call_sync(void)
{
    if (sync_mark() != OK) job_failed(X.error);
    asm("ldy #0");                              /* V is clear, and the next byte is coming */
}

static void wanted_header(void)
{
    uint8_t *p = *(uint8_t **)WANTED;
    X.header[4] = V(DISKID + 1);
    X.header[5] = V(DISKID);
    expect(p[0], p[1]);
    find_header();
    if (X.error != OK) job_failed(X.error);
}

void call_header(void) { wanted_header(); asm("ldy #8"); }

void call_data(void)
{
    wanted_header();
    call_sync();
}

/* five GCR bytes at POINTER to four in BYTES, and back */
void call_decode(void)
{
    for (uint8_t i = 0; i < 5; i++) {
        V(GCR + i) = (*(uint8_t **)POINTER)[V(GCRPLACE)];
        if (++V(GCRPLACE)) continue;
        V(POINTER + 1) = V(NEXTPAGE);
        V(GCRPLACE) = V(NEXTPLACE);
    }
    decode5();
    asm("ldy $34");
}

void call_encode(void)
{
    encode4();
    for (uint8_t i = 0; i < 5; i++) {
        (*(uint8_t **)POINTER)[V(GCRPLACE)] = V(GCR + i);
        if (++V(GCRPLACE) == 0) V(POINTER + 1) = V(GCRPAGE);
    }
    asm("ldy $34");
}

static void its_page(void) { page = (uint8_t *)((uint16_t)V(POINTER + 1) << 8); }

void call_decode_block(void)
{
    its_page();
    decode_block();
    V(POINTER) = 0;
}

void call_encode_block(void)
{
    its_page();
    encode_block();
    V(POINTER) = 0;
}

uint8_t call_sum(void)
{
    uint8_t sum = 0, i = 0;
    do sum ^= (*(uint8_t **)POINTER)[i]; while (++i);
    asm("ldy #0; lda {sum}");
}

/* the rest of a job, for programs that have moved the head themselves */
void call_rest(uint8_t what)
{
    if (what & 0xF0) job_failed(NODRIVE);
    wanted_header();
    its_page();
    read_block();
    job_failed(X.error);
}

void call_seek(void)
{
    any_header();
    if (X.error != OK) job_failed(X.error);
    V(FOUND) = X.header[5];
    V(FOUND + 1) = X.header[4];
    V(FOUND + 2) = X.header[3];
    V(FOUND + 3) = X.header[2];
    V(FOUND + 4) = X.header[1];
    if (V(THISJOB) == (SEEK & 0x70)) {
        V(DISKID) = V(FOUND);
        V(DISKID + 1) = V(FOUND + 1);
        job_failed(OK);
    }
    if (V(DISKID) != V(FOUND) || V(DISKID + 1) != V(FOUND + 1)) job_failed(OTHERID);
    call_rest(V(THISJOB));
}

void motor_on(void) { head_port(d, 0, MOTOR); V(STATUS) = 0xA0; V(TIMER) = 60; }
void motor_off(void) { V(TIMER) = 0xFF; }
void call_read_mode(void) { read_mode(); }

/* these belong to the DOS */
void led_on(void) { asm("php; sei"); head_port(d, 0, LED); asm("plp"); }
void data_high(void) { IO(VIA1 + PRB) &= ~DATA_OUT; }
void data_low_out(void) { IO(VIA1 + PRB) |= DATA_OUT; }
void clk_high(void) { IO(VIA1 + PRB) &= ~CLK_OUT; }
void clk_low_out(void) { IO(VIA1 + PRB) |= CLK_OUT; }
uint8_t bus_in(void) { asm("lda $1800"); }

uint8_t call_sectors(uint8_t t)
{
    uint8_t z = zone(t), n = zones[z];
    asm("ldx {z}; lda {n}");
}

/* back to waiting for commands, with a message */
static void give_up(uint8_t code, uint8_t with_place)
{
    if (with_place) fail_at(d, code); else fail(d, code);
    asm("jmp $EBE7");
}

static uint8_t decimal(uint8_t bcd) { return (bcd >> 4) * 10 + (bcd & 15); }
void end_command(void) { message(d, 0, 0, 0); }
void command_error(uint8_t bcd) { give_up(decimal(bcd), 0); }
void place_error(uint8_t bcd) { give_up(decimal(bcd), 1); }

void job_error(uint8_t b, uint8_t error)
{
    b = (b & 7) * 2;
    V(TRACK) = V(HEADERS + b);
    V(SECTOR) = V(HEADERS + 1 + b);
    give_up(18 + (error & 15), 1);
}

void call_initialize(void)
{
    X.mounted = 0;
    mount(d, 0);
    if (X.result) give_up(X.result, 1);
}

static void call_job(uint8_t what)
{
    uint8_t b = V(JOBNUMBER);
    disk(d, 0, what, b, V(HEADERS + 2 * b), V(HEADERS + 1 + 2 * b));
    if (X.result) give_up(X.result, 1);
    asm("lda #1");
}
void call_read(void) { call_job(READ); asm("lda #1"); }
void call_write(void) { call_job(WRITE); asm("lda #1"); }

void call_wait(uint8_t b, uint8_t nothing)
{
    b &= 7;
    UNTIL(!(V(JOBS + b) & 0x80));
    if (V(JOBS + b) != OK) {
        V(JOBNUMBER) = b;
        call_job(V(LASTJOB + b) & 0xF0);
    }
    asm("lda #1");
}

/* ---------- Buffers and channels ---------- */

/* The DOS needs a buffer for blocks of the directory and side sectors. It is one that
 * nobody uses, and it goes when a channel wants it; until the end of a command it stays. */
static void drop_aux(void)
{
    for (uint8_t b = 0; b < 4; b++) if (X.used[b] == 2) X.used[b] = 0;
    X.aux_track = 0;
    X.auxb = 0xFF;
}

/* While a file is read, the next block already comes into a free buffer: the
 * disk would need another turn otherwise. */
static void drop_ahead(void)
{
    if (!X.ahead) return;
    UNTIL(!(V(JOBS - 1 + X.ahead) & 0x80));
    X.used[X.ahead - 1] = 0;
    X.ahead = 0;
}

static uint8_t is_there(uint8_t b)
{
    if (X.used[b] == 3) drop_ahead();
    if (X.used[b] == 2 && !X.pinned) drop_aux();
    return !X.used[b];
}

static void set_entry(void)
{
    entries = contents(d, X.auxb);
    the_entry = entries + (uint8_t)(32 * X.dir_entry);
}

static uint8_t need_aux(void)
{
    static const uint8_t order[4] = { 0, 3, 2, 1 };
    X.pinned = 1;
    if (X.auxb < 4) return 1;
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t b = order[i];
        if (X.used[b] == 3) drop_ahead();
        if (X.used[b]) continue;
        X.used[b] = 2;
        X.auxb = b;
        set_entry();
        return 1;
    }
    return 0;
}

static int take_buffer(drive1541 *d, int from_top)
{
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t b = from_top ? 3 - i : (i + 1) & 3;
        if (!is_there(b)) continue;
        X.used[b] = 1;
        return b;
    }
    return -1;
}

/* Which channel is it about from here on? */
static void choose(uint8_t c)
{
    X.n = c;
    X.f = X.slot[c];
}

/* c is the chosen one */
static void free_channel(drive1541 *d, int c)
{
    if (MODE(c) != LISTING && MODE(c)) {
        if (MODE(c) == READING) drop_ahead();
        X.used[CH(c).buffer] = 0;
        if (MODE(c) == RECORDS) X.used[CH(c).record_buffer] = 0;
    }
    MODE(c) = CLOSED;
    X.slot[X.n] = 0;
    X.f = 0;
}

static void free_channels(drive1541 *d)
{
    for (uint8_t c = 0; c < 18; c++) { choose(c); free_channel(d, c); }
    memset(X.used, 0, sizeof X.used);
    drop_aux();
}

static void take_slot(uint8_t c, uint8_t mode)
{
    uint8_t s = 1;
    while (X.modes[s]) s++;
    X.slot[c] = s;
    choose(c);
    MODE(c) = mode;
    CH(c).fresh = CH(c).finished = CH(c).changed = CH(c).replace = CH(c).grown = CH(c).last = 0;
    CH(c).last_track = CH(c).first_track = 0;
    CH(c).blocks = CH(c).record = 0;
}

static int new_channel(drive1541 *d, int c, int mode, int from_top)
{
    choose(c);
    free_channel(d, c);
    int b = take_buffer(d, from_top), b2 = 0;
    if (b >= 0 && mode == RECORDS && (b2 = take_buffer(d, from_top)) < 0) { X.used[b] = 0; b = -1; }
    if (b < 0) { fail(d, 70); return 0; }
    take_slot((uint8_t)c, (uint8_t)mode);
    CH(c).buffer = (uint8_t)b;
    CH(c).record_buffer = (uint8_t)b2;
    return 1;
}

static int disk(drive1541 *d, int *at, int job, int b, int t, int s)
{
    uint8_t aux = b == AUX;
    V(TRACK) = (uint8_t)t;
    V(SECTOR) = (uint8_t)s;
    if (t < 1 || t > LASTTRACK || s >= sectors_on(t)) { X.result = 66; return NEXT; }
    if (job != READ) drop_ahead();
    if (aux) {
        if (!need_aux()) { V(TRACK) = V(SECTOR) = 0; X.result = 70; return NEXT; }
        b = X.auxb;
        X.aux_track = 0;
    }
    V(HEADERS + 2 * b) = (uint8_t)t;
    V(HEADERS + 1 + 2 * b) = (uint8_t)s;
    for (X.attempts = 0; ; X.attempts++) {
        V(JOBS + b) = (uint8_t)job;
        IO(VIA2 + T1CH) = 0;                    /* the controller need not wait for its next turn */
        UNTIL(!(V(JOBS + b) & 0x80));
        X.result = V(JOBS + b) == NODRIVE ? 74 : V(JOBS + b) == OK ? 0 : 18 + V(JOBS + b);
        if (!X.result || X.result == 26 || X.result == 74 || X.attempts >= 9) break;
        if (X.attempts == 4) {                  /* perhaps the head is somewhere else */
            V(JOBS + b) = BUMP;
            UNTIL(!(V(JOBS + b) & 0x80));
        }
    }
    if (aux) {
        set_entry();
        if (!X.result) { X.aux_track = (uint8_t)t; X.aux_sector = (uint8_t)s; }
    }
    return NEXT;
}

static int load_block(drive1541 *d, int *at, int c, int t, int s)
{
    CH(c).track = (uint8_t)t;
    CH(c).sector = (uint8_t)s;
    uint8_t b = X.ahead - 1;
    if (X.ahead && V(HEADERS + 2 * b) == (uint8_t)t && V(HEADERS + 1 + 2 * b) == (uint8_t)s) {
        UNTIL(!(V(JOBS + b) & 0x80));
        if (V(JOBS + b) == OK) {                /* the two buffers change places */
            X.used[CH(c).buffer] = 0;
            CH(c).buffer = b;
            X.used[b] = 1;
            X.ahead = 0;
            X.result = 0;
            goto there;
        }
    }
    disk(d, 0, READ, CH(c).buffer, t, s);
there:
    if (X.result) {
        fail_at(d, X.result == 66 ? 67 : X.result);
        free_channel(d, c);
        return NEXT;
    }
    const uint8_t *p = contents(d, CH(c).buffer);
    CH(c).pos = 2;
    CH(c).end = p[0] || p[1] < 2 ? 255 : p[1];
    if (MODE(c) != READING || !p[0]) return NEXT;
    drop_ahead();
    for (b = 0; b < 4; b++) {
        if (X.used[b]) continue;
        X.used[b] = 3;
        X.ahead = b + 1;
        V(HEADERS + 2 * b) = p[0];
        V(HEADERS + 1 + 2 * b) = p[1];
        V(JOBS + b) = READ;
        break;
    }
    return NEXT;
}

/* after an order for the disk: a message if it went wrong */
static uint8_t failed(void)
{
    if (X.result) fail_at(d, X.result);
    return X.result;
}
#pragma noinline failed

/* n = 0: 256 bytes */
static void clear(uint8_t *p, uint8_t n) { do p[--n] = 0; while (n); }
#pragma noinline clear

/* the name in part i of the command into the entry */
static void put_name(uint8_t i)
{
    const uint8_t *name = part(d, i);
    for (uint8_t k = 0; k < 16; k++) the_entry[5 + k] = k < X.part_len[i] ? name[k] : SHSPACE;
}
#pragma noinline put_name

static void write_dir(void) { disk(d, 0, WRITE, AUX, DIRTRACK, X.dir_sector); }
static void write_side(void) { disk(d, 0, WRITE, AUX, X.aux_track, X.aux_sector); }
#pragma noinline write_dir write_side

/* ---------- Directory ---------- */

static int dir_next(drive1541 *d, int *at)
{
    X.result = 0;
    if (X.dir_entry == 7) {
        if (X.aux_track != DIRTRACK || X.aux_sector != X.dir_sector) disk(d, 0, READ, AUX, DIRTRACK, X.dir_sector);
        if (X.result) goto bad;
        X.dir_entry = 0;
        if (!X.aux[0]) { X.dir_end = 1; return NEXT; }
        X.dir_sector = X.aux[1];
        X.aux_sector = 0;
    } else X.dir_entry++;
    if (X.aux_track != DIRTRACK || X.aux_sector != X.dir_sector) disk(d, 0, READ, AUX, DIRTRACK, X.dir_sector);
    if (X.result) {
bad:    fail_at(d, X.result);
        X.dir_end = 1;
        return NEXT;
    }
    set_entry();
    if (!X.free_sector && !entry(d)[2]) {
        X.free_sector = X.dir_sector;
        X.free_entry = X.dir_entry;
    }
    return NEXT;
}

/* ---------- Relative files ---------- */

/* are there this many records? */
static int record_exists(void) { return CH(0).record < (uint32_t)CH(0).blocks * PER_BLOCK / CH(0).length; }

static uint8_t side_of(uint16_t n) { return n / PER_SIDE; }
static uint8_t place_of(uint16_t n) { return SIDE_BLOCKS + 2 * (n % PER_SIDE); }
#pragma noinline side_of place_of

static void empty_records(drive1541 *d, int c)
{
    uint8_t *b = contents(d, CH(c).buffer), n = CH(c).length, i = 2;
    uint8_t m = (uint8_t)((uint32_t)X.k * PER_BLOCK % n);
    b[0] = 0;
    b[1] = (uint8_t)(255 - (uint32_t)(X.k + 1) * PER_BLOCK % n);
    do {
        b[i] = m ? 0 : 0xFF;
        if (++m == n) m = 0;
    } while (++i);
    CH(c).track = X.t;
    CH(c).sector = X.s;
    CH(c).block = X.k;
}

/* the current record between the blocks and its own buffer */
static int move_record(drive1541 *d, int *at, int c, int store)
{
    uint32_t first = (uint32_t)CH(c).record * CH(c).length;
    int block = (int)(first / PER_BLOCK);
    uint8_t place = (uint8_t)(first % PER_BLOCK) + 2, i = 0, n = CH(c).length, *in, *own = contents(d, CH(c).record_buffer);
    X.result = 0;
    while (i < n) {
        load_data(d, 0, c, block);
        if (X.result) return NEXT;
        if (store) CH(c).changed = 1;
        in = contents(d, CH(c).buffer);
        do {
            if (store) in[place] = own[i]; else own[i] = in[place];
            i++;
        } while (++place && i < n);
        place = 2;
        block++;
    }
    CH(c).loaded = 1;
    while (--i && !own[i]) ;
    CH(c).last = i;
    return NEXT;
}

/* ---------- Commands ---------- */

static uint8_t known(uint8_t what)
{
    static const char all[7] = "12RWPAF";
    for (uint8_t i = 0; i < 7; i++) if (all[i] == what) return 1;
    return 0;
}

/* a program in the drive's RAM; it comes back with RTS */
static void run_program(uint16_t a)
{
    *(uint16_t *)0x6F = a;
    asm("jmp ($6F)");
}
#pragma noinline run_program

static void run(uint16_t a)
{
    drop_aux();
    run_program(a);
    V(STEPS) = 0;                               /* programs that move the head use it, too */
}

static void restart(drive1541 *d) { asm("jmp $EAA0"); }

static int memory_command(drive1541 *d, int *at)
{
    uint8_t *a = *(uint8_t **)(COMMAND + 3), n = V(COMMAND + 5), i;
    if (V(COMMAND + 1) != '-') { fail(d, 31); return NEXT; }
    if (V(COMMAND + 2) == 'R') {
        if (X.len < 6) n = 1;
        X.from = a;                             /* the bytes come from there when they are sent */
        X.direct = 1;
        X.message_pos = 0;
        X.message_end = n + 1;
    } else if (V(COMMAND + 2) == 'W') {
        drop_aux();
        for (i = 0; i < n; i++) a[i] = V(COMMAND + 6 + i);
    } else if (V(COMMAND + 2) == 'E') run((uint16_t)a);
    else fail(d, 31);
    return NEXT;
}

/* ---------- Serial bus ---------- */

/* 5 us each, and some for the call */
static void pause(uint8_t n) { while (--n) ; }
#pragma noinline pause
static void pause_ms(uint8_t ms) { while (ms--) pause(200); }
#pragma noinline pause_ms

static void interrupts(drive1541 *d, int on) { if (on) asm("cli"); else asm("sei"); }
static int bus(drive1541 *d) { return IO(VIA1 + PRB); }
static void pull(drive1541 *d, int lines) { IO(VIA1 + PRB) = IO(VIA1 + PRB) | lines; }
static void let_go(drive1541 *d, int lines) { IO(VIA1 + PRB) = IO(VIA1 + PRB) & ~lines; }
static int clk_low(drive1541 *d) { return IO(VIA1 + PRB) & CLK_IN; }
static int called(drive1541 *d) { return V(ATNFLAG) || IO(VIA1 + PRB) & ATN_IN; }

/* ATN has changed, or was free for a moment while the controller was at work: whatever we did is over */
static int interrupted(drive1541 *d) { return (IO(VIA1 + PRB) ^ X.atn) & 0x80 || V(ATNFLAG); }

/* waits for a level of CLK or DATA; 0: ATN has changed */
static uint8_t wait_line(uint8_t mask, uint8_t level)
{
    while ((IO(VIA1 + PRB) & mask) != level) if (interrupted(d)) return 0;
    return !interrupted(d);
}
#define BUS(mask, level) if (!wait_line(mask, level)) return NEXT

static int receive(drive1541 *d, int *at)
{
    uint8_t n;
    X.aborted = 1;
    BUS(CLK_IN, 0);
    interrupts(d, 0);
    let_go(d, DATA_OUT);
    for (n = 18; n && !(IO(VIA1 + PRB) & CLK_IN); n--) ;
    if (!n) {                                   /* no answer: the last byte comes */
        pull(d, DATA_OUT);
        pause(20);                              /* the VIC may stop the C64 for a while, it has to see this */
        let_go(d, DATA_OUT);
    }
    asm("ldx #9; bne b; a: lda $1800; eor {dos_x.atn}; bmi stop; lsr; and #2; bne a; ror {dos_x.byte};"
        "b: lda $1800; eor {dos_x.atn}; bmi stop; and #4; beq b; dex; bne a; stx {dos_x.aborted}; stop: nop");
    if (X.aborted) return NEXT;
    X.byte = ~X.byte;
    pull(d, DATA_OUT);
    return NEXT;
}

static int send(drive1541 *d, int *at)
{
    uint8_t n, byte = X.byte;
    X.aborted = 1;
    interrupts(d, 0);
    let_go(d, CLK_OUT);
    BUS(DATA_IN, 0);
    if (X.last) {
        BUS(DATA_IN, DATA_IN);
        BUS(DATA_IN, 0);
    } else pause(11);
    pull(d, CLK_OUT);
    pause(3);
    for (n = 8; n; n--) {
        if (interrupted(d)) return NEXT;
        if (!(byte & 1)) pull(d, DATA_OUT);
        byte >>= 1;
        asm("nop; nop; nop; nop");
        let_go(d, CLK_OUT);
        pause(11);
        pull(d, CLK_OUT);
        asm("nop; nop");
        let_go(d, DATA_OUT);
    }
    asm("ldx #0; a: lda $1800; eor {dos_x.atn}; bmi stop; lsr; bcc a; stx {dos_x.aborted}; stop: nop");  /* the C64 has it */
    return NEXT;
}

/* ---------- Main loop ---------- */

static int any_open(const drive1541 *d)
{
    for (uint8_t s = 1; s < 6; s++) if (X.modes[s]) return 1;
    return 0;
}

/* the same port as the motor, which an interrupt may switch off in between */
static void light(uint8_t on)
{
    asm("php; sei");
    if (on) head_port(d, 0, LED); else head_port(d, LED, 0);
    asm("plp");
}

static void blink(void)
{
    for (uint8_t i = 0; i < 250 && !called(d); i++) pause_ms(1);
}

void main_loop(void)
{
    asm("ldx #$45; txs; cld; cli");
    for (;;) {
        if (called(d)) attention(d, 0);
        else if (X.pending) run_pending(d, 0);
        else if (X.failed) {                    /* the light flashes */
            light(1);
            blink();
            if (!called(d)) light(0);
            blink();
        } else light(any_open(d));
    }
}

void reset(void)
{
    asm("sei; cld; ldx #0; txa; a: sta $00,x; sta $0100,x; sta $0200,x; sta $0300,x; sta $0400,x; sta $0500,x; sta $0600,x; sta $0700,x; inx; bne a; ldx #$45; txs");
    X.auxb = 0xFF;
    pause_ms(250);
    pause_ms(250);
    pause_ms(250);
    pause_ms(250);
    V(LISTENER) = 0x28;
    V(TALKER) = 0x48;
    V(DATAMARK) = 7;
    V(INTERLEAVE) = 10;
    V(RETRIES) = 5;
    V(CHANGED) = 1;
    IO(VIA1 + PRB) = 0;
    IO(VIA1 + DDRB) = DATA_OUT | CLK_OUT | ATN_ACK;
    IO(VIA1 + PCR) = 0x01;
    IO(VIA1 + IER) = 0x82;
    IO(VIA2 + PRB) = 0;
    IO(VIA2 + DDRB) = DENSITY | LED | MOTOR | 3;
    IO(VIA2 + DDRA) = 0;
    IO(VIA2 + PCR) = 0xEE;
    IO(VIA2 + ACR) = 0x41;
    IO(VIA2 + T1LL) = TICK & 255;
    IO(VIA2 + T1CH) = TICK >> 8;
    IO(VIA2 + IER) = 0xC0;
    X.sensor = IO(VIA2 + PRB) & PROTECT;
    message(d, 73, 0, 0);
    main_loop();
}
