/*
 * drive1541.c – Commodore 1541 (see drive1541.h).
 */
#include "drive1541.h"

#include <dirent.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { IRQ_VIA1 = 1, IRQ_VIA2 = 2 };

/* ---------- Memory ---------- */

static uint8_t mem_read(void *ctx, uint16_t a)
{
    drive1541 *d = ctx;
    if (a & 0x8000) return d->rom[a & 0x3FFF];
    if (!(a & 0x1000)) return d->ram[a & 0x07FF];
    if ((a & 0x1800) == 0x1800)
        return (a & 0x0400) ? via_read(&d->via2, (uint8_t)(a & 15)) : via_read(&d->via1, (uint8_t)(a & 15));
    return (uint8_t)(a >> 8);                   /* nothing there */
}

static void mem_write(void *ctx, uint16_t a, uint8_t v)
{
    drive1541 *d = ctx;
    if (a & 0x8000) return;
    if (!(a & 0x1000)) d->ram[a & 0x07FF] = v;
    else if ((a & 0x1800) == 0x1800) {
        if (a & 0x0400) via_write(&d->via2, (uint8_t)(a & 15), v);
        else via_write(&d->via1, (uint8_t)(a & 15), v);
    }
}

/* ---------- Serial bus ---------- */

/* VIA 1 port B: PB1 DATA OUT, PB3 CLK OUT, PB4 ATN acknowledge (outputs,
 * through inverters: 1 pulls the line; an input pin floats high and pulls
 * too). PB0 DATA IN, PB2 CLK IN, PB7 ATN IN read 1 while the line is low.
 * PB5/PB6: device number jumpers, both closed = device 8. */
static int atna(const drive1541 *d)
{
    return (via_pb_out(&d->via1) >> 4) & 1;
}

int drive1541_clk_out(const drive1541 *d)
{
    return (via_pb_out(&d->via1) >> 3) & 1;
}

int drive1541_data_out(const drive1541 *d)
{
    return ((via_pb_out(&d->via1) >> 1) & 1) | (d->c64_atn ^ atna(d));
}

static uint8_t via1_port(void *ctx, int port, uint8_t out)
{
    drive1541 *d = ctx;
    (void)out;
    if (port == 0) return 0xFF;
    int data_low = d->c64_data || drive1541_data_out(d);
    int clk_low = d->c64_clk || drive1541_clk_out(d);
    uint8_t ext = 0x1A;                         /* outputs released, PB5/PB6 = 0 */
    if (data_low) ext |= 0x01;
    if (clk_low) ext |= 0x04;
    if (d->c64_atn) ext |= 0x80;
    return ext;
}

/* ---------- Mechanics ---------- */

int drive1541_motor(const drive1541 *d)
{
    return (via_pb_out(&d->via2) >> 2) & 1;
}

int drive1541_led(const drive1541 *d)
{
    return (via_pb_out(&d->via2) >> 3) & 1;
}

static int track_of(const drive1541 *d)
{
    return d->halftrack / 2 + 1;
}

static uint32_t track_bits(const drive1541 *d)
{
    if (d->disk && d->disk->len[d->halftrack]) return (uint32_t)d->disk->len[d->halftrack] * 8;
    return (uint32_t)gcr_track_bytes(track_of(d)) * 8;
}

/* VIA 2 port A: the shift register (in read mode); port B: PB4 write
 * protect sensor (0 = covered), PB7 SYNC (0 = SYNC). */
static uint8_t via2_port(void *ctx, int port, uint8_t out)
{
    drive1541 *d = ctx;
    (void)out;
    if (port == 0) return d->writing ? 0xFF : d->shift;
    uint8_t ext = 0x6F;
    if (!d->wps_timer && !(d->disk && d->write_protect)) ext |= 0x10;
    if (!d->sync) ext |= 0x80;
    return ext;
}

/* Each coil phase holds the head at the half tracks h with h % 4 == phase
 * (full tracks at phases 0 and 2): the next phase moves it by one half
 * track, the opposite one does not move it, the end stop at track 1 holds
 * it. While the pins are inputs (after reset) the coils are off. */
static void step_head(drive1541 *d)
{
    if ((d->via2.ddrb & 3) != 3) return;
    uint8_t ph = via_pb_out(&d->via2) & 3;
    d->phase = ph;
    int diff = (ph - (d->halftrack & 3)) & 3;
    int h = d->halftrack + (diff == 1 ? 1 : diff == 3 ? -1 : 0);
    if (h == d->halftrack || h < 0 || h >= GCR_HALFTRACKS) return;
    uint32_t old = track_bits(d);
    d->halftrack = (uint8_t)h;
    uint32_t now = track_bits(d);
    d->bitpos = (uint32_t)((uint64_t)d->bitpos * now / old) % now;   /* same angle */
}

