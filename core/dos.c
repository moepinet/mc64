/*
 * dos.c - our own DOS for the 1541, see dos.h.
 *
 * Kept from the original is what can be seen from outside: the protocol on the
 * serial bus, commands and messages, the layout of the disks and which block
 * comes next, the job queue and the usual variables in the drive's RAM. How it
 * gets done is our own; tests/dosdiff.c compares both over the bus.
 *
 * Two things go on at the same time: the DOS itself, and in the interrupt every
 * 15 ms the controller, which looks for jobs in $00-$05, moves the head and
 * reads or writes blocks.
 */
#include "dos.h"

#include <stddef.h>
#include <string.h>

#include "drive1541.h"

/* ---------- Variables of the 1541 ---------- */

enum {
    JOBS = 0x00, HEADERS = 0x06, DISKID = 0x12, CHANGED = 0x1C, STATUS = 0x20, HEAD = 0x22, FASTBUS = 0x23,
    JOBBUFFER = 0x3F, SECTORS = 0x43, DATAMARK = 0x47, TIMER = 0x48, STACK = 0x49, STEPS = 0x4A, INTERLEAVE = 0x69, RETRIES = 0x6A,
    LISTENER = 0x77, TALKER = 0x78, ATNFLAG = 0x7C, TRACK = 0x80, SECTOR = 0x81,
    COMMAND = 0x0200, COMMANDLEN = 0x0274, BUFFERS = 0x0300, BAM = 0x0700
};

/* where the ROM has our functions, those for programs are in calls[] */
enum { AT_RESET = 0xEAA0, AT_MAIN = 0xEBE7, AT_IRQ = 0xFE67, AT_BACK = 0xC080, AT_JOBEND = 0xF969, AT_IRQEND = 0xFE70 };

enum { VIA1 = 0x1800, VIA2 = 0x1C00 };
enum { PRB = 0, PRA = 1, DDRB = 2, DDRA = 3, T1CL = 4, T1CH = 5, T1LL = 6, T1LH = 7, ACR = 11, PCR = 12, IFR = 13, IER = 14 };
enum { DATA_IN = 0x01, DATA_OUT = 0x02, CLK_IN = 0x04, CLK_OUT = 0x08, ATN_ACK = 0x10, ATN_IN = 0x80 };
enum { MOTOR = 0x04, LED = 0x08, PROTECT = 0x10, DENSITY = 0x60, NOSYNC = 0x80 };

enum { READ = 0x80, WRITE = 0x90, VERIFY = 0xA0, SEEK = 0xB0, BUMP = 0xC0, EXECUTE = 0xD0, RUN = 0xE0, FORMAT = 0xF0 };
enum { CLOSED, READING, WRITING, BUFFER, LISTING, RECORDS };
enum { DEL, SEQ, PRG, USR, REL };
enum { DIRTRACK = 18, LASTTRACK = 35, CR = 13, SHSPACE = 0xA0, AUX = 5, AHEAD = 6, BAMBUFFER = 4, TICK = 0x3A00, COMMANDMAX = 41, DECODING = 12000, NEAR = 10 };

#define X (d->dos)
#define V(a) (d->ram[(a) & 0x7FF])

/* How a function ends: the CPU goes on behind the call, comes back to it
 * after a NOP, or PC has been set */
enum { NEXT, WAIT, JUMP };

/* Functions that wait. "at" is where they go on, at + 1 belongs to the one
 * they call. Local variables do not survive a wait. */
#define BEGIN switch (*at) { default: case 0:
#define END } *at = 0; return NEXT
#define LEAVE do { *at = 0; return NEXT; } while (0)
#define UNTIL(cond) do { *at = __LINE__; /* fall through */ case __LINE__: if (!(cond)) return WAIT; } while (0)
#define SINCE X.since[at - X.at]
#define FIRST(which) (X.at + (which) * DOS_LEVELS)
#define PAUSE(us) do { SINCE = d->cycles; UNTIL(d->cycles - SINCE >= (us)); } while (0)
#define DO(function) do { at[1] = 0; *at = __LINE__; /* fall through */ case __LINE__: \
                          { int r_ = (function); if (r_ != NEXT) return r_; } } while (0)

static uint8_t rd(drive1541 *d, int a) { return d->cpu.read(d, (uint16_t)a); }
static void wr(drive1541 *d, int a, int v) { d->cpu.write(d, (uint16_t)a, (uint8_t)v); }
static int sectors_on(int t) { return t < 18 ? 21 : t < 25 ? 19 : t < 31 ? 18 : 17; }
static uint8_t *contents(drive1541 *d, int b) { return b == AUX ? X.aux : b == AHEAD ? X.ahead : &V(BUFFERS + 256 * b); }
/* its job, and the track and sector for it */
static uint8_t *job_of(drive1541 *d, int b) { return b == AHEAD ? &X.ahead_job : &V(JOBS + b); }
static uint8_t *place_of(drive1541 *d, int b) { return b == AHEAD ? X.ahead_at : &V(HEADERS + 2 * b); }

/* ---------- Controller ----------
 *
 * Runs in the interrupt of timer 1. A job is a byte with bit 7 set in $00-$05,
 * track and sector are in $06-$11; it ends with 1 or an error there. */

enum { OK = 1, NOHEADER, NOSYNCMARK, NODATA, BADDATA, BADGCR, BADVERIFY, PROTECTED, BADHEADER, TOOLONG, OTHERID, NODRIVE = 15 };

static void head_port(drive1541 *d, int clear, int set)
{
    wr(d, VIA2 + PRB, (d->via2.orb & ~clear) | set);
}

static void read_mode(drive1541 *d)
{
    wr(d, VIA2 + PCR, d->via2.pcr | 0xE0);
    wr(d, VIA2 + DDRA, 0);
}

/* every byte under the head sets the V flag, or none */
static void byte_line(drive1541 *d, int on)
{
    wr(d, VIA2 + PCR, on ? d->via2.pcr | 0x0E : d->via2.pcr & ~2);
}

static int byte_came(drive1541 *d)
{
    if (!(d->cpu.p & CPU_FLAG_V)) return 0;
    d->cpu.p &= (uint8_t)~CPU_FLAG_V;
    return 1;
}

/* the head is over this track for sure: the coils follow */
static void head_is_at(drive1541 *d, int track)
{
    V(HEAD) = (uint8_t)track;
    head_port(d, 3, 2 * (track - 1) & 3);
}

static int no_sync(drive1541 *d) { return rd(d, VIA2 + PRB) & NOSYNC; }

/* the next SYNC, or an error after 20 ms */
static int sync_mark(drive1541 *d, int *at)
{
    BEGIN;
    X.error = OK;
    SINCE = d->cycles;
    UNTIL(!no_sync(d) || d->cycles - SINCE > 20480);
    if (no_sync(d)) X.error = NOSYNCMARK;
    UNTIL(X.error != OK || no_sync(d));
    rd(d, VIA2 + PRA);
    byte_came(d);
    END;
}

/* n bytes behind a SYNC */
static int read_gcr(drive1541 *d, int *at, uint8_t *to, int n)
{
    BEGIN;
    DO(sync_mark(d, at + 1));
    if (X.error != OK) LEAVE;
    for (X.i = 0; X.i < n; X.i++) {
        UNTIL(byte_came(d));
        to[X.i] = rd(d, VIA2 + PRA);
    }
    END;
}

/* Any header on the track, or the one of a sector (X.want_sector >= 0) */
static int find_header(drive1541 *d, int *at)
{
    BEGIN;
    for (X.tries = 0; X.tries < 90; X.tries++) {
        DO(read_gcr(d, at + 1, X.gcr, 10));
        if (X.error != OK) LEAVE;
        gcr_decode5(X.gcr, X.header);
        gcr_decode5(X.gcr + 5, X.header + 4);
        if (X.header[0] != 8) continue;
        if (X.want_sector >= 0 && X.header[2] != X.want_sector) continue;
        if (X.header[1] ^ X.header[2] ^ X.header[3] ^ X.header[4] ^ X.header[5]) X.error = BADHEADER;
        LEAVE;
    }
    X.error = NOHEADER;
    END;
}

static void encode_block(drive1541 *d, const uint8_t *data)
{
    uint8_t plain[260] = { V(DATAMARK) }, sum = 0;
    for (int i = 0; i < 256; i++) sum ^= plain[1 + i] = data[i];
    plain[257] = sum;
    for (int i = 0; i < 65; i++) gcr_encode4(plain + 4 * i, X.gcr + 5 * i);
}

static int read_block(drive1541 *d, int *at)
{
    BEGIN;
    DO(find_header(d, at + 1));
    if (X.error != OK) LEAVE;
    DO(read_gcr(d, at + 1, X.gcr, 325));
    if (X.error != OK) LEAVE;
    {
        uint8_t plain[260], sum = 0, *to = contents(d, X.job);
        for (int i = 0; i < 65; i++) gcr_decode5(X.gcr + 5 * i, plain + 4 * i);
        if (plain[0] != V(DATAMARK)) X.error = NODATA;
        else {
            for (int i = 0; i < 256; i++) sum ^= to[i] = plain[1 + i];
            if (sum != plain[257]) X.error = BADDATA;
        }
    }
    PAUSE(DECODING);
    END;
}

static void write_mode(drive1541 *d, int first)
{
    wr(d, VIA2 + DDRA, 0xFF);
    wr(d, VIA2 + PRA, first);
    wr(d, VIA2 + PCR, (d->via2.pcr & 0x1F) | 0xC0);
    byte_came(d);
}

static int write_block(drive1541 *d, int *at)
{
    BEGIN;
    if (!(rd(d, VIA2 + PRB) & PROTECT)) { X.error = PROTECTED; LEAVE; }
    PAUSE(20000);
    DO(find_header(d, at + 1));
    if (X.error != OK) LEAVE;
    encode_block(d, contents(d, X.job));
    for (X.i = 0; X.i < 9; X.i++) UNTIL(byte_came(d));
    write_mode(d, 0xFF);
    for (X.i = 1; X.i < 5 + 325; X.i++) {
        UNTIL(byte_came(d));
        wr(d, VIA2 + PRA, X.i < 5 ? 0xFF : X.gcr[X.i - 5]);
    }
    UNTIL(byte_came(d));
    UNTIL(byte_came(d));
    read_mode(d);
    X.error = OK;
    END;
}

static int verify_block(drive1541 *d, int *at)
{
    BEGIN;
    DO(find_header(d, at + 1));
    if (X.error != OK) LEAVE;
    DO(sync_mark(d, at + 1));
    if (X.error != OK) LEAVE;
    encode_block(d, contents(d, X.job));
    for (X.i = 0; X.i < 323; X.i++) {
        UNTIL(byte_came(d));
        if (rd(d, VIA2 + PRA) != X.gcr[X.i]) { X.error = BADVERIFY; LEAVE; }
    }
    END;
}

/* Byte n of a whole track with empty blocks */
static int track_byte(drive1541 *d, int n)
{
    int t = X.want_track, count = sectors_on(t), size = gcr_track_bytes(t) / count, s = n / size, i = n % size;
    if (s >= count) return 0x55;
    if (i == 0) {
        uint8_t h[8] = { 8, 0, (uint8_t)s, (uint8_t)t, V(DISKID + 1), V(DISKID), 0x0F, 0x0F };
        h[1] = h[2] ^ h[3] ^ h[4] ^ h[5];
        gcr_encode4(h, X.header);
        gcr_encode4(h + 4, X.header + 5);
    }
    if (i < 5) return 0xFF;
    if (i < 15) return X.header[i - 5];
    if (i < 24) return 0x55;
    if (i < 29) return 0xFF;
    return i < 29 + 325 ? X.gcr[i - 29] : 0x55;
}

static int format_track(drive1541 *d, int *at)
{
    BEGIN;
    if (!(rd(d, VIA2 + PRB) & PROTECT)) { X.error = PROTECTED; LEAVE; }
    {
        uint8_t empty[256];
        memset(empty, 1, sizeof empty);
        empty[0] = X.want_track == 1 ? 1 : 0x4B;
        encode_block(d, empty);
    }
    write_mode(d, 0x55);
    for (X.n = 0; X.n < 2 * gcr_track_bytes(X.want_track); X.n++) {     /* the old one goes first */
        UNTIL(byte_came(d));
        wr(d, VIA2 + PRA, X.n < gcr_track_bytes(X.want_track) ? 0x55
                          : track_byte(d, X.n - gcr_track_bytes(X.want_track)));
    }
    UNTIL(byte_came(d));
    UNTIL(byte_came(d));
    read_mode(d);
    for (X.n = 0; X.n < sectors_on(X.want_track); X.n++) {
        X.want_sector = X.n;
        DO(find_header(d, at + 1));
        if (X.error != OK) LEAVE;
        DO(sync_mark(d, at + 1));
        if (X.error != OK) LEAVE;
        for (X.i = 0; X.i < 325; X.i++) {
            UNTIL(byte_came(d));
            if (rd(d, VIA2 + PRA) != X.gcr[X.i] && X.i > 10) { X.error = BADVERIFY; LEAVE; }
            if (X.i == 0) {                     /* find_header has used the buffer */
                uint8_t empty[256];
                memset(empty, 1, sizeof empty);
                empty[0] = X.want_track == 1 ? 1 : 0x4B;
                encode_block(d, empty);
            }
        }
    }
    END;
}

static void half_step(drive1541 *d, int in)
{
    head_port(d, 3, (d->via2.orb + (in ? 1 : 3)) & 3);
}

static void set_track(drive1541 *d, int t)
{
    V(SECTORS) = (uint8_t)sectors_on(t);
    head_port(d, DENSITY, gcr_zone(t) << 5);
}

/* a program in the buffer of the job: it ends with a jump to AT_JOBEND */
static int run_job(drive1541 *d)
{
    V(0x100 + d->cpu.s--) = (AT_IRQ + 7) >> 8;
    V(0x100 + d->cpu.s--) = (AT_IRQ + 7) & 255;
    V(STACK) = d->cpu.s;
    V(JOBBUFFER) = (uint8_t)X.job;
    d->cpu.pc = (uint16_t)(BUFFERS + 256 * X.job);
    return JUMP;
}

