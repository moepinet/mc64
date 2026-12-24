/*
 * test_drive.c – 1541 hardware without the DOS ROM: small 6502 programs in
 * a test ROM read and write the disk through VIA 2 (SYNC, byte ready on SO,
 * latched port A), the head steps, and the serial bus connects C64 and drive.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "c64.h"
#include "c64host.h"
#include "d64.h"
#include "drive1541.h"
#include "gcr.h"

static int errors;

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) errors++;
}

/* test ROM: code at $C000, reset vector to $C000 */
static void load_program(drive1541 *d, const uint8_t *code, size_t len)
{
    static uint8_t rom[16384];
    memset(rom, 0xEA, sizeof rom);
    memcpy(rom, code, len);
    rom[0x3FFC] = 0x00; rom[0x3FFD] = 0xC0;
    drive1541_load_rom(d, rom, sizeof rom);
    drive1541_reset(d);
}

static void write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fwrite(data, 1, len, f);
    fclose(f);
}

static void run(drive1541 *d, long cycles)
{
    while (cycles-- > 0) drive1541_tick(d);
}

/* bit sequence of pat (n bytes) somewhere on half track h, any bit offset */
static int find_bits(const gcr_disk *g, int h, const uint8_t *pat, int n)
{
    long bits = (long)g->len[h] * 8;
    for (long start = 0; start < bits; start++) {
        int k;
        for (k = 0; k < n * 8; k++) {
            long i = (start + k) % bits;
            int b = (g->data[h][i >> 3] >> (7 - (i & 7))) & 1;
            if (b != ((pat[k >> 3] >> (7 - (k & 7))) & 1)) break;
        }
        if (k == n * 8) return 1;
    }
    return 0;
}

/* read the 10 bytes after the first SYNC into $0300 */
static const uint8_t prog_read[] = {
    0x78,                               /* SEI */
    0xA9, 0xEE, 0x8D, 0x0C, 0x1C,       /* PCR: CA2 (SOE) high, CB2 high = read */
    0xA9, 0x01, 0x8D, 0x0B, 0x1C,       /* ACR: latch port A on byte ready */
    0xA9, 0x6E, 0x8D, 0x00, 0x1C,       /* motor, LED, zone 3, phase 2 (track 18) */
    0xA9, 0x6F, 0x8D, 0x02, 0x1C,       /* DDRB */
    0xA9, 0x00, 0x8D, 0x03, 0x1C,       /* port A input */
    0x2C, 0x00, 0x1C, 0x30, 0xFB,       /* wait for SYNC */
    0x2C, 0x00, 0x1C, 0x10, 0xFB,       /* wait for its end */
    0xB8, 0xA2, 0x00,                   /* CLV, LDX #0 */
    0x50, 0xFE, 0xB8,                   /* BVC *, CLV */
    0xAD, 0x01, 0x1C, 0x9D, 0x00, 0x03, /* LDA $1C01, STA $0300,X */
    0xE8, 0xE0, 0x0A, 0xD0, 0xF2,       /* INX, CPX #10, BNE */
    0x4C, 0x35, 0xC0                    /* JMP * */
};

/* write $55 and eight bytes from $C100 in write mode */
static const uint8_t prog_write[] = {
    0x78,
    0xA9, 0xEE, 0x8D, 0x0C, 0x1C,       /* read mode, SOE */
    0xA9, 0x6E, 0x8D, 0x00, 0x1C,       /* motor on, phase 2 */
    0xA9, 0x6F, 0x8D, 0x02, 0x1C,
    0xA9, 0xFF, 0x8D, 0x03, 0x1C,       /* port A output */
    0xA9, 0x55, 0x8D, 0x01, 0x1C,       /* first byte */
    0xA9, 0xCE, 0x8D, 0x0C, 0x1C,       /* CB2 low: write */
    0xB8, 0xA2, 0x00,                   /* CLV, LDX #0 */
    0xBD, 0x00, 0xC1,                   /* LDA $C100,X */
    0x50, 0xFE, 0xB8,                   /* BVC *, CLV */
    0x8D, 0x01, 0x1C,                   /* STA $1C01 */
    0xE8, 0xE0, 0x08, 0xD0, 0xF2,       /* INX, CPX #8, BNE */
    0x50, 0xFE, 0xB8, 0x50, 0xFE, 0xB8, /* two more byte times */
    0xA9, 0xEE, 0x8D, 0x0C, 0x1C,       /* back to read mode */
    0x4C, 0x3B, 0xC0                    /* JMP * */
};