static void byte_ready(drive1541 *d)
{
    if (via_ca2_out(&d->via2)) cpu_set_overflow(&d->cpu);   /* SOE */
    via_ca1(&d->via2, 0);
    d->ca1_low = 1;
}

static void bit_cell(drive1541 *d)
{
    gcr_disk *g = d->disk;
    int h = d->halftrack;
    uint32_t n = track_bits(d);
    uint32_t i = d->bitpos;
    uint8_t *byte = g && g->len[h] ? &g->data[h][i >> 3] : NULL;
    uint8_t mask = (uint8_t)(0x80 >> (i & 7));
    int writing = !via_cb2_out(&d->via2);       /* CB2 low: write */
    if (writing != d->writing) {
        d->writing = (uint8_t)writing;
        d->bitcount = 0;
        d->sync = 0;
        d->last_bits = 0;
        if (writing) d->shift = via_pa_out(&d->via2);
    }
    if (!writing) {
        int bit = byte && (*byte & mask);
        d->last_bits = (uint16_t)(((d->last_bits << 1) | bit) & 0x3FF);
        d->shift = (uint8_t)(d->shift << 1 | bit);
        if (d->last_bits == 0x3FF) {
            d->sync = 1;
            d->bitcount = 0;
        } else {
            if (d->sync) {
                d->sync = 0;
                d->bitcount = 0;
            }
            if (++d->bitcount == 8) {
                d->bitcount = 0;
                byte_ready(d);
            }
        }
    } else {                                    /* write */
        int bit = d->shift >> 7;
        d->shift = (uint8_t)(d->shift << 1);
        if (g && !d->write_protect && !(h & 1)) {
            if (!g->len[h]) {                   /* track never formatted */
                g->len[h] = (uint16_t)gcr_track_bytes(track_of(d));
                memset(g->data[h], 0, GCR_TRACK_MAX);
                n = track_bits(d);
                i %= n;
            }
            byte = &g->data[h][i >> 3];
            mask = (uint8_t)(0x80 >> (i & 7));
            if (bit) *byte |= mask;
            else *byte &= (uint8_t)~mask;
            g->dirty[h] = 1;
        }
        if (++d->bitcount == 8) {               /* next byte from port A */
            d->bitcount = 0;
            d->shift = via_pa_out(&d->via2);
            byte_ready(d);
        }
    }
    d->bitpos = (i + 1) % n;
}

/* ---------- Drive ---------- */

void drive1541_init(drive1541 *d)
{
    memset(d, 0, sizeof *d);
    via_init(&d->via1, via1_port, d);
    via_init(&d->via2, via2_port, d);
    d->halftrack = 34;                          /* track 18 */
    cpu_init(&d->cpu, mem_read, mem_write, d);
}

void drive1541_reset(drive1541 *d)
{
    via_reset(&d->via1);
    via_reset(&d->via2);
    d->sync = 0;
    d->bitcount = 0;
    d->ca1_low = 0;
    memset(&d->dos, 0, sizeof d->dos);
    cpu_reset(&d->cpu);
}

int drive1541_load_rom(drive1541 *d, const uint8_t *data, size_t len)
{
    if (len != 16384) return -1;
    memcpy(d->rom, data, 16384);
    d->has_rom = 1;
    d->own_dos = dos_is_own(d->rom);
    return 0;
}

int drive1541_load_rom_halves(drive1541 *d, const uint8_t *lo, const uint8_t *hi)
{
    memcpy(d->rom, lo, 8192);
    memcpy(d->rom + 8192, hi, 8192);
    d->has_rom = 1;
    d->own_dos = 0;
    return 0;
}

static int is_dos(const uint8_t *rom)
{
    for (size_t i = 0; i + 9 <= 16384; i++)
        if (memcmp(rom + i, "BM DOS V2", 9) == 0) return 1;
    return 0;
}

static int read_exact(const char *path, uint8_t *buf, size_t len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    size_t n = fread(buf, 1, len, f);
    int more = fgetc(f) != EOF;
    fclose(f);
    return n == len && !more ? 0 : -1;
}

/* 16 KB under a usual name, the two 8 KB chips, or any 16 KB file in dir
 * that is a 1541 DOS by content */