/* One interrupt; as long as the head reads or writes nothing else goes on */
static int controller(drive1541 *d, int *at)
{
    BEGIN;
    if ((rd(d, VIA2 + PRB) & PROTECT) != X.sensor) {
        X.sensor = rd(d, VIA2 + PRB) & PROTECT;
        V(CHANGED) = 1;
    }
    for (X.job = AUX; X.job >= 0 && !(V(JOBS + X.job) & 0x80); X.job--) ;
    if (X.job < 0 && X.ahead_job & 0x80) X.job = AHEAD;
    if (X.job < 0) {                            /* the motor stops after a while */
        if ((V(STATUS) & 0x20) && --V(TIMER) == 0) {
            head_port(d, MOTOR, 0);
            V(STATUS) = 0;
        }
        LEAVE;
    }
    byte_line(d, 1);
    if (*job_of(d, X.job) & 1) { *job_of(d, X.job) = NODRIVE; LEAVE; }
    X.n = *job_of(d, X.job) & 0xF0;
    if (X.n == EXECUTE) {
        *at = 0;
        return run_job(d);
    }
    if (!(V(STATUS) & 0x20)) {                  /* motor on, it needs a second */
        head_port(d, 0, MOTOR);
        V(STATUS) = 0xA0;
        V(TIMER) = 60;
        LEAVE;
    }
    if (V(STATUS) & 0x80) {
        if (--V(TIMER)) LEAVE;
        V(STATUS) = 0x20;
    }
    if (X.n == BUMP) {
        if (!V(STEPS)) V(STEPS) = 0xFF - 92;
        half_step(d, 0);
        if (++V(STEPS)) { wr(d, VIA2 + T1CH, TICK >> 9); LEAVE; }
        head_is_at(d, 1);
        V(TIMER) = 0xFF;
        *job_of(d, X.job) = OK;
        LEAVE;
    }
    X.want_track = place_of(d, X.job)[0];
    X.want_sector = place_of(d, X.job)[1];
    if (V(HEAD) && V(HEAD) != X.want_track) {   /* to another track, a half one each time */
        if (!V(STEPS)) V(STEPS) = 2;
        half_step(d, X.want_track > V(HEAD));
        if (--V(STEPS) == 0) V(HEAD) += X.want_track > V(HEAD) ? 1 : -1;
        X.settle = 4;
        LEAVE;
    }
    V(STEPS) = 0;
    if (X.settle && X.settle--) LEAVE;
    set_track(d, X.want_track);
    X.error = OK;
    V(TIMER) = 0xFF;
    if (X.n == FORMAT) {
        DO(format_track(d, at + 1));
    } else {
        X.want_sector = -1;
        DO(find_header(d, at + 1));
        X.want_sector = place_of(d, X.job)[1];
        if (X.error == OK && X.header[3] != X.want_track && X.header[3] >= 1 && X.header[3] <= 42) {
            if (X.idle++ < 3) { head_is_at(d, X.header[3]); LEAVE; }    /* not where we thought */
            X.error = NOHEADER;
        } else if (X.error == OK) head_is_at(d, X.want_track);
        X.idle = 0;
        if (X.job == AHEAD && X.error == OK) {  /* no waiting while bytes can be sent */
            X.tries = (X.want_sector - X.header[2] + sectors_on(X.want_track)) % sectors_on(X.want_track);
            if (X.tries < 1 || X.tries > NEAR) LEAVE;
        }
        if (X.n == SEEK && X.error == OK) {
            V(DISKID) = X.header[5];
            V(DISKID + 1) = X.header[4];
        }
        if (X.error == OK || X.error == BADHEADER) {
            if (X.n != SEEK) X.error = OK;
            if (X.error == OK && (X.header[5] != V(DISKID) || X.header[4] != V(DISKID + 1)) && X.n != RUN) X.error = OTHERID;
        }
        if (X.error == OK) {
            if (X.n == READ) DO(read_block(d, at + 1));
            if (X.n == VERIFY) DO(verify_block(d, at + 1));
            if (X.n == WRITE) {
                DO(write_block(d, at + 1));
                if (X.error == OK) DO(verify_block(d, at + 1));
            }
            if (X.n == RUN) {
                *at = 0;
                return run_job(d);
            }
        }
    }
    V(0x16) = X.header[5];
    V(0x17) = X.header[4];
    V(0x18) = X.header[3];
    V(0x19) = X.header[2];
    V(0x1A) = X.header[1];
    *job_of(d, X.job) = (uint8_t)X.error;
    END;
}

static int interrupt(drive1541 *d, int *at)
{
    BEGIN;
    if (rd(d, VIA1 + IFR) & VIA_IFR_CA1) {
        rd(d, VIA1 + PRA);
        X.attention = V(ATNFLAG) = 1;
    }
    if (rd(d, VIA2 + IFR) & VIA_IFR_T1) {
        wr(d, VIA2 + T1LH, TICK >> 8);
        wr(d, VIA2 + T1CH, TICK >> 8);
        DO(controller(d, at + 1));
        byte_line(d, 0);
    }
    END;
}

/* ---------- Messages ---------- */

static void put_text(drive1541 *d, const char *s) { while (*s) X.message[X.message_end++] = (uint8_t)*s++; }

static void put_number(drive1541 *d, int n)
{
    X.message[X.message_end++] = (uint8_t)('0' + n / 10 % 10);
    X.message[X.message_end++] = (uint8_t)('0' + n % 10);
}

static void message(drive1541 *d, int code, int t, int s)
{
    static const struct { uint8_t code; const char *text; } texts[] = {
        { 0, " OK" }, { 1, " FILES SCRATCHED" }, { 25, " WRITE ERROR" }, { 26, " WRITE PROTECT ON" }, { 28, " WRITE ERROR" },
        { 29, " DISK ID MISMATCH" }, { 39, " FILE NOT FOUND" }, { 50, " RECORD NOT PRESENT" }, { 51, "OVERFLOW IN RECORD" },
        { 52, " FILE TOO LARGE" }, { 60, " WRITE FILE OPEN" }, { 61, " FILE NOT OPEN" }, { 62, " FILE NOT FOUND" },
        { 63, " FILE EXISTS" }, { 64, " FILE TYPE MISMATCH" }, { 65, "NO BLOCK" }, { 66, "ILLEGAL TRACK OR SECTOR" },
        { 67, "ILLEGAL TRACK OR SECTOR" }, { 70, "NO CHANNEL" }, { 71, "DIR ERROR" }, { 72, " DISK FULL" },
        { 73, "CBM DOS V2.6 1541" }, { 74, "DRIVE NOT READY" }
    };
    const char *text = code >= 20 && code < 30 ? "READ ERROR" : code >= 30 && code < 35 ? "SYNTAX ERROR" : "";
    for (size_t i = 0; i < sizeof texts / sizeof *texts; i++) if (texts[i].code == code) text = texts[i].text;
    X.message_pos = X.message_end = 0;
    put_number(d, code);
    put_text(d, ",");
    put_text(d, text);
    put_text(d, ",");
    put_number(d, t);
    put_text(d, ",");
    put_number(d, s);
    X.message[X.message_end++] = CR;
    X.failed = code >= 20 && code != 73;
}

static void fail(drive1541 *d, int code) { message(d, code, 0, 0); }
static void fail_at(drive1541 *d, int code) { message(d, code, V(TRACK), V(SECTOR)); }

/* ---------- Blocks ---------- */

/* A job, with a few more tries. X.result is the error number then. */
static int disk(drive1541 *d, int *at, int job, int b, int t, int s)
{
    BEGIN;
    V(TRACK) = (uint8_t)t;
    V(SECTOR) = (uint8_t)s;
    if (t < 1 || t > LASTTRACK || s < 0 || s >= sectors_on(t)) { X.result = 66; LEAVE; }
    UNTIL(!(X.ahead_job & 0x80));
    if (job == WRITE) X.ahead_job = 0;
    V(HEADERS + 2 * b) = (uint8_t)t;
    V(HEADERS + 2 * b + 1) = (uint8_t)s;
    for (X.attempts = 0; ; X.attempts++) {
        V(JOBS + b) = (uint8_t)job;
        wr(d, VIA2 + T1CH, 0);                  /* the controller need not wait for its next turn */
        UNTIL(!(V(JOBS + b) & 0x80));
        X.result = V(JOBS + b) == NODRIVE ? 74 : V(JOBS + b) == OK ? 0 : 18 + V(JOBS + b);
        if (!X.result || X.result == 26 || X.result == 74 || X.attempts >= 9) break;
        if (X.attempts == 4) {                  /* perhaps the head is somewhere else */
            V(JOBS + b) = BUMP;
            UNTIL(!(V(JOBS + b) & 0x80));
        }
    }
    if (b == AUX) { X.aux_track = t; X.aux_sector = X.result ? 0 : s; }
    END;
}

/* ---------- BAM ---------- */

static uint8_t *bam(drive1541 *d, int t) { return &V(BAM + 4 * t); }
static int is_free(drive1541 *d, int t, int s) { return bam(d, t)[1 + s / 8] >> (s & 7) & 1; }

static void take(drive1541 *d, int t, int s)
{
    if (!is_free(d, t, s)) return;
    bam(d, t)[1 + s / 8] &= (uint8_t)~(1 << (s & 7));
    bam(d, t)[0]--;
    X.bam_changed = 1;
}

static void give(drive1541 *d, int t, int s)
{
    if (t < 1 || t > LASTTRACK || s >= sectors_on(t) || is_free(d, t, s)) return;
    bam(d, t)[1 + s / 8] |= (uint8_t)(1 << (s & 7));
    bam(d, t)[0]++;
    X.bam_changed = 1;
}

static int free_from(drive1541 *d, int t, int s)
{
    for (; s < sectors_on(t); s++) if (is_free(d, t, s)) return s;
    return -1;
}

static int blocks_free(drive1541 *d)
{
    int n = 0;
    for (int t = 1; t <= LASTTRACK; t++) if (t != DIRTRACK) n += bam(d, t)[0];
    return n;
}

/* The first block of a file: as close to the directory as possible. X.t = 0:
 * the disk is full */
static void first_block(drive1541 *d)
{
    for (int far = 1; far < DIRTRACK; far++)
        for (int k = 0; k < 2; k++) {
            X.t = k ? DIRTRACK + far : DIRTRACK - far;
            if (!bam(d, X.t)[0]) continue;
            X.s = free_from(d, X.t, 0);
            take(d, X.t, X.s);
            return;
        }
    X.t = 0;
}

/* The one after X.t, X.s: some sectors on, away from the directory when a track
 * is full, then the other side */
static void next_block(drive1541 *d)
{
    int apart = X.t == DIRTRACK ? 3 : V(INTERLEAVE), sides = 3;
    while (!bam(d, X.t)[0]) {
        if (X.t == DIRTRACK) { X.t = 0; return; }
        X.t += X.t < DIRTRACK ? -1 : 1;
        if (X.t >= 1 && X.t <= LASTTRACK) continue;
        X.t = X.t ? DIRTRACK - 1 : DIRTRACK + 1;
        X.s = 0;
        if (!--sides) { X.t = 0; return; }
    }
    int n = sectors_on(X.t), s = X.s + apart;
    if (s >= n) {
        s -= n;
        if (s > 0) s--;
    }
    X.s = free_from(d, X.t, s);
    if (X.s < 0) X.s = free_from(d, X.t, 0);
    take(d, X.t, X.s);
}

static int save_bam(drive1541 *d, int *at)
{
    BEGIN;
    X.result = 0;
    if (!X.bam_changed) LEAVE;
    X.bam_changed = 0;
    DO(disk(d, at + 1, WRITE, BAMBUFFER, DIRTRACK, 0));
    END;
}

/* ---------- Channels ---------- */

static int take_buffer(drive1541 *d, int from_top)
{
    for (int i = 0; i < 4; i++) {
        int b = from_top ? 3 - i : (i + 1) & 3;
        if (X.used[b]) continue;
        X.used[b] = 1;
        return b;
    }
    return -1;
}

static void free_channel(drive1541 *d, int c)
{
    if (X.ch[c].mode && X.ch[c].mode != LISTING) X.used[X.ch[c].buffer] = 0;
    X.ch[c].mode = CLOSED;
}

static void free_channels(drive1541 *d)
{
    for (int c = 0; c < 18; c++) free_channel(d, c);
    memset(X.used, 0, sizeof X.used);
}

/* A channel with a buffer; 0 if there is none left */
static int new_channel(drive1541 *d, int c, int mode, int from_top)
{
    free_channel(d, c);
    int b = take_buffer(d, from_top);
    if (b < 0) { fail(d, 70); return 0; }
    memset(&X.ch[c], 0, sizeof X.ch[c]);
    X.ch[c].mode = (uint8_t)mode;
    X.ch[c].buffer = (uint8_t)b;
    return 1;
}

/* Disk in the drive? Reads the BAM when it is a new one */
static int mount(drive1541 *d, int *at)
{
    BEGIN;
    X.result = 0;
    if (V(CHANGED)) X.mounted = X.last_track = X.ahead_job = 0;   /* (measured: "*" is still the old name with the original) */
    if (X.mounted) LEAVE;
    V(CHANGED) = 0;
    X.bam_changed = 0;
    free_channels(d);
    DO(disk(d, at + 1, SEEK, BAMBUFFER, DIRTRACK, 0));
    if (X.result) LEAVE;
    DO(disk(d, at + 1, READ, BAMBUFFER, DIRTRACK, 0));
    if (X.result) LEAVE;
    X.mounted = 1;
    END;
}

static int ready(drive1541 *d, int *at)
{
    BEGIN;
    DO(mount(d, at + 1));
    if (X.result) { X.result = 74; fail(d, 74); }
    END;
}

/* While a file is read and its bytes go over the bus, the controller fetches the
 * next block */
static void read_ahead(drive1541 *d, int c)
{
    const uint8_t *next = contents(d, X.ch[c].buffer);
    if (X.ch[c].mode != READING || X.ahead_job & 0x80) return;
    if (next[0] < 1 || next[0] > LASTTRACK || next[1] >= sectors_on(next[0])) return;
    X.ahead_at[0] = next[0];
    X.ahead_at[1] = next[1];
    X.ahead_job = READ;
    wr(d, VIA2 + T1CH, 0);
}