/* ---------- with the real DOS ROM (only if roms/ has it) ---------- */

static char screen[25 * 41 + 1];

static void host_run(c64host *h, double seconds)
{
    static float tmp[1024];
    int n = (int)(seconds * C64_SAMPLE_RATE);
    while (n > 0) {
        int k = n < 1024 ? n : 1024;
        c64host_render(h, tmp, k);
        n -= k;
    }
}

/* BASIC waits for input: READY. on the line above the cursor */
static int basic_waiting(c64host *h)
{
    static const uint8_t ready[] = { 0x12, 0x05, 0x01, 0x04, 0x19, 0x2E };
    int row = c64host_ram(h, 0xD6);
    if (row < 1 || row > 24) return 0;
    for (int i = 0; i < 6; i++)
        if (c64host_ram(h, (uint16_t)(0x0400 + (row - 1) * 40 + i)) != ready[i]) return 0;
    return 1;
}

/* type the text, then run until BASIC waits again (at most max seconds) */
static const char *type_wait(c64host *h, const char *text, double max)
{
    c64host_paste(h, text);
    host_run(h, strlen(text) * 0.07 + 0.5);
    for (double t = 0; t < max && !basic_waiting(h); t += 0.25) host_run(h, 0.25);
    c64host_screen_text(h, screen, sizeof screen);
    return screen;
}

/* what the machine has done n s from now */
static uint32_t ram_after(c64host *h, double n)
{
    static uint8_t ram[65536];
    host_run(h, n);
    for (int i = 0; i < 65536; i++) ram[i] = c64host_ram(h, (uint16_t)i);
    return c64_crc32(ram, sizeof ram);
}

enum { ORIGINAL, BUILTIN, OWN_DOS };