int drive1541_find_rom(const char *dir, uint8_t rom[16384])
{
    static const char *const names[] = {
        "1541.rom", "1541.bin", "dos1541", "dos1541.bin", "d1541II", "1541-II.bin",
        "251968-03.bin", "1541-ii.251968-03.bin", "dos1541-325302-01+901229-05.bin", NULL };
    static const char *const lo_names[] = { "325302-01.bin", "1541-c000.325302-01.bin", NULL };
    static const char *const hi_names[] = {
        "901229-06.bin", "901229-05.bin", "901229-03.bin", "1541-e000.901229-06aa.bin",
        "1541-e000.901229-05.bin", NULL };
    char path[1024];
    for (const char *const *n = names; *n; n++) {
        snprintf(path, sizeof path, "%s/%s", dir, *n);
        if (read_exact(path, rom, 16384) == 0) return 0;
    }
    for (const char *const *lo = lo_names; *lo; lo++) {
        snprintf(path, sizeof path, "%s/%s", dir, *lo);
        if (read_exact(path, rom, 8192) != 0) continue;
        for (const char *const *hi = hi_names; *hi; hi++) {
            snprintf(path, sizeof path, "%s/%s", dir, *hi);
            if (read_exact(path, rom + 8192, 8192) == 0) return 0;
        }
    }
    DIR *dp = opendir(dir);
    if (!dp) return -1;
    struct dirent *e;
    int found = -1;
    while (found != 0 && (e = readdir(dp)) != NULL) {
        if (e->d_name[0] == '.') continue;
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (read_exact(path, rom, 16384) == 0 && is_dos(rom)) found = 0;
    }
    closedir(dp);
    return found;
}

int drive1541_insert(drive1541 *d, d64 *img)
{
    drive1541_eject(d);
    if (!img) return 0;
    gcr_disk *g = malloc(sizeof *g);
    if (!g) return -1;
    gcr_from_d64(g, img);
    d->disk = g;
    d->image = img;
    d->write_protect = 0;
    d->wps_timer = 200000;                      /* sensor covered while it slides in */
    return 0;
}

void drive1541_eject(drive1541 *d)
{
    if (!d->disk) return;
    drive1541_flush(d);
    free(d->disk);
    d->disk = NULL;
    d->image = NULL;
    d->wps_timer = 200000;
}

int drive1541_flush(drive1541 *d)
{
    if (!d->disk || !d->image) return 0;
    int n = 0;
    for (int h = 0; h < GCR_HALFTRACKS; h += 2) {
        if (!d->disk->dirty[h]) continue;
        d->disk->dirty[h] = 0;
        if (h / 2 + 1 > d->image->tracks) continue;
        if (gcr_to_d64(d->disk, d->image, h / 2 + 1) > 0) {
            d->image->dirty = 1;
            n++;
        }
    }
    return n;
}

#define STATE_SIZE offsetof(drive1541, rom)

size_t drive1541_state_size(int own_dos)
{
    return STATE_SIZE + (own_dos ? sizeof(dos_state) : 0);
}

uint32_t drive1541_state_layout(int own_dos)
{
    const uint32_t v[] = {
        (uint32_t)STATE_SIZE, (uint32_t)sizeof(cpu6510), (uint32_t)sizeof(via6522),
        (uint32_t)offsetof(drive1541, via1), (uint32_t)offsetof(drive1541, ram),
        (uint32_t)offsetof(drive1541, halftrack), (uint32_t)offsetof(drive1541, c64_atn),
        (uint32_t)offsetof(drive1541, cycles),
    };
    uint32_t h = 2166136261u;                          /* FNV-1a */
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
        for (int k = 0; k < 4; k++) h = (h ^ ((v[i] >> (8 * k)) & 0xFF)) * 16777619u;
    return own_dos ? h ^ dos_state_id() : h;
}

void drive1541_save_state(const drive1541 *d, uint8_t *out)
{
    drive1541 copy;
    memcpy(&copy, d, STATE_SIZE);
    copy.cpu.read = NULL; copy.cpu.write = NULL; copy.cpu.ctx = NULL;
    copy.via1.port_in = NULL; copy.via1.ctx = NULL;
    copy.via2.port_in = NULL; copy.via2.ctx = NULL;
    memcpy(out, &copy, STATE_SIZE);
    if (d->own_dos) memcpy(out + STATE_SIZE, &d->dos, sizeof d->dos);
}

void drive1541_load_state(drive1541 *d, const uint8_t *in)
{
    memcpy(d, in, STATE_SIZE);
    if (d->own_dos) memcpy(&d->dos, in + STATE_SIZE, sizeof d->dos);
    d->cpu.read = mem_read; d->cpu.write = mem_write; d->cpu.ctx = d;
    d->via1.port_in = via1_port; d->via1.ctx = d;
    d->via2.port_in = via2_port; d->via2.ctx = d;
    if (d->own_dos && !dos_state_ok(&d->dos)) drive1541_reset(d);       /* a damaged file: the drive starts again */
}