/* reads a block into the channel's buffer */
static int load_block(drive1541 *d, int *at, int c, int t, int s)
{
    BEGIN;
    X.ch[c].track = (uint8_t)t;
    X.ch[c].sector = (uint8_t)s;
    if (X.ahead_job && X.ahead_at[0] == t && X.ahead_at[1] == s) {
        UNTIL(!(X.ahead_job & 0x80));
        X.result = X.ahead_job != OK;
        X.ahead_job = 0;
        if (!X.result) memcpy(contents(d, X.ch[c].buffer), X.ahead, 256);
    } else X.result = 1;
    if (X.result) DO(disk(d, at + 1, READ, X.ch[c].buffer, t, s));
    if (X.result) {
        fail_at(d, X.result == 66 ? 67 : X.result);
        free_channel(d, c);
        LEAVE;
    }
    {
        const uint8_t *b = contents(d, X.ch[c].buffer);
        X.ch[c].pos = 2;
        X.ch[c].end = b[0] || b[1] < 2 ? 255 : b[1];    /* (a damaged end: the whole block) */
    }
    read_ahead(d, c);
    END;
}

/* The first block of a file that goes over the bus. When there is only one byte in it,
 * the original sends four (measured on the bus): the byte, and then the block from its
 * start up to that byte. */
static int load_first(drive1541 *d, int *at, int c, int t, int s)
{
    BEGIN;
    DO(load_block(d, at + 1, c, t, s));
    if (X.ch[c].mode == READING) {
        const uint8_t *b = contents(d, X.ch[c].buffer);
        X.ch[c].fresh = !b[0] && b[1] == 2;
    }
    END;
}

static int save_block(drive1541 *d, int *at, int c)
{
    BEGIN;
    DO(disk(d, at + 1, WRITE, X.ch[c].buffer, X.ch[c].track, X.ch[c].sector));
    X.ch[c].changed = 0;
    if (X.result) { fail_at(d, X.result); free_channel(d, c); }
    END;
}

/* A full block of a sequential file is written at once, with the next one already
 * chosen, even if nothing follows (as on the disks that the original writes) */
static int block_full(drive1541 *d, int *at, int c)
{
    BEGIN;
    X.t = X.ch[c].track;
    X.s = X.ch[c].sector;
    next_block(d);
    if (!X.t) {                                 /* the file stays open in the directory */
        free_channel(d, c);
        fail(d, X.result = 72);
        LEAVE;
    }
    contents(d, X.ch[c].buffer)[0] = (uint8_t)X.t;
    contents(d, X.ch[c].buffer)[1] = (uint8_t)X.s;
    DO(save_block(d, at + 1, c));
    if (X.result) LEAVE;
    X.ch[c].last_track = X.ch[c].track;
    X.ch[c].last_sector = X.ch[c].sector;
    X.ch[c].track = (uint8_t)X.t;
    X.ch[c].sector = (uint8_t)X.s;
    X.ch[c].blocks++;
    X.ch[c].pos = 2;
    END;
}

static int write_byte(drive1541 *d, int *at, int c, int byte)
{
    BEGIN;
    X.result = 0;
    contents(d, X.ch[c].buffer)[X.ch[c].pos++] = (uint8_t)byte;
    if (X.ch[c].pos == 256) DO(block_full(d, at + 1, c));
    END;
}

/* ---------- Directory ---------- */

static void dir_start(drive1541 *d)
{
    X.dir_sector = 1;
    X.dir_entry = -1;
    X.dir_end = 0;
    X.free_sector = 0;
    X.aux_sector = 0;
}

static uint8_t *entry(drive1541 *d) { return X.aux + 32 * X.dir_entry; }

/* block X.dir_sector of the directory into the aux buffer */
static int load_dir(drive1541 *d, int *at)
{
    BEGIN;
    X.result = 0;
    if (X.aux_track != DIRTRACK || X.aux_sector != X.dir_sector) DO(disk(d, at + 1, READ, AUX, DIRTRACK, X.dir_sector));
    if (X.result) { fail_at(d, X.result); X.dir_end = 1; }
    END;
}

/* The next entry; X.dir_end: there is none (or an error in X.result) */
static int dir_next(drive1541 *d, int *at)
{
    BEGIN;
    DO(load_dir(d, at + 1));
    if (!X.result && ++X.dir_entry == 8) {
        X.dir_entry = 0;
        if (!X.aux[0]) { X.dir_end = 1; LEAVE; }
        X.dir_sector = X.aux[1];
        X.aux_sector = 0;
        DO(load_dir(d, at + 1));
    }
    if (X.result) LEAVE;
    if (!X.free_sector && !entry(d)[2]) {
        X.free_sector = X.dir_sector;
        X.free_entry = X.dir_entry;
    }
    END;
}

static const uint8_t *part(const drive1541 *d, int i) { return &d->ram[COMMAND + d->dos.part[i]]; }

static int matches(const uint8_t *name, const uint8_t *pattern, int n)
{
    for (int i = 0; i < 16; i++) {
        if (i == n) return name[i] == SHSPACE;
        if (pattern[i] == '*') return 1;
        if (name[i] == SHSPACE || (pattern[i] != '?' && pattern[i] != name[i])) return 0;
    }
    return 1;
}

static int has_wildcard(const drive1541 *d, int i)
{
    for (int k = 0; k < d->dos.part_len[i]; k++) if (part(d, i)[k] == '*' || part(d, i)[k] == '?') return 1;
    return 0;
}

/* Is the file of this entry open? 2: something is written to it (but not in place of it, "@") */
static int in_use(drive1541 *d)
{
    int found = 0;
    for (int c = 0; c < 15; c++)
        if (X.ch[c].mode && X.ch[c].dir_sector == X.dir_sector && X.ch[c].dir_entry == X.dir_entry)
            found |= X.ch[c].mode == WRITING && !X.ch[c].replace ? 2 : 1;
    return found;
}

/* The file with the name in part p of the command; X.dir_end if not found */
static int find(drive1541 *d, int *at, int p)
{
    BEGIN;
    dir_start(d);
    for (;;) {
        DO(dir_next(d, at + 1));
        if (X.dir_end) LEAVE;
        if (X.first_program && (entry(d)[2] & 7) != PRG) continue;
        if (entry(d)[2] && matches(entry(d) + 5, part(d, p), X.part_len[p])) LEAVE;
    }
    END;
}

/* A new entry for the name in part p, in the first gap that find() has seen */
static int new_entry(drive1541 *d, int *at, int p, int type)
{
    BEGIN;
    if (X.free_sector) X.dir_sector = X.free_sector;
    DO(load_dir(d, at + 1));                    /* the one with the gap, or the last one */
    if (X.result) LEAVE;
    if (!X.free_sector) {                       /* one more block */
        X.t2 = X.t;
        X.s2 = X.s;
        X.t = DIRTRACK;
        X.s = X.dir_sector;
        next_block(d);
        if (!X.t) { fail(d, X.result = 72); LEAVE; }
        X.aux[0] = DIRTRACK;
        X.aux[1] = (uint8_t)X.s;
        DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
        if (X.result) { fail_at(d, X.result); LEAVE; }
        memset(X.aux, 0, 256);
        X.aux[1] = 0xFF;
        X.dir_sector = X.s;
        X.free_entry = 0;
        X.t = X.t2;
        X.s = X.s2;
    }
    X.dir_entry = X.free_entry;
    memset(entry(d) + 2, 0, 30);
    memset(entry(d) + 5, SHSPACE, 16);
    memcpy(entry(d) + 5, part(d, p), X.part_len[p] < 16 ? X.part_len[p] : 16);
    entry(d)[2] = (uint8_t)type;
    entry(d)[3] = (uint8_t)X.t;
    entry(d)[4] = (uint8_t)X.s;
    DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
    if (X.result) fail_at(d, X.result);
    END;
}

/* gives the blocks of a file back, from X.t, X.s on */
static int free_blocks(drive1541 *d, int *at)
{
    BEGIN;
    X.result = 0;
    if (!new_channel(d, 17, READING, 0)) { X.result = 70; LEAVE; }
    for (X.k = 0; X.t && X.k < 700; X.k++) {
        DO(disk(d, at + 1, READ, X.ch[17].buffer, X.t, X.s));
        if (X.result) { fail_at(d, X.result == 66 ? 67 : X.result); break; }
        give(d, X.t, X.s);
        X.t = contents(d, X.ch[17].buffer)[0];
        X.s = contents(d, X.ch[17].buffer)[1];
    }
    free_channel(d, 17);
    END;
}

/* ---------- Relative files ----------
 *
 * Records of the same length one after the other in the 254 bytes of each block.
 * Where the blocks are is in the side sectors: up to six with 120 blocks each,
 * all of them have the addresses of all six. X.records has the current record. */

enum { SIDE_NUMBER = 2, SIDE_LENGTH = 3, SIDE_LIST = 4, SIDE_BLOCKS = 16, PER_SIDE = 120, SIDES = 6, PER_BLOCK = 254 };

static long records_of(const dos_channel *f, int blocks) { return (long)blocks * PER_BLOCK / f->length; }

/* side sector n into the aux buffer */
static int load_side(drive1541 *d, int *at, int c, int n)
{
    BEGIN;
    X.result = 0;
    if (X.aux_track != X.ch[c].side_track || X.aux_sector != X.ch[c].side_sector)
        DO(disk(d, at + 1, READ, AUX, X.ch[c].side_track, X.ch[c].side_sector));
    if (!X.result && n) DO(disk(d, at + 1, READ, AUX, X.aux[SIDE_LIST + 2 * n], X.aux[SIDE_LIST + 2 * n + 1]));
    if (X.result) fail_at(d, X.result == 66 ? 67 : X.result);
    END;
}

static int save_changed(drive1541 *d, int *at, int c)
{
    BEGIN;
    X.result = 0;
    if (X.ch[c].changed) DO(save_block(d, at + 1, c));
    END;
}

/* data block n into the channel's buffer */
static int load_data(drive1541 *d, int *at, int c, int n)
{
    BEGIN;
    X.result = 0;
    if (X.ch[c].block == n) LEAVE;
    DO(save_changed(d, at + 1, c));
    if (X.result) LEAVE;
    X.ch[c].block = -1;
    DO(load_side(d, at + 1, c, n / PER_SIDE));
    if (X.result) LEAVE;
    DO(load_block(d, at + 1, c, X.aux[SIDE_BLOCKS + 2 * (n % PER_SIDE)], X.aux[SIDE_BLOCKS + 2 * (n % PER_SIDE) + 1]));
    if (!X.result) X.ch[c].block = n;
    END;
}

/* new data block X.k in the buffer, X.t and X.s is where; empty records in it */
static void empty_records(drive1541 *d, int c)
{
    uint8_t *b = contents(d, X.ch[c].buffer);
    long begin = (long)X.k * PER_BLOCK, all = records_of(&X.ch[c], X.k + 1) * X.ch[c].length;
    b[0] = 0;
    b[1] = (uint8_t)(all - begin + 1);
    for (int i = 0; i < PER_BLOCK; i++) b[2 + i] = (begin + i) % X.ch[c].length ? 0 : 0xFF;
    X.ch[c].track = (uint8_t)X.t;
    X.ch[c].sector = (uint8_t)X.s;
    X.ch[c].block = X.k;
}

static void empty_side(drive1541 *d, int c, int n)
{
    memset(X.aux + SIDE_BLOCKS, 0, 256 - SIDE_BLOCKS);
    X.aux[0] = 0;
    X.aux[1] = SIDE_BLOCKS - 1;
    X.aux[SIDE_NUMBER] = (uint8_t)n;
    X.aux[SIDE_LENGTH] = X.ch[c].length;
}

/* a new block behind the last one of the file */
static void one_more(drive1541 *d, int c)
{
    X.t = X.ch[c].track;
    X.s = X.ch[c].sector;
    next_block(d);
}

/* Appends blocks until there are X.count of them; there is room for them. Each one is
 * written when it is known where the next one is, the side sector when it is full. With
 * a new side sector the data block behind it is taken first (the disks of the original
 * show this order). */
static int extend(drive1541 *d, int *at, int c)
{
    BEGIN;
    DO(load_data(d, at + 1, c, X.ch[c].blocks - 1));
    if (X.result) LEAVE;
    DO(load_side(d, at + 1, c, (X.ch[c].blocks - 1) / PER_SIDE));
    if (X.result) LEAVE;
    for (X.t2 = 0; X.ch[c].blocks < X.count; X.ch[c].blocks++) {
        X.k = X.ch[c].blocks;
        X.t = X.t2;
        X.s = X.s2;
        X.t2 = 0;
        if (!X.t) one_more(d, c);
        contents(d, X.ch[c].buffer)[0] = (uint8_t)X.t;
        contents(d, X.ch[c].buffer)[1] = (uint8_t)X.s;
        DO(save_block(d, at + 1, c));
        if (X.result) LEAVE;
        empty_records(d, c);
        X.ch[c].changed = 1;
        if (X.k % PER_SIDE == 0) {              /* one more side sector: all have to know */
            if (X.k + 1 < X.count) {
                one_more(d, c);
                X.t2 = X.t;
                X.s2 = X.s;
            }
            one_more(d, c);
            X.aux[0] = (uint8_t)X.t;
            X.aux[1] = (uint8_t)X.s;
            for (X.m = 0; X.m <= X.k / PER_SIDE; X.m++) {
                DO(disk(d, at + 1, WRITE, AUX, X.aux_track, X.aux_sector));
                if (X.result) { fail_at(d, X.result); LEAVE; }
                if (X.m == X.k / PER_SIDE) break;
                DO(load_side(d, at + 1, c, X.m));
                if (X.result) LEAVE;
                X.aux[SIDE_LIST + 2 * (X.k / PER_SIDE)] = (uint8_t)X.t;
                X.aux[SIDE_LIST + 2 * (X.k / PER_SIDE) + 1] = (uint8_t)X.s;
            }
            empty_side(d, c, X.k / PER_SIDE);
            X.aux_track = X.t;
            X.aux_sector = X.s;
        }
        X.aux[SIDE_BLOCKS + 2 * (X.k % PER_SIDE)] = X.ch[c].track;
        X.aux[SIDE_BLOCKS + 2 * (X.k % PER_SIDE) + 1] = X.ch[c].sector;
        X.aux[1] = (uint8_t)(SIDE_BLOCKS + 2 * (X.k % PER_SIDE) + 1);
    }
    DO(disk(d, at + 1, WRITE, AUX, X.aux_track, X.aux_sector));
    if (X.result) fail_at(d, X.result);
    END;
}