static void real_dos(int which)
{
    static const char *const names[] = { "original ROMs", "built-in ROMs", "original ROMs with our DOS" };
    c64host *h = c64host_create();
    char err[256];
    printf("%s:\n", names[which]);
    if ((which == BUILTIN ? c64host_use_roms(h, C64HOST_ROMS_BUILTIN) : c64host_load_roms(h, "roms", err, sizeof err)) != 0 ||
        (which == ORIGINAL && c64host_load_drive_rom(h, "roms") != 0)) {
        printf("(no C64 or 1541 ROMs in roms/: skipped)\n");
        c64host_destroy(h);
        return;
    }
    check(c64host_set_true_drive(h, 1) == 0 && c64host_own_dos(h) == (which != ORIGINAL), "real DOS: drive on");
    host_run(h, 3.0);
    c64host_new_disk(h, "echt");
    const char *sc = type_wait(h, "new\r10 print \"echt\"\rsave \"prog\",8\r", 60);
    check(strstr(sc, "SAVING PROG") != NULL, "real DOS: SAVE \"PROG\",8");
    size_t len = 0;
    uint8_t *img = c64host_take_dirty_disk(h, &len);
    d64 back = { 0 };
    d64_entry e;
    int found = img && d64_open(&back, img, len) == 0 && d64_find(&back, (const uint8_t *)"PROG", 4, &e) == 0;
    size_t flen = 0;
    uint8_t *file = found ? d64_read_file(&back, &e, &flen) : NULL;
    check(file && flen > 10 && file[0] == 0x01 && file[1] == 0x08 && memmem(file, flen, "ECHT", 4),
          "real DOS: written GCR decoded back, file in the image");
    free(file);
    free(img);
    d64_free(&back);
    sc = type_wait(h, "new\rload \"prog\",8\r", 60);
    sc = type_wait(h, "list\r", 5);
    const char *ls = strstr(sc, "LIST");
    check(ls && strstr(ls, "10 PRINT \"ECHT\"") != NULL, "real DOS: LOAD reads it back");
    /* snapshots in the middle of a LOAD: it goes on as if nothing had happened */
    int same = 0;
    c64host_paste(h, "load \"prog\",8\r");
    host_run(h, 1.4);
    for (int i = 0; i < 12; i++) {
        host_run(h, 0.237);
        size_t slen = 0;
        uint8_t *snap = c64host_snapshot_save(h, &slen);
        uint32_t a = ram_after(h, 0.5);
        c64host_snapshot_load(h, snap, slen);
        same += a == ram_after(h, 0.5);
        c64host_snapshot_load(h, snap, slen);
        free(snap);
    }
    check(same == 12, "real DOS: snapshots during LOAD go on exactly");
    type_wait(h, "\r", 60);
    sc = type_wait(h, "verify \"prog\",8\r", 60);
    const char *vf = strstr(sc, "VERIFYING");
    check(vf && strstr(vf, "\nOK"), "real DOS: VERIFY OK");
    /* an interrupt routine calls a function (JSR $FFCC, JMP $EA31) while LOAD waits */
    type_wait(h, "poke49152,32:poke49153,204:poke49154,255:poke49155,76:poke49156,49:poke49157,234\r", 5);
    type_wait(h, "poke56333,127:poke788,0:poke789,192:poke56333,129\r", 5);
    sc = type_wait(h, "load \"prog\",8\r", 60);
    const char *ld = strstr(sc, "LOADING");
    check(ld && strstr(ld, "READY.") && !strstr(ld, "ERROR"), "real DOS: CLRCHN from an interrupt during LOAD");
    type_wait(h, "poke56333,127:poke788,49:poke789,234:poke56333,129\r", 5);
    /* The original ROMs have a race here: the drive answers TALK with a CLK pulse of
     * 67 cycles, and the C64 looks every 27 cycles. If the VIC stops it for 43 cycles
     * in this moment, it misses the pulse and waits forever. So not at any time. */
    host_run(h, 0.1);
    sc = type_wait(h, "load \"missing\",8\r", 60);
    check(strstr(sc, "?FILE NOT FOUND") != NULL, "real DOS: missing file");
    sc = type_wait(h, "new\r10 open15,8,15:input#15,a,b$:printa;b$:close15\rrun\r", 20);
    check(strstr(sc, "\n 62 FILE NOT FOUND") != NULL, "real DOS: error channel 62,FILE NOT FOUND");
    c64host_destroy(h);
}

/* ---------- the fast drive hands over to the real one ---------- */

static c64host *host_with(int which, const d64 *disk)
{
    c64host *h = c64host_create();
    char err[256];
    if ((which == BUILTIN ? c64host_use_roms(h, C64HOST_ROMS_BUILTIN) : c64host_load_roms(h, "roms", err, sizeof err)) != 0 ||
        (which == ORIGINAL && c64host_load_drive_rom(h, "roms") != 0)) {
        c64host_destroy(h);
        return NULL;
    }
    c64host_insert_disk(h, disk->data, disk->size, 0);
    host_run(h, 3.0);
    return h;
}

/* what is in the files, one after the other */
static uint32_t files_crc(c64host *h)
{
    size_t len = 0;
    uint8_t *img = c64host_take_dirty_disk(h, &len);
    static const char *const names[] = { "DATA", "COPY", "NEW", "RELATIVE", "OTHER" };
    uint32_t crc = 0;
    d64 d = { 0 };
    if (img && d64_open(&d, img, len) == 0)
        for (int i = 0; i < 5; i++) {
            d64_entry e;
            size_t n = 0;
            if (d64_find(&d, (const uint8_t *)names[i], (int)strlen(names[i]), &e) != 0) continue;
            uint8_t *f = d64_read_file(&d, &e, &n);
            if (f) crc = crc * 31 + c64_crc32(f, n) + e.type;
            free(f);
        }
    d64_free(&d);
    free(img);
    return crc;
}

/* The same programs with the real drive from the start and with the fast one, which
 * has to hand over: same screen, same files. */