void drive1541_tick(drive1541 *d)
{
    if (d->ca1_low) {
        via_ca1(&d->via2, 1);
        d->ca1_low = 0;
    }
    if (d->own_dos && cpu_at_fetch(&d->cpu)) dos_run(d);
    cpu_step(&d->cpu);
    via_tick(&d->via1);
    via_tick(&d->via2);
    step_head(d);
    if (drive1541_motor(d)) {
        d->cell += 4;                           /* 1 cycle = 4 quarter microseconds */
        uint8_t len = (uint8_t)(16 - ((via_pb_out(&d->via2) >> 5) & 3));
        if (d->cell >= len) {
            d->cell -= len;
            bit_cell(d);
        }
    }
    if (d->wps_timer) d->wps_timer--;
    cpu_set_irq(&d->cpu, IRQ_VIA1, d->via1.irq);
    cpu_set_irq(&d->cpu, IRQ_VIA2, d->via2.irq);
    cpu_end_cycle(&d->cpu);
    d->cycles++;
}

/* ---------- The serial bus without a C64 ---------- */

enum { FREE = 1, LOW = 0, BUS_LONG = 20000000 };

static void run(drive1541 *d, int cycles) { while (cycles-- > 0) drive1541_tick(d); }

static void set_atn(drive1541 *d, int low)
{
    d->c64_atn = (uint8_t)low;
    via_ca1(&d->via1, low);
}

static int clk_line(const drive1541 *d) { return !(d->c64_clk || drive1541_clk_out(d)); }
static int data_line(const drive1541 *d) { return !(d->c64_data || drive1541_data_out(d)); }

/* 1 = the line has got the level in time */
static int line_is(drive1541 *d, int (*line)(const drive1541 *), int level, int cycles)
{
    for (; line(d) != level; cycles--) {
        if (cycles <= 0) return 0;
        drive1541_tick(d);
    }
    return 1;
}

static int send_byte(drive1541 *d, int byte, int last)
{
    d->c64_data = 0;
    run(d, 20);
    if (data_line(d) == FREE) return -1;        /* nobody listens */
    d->c64_clk = 0;
    if (!line_is(d, data_line, FREE, BUS_LONG)) return -1;
    if (last) {
        line_is(d, data_line, LOW, 1000);
        line_is(d, data_line, FREE, 1000);
    }
    run(d, 40);
    d->c64_clk = 1;
    for (int i = 0; i < 8; i++) {
        run(d, 20);
        d->c64_data = !(byte >> i & 1);
        run(d, 50);
        d->c64_clk = 0;
        run(d, 25);
        d->c64_clk = 1;
        d->c64_data = 0;
    }
    int ok = line_is(d, data_line, LOW, 1000);
    run(d, 60);
    return ok ? 0 : -1;
}

/* a byte under ATN, which stays low */
static int send_command(drive1541 *d, int byte)
{
    if (!d->c64_atn) {
        d->c64_data = 0;
        d->c64_clk = 1;
        set_atn(d, 0);                          /* a VIA that has just been reset needs to see the edge */
        set_atn(d, 1);
        run(d, 1000);
    }
    return send_byte(d, byte, 0);
}

static void release_bus(drive1541 *d)
{
    set_atn(d, 0);
    run(d, 60);
    d->c64_clk = d->c64_data = 0;
    run(d, 200);
}

int drive1541_listen(drive1541 *d, int sa, const uint8_t *b, int n, int hold)
{
    int rc = send_command(d, 0x28);
    if (rc == 0 && n > 0) rc = send_command(d, sa);
    if (rc == 0 && n > 0) {
        set_atn(d, 0);
        run(d, 100);
        for (int i = 0; rc == 0 && i < n; i++) rc = send_byte(d, b[i], i == n - 1);
    }
    if (send_command(d, 0x3F) != 0) rc = -1;
    if (!hold) release_bus(d);
    return rc;
}

size_t drive1541_talk(drive1541 *d, int channel, uint8_t *out, size_t n)
{
    size_t got = 0;
    int last = 0;
    if (send_command(d, 0x48) == 0 && send_command(d, 0x60 | channel) == 0) {
        d->c64_data = 1;                        /* turn around */
        set_atn(d, 0);
        d->c64_clk = 0;
        int ok = line_is(d, clk_line, LOW, 1000000);     /* it may be reading a block */
        while (ok && got < n && !last) {
            if (!line_is(d, clk_line, FREE, BUS_LONG)) break;
            d->c64_data = 0;
            if (!line_is(d, clk_line, LOW, 250)) {      /* a pause: the last one */
                d->c64_data = 1;
                run(d, 65);
                d->c64_data = 0;
                last = 1;
                if (!line_is(d, clk_line, LOW, 1000)) break;
            }
            int byte = 0;
            for (int i = 0; ok && i < 8; i++) {
                ok = line_is(d, clk_line, FREE, 1000);
                run(d, 12);
                byte |= data_line(d) << i;
                ok = ok && line_is(d, clk_line, LOW, 1000);
            }
            d->c64_data = 1;
            if (ok) out[got++] = (uint8_t)byte;
            run(d, 100);
        }
    }
    send_command(d, 0x5F);
    release_bus(d);
    return got;
}