/* the current record between the blocks and X.records */
static int move_record(drive1541 *d, int *at, int c, int store)
{
    BEGIN;
    X.result = 0;
    for (X.r = 0; X.r < X.ch[c].length; X.r++) {
        DO(load_data(d, at + 1, c, (int)((X.ch[c].record * X.ch[c].length + X.r) / PER_BLOCK)));
        if (X.result) LEAVE;
        uint8_t *in = &contents(d, X.ch[c].buffer)[2 + (X.ch[c].record * X.ch[c].length + X.r) % PER_BLOCK];
        if (store) { *in = X.records[X.ch[c].buffer][X.r]; X.ch[c].changed = 1; }
        else X.records[X.ch[c].buffer][X.r] = *in;
    }
    X.ch[c].loaded = 1;
    X.ch[c].last = 0;
    for (int i = 0; i < X.ch[c].length; i++) if (X.records[X.ch[c].buffer][i]) X.ch[c].last = (uint8_t)i;
    END;
}

static int record_exists(const dos_channel *f) { return f->record < (uint32_t)records_of(f, f->blocks); }

static int write_record_byte(drive1541 *d, int *at, int c, int byte)
{
    BEGIN;
    X.result = 0;
    if (!record_exists(&X.ch[c])) {
        X.count = (int)(((X.ch[c].record + 1) * X.ch[c].length + PER_BLOCK - 1) / PER_BLOCK);
        int missing = X.count - X.ch[c].blocks - blocks_free(d);
        if (X.count > PER_SIDE * SIDES || missing > 0) X.result = 52;
        else if (missing + (X.count - 1) / PER_SIDE > (X.ch[c].blocks - 1) / PER_SIDE) X.result = 72;    /* for the side sectors */
        if (X.result) { fail(d, X.result); LEAVE; }
        DO(extend(d, at + 1, c));
        if (X.result) LEAVE;
    }
    if (!X.ch[c].loaded) DO(move_record(d, at + 1, c, 0));
    if (X.result) LEAVE;
    X.ch[c].written = X.ch[c].grown = 1;
    if (X.ch[c].offset < X.ch[c].length) X.records[X.ch[c].buffer][X.ch[c].offset++] = (uint8_t)byte;
    else fail(d, 51);
    END;
}

/* what has been written is one record, the rest of it is empty */
static int end_record(drive1541 *d, int *at, int c)
{
    BEGIN;
    X.result = 0;
    if (!X.ch[c].written) LEAVE;
    X.ch[c].written = 0;
    memset(X.records[X.ch[c].buffer] + X.ch[c].offset, 0, 256u - X.ch[c].offset);
    DO(move_record(d, at + 1, c, 1));
    X.ch[c].record++;
    X.ch[c].offset = X.ch[c].loaded = 0;
    END;
}

static int position(drive1541 *d, int *at)
{
    BEGIN;
    X.c = X.len > 1 ? V(COMMAND + 1) & 15 : 15;
    if (X.c == 15 || X.ch[X.c].mode != RECORDS) { fail(d, 70); LEAVE; }
    X.k = (X.len > 2 ? V(COMMAND + 2) : 1) | (X.len > 3 ? V(COMMAND + 3) << 8 : 0);
    X.m = X.len > 4 ? V(COMMAND + 4) : 1;
    X.ch[X.c].record = X.k ? (uint32_t)X.k - 1 : 0;
    X.ch[X.c].loaded = 0;
    X.ch[X.c].offset = X.m ? (uint8_t)(X.m - 1) : 0;
    int missing = !record_exists(&X.ch[X.c]);
    if (missing || X.ch[X.c].offset >= X.ch[X.c].length) {
        X.ch[X.c].offset = 0;
        fail(d, missing ? 50 : 51);
        LEAVE;
    }
    DO(move_record(d, at + 1, X.c, 0));
    END;
}

/* ---------- Opening and closing ---------- */

static int find_colon(drive1541 *d)
{
    for (int i = 0; i < X.len; i++) if (V(COMMAND + i) == ':') return i;
    return -1;
}

/* Splits the command from "from" on into names. ',' and '=' are between them,
 * X.equals = names before the '='. Returns 0 for another drive. */
static int split(drive1541 *d, int from)
{
    int ok = 1, i = from, start = from, colon = 0;
    X.equals = 0;
    for (X.parts = 0; X.parts < 6; i++) {
        int c = V(COMMAND + i);
        if (i < X.len && c != ',' && c != '=') {
            if (c != ':' || colon) continue;
            c = V(COMMAND + i - 1);             /* only the first one: the number of the drive */
            if (i > start && c >= '1' && c <= '9') ok = 0;
            start = i + 1;
            colon = 1;
            continue;
        }
        X.part[X.parts] = (uint8_t)start;
        X.part_len[X.parts++] = (uint8_t)(i - start);
        if (i >= X.len) break;
        if (c == '=' && !X.equals) X.equals = X.parts;
        start = i + 1;
        colon = 0;
    }
    return ok;
}

/* the same for a command that needs names; 0: it has none, or another drive */
static int split_command(drive1541 *d)
{
    if (find_colon(d) < 0) { fail(d, 34); return 0; }
    if (!split(d, 0)) { fail(d, 74); return 0; }
    return 1;
}

static int close_records(drive1541 *d, int *at, int c);

static int close_file(drive1541 *d, int *at, int c)
{
    BEGIN;
    if (X.ch[c].mode == RECORDS) { DO(close_records(d, at + 1, c)); LEAVE; }
    if (X.ch[c].mode != WRITING) { free_channel(d, c); LEAVE; }
    if (X.ch[c].pos == 2 && X.ch[c].last_track) {       /* it has ended with the block before */
        X.ch[c].track = X.ch[c].last_track;
        X.ch[c].sector = X.ch[c].last_sector;
        X.ch[c].blocks--;
        X.ch[c].pos = 256;
    } else if (X.ch[c].pos == 2) DO(write_byte(d, at + 1, c, CR));
    contents(d, X.ch[c].buffer)[0] = 0;
    contents(d, X.ch[c].buffer)[1] = (uint8_t)(X.ch[c].pos - 1);
    DO(save_block(d, at + 1, c));
    if (X.result) LEAVE;
    X.dir_sector = X.ch[c].dir_sector;
    X.dir_entry = X.ch[c].dir_entry;
    DO(disk(d, at + 1, READ, AUX, DIRTRACK, X.dir_sector));
    if (X.result) { fail_at(d, X.result); free_channel(d, c); LEAVE; }
    if (X.ch[c].replace) {
        X.t = entry(d)[3];
        X.s = entry(d)[4];
        entry(d)[3] = X.ch[c].first_track;
        entry(d)[4] = X.ch[c].first_sector;
        entry(d)[28] = entry(d)[29] = 0;
        DO(free_blocks(d, at + 1));
        if (X.result) LEAVE;
    }
    X.ch[c].blocks++;
    entry(d)[2] = (uint8_t)(X.ch[c].type | 0x80 | (entry(d)[2] & 0x40));
    entry(d)[30] = (uint8_t)X.ch[c].blocks;
    entry(d)[31] = (uint8_t)(X.ch[c].blocks >> 8);
    DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
    if (X.result) fail_at(d, X.result);
    DO(save_bam(d, at + 1));
    if (X.result) fail_at(d, X.result);
    free_channel(d, c);
    END;
}

/* a relative file, there already or a new one (X.record_len) */
static int open_records(drive1541 *d, int *at, int c)
{
    BEGIN;
    if (X.dir_end && (X.record_len < 1 || X.record_len > PER_BLOCK)) { fail(d, X.record_len ? 50 : 62); LEAVE; }
    if (!X.dir_end && X.record_len && X.record_len != entry(d)[23]) { fail(d, 50); LEAVE; }
    if (!new_channel(d, c, RECORDS, 0)) LEAVE;
    X.ch[c].type = REL;
    X.ch[c].block = -1;
    if (!X.dir_end) {
        X.ch[c].length = entry(d)[23];
        X.ch[c].side_track = entry(d)[21];
        X.ch[c].side_sector = entry(d)[22];
        X.ch[c].dir_sector = (uint8_t)X.dir_sector;
        X.ch[c].dir_entry = (uint8_t)X.dir_entry;
        if (!X.ch[c].length) { free_channel(d, c); fail(d, 64); LEAVE; }
        DO(load_side(d, at + 1, c, 0));
        X.k = 0;
        if (!X.result) {
            while (X.k < SIDES - 1 && X.aux[SIDE_LIST + 2 * X.k + 2]) X.k++;
            if (X.k) DO(load_side(d, at + 1, c, X.k));
        }
        if (X.result) { free_channel(d, c); LEAVE; }
        X.ch[c].blocks = (uint16_t)(PER_SIDE * X.k + (X.aux[1] < SIDE_BLOCKS ? 0 : (X.aux[1] - (SIDE_BLOCKS - 1)) / 2));
        LEAVE;
    }
    X.ch[c].length = X.record_len;
    first_block(d);
    if (X.t) {
        X.k = 0;
        empty_records(d, c);
        next_block(d);
    }
    if (!X.t) { free_channel(d, c); X.mounted = 0; fail(d, 72); LEAVE; }
    X.ch[c].side_track = (uint8_t)X.t;
    X.ch[c].side_sector = (uint8_t)X.s;
    DO(save_block(d, at + 1, c));
    if (X.result) LEAVE;
    memset(X.aux, 0, sizeof X.aux);
    empty_side(d, c, 0);
    X.aux[SIDE_LIST] = X.ch[c].side_track;
    X.aux[SIDE_LIST + 1] = X.ch[c].side_sector;
    X.aux[SIDE_BLOCKS] = X.ch[c].track;
    X.aux[SIDE_BLOCKS + 1] = X.ch[c].sector;
    X.aux[1] = SIDE_BLOCKS + 1;
    DO(disk(d, at + 1, WRITE, AUX, X.ch[c].side_track, X.ch[c].side_sector));
    X.t = X.ch[c].track;
    X.s = X.ch[c].sector;
    if (X.result) fail_at(d, X.result);
    else DO(new_entry(d, at + 1, 0, REL | 0x80));
    if (X.result) { free_channel(d, c); X.mounted = 0; LEAVE; }
    X.ch[c].blocks = 1;
    X.ch[c].dir_sector = (uint8_t)X.dir_sector;
    X.ch[c].dir_entry = (uint8_t)X.dir_entry;
    entry(d)[21] = X.ch[c].side_track;
    entry(d)[22] = X.ch[c].side_sector;
    entry(d)[23] = X.ch[c].length;
    DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
    if (X.result) fail_at(d, X.result);
    DO(save_bam(d, at + 1));
    END;
}

static int close_records(drive1541 *d, int *at, int c)
{
    BEGIN;
    DO(save_changed(d, at + 1, c));
    if (X.result) LEAVE;
    X.dir_sector = X.ch[c].dir_sector;
    X.dir_entry = X.ch[c].dir_entry;
    if (X.ch[c].grown) DO(disk(d, at + 1, READ, AUX, DIRTRACK, X.dir_sector));
    if (!X.result && X.ch[c].grown) {
        X.k = X.ch[c].blocks + (X.ch[c].blocks + PER_SIDE - 1) / PER_SIDE;
        entry(d)[30] = (uint8_t)X.k;
        entry(d)[31] = (uint8_t)(X.k >> 8);
        DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
    }
    if (!X.result) DO(save_bam(d, at + 1));
    if (X.result) fail_at(d, X.result);
    free_channel(d, c);
    END;
}

/* opens the file that find() has found for reading */
static int open_found(drive1541 *d, int *at, int c)
{
    BEGIN;
    if (!new_channel(d, c, READING, 0)) LEAVE;
    X.ch[c].type = entry(d)[2] & 7;
    X.ch[c].dir_sector = (uint8_t)X.dir_sector;
    X.ch[c].dir_entry = (uint8_t)X.dir_entry;
    X.ch[c].blocks = (uint16_t)(entry(d)[30] | entry(d)[31] << 8);
    if (c < 15) DO(load_first(d, at + 1, c, entry(d)[3], entry(d)[4]));
    else DO(load_block(d, at + 1, c, entry(d)[3], entry(d)[4]));
    END;
}

static int open_to_write(drive1541 *d, int *at, int c)
{
    BEGIN;
    X.replace = X.replace && !X.dir_end;
    if (!X.dir_end && !X.replace) { fail(d, 63); LEAVE; }
    if (V(BAM + 2) != 'A') { fail(d, 73); LEAVE; }
    if (X.replace) {
        X.free_sector = X.dir_sector;
        X.free_entry = X.dir_entry;
        if ((entry(d)[2] & 7) != X.type) { fail(d, 64); LEAVE; }
    }
    if (!new_channel(d, c, WRITING, 0)) LEAVE;
    first_block(d);
    if (!X.t) { free_channel(d, c); fail(d, 72); LEAVE; }
    if (X.replace) {
        entry(d)[28] = (uint8_t)X.t;
        entry(d)[29] = (uint8_t)X.s;
        entry(d)[2] |= 0x20;
        DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
        if (X.result) fail_at(d, X.result);
    } else DO(new_entry(d, at + 1, 0, X.type));
    if (X.result) { free_channel(d, c); X.mounted = 0; LEAVE; }
    X.ch[c].type = X.type;
    X.ch[c].replace = X.replace;
    X.ch[c].track = X.ch[c].first_track = (uint8_t)X.t;
    X.ch[c].sector = X.ch[c].first_sector = (uint8_t)X.s;
    X.ch[c].dir_sector = (uint8_t)X.dir_sector;
    X.ch[c].dir_entry = (uint8_t)X.dir_entry;
    X.ch[c].pos = 2;
    DO(save_bam(d, at + 1));
    END;
}