static void take_over(int which)
{
    static const struct { const char *what, *text, *want; } programs[] = {
        { "a file is written while another one is read",
          "10 open2,8,2,\"data,s,r\":fori=1to300:get#2,a$:s=s+asc(a$+chr$(0)):next\r"
          "20 open3,8,3,\"copy,s,w\":fori=1to200:get#2,a$:print#3,a$;\r"
          "25 s=s+asc(a$+chr$(0)):next:close3:get#2,a$:printasc(a$+chr$(0));s\r"
          "30 close2:open15,8,15:input#15,a,b$:printa;b$:close15\rrun\r", "\n 0 OK" },
        { "a program in the drive's memory",
          "10 a$=\"m-w\"+chr$(0)+chr$(3)+chr$(6)+chr$(169)+chr$(77)+chr$(141)\r"
          "15 open15,8,15:print#15,a$+chr$(0)+chr$(4)+chr$(96)\r"
          "20 print#15,\"m-e\"chr$(0)chr$(3):print#15,\"m-r\"chr$(0)chr$(4)\r"
          "30 get#15,a$:printasc(a$+chr$(0)):close15\rrun\r", "\n 77" },
        { "blocks",
          "10 open15,8,15:open2,8,2,\"#\":print#15,\"u1 2 0 18 0\":print#15,\"b-p 2 144\"\r"
          "20 fori=1to8:get#2,a$:printa$;:next:close2:close15\rrun\r", "\nTAKEOVER" },
        { "a relative file",
          "10 open2,8,2,\"relative,l,\"+chr$(20):print#2,\"first\":print#2,\"second\":close2\r"
          "20 open2,8,2,\"relative\":input#2,a$,b$:printa$;b$:close2\rrun\r", "\nFIRST" },
        { "rename and scratch",
          "10 open15,8,15,\"r:other=copy\":input#15,a,b$:printa;b$\r"
          "20 print#15,\"s:rel*\":input#15,a,b$,c:printa;b$;c:close15\rrun\r", "\n 1 FILES SCRATCHED 1" },
    };
    d64 disk = { 0 };
    uint8_t data[700];
    for (int i = 0; i < 700; i++) data[i] = (uint8_t)(i * 7 + (i >> 8));
    d64_format(&disk, "TAKEOVER", "TO");
    d64_save(&disk, (const uint8_t *)"DATA", 4, data, sizeof data);
    d64_sector(&disk, 18, 1)[2] = 0x80 | D64_SEQ;
    c64host *real = host_with(which, &disk), *h = host_with(which, &disk);
    if (!real || !h) {
        printf("(no C64 or 1541 ROMs in roms/: skipped)\n");
        return;
    }
    c64host_set_true_drive(real, 1);
    char want[sizeof screen];
    for (size_t i = 0; i < sizeof programs / sizeof programs[0]; i++) {
        c64host_reset(real);
        c64host_reset(h);
        host_run(real, 3.0);
        host_run(h, 3.0);
        int fast = !c64host_true_drive(h) && c64host_true_drive(real);
        memcpy(want, type_wait(real, programs[i].text, 90), sizeof want);
        const char *got = type_wait(h, programs[i].text, 90);
        int ok = fast && c64host_true_drive(h) && !strcmp(want, got) && strstr(got, programs[i].want) && files_crc(h) == files_crc(real);
        check(ok, programs[i].what);
        if (!ok) printf("fast before %d, real now %d, expected:\n%s\ngot:\n%s\n", fast, c64host_true_drive(h), want, got);
    }
    c64host_destroy(real);

    /* what the fast drive has saved is there, too */
    c64host_reset(h);
    host_run(h, 3.0);
    type_wait(h, "new\r10 rem\rsave\"new\",8\rnew\r", 20);
    int fast = !c64host_true_drive(h);
    const char *sc = type_wait(h, "10 open2,8,2,\"new,p,r\":get#2,a$:open3,8,3,\"#\":get#2,b$\r"
                                  "20 printasc(a$);asc(b$):close3:close2\rrun\r", 60);
    check(fast && c64host_true_drive(h) && strstr(sc, "\n 1  8"), "after SAVE with the fast drive");

    /* memory orders alone stay with the fast one; a snapshot between M-W and M-E */
    c64host_reset(h);
    host_run(h, 3.0);
    sc = type_wait(h, "new\r10 a$=\"m-w\"+chr$(0)+chr$(3)+chr$(6)+chr$(169)+chr$(78)+chr$(141)\r"
                      "15 open15,8,15:print#15,a$+chr$(0)+chr$(4)+chr$(96)\r"
                      "20 print#15,\"m-r\"chr$(1)chr$(3)chr$(3)\r"
                      "30 get#15,a$,b$,c$:printasc(a$);asc(b$);len(c$):close15\rrun\r", 20);
    check(!c64host_true_drive(h) && strstr(sc, "\n 78  141  0"), "M-W and M-R do not need it");
    size_t len = 0;
    uint8_t *snap = c64host_snapshot_save(h, &len);
    c64host_reset(h);
    host_run(h, 1.0);
    check(c64host_snapshot_check(h, snap, len, NULL) == 0 && c64host_snapshot_load(h, snap, len) == 0, "snapshot after M-W");
    sc = type_wait(h, "new\r10 open15,8,15:print#15,\"m-e\"chr$(0)chr$(3):print#15,\"m-r\"chr$(0)chr$(4)\r"
                      "20 get#15,a$:printasc(a$+chr$(0)):close15\rrun\r", 60);
    check(c64host_true_drive(h) && strstr(sc, "\n 78"), "M-E goes on after it");
    free(snap);

    /* another disk */
    c64host_reset(h);
    host_run(h, 3.0);
    c64host_new_disk(h, "second");
    host_run(h, 0.5);
    sc = type_wait(h, "new\r10 open15,8,15:open2,8,2,\"#\":print#15,\"u1 2 0 18 0\":print#15,\"b-p 2 144\"\r"
                      "20 fori=1to6:get#2,a$:printa$;:next:close2:close15\rrun\r", 60);
    check(strstr(sc, "\nSECOND") != NULL, "after another disk was inserted");
    c64host_reset(h);
    check(!c64host_true_drive(h), "a restart brings the fast drive back");
    c64host_set_true_drive(h, 1);
    c64host_reset(h);
    check(c64host_true_drive(h), "but not if the real one was chosen");
    c64host_destroy(h);
    d64_free(&disk);
}