/* goes on at the end of a file */
static int open_to_append(drive1541 *d, int *at, int c)
{
    BEGIN;
    DO(open_found(d, at + 1, c));
    X.ch[c].blocks = 0;
    while (X.ch[c].mode && contents(d, X.ch[c].buffer)[0]) {
        DO(load_block(d, at + 1, c, contents(d, X.ch[c].buffer)[0], contents(d, X.ch[c].buffer)[1]));
        X.ch[c].blocks++;
    }
    if (!X.ch[c].mode) LEAVE;
    X.ch[c].mode = WRITING;
    X.ch[c].pos = X.ch[c].end + 1;
    if (!X.ch[c].blocks) X.ch[c].blocks = 1;    /* (one too many, as in the directories that the original writes) */
    if (X.ch[c].pos == 256) DO(block_full(d, at + 1, c));
    END;
}

/* "=P" behind the names: only files of this type */
static void type_wanted(drive1541 *d)
{
    X.type = 0;
    if (!X.equals || X.parts <= X.equals) return;
    for (int i = 1; i <= REL; i++) if (X.part_len[X.equals] && part(d, X.equals)[0] == "DSPUR"[i]) X.type = (uint8_t)i;
    X.parts = X.equals;
}

/* Other orders may come between the lines of a listing: its names and its place in
 * the directory are exchanged with those of the last order */
static void swap_listing(drive1541 *d)
{
    for (int i = 0; i <= COMMANDMAX; i++) {
        uint8_t c = V(COMMAND + i);
        V(COMMAND + i) = X.list_command[i];
        X.list_command[i] = c;
    }
    int len = X.len;
    X.len = X.list_len;
    X.list_len = len;
}

static void keep_listing(drive1541 *d)
{
    swap_listing(d);
    X.list_sector = X.dir_sector;
    X.list_entry = X.dir_entry;
}

static int open_file(drive1541 *d, int *at)
{
    BEGIN;
    DO(close_file(d, at + 1, X.c));
    if (V(COMMAND) == '#') {
        if (V(CHANGED) || !X.mounted) DO(mount(d, at + 1));     /* later it would close this channel */
        int b = X.len > 1 ? V(COMMAND + 1) - '0' : -1;
        if (b >= 0 && (b > 3 || X.used[b])) { fail(d, 70); LEAVE; }
        if (!new_channel(d, X.c, BUFFER, 1)) LEAVE;
        if (b >= 0) {
            X.used[X.ch[X.c].buffer] = 0;
            X.used[X.ch[X.c].buffer = (uint8_t)b] = 1;
        }
        X.ch[X.c].pos = X.ch[X.c].fresh = 1;    /* the first byte is the buffer's number */
        X.ch[X.c].end = 255;
        LEAVE;
    }
    DO(ready(d, at + 1));
    if (X.result) LEAVE;
    if (V(COMMAND) == '$') {
        if (X.c) {                              /* the blocks themselves */
            if (!new_channel(d, X.c, READING, 0)) LEAVE;
            DO(load_block(d, at + 1, X.c, DIRTRACK, 0));
            LEAVE;
        }
        X.len = V(COMMANDLEN);
        if (!split(d, 1) || (X.len > 1 && V(COMMAND + 1) >= '1' && V(COMMAND + 1) <= '9' && (X.len == 2 || V(COMMAND + 2) == ':'))) { fail(d, 74); LEAVE; }
        free_channel(d, X.c);
        X.ch[X.c].mode = LISTING;
        X.ch[X.c].finished = X.ch[X.c].dir_sector = 0;
        X.line_pos = X.line_end = X.listing = 0;
        dir_start(d);
        keep_listing(d);
        LEAVE;
    }
    X.replace = V(COMMAND) == '@';
    if (!split(d, 0)) { fail(d, 74); LEAVE; }
    X.mode = 0;
    X.type = 0;
    if (X.equals && X.parts > X.equals) X.parts = X.equals;     /* a type like in "$" says nothing here */
    for (int i = 1; i < X.parts; i++) {
        int o = X.part_len[i] ? part(d, i)[0] : 0;
        if (o == 'R' || o == 'W' || o == 'A' || o == 'M') X.mode = (uint8_t)o;
        if (o == 'S') X.type = SEQ;
        if (o == 'P') X.type = PRG;
        if (o == 'U') X.type = USR;
        if (o == 'L') { X.type = REL; X.record_len = i + 1 < X.parts && X.part_len[i + 1] ? part(d, i + 1)[0] : 0; break; }
    }
    if (X.c == 0) X.mode = 'R';
    if (X.c == 1) X.mode = 'W';
    if (X.c < 2 && !X.type) X.type = PRG;
    if (!X.mode) X.mode = 'R';
    X.first_program = X.c == 0 && V(COMMAND) == '*';        /* "*": the last program, or the first one */
    if (X.first_program && X.last_track) {
        X.first_program = 0;
        if (!new_channel(d, X.c, READING, 0)) LEAVE;
        X.ch[X.c].type = PRG;
        DO(load_first(d, at + 1, X.c, X.last_track, X.last_sector));
        LEAVE;
    }
    if (X.mode == 'W' && has_wildcard(d, 0)) { fail(d, 33); LEAVE; }
    DO(find(d, at + 1, 0));
    X.first_program = 0;
    if (X.result) LEAVE;
    if (X.mode == 'W') {
        if (!X.type) X.type = SEQ;
        DO(open_to_write(d, at + 1, X.c));
        if (X.c == 1 && !X.result) {
            X.last_track = X.ch[X.c].track;
            X.last_sector = X.ch[X.c].sector;
        }
        LEAVE;
    }
    if (X.dir_end && X.type != REL) { fail(d, 62); LEAVE; }
    if (!X.dir_end && X.type && (entry(d)[2] & 7) != X.type) { fail(d, 64); LEAVE; }
    if (X.type == REL || (entry(d)[2] & 7) == REL) {
        if (X.type != REL) X.record_len = 0;
        DO(open_records(d, at + 1, X.c));
        LEAVE;
    }
    if ((!(entry(d)[2] & 0x80) || in_use(d) > 1) && X.mode != 'M') { fail(d, 60); LEAVE; }
    if (X.mode == 'A') DO(open_to_append(d, at + 1, X.c));
    else {
        X.t = entry(d)[3];
        X.s = entry(d)[4];
        if (X.c == 0) {
            X.last_track = (uint8_t)X.t;
            X.last_sector = (uint8_t)X.s;
        }
        DO(open_found(d, at + 1, X.c));
    }
    END;
}

/* ---------- Reading ---------- */

static void end_line(drive1541 *d, int n)
{
    while (n < 31) X.line[n++] = ' ';
    X.line[31] = 0;
    X.line_pos = 0;
    X.line_end = 32;
}

static int wanted(const drive1541 *d, const uint8_t *e)
{
    if (!e[2] || (d->dos.type && (e[2] & 7) != d->dos.type)) return 0;
    for (int i = 0; i < d->dos.parts; i++) if (matches(e + 5, part(d, i), d->dos.part_len[i])) return 1;
    return !d->dos.parts;
}

/* One more line of the directory as a BASIC program */
static int list_line(drive1541 *d, int *at)
{
    BEGIN;
    memset(X.line, ' ', sizeof X.line);
    X.line[0] = X.line[1] = 1;
    if (X.listing == 0) {
        const uint8_t *b = &V(BAM + 0x90);
        X.listing = 1;
        X.line[0] = 1;
        X.line[1] = 4;
        X.line[2] = X.line[3] = 1;
        X.line[4] = X.line[5] = 0;
        X.line[6] = 0x12;
        X.line[7] = X.line[24] = '"';
        for (int i = 0; i < 16; i++) X.line[8 + i] = b[i] == SHSPACE ? ' ' : b[i];
        for (int i = 0; i < 5; i++) X.line[26 + i] = b[18 + i] == SHSPACE ? ' ' : b[18 + i];
        end_line(d, 31);
        LEAVE;
    }
    if (X.listing == 1) {
        swap_listing(d);
        split(d, 1);
        if (X.parts == 1 && (!X.part_len[0] || (X.part_len[0] == 1 && part(d, 0)[0] == '0'))) X.parts = 0;
        type_wanted(d);
        X.dir_sector = X.list_sector;
        X.dir_entry = X.list_entry;
        X.dir_end = 0;
        do DO(dir_next(d, at + 1)); while (!X.dir_end && !wanted(d, entry(d)));
        keep_listing(d);
        if (!X.dir_end) {
            const uint8_t *e = entry(d);
            int blocks = e[30] | e[31] << 8, p = blocks < 10 ? 7 : blocks < 100 ? 6 : 5, n = 0;
            X.line[2] = e[30];
            X.line[3] = e[31];
            X.line[p++] = '"';
            while (n < 16 && e[5 + n] != SHSPACE) X.line[p + n] = e[5 + n], n++;
            X.line[p + n] = '"';
            for (int i = n + 1; i < 16; i++) X.line[p + i] = e[5 + i] & 0x7F;
            if (!(e[2] & 0x80)) X.line[p + 17] = '*';
            memcpy(X.line + p + 18, &"DELSEQPRGUSRREL?????????"[3 * (e[2] & 7)], 3);
            if (e[2] & 0x40) X.line[p + 21] = '<';
            end_line(d, 32);
            LEAVE;
        }
        X.listing = 2;
        X.line[2] = (uint8_t)blocks_free(d);
        X.line[3] = (uint8_t)(blocks_free(d) >> 8);
        memcpy(X.line + 4, "BLOCKS FREE.", 12);
        end_line(d, 29);
        X.line[29] = X.line[30] = 0;
        LEAVE;
    }
    X.listing = 3;
    END;
}

/* The byte that channel c has to send, 0 if there is none; X.last: it is the
 * last one */
static int has_byte(drive1541 *d, int c)
{
    X.last = 0;
    if (c == 15) {
        X.byte = X.message[X.message_pos];
        X.last = X.message_pos == X.message_end - 1;
        return 1;
    }
    dos_channel *f = &X.ch[c];
    if (!f->mode || f->mode == WRITING || f->finished) return 0;
    if (f->mode == LISTING) {
        X.byte = X.line[X.line_pos];
        X.last = X.listing == 2 && X.line_pos == X.line_end - 1;
        return X.line_pos < X.line_end;
    }
    if (f->mode == RECORDS) {
        X.byte = f->loaded ? X.records[f->buffer][f->offset] : CR;
        X.last = !f->loaded || f->offset >= f->last;
        return 1;
    }
    const uint8_t *b = contents(d, f->buffer);
    X.byte = b[f->pos & 255];
    if (f->mode == BUFFER && f->fresh) X.byte = f->buffer;
    X.last = f->mode == BUFFER ? f->pos == f->end || f->pos == 255 : !b[0] && f->pos >= f->end && !f->fresh;
    return 1;
}

/* before the first byte of a line there is something to do */
static int prepare(drive1541 *d, int *at, int c)
{
    BEGIN;
    if (c < 15 && X.ch[c].mode == LISTING && X.line_pos == X.line_end && X.listing < 2) DO(list_line(d, at + 1));
    else if (c < 15 && X.ch[c].mode == RECORDS && !X.ch[c].loaded && record_exists(&X.ch[c])) DO(move_record(d, at + 1, c, 0));
    END;
}

/* the listener has it: on to the next one */
static int advance(drive1541 *d, int *at, int c)
{
    BEGIN;
    if (c == 15) {
        if (++X.message_pos == X.message_end) message(d, 0, 0, 0);
        LEAVE;
    }
    if (X.ch[c].mode == LISTING) {
        X.line_pos++;
        if (X.last) X.ch[c].finished = 1;
        LEAVE;
    }
    if (X.ch[c].mode == BUFFER) {
        X.ch[c].pos = X.last ? 1 : X.ch[c].pos + 1;
        X.ch[c].fresh = 0;
        LEAVE;
    }
    if (X.ch[c].mode == RECORDS) {
        if (!X.ch[c].loaded) { fail(d, 50); LEAVE; }    /* only the CR was sent */
        X.ch[c].offset++;
        if (!X.last) LEAVE;
        X.ch[c].record++;                       /* on to the next one */
        X.ch[c].offset = X.ch[c].loaded = 0;
        LEAVE;
    }
    if (X.last) { X.ch[c].finished = 1; LEAVE; }
    if (X.ch[c].fresh) { X.ch[c].fresh = X.ch[c].pos = 0; LEAVE; }      /* (see load_first) */
    if (++X.ch[c].pos == 256)
        DO(load_block(d, at + 1, c, contents(d, X.ch[c].buffer)[0], contents(d, X.ch[c].buffer)[1]));
    END;
}

/* ---------- Commands ---------- */

/* Numbers after the command, decimal, with anything between them */
static int numbers(drive1541 *d, int from, int *to, int max)
{
    int n = 0;
    for (int i = from; i < X.len && n < max; ) {
        int c = V(COMMAND + i);
        if (c < '0' || c > '9') { i++; continue; }
        uint8_t v = 0;
        for (; i < X.len && V(COMMAND + i) >= '0' && V(COMMAND + i) <= '9'; i++) v = (uint8_t)(v * 10 + V(COMMAND + i) - '0');
        to[n++] = v;
    }
    return n;
}

static void empty_bam(drive1541 *d)
{
    memset(&V(BAM), 0, 0x90);
    V(BAM) = DIRTRACK;
    V(BAM + 1) = 1;
    V(BAM + 2) = 'A';
    for (int t = 1; t <= LASTTRACK; t++)
        for (int s = 0; s < sectors_on(t); s++) give(d, t, s);
    X.bam_changed = 1;
}

/* N: new disk, with an ID all of it is written */
static int new_disk(drive1541 *d, int *at)
{
    BEGIN;
    if (!split_command(d)) LEAVE;
    free_channels(d);
    if (X.parts > 1) {
        V(DISKID) = X.part_len[1] ? part(d, 1)[0] : 0;
        V(DISKID + 1) = X.part_len[1] > 1 ? part(d, 1)[1] : 0;
        V(CHANGED) = 0;
        V(JOBS + BAMBUFFER) = BUMP;
        UNTIL(!(V(JOBS + BAMBUFFER) & 0x80));
        for (X.k = 1; X.k <= LASTTRACK; X.k++) {
            V(HEADERS + 2 * BAMBUFFER) = (uint8_t)X.k;
            V(JOBS + BAMBUFFER) = FORMAT;
            UNTIL(!(V(JOBS + BAMBUFFER) & 0x80));
            if (V(JOBS + BAMBUFFER) == OK) continue;
            fail(d, 21);                        /* also on a protected disk */
            X.mounted = 0;
            LEAVE;
        }
    } else {
        X.mounted = 0;
        DO(mount(d, at + 1));
        if (X.result) { fail_at(d, X.result); LEAVE; }
    }
    X.t = V(BAM + 0xA2);
    X.s = V(BAM + 0xA3);
    empty_bam(d);
    memset(&V(BAM + 0x90), 0, 0x70);
    memset(&V(BAM + 0x90), SHSPACE, 27);
    memcpy(&V(BAM + 0x90), part(d, 0), X.part_len[0] < 16 ? X.part_len[0] : 16);
    V(BAM + 0xA2) = X.parts > 1 ? V(DISKID) : (uint8_t)X.t;
    V(BAM + 0xA3) = X.parts > 1 ? V(DISKID + 1) : (uint8_t)X.s;
    V(BAM + 0xA5) = '2';
    V(BAM + 0xA6) = 'A';
    take(d, DIRTRACK, 0);
    take(d, DIRTRACK, 1);
    DO(save_bam(d, at + 1));
    if (!X.result) {
        memset(X.aux, 0, 256);
        X.aux[1] = 0xFF;
        DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, 1));
    }
    if (X.result) fail_at(d, X.result);
    X.mounted = !X.result;
    END;
}

/* V: a new BAM from the files; the ones never closed go */
static int validate(drive1541 *d, int *at)
{
    BEGIN;
    DO(mount(d, at + 1));
    if (X.result) { fail_at(d, X.result); LEAVE; }
    free_channels(d);
    empty_bam(d);
    take(d, DIRTRACK, 0);
    if (!new_channel(d, 17, READING, 0)) LEAVE;
    dir_start(d);
    for (;;) {
        DO(dir_next(d, at + 1));
        if (X.result) { X.mounted = 0; break; }
        if (X.dir_end) break;
        if (X.dir_entry == 0) take(d, DIRTRACK, X.dir_sector);
        if (!entry(d)[2]) continue;
        if (!(entry(d)[2] & 0x80)) {
            entry(d)[2] = 0;
            DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
            continue;
        }
        for (X.m = 0; X.m < 2; X.m++) {         /* the file, then the side sectors */
            X.t = entry(d)[X.m ? 21 : 3];
            X.s = entry(d)[X.m ? 22 : 4];
            for (X.k = 0; X.t && X.k < 700; X.k++) {
                DO(disk(d, at + 1, READ, X.ch[17].buffer, X.t, X.s));
                if (X.result) { fail_at(d, X.result == 66 ? 67 : X.result); X.mounted = 0; free_channel(d, 17); LEAVE; }
                take(d, X.t, X.s);
                X.t = contents(d, X.ch[17].buffer)[0];
                X.s = contents(d, X.ch[17].buffer)[1];
            }
        }
    }
    free_channel(d, 17);
    if (!X.mounted) LEAVE;
    DO(save_bam(d, at + 1));
    if (X.result) fail_at(d, X.result);
    END;
}

static int scratch(drive1541 *d, int *at)
{
    BEGIN;
    if (!split_command(d)) LEAVE;
    if (X.equals && X.parts > X.equals + 1) { fail(d, 30); LEAVE; }
    DO(ready(d, at + 1));
    if (X.result) LEAVE;
    X.count = 0;
    dir_start(d);
    type_wanted(d);
    for (;;) {
        DO(dir_next(d, at + 1));
        if (X.result) LEAVE;
        if (X.dir_end) break;
        if (!wanted(d, entry(d)) || (entry(d)[2] & 0x40) || in_use(d)) continue;
        entry(d)[2] = 0;
        X.m = entry(d)[21];
        X.r = entry(d)[22];
        X.t = entry(d)[3];
        X.s = entry(d)[4];
        DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
        if (X.result) { fail_at(d, X.result); LEAVE; }
        DO(free_blocks(d, at + 1));
        if (X.result) LEAVE;
        X.t = X.m;
        X.s = X.r;
        DO(free_blocks(d, at + 1));
        if (X.result) LEAVE;
        X.count++;
    }
    DO(save_bam(d, at + 1));
    if (X.result) fail_at(d, X.result);
    else message(d, 1, X.count, 0);
    END;
}

static int rename_file(drive1541 *d, int *at)
{
    BEGIN;
    if (!split_command(d)) LEAVE;
    if (X.equals != 1 || X.parts != 2 || has_wildcard(d, 0)) { fail(d, 30); LEAVE; }
    DO(ready(d, at + 1));
    if (X.result) LEAVE;
    DO(find(d, at + 1, 1));
    if (X.result) LEAVE;
    if (X.dir_end) { fail(d, 62); LEAVE; }
    DO(find(d, at + 1, 0));
    if (X.result) LEAVE;
    if (!X.dir_end) { fail(d, 63); LEAVE; }
    DO(find(d, at + 1, 1));
    if (X.result) LEAVE;
    memset(entry(d) + 5, SHSPACE, 16);
    memcpy(entry(d) + 5, part(d, 0), X.part_len[0] < 16 ? X.part_len[0] : 16);
    DO(disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector));
    if (X.result) fail_at(d, X.result);
    END;
}

/* C: copies one file, or joins several */
static int copy(drive1541 *d, int *at)
{
    BEGIN;
    if (!split_command(d)) LEAVE;
    if (X.equals != 1 || has_wildcard(d, 0)) { fail(d, 30); LEAVE; }
    DO(ready(d, at + 1));
    if (X.result) LEAVE;
    for (X.r = 1; X.r < X.parts; X.r++) {       /* are they all there? */
        DO(find(d, at + 1, X.r));
        if (X.result) LEAVE;
        if (X.dir_end) { fail(d, 62); LEAVE; }
        if ((entry(d)[2] & 7) == REL) { fail(d, 64); LEAVE; }
        if (X.r == 1) X.type = entry(d)[2] & 7;
    }
    DO(find(d, at + 1, 0));
    if (X.result) LEAVE;
    X.replace = 0;
    DO(open_to_write(d, at + 1, 16));
    if (!X.ch[16].mode) LEAVE;
    for (X.r = 1; X.r < X.parts; X.r++) {
        DO(find(d, at + 1, X.r));
        if (X.result || X.dir_end) break;
        DO(open_found(d, at + 1, 17));
        while (X.ch[17].mode && !X.ch[17].finished) {
            has_byte(d, 17);
            DO(write_byte(d, at + 1, 16, X.byte));
            if (X.result) LEAVE;
            has_byte(d, 17);
            DO(advance(d, at + 1, 17));
        }
        free_channel(d, 17);
    }
    DO(close_file(d, at + 1, 16));
    END;
}

/* the channel of a block command: number n[0] must be a "#" one */
static int buffer_channel(drive1541 *d, int c)
{
    if (c < 15 && X.ch[c].mode == BUFFER) return 1;
    fail(d, 70);
    return 0;
}

static int no_block(drive1541 *d)
{
    if (X.t >= 1 && X.t <= LASTTRACK && X.s < sectors_on(X.t)) return 0;
    message(d, 66, X.t, X.s);
    return 1;
}

static int block_command(drive1541 *d, int *at)
{
    int n[4] = { 0 }, count, colon = find_colon(d);
    int what = V(COMMAND) == 'U' ? (V(COMMAND + 1) & 1 ? '1' : '2') : X.len > 2 ? V(COMMAND + 2) : 0;
    count = numbers(d, colon >= 0 ? colon + 1 : 3, n, 4);
    BEGIN;
    if (V(COMMAND) == 'B' && X.len > 2)
        for (int i = 0; i + 1 < X.len; i++) if (V(COMMAND + i) == '-') { what = V(COMMAND + i + 1); break; }
    X.m = what;
    if (!strchr("12RWPAF", what) || !what) { fail(d, 31); LEAVE; }
    if (what == 'A' || what == 'F') {
        if (count < 3) { fail(d, 30); LEAVE; }
        X.t = n[1];
        X.s = n[2];
        DO(ready(d, at + 1));
        if (X.result) LEAVE;
        if (no_block(d)) LEAVE;
        if (X.m == 'F' || is_free(d, X.t, X.s)) {
            if (X.m == 'F') give(d, X.t, X.s); else take(d, X.t, X.s);
            DO(save_bam(d, at + 1));
            if (X.result) fail_at(d, X.result);
            LEAVE;
        }
        for (; X.t <= LASTTRACK; X.t++, X.s = 0) {      /* taken: tell where the next one is */
            int s = X.t == DIRTRACK ? -1 : free_from(d, X.t, X.s);
            if (s >= 0) { message(d, 65, X.t, s); LEAVE; }
        }
        message(d, 65, 0, 0);
        LEAVE;
    }
    if (!count) { fail(d, 30); LEAVE; }
    if (!buffer_channel(d, n[0])) LEAVE;
    if (what == 'P') {
        X.ch[n[0]].fresh = 0;
        X.ch[n[0]].pos = (uint16_t)n[1];
        LEAVE;
    }
    if (count < 4) { fail(d, 30); LEAVE; }
    X.c = n[0];
    X.t = n[2];
    X.s = n[3];
    if (n[1]) { fail(d, 74); LEAVE; }
    if (no_block(d)) LEAVE;
    DO(ready(d, at + 1));
    if (X.result || !buffer_channel(d, X.c)) LEAVE;     /* another disk closes the channels */
    if (X.m == 'W') contents(d, X.ch[X.c].buffer)[0] = (uint8_t)(X.ch[X.c].pos - 1);
    DO(disk(d, at + 1, X.m == '1' || X.m == 'R' ? READ : WRITE, X.ch[X.c].buffer, X.t, X.s));
    if (X.result) { fail_at(d, X.result); LEAVE; }
    X.ch[X.c].fresh = 0;
    X.ch[X.c].track = (uint8_t)X.t;
    X.ch[X.c].sector = (uint8_t)X.s;
    if (X.m == '1') {
        X.ch[X.c].pos = 0;
        X.ch[X.c].end = 255;
    }
    if (X.m == 'R') {
        X.ch[X.c].pos = 1;
        X.ch[X.c].end = contents(d, X.ch[X.c].buffer)[0];
    }
    if (X.m == 'W') X.ch[X.c].pos = 1;
    END;
}

/* lets the CPU run a program in the drive's RAM; it comes back with RTS */
#define RUN_AT(address) do { *at = __LINE__; run_program(d, address); return JUMP; case __LINE__:; } while (0)
static void run_program(drive1541 *d, int address);
static void restart(drive1541 *d);

static int memory_command(drive1541 *d, int *at)
{
    int a = V(COMMAND + 3) | V(COMMAND + 4) << 8, n = V(COMMAND + 5);
    BEGIN;
    if (V(COMMAND + 1) != '-') { fail(d, 31); LEAVE; }
    switch (V(COMMAND + 2)) {
    case 'R':
        if (X.len < 6) n = 1;
        for (int i = 0; i < n; i++) X.message[i] = rd(d, (a + i) & 0xFFFF);
        X.message[n] = CR;
        X.message_pos = 0;
        X.message_end = n + 1;
        LEAVE;
    case 'W':
        for (int i = 0; i < n; i++) wr(d, (a + i) & 0xFFFF, V(COMMAND + 6 + i));
        LEAVE;
    case 'E':
        break;
    default:
        fail(d, 31);
        LEAVE;
    }
    RUN_AT(a);
    END;
}

static int user_command(drive1541 *d, int *at)
{
    int what = V(COMMAND + 1) & 15;
    BEGIN;
    if (X.len < 2 || V(COMMAND + 1) == '0') LEAVE;
    if (what == 1 || what == 2) {
        DO(block_command(d, at + 1));
        LEAVE;
    }
    if (what == 9) {
        if (X.len > 2 && (V(COMMAND + 2) == '+' || V(COMMAND + 2) == '-')) { V(FASTBUS) = V(COMMAND + 2) == '-'; LEAVE; }
        free_channels(d);
        message(d, 73, 0, 0);
        X.mounted = 0;
        LEAVE;
    }
    if (what == 10) { restart(d); return JUMP; }
    if (what < 3 || what > 8) { fail(d, 31); LEAVE; }
    RUN_AT(0x0500 + 3 * (what - 3));
    END;
}

static int command(drive1541 *d, int *at)
{
    BEGIN;
    if (V(COMMAND) == 'I') {
        for (X.k = 0; X.k < X.len && (V(COMMAND + X.k) < '0' || V(COMMAND + X.k) > '9'); X.k++) ;
        if (X.k < X.len && V(COMMAND + X.k) != '0') { message(d, 74, 0, 0); LEAVE; }
        X.mounted = 0;
        DO(mount(d, at + 1));
        if (X.result) fail_at(d, X.result);
    } else if (V(COMMAND) == 'V') DO(validate(d, at + 1));
    else if (V(COMMAND) == 'N') DO(new_disk(d, at + 1));
    else if (V(COMMAND) == 'S') DO(scratch(d, at + 1));
    else if (V(COMMAND) == 'R') DO(rename_file(d, at + 1));
    else if (V(COMMAND) == 'C') DO(copy(d, at + 1));
    else if (V(COMMAND) == 'B') DO(block_command(d, at + 1));
    else if (V(COMMAND) == 'M') DO(memory_command(d, at + 1));
    else if (V(COMMAND) == 'U') DO(user_command(d, at + 1));
    else if (V(COMMAND) == 'P') DO(position(d, at + 1));
    else fail(d, 31);
    END;
}

/* ---------- Serial bus ---------- */

static int bus(drive1541 *d) { return rd(d, VIA1 + PRB); }

/* the controller must not come in between the bits */
static void interrupts(drive1541 *d, int on)
{
    if (on) d->cpu.p &= (uint8_t)~CPU_FLAG_I;
    else d->cpu.p |= CPU_FLAG_I;
}

static int called(drive1541 *d) { return X.attention || (bus(d) & ATN_IN); }
static int clk_low(drive1541 *d) { return bus(d) & CLK_IN; }
static int data_low(drive1541 *d) { return bus(d) & DATA_IN; }
static void pull(drive1541 *d, int lines) { wr(d, VIA1 + PRB, d->via1.orb | lines); }
static void let_go(drive1541 *d, int lines) { wr(d, VIA1 + PRB, d->via1.orb & ~lines); }