int main(int argc, char **argv)
{
    if (argc > 1) {                             /* only one of the parts with a DOS */
        real_dos(atoi(argv[1]));
        take_over(atoi(argv[1]));
        return errors != 0;
    }
    d64 img = { 0 };
    d64_format(&img, "DRIVE TEST", "DT");
    drive1541 *d = calloc(1, sizeof *d);
    drive1541_init(d);

    /* reading: SYNC, byte ready on SO, latched port A */
    drive1541_insert(d, &img);
    load_program(d, prog_read, sizeof prog_read);
    run(d, 20000);
    check(memcmp(d->ram + 0x300, d->disk->data[34] + 5, 10) == 0,
          "read: 10 bytes after SYNC = header GCR of track 18");
    uint8_t hdr[8];
    gcr_decode5(d->ram + 0x300, hdr);
    gcr_decode5(d->ram + 0x305, hdr + 4);
    check(hdr[0] == 0x08 && hdr[3] == 18 && hdr[4] == 'T' && hdr[5] == 'D', "read: header mark, track 18, ID DT");
    check(drive1541_motor(d) && drive1541_led(d), "motor and LED on");

    /* bit cell timing: track 18 lies in zone 2, 3.5 us per bit, 7142 bytes */
    via_write(&d->via2, 0, 0x4E);       /* density zone 2 */
    run(d, 20);
    uint32_t p0 = d->bitpos;
    run(d, 7142L * 8 * 14 / 4);
    check(d->disk->len[34] == 7142 && d->bitpos == p0, "zone 2: 7142 bytes per revolution (199976 cycles)");
    via_write(&d->via2, 0, 0x6E);

    /* head: each phase holds it at half tracks h % 4 == phase */
    via_write(&d->via2, 0, 0x6F);       /* phase 3 */
    run(d, 2);
    via_write(&d->via2, 0, 0x6C);       /* phase 0 */
    run(d, 2);
    check(d->halftrack == 36, "stepper: two phases up = track 19");
    via_write(&d->via2, 0, 0x6F);
    run(d, 2);
    via_write(&d->via2, 0, 0x6E);
    run(d, 2);
    via_write(&d->via2, 0, 0x6D);
    run(d, 2);
    check(d->halftrack == 33, "stepper: three phases down = half track 17.5");
    via_write(&d->via2, 0, 0x6F);       /* opposite phase: does not move */
    run(d, 2);
    check(d->halftrack == 33, "stepper: opposite phase holds the head");
    via_write(&d->via2, 0, 0x6E);
    run(d, 2);

    /* writing: bytes from port A go onto the track */
    static const uint8_t data[8] = { 0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF };
    static uint8_t prog[0x110];
    memcpy(prog, prog_write, sizeof prog_write);
    memcpy(prog + 0x100, data, sizeof data);
    load_program(d, prog, sizeof prog);
    run(d, 3000);
    uint8_t want[9] = { 0x55 };
    memcpy(want + 1, data, 8);
    check(d->halftrack == 34 && find_bits(d->disk, 34, want, 9), "write: $55 01 23 .. EF on track 18");
    check(d->disk->dirty[34] && !d->writing, "write: track marked, back in read mode");

    /* C64 and drive on the serial bus */
    c64 *m = calloc(1, sizeof *m);
    c64_init(m);
    drive1541 *e = calloc(1, sizeof *e);
    drive1541_init(e);
    static const uint8_t loop[] = { 0x4C, 0x00, 0xC0 };
    load_program(e, loop, sizeof loop);
    c64_attach_drive(m, e);
    c64_poke(m, 0xDD02, 0x3F);
    c64_poke(m, 0xDD00, 0x03);
    via_write(&e->via1, 2, 0x1A);
    via_write(&e->via1, 0, 0x00);
    via_write(&e->via1, 12, 0x01);      /* CA1: ATN, rising edge */
    c64_run(m, 4);
    check((c64_peek(m, 0xDD00) & 0xC0) == 0xC0, "bus idle: CLK and DATA high");
    via_write(&e->via1, 0, 0x02);
    c64_run(m, 4);
    check((c64_peek(m, 0xDD00) & 0xC0) == 0x40, "drive pulls DATA (PB1): C64 reads DATA low");
    via_write(&e->via1, 0, 0x08);
    c64_run(m, 4);
    check((c64_peek(m, 0xDD00) & 0xC0) == 0x80, "drive pulls CLK (PB3): C64 reads CLK low");
    via_write(&e->via1, 0, 0x00);
    c64_poke(m, 0xDD00, 0x03 | 0x08);   /* C64: ATN */
    c64_run(m, 4);
    check((via_peek(&e->via1, 0) & 0x80) && (e->via1.ifr & VIA_IFR_CA1), "ATN: drive sees PB7 and the CA1 edge");
    check((c64_peek(m, 0xDD00) & 0x80) == 0, "ATN: hardware pulls DATA before the CPU acts");
    via_write(&e->via1, 0, 0x10);       /* acknowledge */
    c64_run(m, 4);
    check((c64_peek(m, 0xDD00) & 0x80) == 0x80, "ATNA set: DATA released");
    c64_poke(m, 0xDD00, 0x03 | 0x10);   /* C64: CLK, no ATN */
    c64_run(m, 4);
    check((via_peek(&e->via1, 0) & 0x84) == 0x04 && (c64_peek(m, 0xDD00) & 0x80) == 0,
          "C64 pulls CLK: drive PB2; ATNA without ATN pulls DATA");
    uint64_t c0 = e->cycles;
    c64_run(m, C64_PAL_HZ);
    check(e->cycles - c0 == DRIVE1541_HZ, "clock: 1000000 drive cycles per 985248 C64 cycles");

    /* drive state in snapshots: same continuation after save and load */
    uint8_t *st = malloc(drive1541_state_size(0));
    drive1541_save_state(d, st);
    run(d, 5000);
    uint16_t pc1 = d->cpu.pc;
    uint32_t pos1 = d->bitpos;
    drive1541_load_state(d, st);
    run(d, 5000);
    check(d->cpu.pc == pc1 && d->bitpos == pos1 && d->cpu.read != NULL,
          "drive state: saved, loaded, runs on the same way");
    free(st);

    /* host: ROM found by content, switch, snapshot with the drive block */
    static uint8_t rom[16384];
    memset(rom, 0xEA, sizeof rom);
    memcpy(rom, loop, sizeof loop);
    memcpy(rom + 0x2000, "CBM DOS V2.6 1541", 17);
    rom[0x3FFC] = 0x00; rom[0x3FFD] = 0xC0;
    write_file("build/test1541/mydos.bin", rom, sizeof rom);
    c64host *h = c64host_create();
    check(c64host_use_roms(h, C64HOST_ROMS_BUILTIN) == 0 && c64host_set_true_drive(h, 1) == 0 && c64host_true_drive(h) &&
          c64host_own_dos(h), "host: real 1541 with our DOS");
    c64host_render(h, NULL, 4410);
    size_t olen = 0;
    uint8_t *osnap = c64host_snapshot_save(h, &olen);
    check(osnap && olen == c64_snapshot_size() + 12 + drive1541_state_size(1), "snapshot carries the state of our DOS");
    check(c64host_load_drive_rom(h, "build/test1541") == 0, "host: 1541 ROM found by its content");
    check(c64host_own_dos(h), "the built-in ROMs stay with our DOS");
    c64_load_builtin_roms(m);                   /* the same ROMs as files */
    write_file("build/test1541/basic.rom", m->basic, sizeof m->basic);
    write_file("build/test1541/kernal.rom", m->kernal, sizeof m->kernal);
    write_file("build/test1541/chargen.rom", m->chargen, sizeof m->chargen);
    char err[256] = "";
    check(c64host_load_roms(h, "build/test1541", err, sizeof err) == 0 && !c64host_own_dos(h), "ROM files: with the drive's one");
    c64host_render(h, NULL, 4410);
    size_t slen = 0;
    uint8_t *snap = c64host_snapshot_save(h, &slen);
    check(snap && slen == c64_snapshot_size() + 12 + drive1541_state_size(0), "snapshot carries the drive state");
    c64host_set_true_drive(h, 0);
    check(c64host_snapshot_check(h, snap, slen, NULL) == 0, "snapshot check: drive block understood");
    check(c64host_snapshot_load(h, snap, slen) == 0 && c64host_true_drive(h), "loading it turns the real 1541 on");
    check(c64host_snapshot_check(h, osnap, olen, NULL) == 0 && c64host_snapshot_load(h, osnap, olen) == 0 && c64host_own_dos(h),
          "a snapshot of our DOS switches to it");
    check(c64host_snapshot_load(h, snap, slen) == 0 && !c64host_own_dos(h), "and one of the ROM back");
    c64host_reset(h);
    check(!c64host_own_dos(h) && c64host_use_roms(h, C64HOST_ROMS_BUILTIN) == 0 && c64host_own_dos(h), "built-in ROMs: our DOS again");
    c64host *g = c64host_create();
    check((c64host_snapshot_check(g, snap, slen, NULL) & C64SNAP_NEEDS_1541) != 0,
          "without the ROM: warning NEEDS_1541");
    check(c64host_snapshot_load(g, snap, slen) == 0 && !c64host_true_drive(g), "and it loads with the fast drive");
    c64host_use_roms(g, C64HOST_ROMS_BUILTIN);
    check(c64host_snapshot_check(g, osnap, olen, NULL) == 0 && c64host_snapshot_load(g, osnap, olen) == 0 && c64host_true_drive(g),
          "one of our DOS needs no ROM");
    free(snap);
    free(osnap);
    c64host_destroy(g);
    c64host_destroy(h);

    real_dos(ORIGINAL);
    real_dos(BUILTIN);
    real_dos(OWN_DOS);
    for (int which = ORIGINAL; which <= OWN_DOS; which++) {
        printf("the real 1541 takes over, %s:\n", which == ORIGINAL ? "original ROMs" : which == BUILTIN ? "built-in ROMs" : "original ROMs with our DOS");
        take_over(which);
    }

    drive1541_eject(d);
    free(d);
    free(e);
    free(m);
    d64_free(&img);
    printf("1541: %d failed\n", errors);
    return errors != 0;
}