/* ATN has changed: whatever we did is over */
static int interrupted(drive1541 *d) { return (!(bus(d) & ATN_IN)) == X.under_atn || (!X.under_atn && X.attention); }

#define BUS(cond) do { UNTIL((cond) || interrupted(d)); if (interrupted(d)) { X.aborted = 1; LEAVE; } } while (0)

static int receive(drive1541 *d, int *at)
{
    BEGIN;
    X.aborted = X.eoi = 0;
    BUS(!clk_low(d));
    PAUSE(X.under_atn ? 60 : 40);
    interrupts(d, 0);
    let_go(d, DATA_OUT);
    SINCE = d->cycles;
    BUS(clk_low(d) || d->cycles - SINCE > 256);
    if (!clk_low(d)) {                          /* no answer: the last byte comes */
        X.eoi = 1;
        pull(d, DATA_OUT);
        PAUSE(120);                             /* the VIC may stop the C64 for a while, it has to see this */
        let_go(d, DATA_OUT);
        BUS(clk_low(d));
    }
    for (X.bit = 0; X.bit < 8; X.bit++) {
        BUS(!clk_low(d));
        X.byte = (uint8_t)(X.byte >> 1 | (data_low(d) ? 0 : 0x80));
        BUS(clk_low(d));
    }
    PAUSE(60);
    pull(d, DATA_OUT);
    END;
}

static int send(drive1541 *d, int *at)
{
    BEGIN;
    X.aborted = 0;
    interrupts(d, 0);
    let_go(d, CLK_OUT);
    BUS(!data_low(d));
    if (X.last) {
        BUS(data_low(d));
        BUS(!data_low(d));
        PAUSE(30);
    } else PAUSE(88);
    pull(d, CLK_OUT);
    PAUSE(28);
    for (X.bit = 0; X.bit < 8; X.bit++) {
        PAUSE(70);
        if (!(X.byte >> X.bit & 1)) pull(d, DATA_OUT);
        PAUSE(23);
        let_go(d, CLK_OUT);
        PAUSE(74);
        pull(d, CLK_OUT);
        PAUSE(18);
        let_go(d, DATA_OUT);
        if (interrupted(d)) { X.aborted = 1; LEAVE; }
    }
    BUS(data_low(d));
    END;
}

static int listen(drive1541 *d, int *at)
{
    BEGIN;
    if (X.opening || X.sa == 15) X.len = 0;
    else if (X.ch[X.sa].mode != WRITING && X.ch[X.sa].mode != BUFFER && X.ch[X.sa].mode != RECORDS) LEAVE;
    for (;;) {
        DO(receive(d, at + 1));
        interrupts(d, 1);
        if (X.aborted) break;
        if (X.opening || X.sa == 15) {
            if (X.len <= COMMANDMAX) V(COMMAND + X.len) = X.byte;
            if (X.len < 255) X.len++;
        } else if (X.ch[X.sa].mode == BUFFER) {
            contents(d, X.ch[X.sa].buffer)[X.ch[X.sa].pos & 255] = X.byte;
            X.ch[X.sa].pos = (X.ch[X.sa].pos + 1) & 255;
            X.ch[X.sa].fresh = 0;
        } else {
            if (X.ch[X.sa].mode == RECORDS) DO(write_record_byte(d, at + 1, X.sa, X.byte));
            else DO(write_byte(d, at + 1, X.sa, X.byte));
            if (X.result) LEAVE;
        }
    }
    if (!X.opening && X.sa < 15 && X.ch[X.sa].mode == RECORDS) DO(end_record(d, at + 1, X.sa));
    if ((X.opening || X.sa == 15) && X.len) X.pending = X.sa + 1;
    END;
}

static int talk(drive1541 *d, int *at)
{
    BEGIN;
    UNTIL(!clk_low(d) || interrupted(d));
    PAUSE(60);
    pull(d, CLK_OUT);
    let_go(d, DATA_OUT);
    interrupts(d, 1);
    PAUSE(75);
    for (;;) {
        DO(prepare(d, at + 1, X.sa));
        if (interrupted(d) || !has_byte(d, X.sa)) LEAVE;
        PAUSE(50);
        DO(send(d, at + 1));
        interrupts(d, 1);
        if (X.aborted) LEAVE;
        PAUSE(200);
        has_byte(d, X.sa);
        DO(advance(d, at + 1, X.sa));
        PAUSE(80);
    }
    END;
}

/* The name for OPEN or the command that has come over the bus */
static int run_pending(drive1541 *d, int *at)
{
    BEGIN;
    X.c = X.pending - 1;
    X.pending = 0;
    head_port(d, 0, LED);
    if (X.len > 1 && X.len <= COMMANDMAX && V(COMMAND) != 'P' && V(COMMAND) != 'M' && V(COMMAND + X.len - 1) == CR) X.len--;
    V(COMMANDLEN) = (uint8_t)X.len;
    message(d, 0, 0, 0);
    if (X.len > COMMANDMAX) fail(d, 32);
    else if (X.c < 15) DO(open_file(d, at + 1));
    else DO(command(d, at + 1));
    END;
}

/* ATN is low: commands for the devices */
static int attention(drive1541 *d, int *at)
{
    BEGIN;
    X.listening = X.talking = X.opening = 0;
    X.under_atn = 1;
    let_go(d, CLK_OUT);
    pull(d, DATA_OUT | ATN_ACK);
    PAUSE(100);                                 /* the interrupt comes first, and CLK gets low */
    X.attention = V(ATNFLAG) = 0;
    rd(d, VIA1 + 1);                            /* its interrupt may still wait, after a job */
    for (;;) {
        DO(receive(d, at + 1));
        if (X.aborted) break;
        /* not before talk(), and not at the end: the lines have to be free quickly then */
        if (X.byte != 0x3F && X.byte != 0x5F && (!X.talking || X.byte < 0x60)) interrupts(d, 1);
        if (X.attention) {                      /* ATN was free for a moment, during a job */
            X.attention = V(ATNFLAG) = 0;
            X.listening = X.talking = X.opening = 0;
            if (X.pending) {                    /* the order before comes first, the C64 waits meanwhile */
                X.kept = X.byte;
                interrupts(d, 1);
                DO(run_pending(d, at + 1));
                X.byte = X.kept;
            }
        }
        if (X.byte == 0x3F) X.listening = 0;
        else if (X.byte == 0x5F) X.talking = 0;
        else if (X.byte == V(LISTENER)) X.listening = 1;
        else if (X.byte == V(TALKER)) X.talking = 1;
        else if (X.byte < 0x60) {               /* somebody else */
            X.listening = X.talking = 0;
            PAUSE(100);                         /* the C64 has to see that the byte has arrived */
            let_go(d, DATA_OUT);
            UNTIL(interrupted(d));
            break;
        } else if (X.listening || X.talking) {
            X.sa = X.byte & 15;
            X.opening = X.byte >= 0xF0;
            if (X.byte >= 0xE0 && X.byte < 0xF0) {
                X.listening = 0;
                if (X.sa == 15) {
                    for (X.c = 0; X.c < 15; X.c++) DO(close_file(d, at + 1, X.c));
                } else DO(close_file(d, at + 1, X.sa));
            }
        }
    }
    X.under_atn = 0;
    if (X.listening || X.talking) {
        let_go(d, ATN_ACK);
        if (!called(d)) {
            if (X.listening) DO(listen(d, at + 1));
            else DO(talk(d, at + 1));
        }
    }
    let_go(d, ATN_ACK | DATA_OUT | CLK_OUT);    /* GEOS waits for this for 330 cycles only */
    interrupts(d, 1);
    END;
}

/* ---------- Main loop ---------- */

static int any_open(const drive1541 *d)
{
    for (int c = 0; c < 15; c++) if (d->dos.ch[c].mode) return 1;
    return 0;
}

static int main_loop(drive1541 *d, int *at)
{
    BEGIN;
    d->cpu.s = 0x45;
    d->cpu.p &= (uint8_t)~(CPU_FLAG_I | CPU_FLAG_D);
    X.running = 0;
    for (;;) {
        UNTIL(called(d) || X.pending || X.failed || ((d->via2.orb & LED) != 0) != any_open(d));
        if (called(d)) {
            DO(attention(d, at + 1));
        } else if (X.pending) {
            DO(run_pending(d, at + 1));
        } else if (X.failed) {                  /* the light flashes */
            head_port(d, 0, LED);
            SINCE = d->cycles;
            UNTIL(called(d) || d->cycles - SINCE > 250000);
            if (!called(d)) head_port(d, LED, 0);
            SINCE = d->cycles;
            UNTIL(called(d) || d->cycles - SINCE > 250000);
        } else head_port(d, LED, any_open(d) ? LED : 0);
    }
    END;
}

static int reset(drive1541 *d, int *at)
{
    BEGIN;
    d->cpu.s = 0x45;
    d->cpu.p |= CPU_FLAG_I;
    memset(d->ram, 0, sizeof d->ram);
    memset(&X, 0, sizeof X);
    PAUSE(1000000);
    V(LISTENER) = 0x28;
    V(TALKER) = 0x48;
    V(DATAMARK) = 7;
    V(INTERLEAVE) = 10;
    V(RETRIES) = 5;
    V(CHANGED) = 1;
    wr(d, VIA1 + DDRB, DATA_OUT | CLK_OUT | ATN_ACK);
    wr(d, VIA1 + PCR, 0x01);
    wr(d, VIA1 + IER, 0x82);
    wr(d, VIA2 + PRB, 0);
    wr(d, VIA2 + DDRB, DENSITY | LED | MOTOR | 3);
    wr(d, VIA2 + DDRA, 0);
    wr(d, VIA2 + PCR, 0xEE);
    wr(d, VIA2 + ACR, 0x41);
    wr(d, VIA2 + T1LL, TICK & 255);
    wr(d, VIA2 + T1CH, TICK >> 8);
    wr(d, VIA2 + IER, 0xC0);
    X.sensor = rd(d, VIA2 + PRB) & PROTECT;
    message(d, 73, 0, 0);
    END;
}

/* ---------- Entry points ---------- */

/* ---------- Functions for programs in the drive's RAM ----------
 *
 * Fast loaders and copy programs call some functions of the original ROM: what
 * they do and where they are is documented in many books. Those that belong to the
 * controller wait in level 2 of X.at: they can be called in a job or by a program. */

enum {
    FOUND = 0x16, THISJOB = 0x45, MARK = 0x38, DATASUM = 0x3A, GCRPAGE = 0x2F, POINTER = 0x30, WANTED = 0x32, GCRPLACE = 0x34, NEXTPAGE = 0x4E, NEXTPLACE = 0x4F,
    BYTES = 0x52, JOBNUMBER = 0xF9, LASTJOB = 0x025B, OVERFLOW = 0x01BA
};

static void set_a(drive1541 *d, int v)
{
    d->cpu.a = (uint8_t)v;
    d->cpu.p = (uint8_t)((d->cpu.p & 0x7D) | (v & 0x80) | (v & 0xFF ? 0 : 2));
}

static int job_failed(drive1541 *d, int error)
{
    memset(FIRST(2), 0, sizeof X.saved);
    d->cpu.a = (uint8_t)error;
    d->cpu.pc = AT_JOBEND;
    return JUMP;
}

/* back to waiting for commands, with a message */
static int give_up(drive1541 *d, int code, int with_place)
{
    if (with_place) fail_at(d, code); else fail(d, code);
    d->cpu.pc = AT_MAIN;
    return JUMP;
}

/* the next SYNC: the CPU then reads the bytes behind it with BVC, CLV, LDA $1C01 */
static int call_sync(drive1541 *d, int *at)
{
    BEGIN;
    DO(sync_mark(d, at + 1));
    d->cpu.y = 0;
    if (X.error != OK) return job_failed(d, X.error);
    END;
}

/* the header with the track and sector that WANTED points to */
static int call_header(drive1541 *d, int *at)
{
    BEGIN;
    X.want_sector = rd(d, (V(WANTED) | V(WANTED + 1) << 8) + 1);
    DO(find_header(d, at + 1));
    if (X.error == OK && (X.header[3] != rd(d, V(WANTED) | V(WANTED + 1) << 8) || X.header[5] != V(DISKID) || X.header[4] != V(DISKID + 1)))
        X.error = NOHEADER;
    d->cpu.y = 8;
    if (X.error != OK) return job_failed(d, X.error);
    END;
}

static int call_data(drive1541 *d, int *at)
{
    BEGIN;
    DO(call_header(d, at + 1));
    DO(call_sync(d, at + 1));
    END;
}

/* five GCR bytes at POINTER to four in BYTES, and back */
static void call_decode(drive1541 *d)
{
    uint8_t g[5];
    for (int i = 0; i < 5; i++) {
        g[i] = rd(d, (V(POINTER) | V(POINTER + 1) << 8) + V(GCRPLACE));
        if (++V(GCRPLACE)) continue;
        V(POINTER + 1) = V(NEXTPAGE);
        V(GCRPLACE) = V(NEXTPLACE);
    }
    gcr_decode5(g, &V(BYTES));
    d->cpu.y = V(GCRPLACE);
}

static void call_encode(drive1541 *d)
{
    uint8_t g[5];
    gcr_encode4(&V(BYTES), g);
    for (int i = 0; i < 5; i++) {
        wr(d, (V(POINTER) | V(POINTER + 1) << 8) + V(GCRPLACE), g[i]);
        if (++V(GCRPLACE) == 0) V(POINTER + 1) = V(GCRPAGE);
    }
    d->cpu.y = V(GCRPLACE);
}

/* the same with a whole block: its GCR bytes are in a buffer and in 69 bytes below $0200 */
static void call_decode_block(drive1541 *d)
{
    uint8_t g[325], plain[260];
    int page = V(POINTER + 1) << 8;
    for (int i = 0; i < 325; i++) g[i] = rd(d, i < 256 ? page + i : OVERFLOW + i - 256);
    for (int i = 0; i < 65; i++) gcr_decode5(g + 5 * i, plain + 4 * i);
    V(MARK) = plain[0];
    for (int i = 0; i < 256; i++) wr(d, page + i, plain[1 + i]);
    V(DATASUM) = plain[257];
    V(POINTER) = 0;
}

static void call_encode_block(drive1541 *d)
{
    uint8_t g[5], plain[260] = { V(DATAMARK) };
    int page = V(POINTER + 1) << 8;
    for (int i = 0; i < 256; i++) plain[1 + i] = rd(d, page + i);
    plain[257] = V(DATASUM);
    for (int i = 0; i < 65; i++) {
        gcr_encode4(plain + 4 * i, g);
        for (int k = 0; k < 5; k++) wr(d, 5 * i + k < 69 ? OVERFLOW + 1 + 5 * i + k : page + 5 * i + k - 69, g[k]);
    }
    V(POINTER) = 0;
}

/* The rest of a job, for programs that have moved the head themselves: they set
 * STACK, WANTED and POINTER, and get the result in the job of JOBBUFFER */
static int call_rest(drive1541 *d, int *at)
{
    BEGIN;
    if (d->cpu.a & 0xF0) return job_failed(d, NODRIVE);     /* (nobody writes or verifies like this) */
    DO(call_header(d, at + 1));
    DO(read_gcr(d, at + 1, X.gcr, 325));
    if (X.error != OK) return job_failed(d, X.error);
    {
        uint8_t plain[260], sum = 0;
        for (int i = 0; i < 65; i++) gcr_decode5(X.gcr + 5 * i, plain + 4 * i);
        for (int i = 0; i < 256; i++) {
            sum ^= plain[1 + i];
            wr(d, (V(POINTER + 1) << 8) + i, plain[1 + i]);
        }
        V(MARK) = plain[0];
        V(DATASUM) = sum;
        X.error = plain[0] != V(DATAMARK) ? NODATA : sum != plain[257] ? BADDATA : OK;
    }
    PAUSE(DECODING);
    return job_failed(d, X.error);
    END;
}

/* the same from where the head looks for a header; for SEEK this is all */
static int call_seek(drive1541 *d, int *at)
{
    BEGIN;
    X.want_sector = -1;
    DO(find_header(d, at + 1));
    if (X.error != OK) return job_failed(d, X.error);
    V(FOUND) = X.header[5];                     /* disk ID, track, sector, checksum */
    V(FOUND + 1) = X.header[4];
    V(FOUND + 2) = X.header[3];
    V(FOUND + 3) = X.header[2];
    V(FOUND + 4) = X.header[1];
    if (V(THISJOB) == (SEEK & 0x70)) {
        V(DISKID) = V(FOUND);
        V(DISKID + 1) = V(FOUND + 1);
        return job_failed(d, OK);
    }
    if (V(DISKID) != V(FOUND) || V(DISKID + 1) != V(FOUND + 1)) return job_failed(d, OTHERID);
    d->cpu.a = V(THISJOB);
    DO(call_rest(d, at + 1));
    END;
}

/* a job for buffer JOBNUMBER, place in HEADERS */
static int call_job(drive1541 *d, int *at, int job)
{
    BEGIN;
    DO(disk(d, at + 1, job, V(JOBNUMBER), V(HEADERS + 2 * V(JOBNUMBER)), V(HEADERS + 2 * V(JOBNUMBER) + 1)));
    if (X.result) return give_up(d, X.result, 1);
    set_a(d, OK);
    END;
}

/* waits for job X, tries it again if it has failed */
static int call_wait(drive1541 *d, int *at)
{
    BEGIN;
    UNTIL(!(V(JOBS + (d->cpu.x & 7)) & 0x80));
    if (V(JOBS + (d->cpu.x & 7)) != OK) {
        V(JOBNUMBER) = d->cpu.x & 7;
        DO(call_job(d, at + 1, V(LASTJOB + V(JOBNUMBER)) & 0xF0));
    }
    set_a(d, OK);
    END;
}

static int call_initialize(drive1541 *d, int *at)
{
    BEGIN;
    X.mounted = 0;
    DO(mount(d, at + 1));
    if (X.result) return give_up(d, X.result, 1);
    END;
}

enum {
    F_NONE, F_RESET, F_MAIN, F_IRQ, F_BACK, F_JOBEND,
    F_LED, F_END, F_COMMANDERROR, F_INITIALIZE, F_READ, F_WRITE, F_WAIT, F_JOBERROR, F_ERROR, F_DATA1, F_DATA0, F_CLK1, F_CLK0, F_BUS,
    F_SECTORS, F_DATA, F_HEADER, F_SYNC, F_SUM, F_ENCODE, F_ENCODEBLOCK, F_DECODE, F_DECODEBLOCK, F_MOTORON, F_MOTOROFF, F_READMODE,
    F_SEEK, F_REST
};

static const struct { uint16_t address; uint8_t function; } calls[] = {
    { 0xC100, F_LED }, { 0xC118, F_LED }, { 0xC194, F_END }, { 0xC1C8, F_COMMANDERROR }, { 0xD042, F_INITIALIZE }, { 0xD586, F_READ },
    { 0xD58A, F_WRITE }, { 0xD599, F_WAIT }, { 0xE60A, F_JOBERROR }, { 0xE645, F_ERROR }, { 0xE99C, F_DATA1 }, { 0xE9A5, F_DATA0 },
    { 0xE9AE, F_CLK0 }, { 0xE9B7, F_CLK1 }, { 0xE9C0, F_BUS }, { 0xEBFF, F_MAIN }, { 0xF24B, F_SECTORS }, { 0xF50A, F_DATA },
    { 0xF510, F_HEADER }, { 0xF556, F_SYNC }, { 0xF5E9, F_SUM }, { 0xF6D0, F_ENCODE }, { 0xF78F, F_ENCODEBLOCK }, { 0xF7E6, F_DECODE },
    { 0xF8E0, F_DECODEBLOCK }, { 0xF97E, F_MOTORON }, { 0xF98F, F_MOTOROFF }, { 0xFE00, F_READMODE },
    { 0xF3B1, F_SEEK }, { 0xF4CA, F_REST }
};


static const char SIGN[] = "MC64 DOS FOR THE 1541, MIT LICENSE";

void dos_make_rom(uint8_t rom[16384])
{
    static const uint8_t restore[] = { 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40 };    /* Y, X, A, RTI */
    static const uint8_t save[] = { 0x48, 0x8A, 0x48, 0x98, 0x48 };
#define PUT(a, ...) do { const uint8_t b_[] = { __VA_ARGS__ }; memcpy(rom + (a) - 0xC000, b_, sizeof b_); } while (0)
    memset(rom, 0x60, 16384);
    memcpy(rom, SIGN, sizeof SIGN);
    PUT(AT_RESET - 1, 0xEA, DOS_OPCODE, F_RESET);
    PUT(AT_RESET + 2, 0x4C, AT_MAIN & 255, AT_MAIN >> 8);
    PUT(AT_MAIN - 1, 0xEA, DOS_OPCODE, F_MAIN);
    memcpy(rom + AT_IRQ - 0xC000, save, sizeof save);
    PUT(AT_IRQ + 5, 0xEA, DOS_OPCODE, F_IRQ);
    memcpy(rom + AT_IRQ + 8 - 0xC000, restore, sizeof restore);
    PUT(AT_BACK - 1, 0xEA, DOS_OPCODE, F_BACK);
    PUT(AT_JOBEND - 1, 0xEA, DOS_OPCODE, F_JOBEND);
    PUT(0xE5C4, '1', '5', '4', '1' | 0x80);     /* programs look here which drive it is */
    for (size_t i = 0; i < sizeof calls / sizeof *calls; i++) PUT(calls[i].address - 1, 0xEA, DOS_OPCODE, calls[i].function);
    PUT(0xFFFA, AT_MAIN & 255, AT_MAIN >> 8, AT_RESET & 255, AT_RESET >> 8, AT_IRQ & 255, AT_IRQ >> 8);
#undef PUT
}

int dos_is_own(const uint8_t *rom) { return !memcmp(rom, SIGN, sizeof SIGN); }

static void restart(drive1541 *d)
{
    memset(FIRST(0), 0, sizeof X.saved);
    d->cpu.pc = AT_RESET;
}

static void run_program(drive1541 *d, int address)
{
    memcpy(X.saved, FIRST(0), sizeof X.saved);
    memset(FIRST(0), 0, sizeof X.saved);
    memset(FIRST(2), 0, sizeof X.saved);
    X.running = 1;
    X.ahead_job = 0;
    V(0x100 + d->cpu.s--) = (AT_BACK - 1) >> 8;
    V(0x100 + d->cpu.s--) = (AT_BACK - 1) & 255;
    d->cpu.pc = (uint16_t)address;
}

/* Lines above that come or go change it. If only their meaning changes, count STATE up. */
uint32_t dos_state_id(void)
{
    enum { STATE = 2 };
    return (uint32_t)(__LINE__ * 65599u + sizeof(dos_state) * 251u + offsetof(dos_state, ch) + STATE * 7919u);
}

/* Snapshots are files: 0 if a number in this one would lead to a place outside of the drive */
int dos_state_ok(const dos_state *s)
{
#define IN(x, from, to) ((x) >= (from) && (x) <= (to))
    int ok = IN(s->i, 0, (int)sizeof s->gcr) && IN(s->job, -1, AHEAD) && s->bit <= 8 && s->sa < 16 && s->pending <= 16
          && IN(s->t, 0, 255) && IN(s->s, -1, 255) && IN(s->t2, 0, 255) && IN(s->s2, -1, 255) && IN(s->k, 0, 70000) && IN(s->r, -1, 255)
          && IN(s->c, 0, 17) && IN(s->dir_entry, -1, 8) && IN(s->free_entry, 0, 7) && IN(s->list_entry, -1, 8) && IN(s->list_len, 0, 42)
          && IN(s->parts, 0, 6) && IN(s->equals, 0, 5) && IN(s->message_pos, 0, 259) && IN(s->message_end, 0, 259)
          && IN(s->line_pos, 0, 40) && IN(s->line_end, 0, 40);
    for (int c = 0; c < 18; c++) {
        const dos_channel *f = &s->ch[c];
        ok = ok && f->buffer < 4 && f->pos <= 256 && f->end <= 256 && f->dir_entry < 8 && IN(f->block, -1, SIDES * PER_SIDE - 1)
          && f->record <= 65535 && (f->length || f->mode != RECORDS);
    }
#undef IN
    return ok;
}

static int call(drive1541 *d, int function)
{
    switch (function) {
    case F_RESET: return reset(d, FIRST(0));
    case F_MAIN: return main_loop(d, FIRST(0));
    case F_IRQ: return interrupt(d, FIRST(1));
    case F_BACK:                                /* the program in the RAM is through */
        memcpy(FIRST(0), X.saved, sizeof X.saved);
        V(STEPS) = 0;                           /* programs that move the head use it, too */
        d->cpu.pc = AT_MAIN;
        return JUMP;
    case F_JOBEND:                              /* so is a job: back to who has set STACK */
        V(JOBS + (V(JOBBUFFER) & 7)) = d->cpu.a;
        d->cpu.s = V(STACK);
        byte_line(d, 0);
        break;
    case F_LED: head_port(d, 0, LED); break;
    case F_END: message(d, 0, 0, 0); break;
    case F_COMMANDERROR: return give_up(d, (d->cpu.a >> 4) * 10 + (d->cpu.a & 15), 0);     /* $31 = error 31 */
    case F_ERROR: return give_up(d, (d->cpu.a >> 4) * 10 + (d->cpu.a & 15), 1);
    case F_JOBERROR:
        V(TRACK) = V(HEADERS + 2 * (d->cpu.x & 7));
        V(SECTOR) = V(HEADERS + 2 * (d->cpu.x & 7) + 1);
        return give_up(d, 18 + (d->cpu.a & 15), 1);
    case F_INITIALIZE: return call_initialize(d, FIRST(0));
    case F_READ: return call_job(d, FIRST(0), READ);
    case F_WRITE: return call_job(d, FIRST(0), WRITE);
    case F_WAIT: return call_wait(d, FIRST(0));
    case F_DATA1: let_go(d, DATA_OUT); break;
    case F_DATA0: pull(d, DATA_OUT); break;
    case F_CLK1: let_go(d, CLK_OUT); break;
    case F_CLK0: pull(d, CLK_OUT); break;
    case F_BUS: set_a(d, bus(d)); break;
    case F_SECTORS: d->cpu.x = (uint8_t)gcr_zone(d->cpu.a); set_a(d, sectors_on(d->cpu.a)); break;
    case F_DATA: return call_data(d, FIRST(2));
    case F_HEADER: return call_header(d, FIRST(2));
    case F_SYNC: return call_sync(d, FIRST(2));
    case F_SUM: {
        int sum = 0;
        for (int i = 0; i < 256; i++) sum ^= rd(d, (V(POINTER) | V(POINTER + 1) << 8) + i);
        d->cpu.y = 0;
        set_a(d, sum);
        break;
    }
    case F_ENCODE: call_encode(d); break;
    case F_DECODE: call_decode(d); break;
    case F_ENCODEBLOCK: call_encode_block(d); break;
    case F_DECODEBLOCK: call_decode_block(d); break;
    case F_MOTORON: head_port(d, 0, MOTOR); V(STATUS) = 0xA0; V(TIMER) = 60; break;
    case F_MOTOROFF: V(TIMER) = 0xFF; break;     /* after a while */
    case F_SEEK: return call_seek(d, FIRST(2));
    case F_REST: return call_rest(d, FIRST(2));
    case F_READMODE: wr(d, VIA2 + PCR, d->via2.pcr | 0xE0); wr(d, VIA2 + DDRA, 0); break;
    }
    return NEXT;
}

void dos_run(drive1541 *d)
{
    cpu6510 *c = &d->cpu;
    for (int n = 0; n < 8 && !c->int_pending; n++) {
        uint16_t pc = c->pc;
        if (pc < 0xC000 || d->rom[pc & 0x3FFF] != DOS_OPCODE) return;
        int r = call(d, d->rom[(pc + 1) & 0x3FFF]);
        if (r == NEXT) c->pc = (uint16_t)(pc + 2);
        else if (r == WAIT) { c->pc = (uint16_t)(pc - 1); return; }
    }
}
