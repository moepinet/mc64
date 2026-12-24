/*
 * c64.c – C64 (PAL or NTSC) memory and banking, ROM loading.
 *
 * Banking without a cartridge (EXROM = GAME = 1), lines from processor port $01:
 *   $A000-$BFFF  BASIC, if LORAM and HIRAM
 *   $D000-$DFFF  I/O (CHAREN = 1) or character set (CHAREN = 0),
 *                if LORAM or HIRAM; otherwise RAM
 *   $E000-$FFFF  KERNAL, if HIRAM
 * Writes always go to RAM, except to visible I/O.
 * Port inputs are pulled up to 1 by resistors.
 */
#include "c64.h"

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "d64.h"
#include "datasette.h"
#include "builtin_rom.h"
#include "demo_rom.h"
#include "drive1541.h"
#include "t64.h"

static void lightpen_update(c64 *m);

/* ---------- Processor port ---------- */

static void port_update(c64 *m)
{
    m->bank = (uint8_t)((m->port_data | (uint8_t)~m->port_ddr) & 0x07);
}

static uint8_t port_read(const c64 *m)
{
    /* Inputs: bits 0-2 pulled up, bit 4 (cassette switch) = 1 = no key pressed */
    uint8_t in = m->tape && m->tape->button != TAPE_STOP ? 0x07 : 0x17;
    return (uint8_t)((m->port_data & m->port_ddr) | ((uint8_t)~m->port_ddr & in));
}

/* ---------- Memory as seen by the VIC-II ---------- */

/* Bank from CIA2 PA0/PA1 (inverted); in banks 0 and 2 the character ROM
 * sits at $1000-$1FFF. Otherwise the VIC always sees RAM. */
static uint8_t vic_mem(void *ctx, uint16_t a14)
{
    const c64 *m = ctx;
    uint16_t bank = (uint16_t)((~cia_pa_out(&m->cia2) & 0x03) << 14);
    if ((a14 & 0x3000) == 0x1000 && !(bank & 0x4000)) return m->chargen[a14 & 0x0FFF];
    return m->ram[bank | (a14 & 0x3FFF)];
}

/* ---------- I/O area $D000-$DFFF ---------- */

static uint8_t io_read(const c64 *m, uint16_t a)
{
    switch ((a >> 8) & 0x0F) {
    case 0x0: case 0x1: case 0x2: case 0x3:
        return vic_peek(&m->vic, a & 0x3F);
    case 0x4: case 0x5: case 0x6: case 0x7:
        if (m->mouse_port && ((a & 0x1F) == 0x19 || (a & 0x1F) == 0x1A)) return m->pot[(a & 0x1F) - 0x19];
        return sid_read(&m->sid, a & 0x1F);
    case 0x8: case 0x9: case 0xA: case 0xB:
        return m->color[a & 0x3FF] & 0x0F;
    case 0xC:
        return cia_peek(&m->cia1, a & 0x0F);
    case 0xD:
        return cia_peek(&m->cia2, a & 0x0F);
    default:
        return 0xFF;                                /* I/O 1/2: open */
    }
}

static void io_write(c64 *m, uint16_t a, uint8_t v)
{
    switch ((a >> 8) & 0x0F) {
    case 0x0: case 0x1: case 0x2: case 0x3:
        vic_write(&m->vic, a & 0x3F, v);
        break;
    case 0x4: case 0x5: case 0x6: case 0x7:
        sid_write(&m->sid, a & 0x1F, v);
        break;
    case 0x8: case 0x9: case 0xA: case 0xB:
        m->color[a & 0x3FF] = v & 0x0F;
        break;
    case 0xC:
        cia_write(&m->cia1, a & 0x0F, v);
        if ((a & 0x0F) == 0x01 || (a & 0x0F) == 0x03) lightpen_update(m);   /* PB4 = LP */
        break;
    case 0xD:
        cia_write(&m->cia2, a & 0x0F, v);
        break;
    default:
        break;
    }
}

/* ---------- Bus ---------- */

static uint8_t bus_read(void *ctx, uint16_t a)
{
    c64 *m = ctx;
    switch (a >> 12) {
    case 0x0:
        if (a == 0x0000) return m->port_ddr;
        if (a == 0x0001) return port_read(m);
        break;
    case 0xA: case 0xB:
        if ((m->bank & 0x03) == 0x03) return m->basic[a & 0x1FFF];
        break;
    case 0xD:
        if (m->bank & 0x03) {
            if (!(m->bank & 0x04)) return m->chargen[a & 0x0FFF];
            if ((a & 0x0F00) == 0x0C00) return cia_read(&m->cia1, a & 0x0F);
            if ((a & 0x0F00) == 0x0D00) return cia_read(&m->cia2, a & 0x0F);
            if ((a & 0x0F00) < 0x0400) return vic_read(&m->vic, a & 0x3F);
            return io_read(m, a);
        }
        break;
    case 0xE: case 0xF:
        if (m->bank & 0x02) return m->kernal[a & 0x1FFF];
        break;
    }
    return m->ram[a];
}

static void bus_write(void *ctx, uint16_t a, uint8_t v)
{
    c64 *m = ctx;
    if (a <= 0x0001) {
        if (a == 0) m->port_ddr = v; else m->port_data = v;
        port_update(m);
        m->ram[a] = v;     /* the RAM underneath receives the value as well */
        return;
    }
    if ((a >> 12) == 0xD && (m->bank & 0x03) && (m->bank & 0x04)) {
        io_write(m, a, v);
        return;
    }
    m->ram[a] = v;
}

void c64_poke(c64 *m, uint16_t a, uint8_t v)
{
    bus_write(m, a, v);
}

uint8_t c64_read(c64 *m, uint16_t a)
{
    return bus_read(m, a);
}

uint8_t c64_peek(const c64 *m, uint16_t a)
{
    if (a >= 0xD000 && a < 0xE000 && (m->bank & 0x03) && (m->bank & 0x04)) {
        return io_read(m, a);
    }
    return bus_read((void *)m, a);
}

/* ---------- CIA ports ---------- */

/* CIA1: keyboard matrix between PA (columns) and PB (rows),
 * joystick 2 on PA, joystick 1 on PB. A pressed key connects its
 * column and row line: if one of them is 0, both are 0. */
static uint8_t cia1_port(void *ctx, int port, uint8_t pa, uint8_t pb)
{
    const c64 *m = ctx;
    uint8_t pa_eff = (uint8_t)(pa & ~m->joy[1]);
    uint8_t pb_eff = (uint8_t)(pb & ~m->joy[0]);
    uint8_t ext = 0xFF;
    for (int col = 0; col < 8; col++) {
        uint8_t rows = m->keys[col];
        if (!rows) continue;
        if (port == 1) {
            if (!(pa_eff & (1 << col))) ext &= (uint8_t)~rows;
        } else {
            if (rows & ~pb_eff) ext &= (uint8_t)~(1 << col);
        }
    }
    return (uint8_t)(ext & ~m->joy[port == 0 ? 1 : 0]);
}

/* CIA2: serial bus. Outputs PA3-5 go to the bus inverted,
 * PA6 (CLK IN) and PA7 (DATA IN) read the lines. Without devices only
 * the C64 itself pulls the lines to 0. */
static uint8_t cia2_port(void *ctx, int port, uint8_t pa, uint8_t pb)
{
    (void)pb;
    c64 *m = ctx;
    if (port == 1) return (uint8_t)~m->user_low;
    int clk_low = (pa & 0x10) || (m->drive && drive1541_clk_out(m->drive));
    int data_low = (pa & 0x20) || (m->drive && drive1541_data_out(m->drive));
    return (uint8_t)(0x3F | (clk_low ? 0 : 0x40) | (data_low ? 0 : 0x80));
}

/* ---------- Machine ---------- */

void c64_init(c64 *m)
{
    memset(m, 0, sizeof *m);
    c64_reset(m);
}

void c64_reset(c64 *m)
{
    /* RAM power-on pattern: alternating 64 bytes of $00 and $FF */
    for (unsigned i = 0; i < sizeof m->ram; i++) m->ram[i] = (i & 0x40) ? 0xFF : 0x00;
    memset(m->color, 0, sizeof m->color);
    vic_init(&m->vic, vic_mem, m, m->color);
    cia_init(&m->cia1, cia1_port, m);
    cia_init(&m->cia2, cia2_port, m);
    uint8_t sid_model = m->sid.model;                      /* chip selection survives the reset */
    sid_init(&m->sid, c64_hz(m), C64_SAMPLE_RATE);
    sid_set_model(&m->sid, sid_model);
    memset(m->keys, 0, sizeof m->keys);
    m->tod_acc = 0;
    m->port_ddr = 0;
    m->port_data = 0;
    port_update(m);
    m->cycle = 0;
    cpu_init(&m->cpu, bus_read, bus_write, m);
    if (m->drive) drive1541_reset(m->drive);
    c64_attach_spare(m, m->spare);
}

void c64_set_ntsc(c64 *m, int ntsc)
{
    m->vic.ntsc = ntsc != 0;
}

static void read_pots(c64 *m);

/* ---------- Real 1541 on the serial bus ---------- */

void c64_attach_drive(c64 *m, struct drive1541 *d)
{
    m->drive = d;
}

/* The drive sees what CIA 2 drives on PA3-5 (through inverters: 1 pulls
 * the line low; an input pin floats high and pulls as well) and runs its
 * share of 1 MHz against the C64's clock. What the C64 changes in a cycle is seen
 * in the next one: fast loaders with two bits every 8 cycles have no time to spare. */
static void drive_cycle(c64 *m)
{
    drive1541 *d = m->drive;
    d->clock_frac += DRIVE1541_HZ;
    const uint32_t hz = c64_hz(m);
    while (d->clock_frac >= hz) {
        d->clock_frac -= hz;
        drive1541_tick(d);
    }
    uint8_t pa = cia_pa_out(&m->cia2);
    d->c64_atn = (pa >> 3) & 1;
    d->c64_clk = (pa >> 4) & 1;
    d->c64_data = (pa >> 5) & 1;
    via_ca1(&d->via1, d->c64_atn);
}

/* ---------- Real 1541 beside the image ----------
 *
 * It runs only after it was switched on or got another disk: until then it needs
 * about 2 s, like after LOAD in a real one. When an order comes before that, the rest
 * is made up for at once. */

enum { SPARE_START = 1200000, SPARE_DISK = 300000, SPARE_READ = 1000000 };

void c64_attach_spare(c64 *m, struct drive1541 *d)
{
    m->spare = d;
    m->spare_wait = d ? SPARE_START : 0;
    m->spare_new = d != NULL;
    m->spare_stale = m->spare_loaded = 0;
    if (d) {
        drive1541_reset(d);
        d->c64_atn = d->c64_clk = d->c64_data = 0;
    }
}

void c64_spare_disk(c64 *m)
{
    if (!m->spare) return;
    if (!m->spare_new) m->spare_wait = 0;
    if (m->spare_wait < SPARE_DISK) m->spare_wait = SPARE_DISK;
    m->spare_new = 1;
    m->spare_stale = 0;
}

static void spare_cycle(c64 *m)
{
    drive1541_tick(m->spare);
    if (--m->spare_wait || !m->spare_new) return;
    m->spare_new = 0;
    drive1541_listen(m->spare, 0x6F, (const uint8_t *)"I0", 2, 0);
    m->spare_wait = SPARE_READ;
}

/* it has read the disk and waits for orders */
static void spare_ready(c64 *m)
{
    if (m->spare_stale) {
        drive1541_insert(m->spare, m->disk);
        c64_spare_disk(m);
    }
    while (m->spare_new) spare_cycle(m);
    m->spare_wait = 0;
    drive1541_listen(m->spare, 0, NULL, 0, 0);
}

/* ---------- Drive 8: LOAD and SAVE via the KERNAL ---------- */

/* Calls a KERNAL routine that returns to return_to with RTS */
static void kernal_call(c64 *m, uint16_t routine, uint16_t return_to)
{
    uint16_t r = (uint16_t)(return_to - 1);
    m->ram[0x100 + m->cpu.s--] = (uint8_t)(r >> 8);
    m->ram[0x100 + m->cpu.s--] = (uint8_t)(r & 0xFF);
    m->cpu.pc = routine;
}

static int file_name(const c64 *m, uint8_t *name)
{
    int len = m->ram[0xB7];
    uint16_t p = (uint16_t)(m->ram[0xBB] | m->ram[0xBC] << 8);
    for (int i = 0; i < len; i++) name[i] = c64_peek(m, (uint16_t)(p + i));
    return len;
}

/* text of the error channel, e.g. "62,FILE NOT FOUND,00,00" */
static void drive_status(d64 *d, int code, const char *text)
{
    snprintf(d->drive.status, sizeof d->drive.status, "%02d,%s,00,00", code, text);
}

/* at $F4C4: "SEARCHING FOR" is already shown, $B9 = secondary address */
void c64_image_load(c64 *m)
{
    uint8_t name[256];
    int len = file_name(m, name);
    uint8_t *data = NULL;
    size_t n = 0;
    if (len == 1 && name[0] == '$') {
        data = d64_dir_program(m->disk, &n);
    } else {
        d64_entry e;
        if (d64_find(m->disk, name, len, &e) == 0) data = d64_read_file(m->disk, &e, &n);
    }
    if (!data || n < 2) {
        free(data);
        drive_status(m->disk, 62, "FILE NOT FOUND");
        m->cpu.pc = 0xF704;                     /* ?FILE NOT FOUND */
        return;
    }
    drive_status(m->disk, 0, " OK");
    uint16_t addr = m->ram[0xB9] == 0 ? (uint16_t)(m->ram[0xC3] | m->ram[0xC4] << 8)
                                      : (uint16_t)(data[0] | data[1] << 8);
    int verify = m->ram[0x93] != 0;
    uint8_t status = 0x40;                      /* end of file */
    for (size_t i = 2; i < n; i++, addr++) {
        if (!verify) c64_poke(m, addr, data[i]);
        else if (c64_peek(m, addr) != data[i]) status |= 0x10;
    }
    free(data);
    m->ram[0xAE] = (uint8_t)(addr & 0xFF);
    m->ram[0xAF] = (uint8_t)(addr >> 8);
    m->ram[0x90] = status;
    kernal_call(m, 0xF5D2, 0xF5A9);             /* "LOADING", then CLC, LDX $AE, LDY $AF, RTS */
}

/* at $F605: start in $C1/$C2, end (exclusive) in $AE/$AF */
void c64_image_save(c64 *m)
{
    uint8_t name[256];
    int len = file_name(m, name);
    uint16_t start = (uint16_t)(m->ram[0xC1] | m->ram[0xC2] << 8);
    uint16_t end = (uint16_t)(m->ram[0xAE] | m->ram[0xAF] << 8);
    size_t n = (uint16_t)(end - start);
    uint8_t *buf = malloc(n + 2);
    if (buf) {
        buf[0] = (uint8_t)(start & 0xFF);
        buf[1] = (uint8_t)(start >> 8);
        for (size_t i = 0; i < n; i++) buf[2 + i] = c64_peek(m, (uint16_t)(start + i));
        int rc = d64_save(m->disk, name, len, buf, n + 2);
        m->disk_result = rc == 0 ? 1 : rc;
        m->spare_stale = 1;
        if (rc == 0) drive_status(m->disk, 0, " OK");
        else if (rc == -1) drive_status(m->disk, 72, "DISK FULL");
        else drive_status(m->disk, 33, "SYNTAX ERROR");
        free(buf);
    }
    m->ram[0x90] = 0;
    kernal_call(m, 0xF68F, 0xF657);             /* "SAVING name", then CLC, RTS */
}

/* ---------- Drive 8: other accesses over the serial bus ----------
 *
 * Besides LOAD and SAVE, programs talk to the drive with the KERNAL's bus
 * routines: OPEN/CLOSE, GET#/INPUT# and the error channel 15 (loaders read
 * it after a failed LOAD, e.g. to ask for the next disk). Every byte the
 * C64 sends passes through ISOUR ($ED40; under ATN: LISTEN, TALK, secondary
 * address, UNLISTEN, UNTALK), every byte it receives through ACPTR
 * ($EE13). There the drive answers straight from the image, without the
 * handshake on the lines. Reading works. For everything else the real drive takes
 * over if there is one (c64_attach_spare), otherwise the error channel says
 * 26,WRITE PROTECT ON or 31,SYNTAX ERROR. */

/* back to the caller of a KERNAL routine, like CLI, RTS */
static void kernal_return(c64 *m)
{
    uint8_t lo = m->ram[0x100 + (uint8_t)(m->cpu.s + 1)];
    uint8_t hi = m->ram[0x100 + (uint8_t)(m->cpu.s + 2)];
    m->cpu.s = (uint8_t)(m->cpu.s + 2);
    m->cpu.pc = (uint16_t)((lo | hi << 8) + 1);
    m->cpu.p &= (uint8_t)~CPU_FLAG_I;
    cia_read(&m->cia1, 13);                     /* its timeout does this, too; GEOS relies on it */
}

static void channel_set(d64_channel *c, uint8_t *buf, size_t len)
{
    free(c->buf);
    c->buf = buf;
    c->len = buf ? len : 0;
    c->pos = 0;
}

/* channel 15 after TALK: the error text with CR, read once */
static void error_channel(d64 *d)
{
    d64_channel *c = &d->drive.ch[15];
    if (c->pos < c->len) return;                /* still reading */
    if (!d->drive.status[0]) drive_status(d, 73, "CBM DOS V2.6 1541");
    size_t n = strlen(d->drive.status);
    uint8_t *buf = malloc(n + 1);
    if (!buf) return;
    memcpy(buf, d->drive.status, n);
    buf[n] = 0x0D;
    channel_set(c, buf, n + 1);
    drive_status(d, 0, " OK");                  /* the drive forgets the error */
}

/* command on channel 15 (PRINT#15 or the name after OPEN 15) */
static void drive_command(d64 *d, const uint8_t *in, int len)
{
    while (len > 0 && in[len - 1] == 0x0D) len--;
    if (len == 0) return;
    if (in[0] == 'I' || in[0] == 'V') drive_status(d, 0, " OK");
    else if (in[0] == 'U' && len > 1 && (in[1] == 'J' || in[1] == 'I' || in[1] == ':' || in[1] == ';'))
        drive_status(d, 73, "CBM DOS V2.6 1541");
    else drive_status(d, 31, "SYNTAX ERROR");
}

/* does this OPEN write a file? */
static int opens_to_write(int sa, const uint8_t *in, int len)
{
    if (sa == 1 || in[0] == '@') return 1;
    for (int i = 0; i + 1 < len; i++)
        if (in[i] == ',' && (in[i + 1] == 'W' || in[i + 1] == 'A')) return 1;
    return 0;
}

/* OPEN sa,8,sa,"name": "0:NAME,P,R" -> NAME; "$" = directory */
static void drive_open(d64 *d, int sa, const uint8_t *in, int len)
{
    d64_channel *c = &d->drive.ch[sa];
    channel_set(c, NULL, 0);
    int colon = -1;
    for (int i = 0; i < len && in[i] != ','; i++)
        if (in[i] == ':') colon = i;
    int start = colon + 1, end = start;
    while (end < len && in[end] != ',') end++;
    if (len > 0 && opens_to_write(sa, in, len)) {
        drive_status(d, 26, "WRITE PROTECT ON");
        return;
    }
    size_t n = 0;
    uint8_t *data = NULL;
    if (len > 0 && in[0] == '$') {
        data = d64_dir_program(d, &n);
    } else if (end > start) {
        d64_entry e;
        if (d64_find(d, in + start, end - start, &e) == 0) data = d64_read_file(d, &e, &n);
    } else {
        drive_status(d, 34, "SYNTAX ERROR");
        return;
    }
    if (!data) {
        drive_status(d, 62, "FILE NOT FOUND");
        return;
    }
    channel_set(c, data, n);
    memcpy(c->name, in, (size_t)len);
    c->namelen = len;
    drive_status(d, 0, " OK");
}

/* What an order that the C64 has sent needs: nothing but the image, the real drive's
 * memory, or the real drive itself. */
enum { IMAGE_ONLY, MEMORY_WRITE, MEMORY_READ, REAL_DRIVE };

static int needs(const d64 *d, const d64_drive *v)
{
    const uint8_t *in = v->in;
    int len = v->inlen;
    if (len == 0) return IMAGE_ONLY;
    if (v->sa == 15) {
        switch (in[0]) {
        case 'M':
            if (len < 5 || in[1] != '-') return IMAGE_ONLY;
            return in[2] == 'W' ? MEMORY_WRITE : in[2] == 'R' ? MEMORY_READ : in[2] == 'E' ? REAL_DRIVE : IMAGE_ONLY;
        case 'U':
            return len > 1 && (in[1] & 15) >= 1 && (in[1] & 15) <= 8 ? REAL_DRIVE : IMAGE_ONLY;
        case 'B': case 'C': case 'N': case 'P': case 'R': case 'S': case 'V':
            return REAL_DRIVE;
        }
        return IMAGE_ONLY;
    }
    if (!v->opening) return IMAGE_ONLY;
    if (in[0] == '#' || opens_to_write(v->sa, in, len)) return REAL_DRIVE;
    for (int i = 0; i + 1 < len; i++) if (in[i] == ',' && in[i + 1] == 'L') return REAL_DRIVE;
    int start = 0, end;
    for (end = 0; end < len && in[end] != ','; end++) if (in[end] == ':') start = end + 1;
    d64_entry e;
    return in[0] != '$' && end > start && d64_find(d, in + start, end - start, &e) == 0 && (e.type & 7) == D64_REL
        ? REAL_DRIVE : IMAGE_ONLY;
}

/* M-R: the bytes come from channel 15 */
static void read_memory(c64 *m)
{
    d64_drive *v = &m->disk->drive;
    int a = v->in[3] | v->in[4] << 8, n = v->inlen > 5 ? v->in[5] : 1;
    uint8_t *buf = malloc((size_t)n + 1);
    if (!buf) return;
    for (int i = 0; i < n; i++) buf[i] = m->spare->cpu.read(m->spare, (uint16_t)(a + i));
    buf[n] = 0x0D;
    channel_set(&v->ch[15], buf, (size_t)n + 1);
}

/* The real drive takes the image's place on the bus. It opens the files that are open
 * and reads as far as the C64 has read, then it gets the order. The C64 has just sent
 * UNLISTEN, so ATN and CLK are low. */
static void take_over(c64 *m)
{
    uint8_t skipped[256];
    drive1541 *s = m->spare;
    d64_drive *v = &m->disk->drive;
    for (int c = 0; c < 15; c++) {
        d64_channel *f = &v->ch[c];
        if (f->buf && !(v->opening && c == v->sa)) {
            drive1541_listen(s, 0xF0 | c, f->name, f->namelen, 0);
            for (size_t left = f->pos, n; left; left -= n) {
                n = left < sizeof skipped ? left : sizeof skipped;
                if (drive1541_talk(s, c, skipped, n) < n) break;
            }
        }
        channel_set(f, NULL, 0);
    }
    channel_set(&v->ch[15], NULL, 0);
    drive1541_listen(s, (v->opening ? 0xF0 : 0x60) | v->sa, v->in, v->inlen, 1);
    v->opening = v->inlen = v->listening = v->talking = 0;
    v->status[0] = 0;
    s->clock_frac = 0;
    m->drive = s;
    m->disk = NULL;
    m->spare = NULL;
}

/* end of a LISTEN: carry out what the C64 has sent */
static void drive_unlisten(c64 *m)
{
    d64 *d = m->disk;
    d64_drive *v = &d->drive;
    int what = m->spare ? needs(d, v) : IMAGE_ONLY;
    if (what != IMAGE_ONLY) spare_ready(m);
    if (what == REAL_DRIVE) {
        take_over(m);
        return;
    }
    if (what == MEMORY_WRITE) {
        drive1541_listen(m->spare, 0x6F, v->in, v->inlen, 0);
        m->spare_loaded = 1;
        drive_status(d, 0, " OK");
    } else if (what == MEMORY_READ) read_memory(m);
    else if (v->sa == 15) drive_command(d, v->in, v->inlen);
    else if (v->opening) drive_open(d, v->sa, v->in, v->inlen);
    v->opening = 0;
    v->inlen = 0;
    v->listening = 0;
}

/* ISOUR: byte in $95, under ATN if PA3 drives the line. 1 = handled. */
int c64_image_send(c64 *m)
{
    d64 *d = m->disk;
    d64_drive *v = &d->drive;
    uint8_t b = m->ram[0x95];
    int atn = (m->cia2.pra & m->cia2.ddra & 0x08) != 0;
    if (!atn) {
        if (!v->listening) return 0;
        if ((v->opening || v->sa == 15) && v->inlen < (int)sizeof v->in) v->in[v->inlen++] = b;
        return 1;
    }
    switch (b & 0xE0) {
    case 0x20:                                  /* LISTEN / UNLISTEN */
        if (b == 0x3F) {
            if (!v->listening) return 0;
            drive_unlisten(m);
            return 1;
        }
        if ((b & 0x1F) != 8) return 0;
        v->listening = 1;
        v->talking = 0;
        v->opening = 0;
        v->inlen = 0;
        v->sa = 0;
        return 1;
    case 0x40:                                  /* TALK / UNTALK */
        if (b == 0x5F) {
            if (!v->talking) return 0;
            v->talking = 0;
            return 1;
        }
        if ((b & 0x1F) != 8) {
            v->talking = 0;
            return 0;
        }
        v->talking = 1;
        v->listening = 0;
        v->sa = 0;
        return 1;
    case 0x60:                                  /* secondary address: $6x data, */
    case 0xE0:                                  /* $Ex CLOSE, $Fx OPEN */
        if (!v->listening && !v->talking) return 0;
        v->sa = b & 0x0F;
        if ((b & 0xF0) == 0x60) {
            if (v->talking && v->sa == 15) error_channel(d);
        } else if ((b & 0xF0) == 0xE0) {        /* CLOSE */
            if (v->sa == 15) for (int i = 0; i < 15; i++) channel_set(&v->ch[i], NULL, 0);
            else channel_set(&v->ch[v->sa], NULL, 0);
        } else if ((b & 0xF0) == 0xF0) {        /* OPEN: name follows */
            v->opening = 1;
            v->inlen = 0;
        }
        return 1;
    default:
        return 0;
    }
}

/* ACPTR: next byte from the open channel; the last one with EOI */
int c64_image_receive(c64 *m, uint8_t *byte)
{
    d64_drive *v = &m->disk->drive;
    if (!v->talking) return 0;
    d64_channel *c = &v->ch[v->sa];
    uint8_t b = 0x0D;
    if (c->pos < c->len) {
        b = c->buf[c->pos++];
        if (c->pos == c->len) m->ram[0x90] |= 0x40;
    } else {
        m->ram[0x90] |= 0x42;                   /* nothing there: EOI, timeout */
    }
    *byte = b;
    return 1;
}

static void drive_acptr(c64 *m)
{
    uint8_t b;
    if (!c64_image_receive(m, &b)) return;
    m->cpu.a = b;
    m->cpu.p = (uint8_t)((m->cpu.p & ~(CPU_FLAG_N | CPU_FLAG_Z | CPU_FLAG_C)) |
                         (b & 0x80 ? CPU_FLAG_N : 0) | (b ? 0 : CPU_FLAG_Z));
    kernal_return(m);
}

static void disk_trap(c64 *m)
{
    if (!cpu_at_fetch(&m->cpu) || !(m->bank & 0x02)) return;
    const uint8_t *k = m->kernal;
    switch (m->cpu.pc) {
    case 0xF4C4:
        if (m->ram[0xBA] == 8 && k[0x14C4] == 0xA9 && k[0x14C5] == 0x60) c64_image_load(m);
        break;
    case 0xF605:
        if (m->ram[0xBA] == 8 && k[0x1605] == 0x20 && k[0x1606] == 0xD5 && k[0x1607] == 0xF3)
            c64_image_save(m);
        break;
    case 0xED40:                                /* ISOUR: SEI, JSR $EE97 */
        if ((k[0x0D40] == 0x78 && k[0x0D41] == 0x20 && k[0x0D42] == 0x97) && c64_image_send(m))
            kernal_return(m);
        break;
    case 0xEE13:                                /* ACPTR: SEI, LDA #0, STA $A5 */
        if (m->disk->drive.talking && k[0x0E13] == 0x78 && k[0x0E14] == 0xA9 && k[0x0E16] == 0x85)
            drive_acptr(m);
        break;
    case 0xEDD6:                                /* TKSA: waits for the drive to take CLK */
        if (m->disk->drive.talking && k[0x0DD6] == 0x20 && k[0x0DD9] == 0x30)
            m->cpu.pc = 0xEDDB;                 /* CLI, RTS */
        break;
    }
}

void c64_attach_disk(c64 *m, struct d64 *d)
{
    m->disk = d;
}

/* ---------- Tape (device 1): T64 images ---------- */

/* at $F533 (tape branch of LOAD, A = device): take the program straight from
 * the image instead of PRESS PLAY ON TAPE. Relocated to $C3/$C4 only with
 * secondary address 0 and a BASIC program ($0801), as a tape header of type 1
 * would; anything else goes to its own address. */
static void trap_tape_load(c64 *m, const uint8_t *img, size_t len)
{
    t64_entry dir[T64_MAX_ENTRIES];
    int n = t64_dir(img, len, dir, T64_MAX_ENTRIES);
    uint8_t name[256];
    int nlen = file_name(m, name);
    int i = t64_find(dir, n, name, nlen);
    if (i < 0) {
        m->cpu.pc = 0xF704;                     /* ?FILE NOT FOUND */
        return;
    }
    const t64_entry *e = &dir[i];
    uint16_t addr = m->ram[0xB9] == 0 && e->start == 0x0801
                        ? (uint16_t)(m->ram[0xC3] | m->ram[0xC4] << 8) : e->start;
    int verify = m->ram[0x93] != 0;
    uint8_t status = 0;
    for (uint32_t k = 0; k < e->size; k++, addr++) {
        uint8_t b = img[e->offset + k];
        if (!verify) c64_poke(m, addr, b);
        else if (c64_peek(m, addr) != b) status |= 0x10;
    }
    m->ram[0xAE] = (uint8_t)(addr & 0xFF);
    m->ram[0xAF] = (uint8_t)(addr >> 8);
    m->ram[0x90] = status;
    /* "SEARCHING [FOR name]", then "LOADING", then CLC, LDX $AE, LDY $AF, RTS */
    uint16_t r = 0xF5A9 - 1;
    m->ram[0x100 + m->cpu.s--] = (uint8_t)(r >> 8);
    m->ram[0x100 + m->cpu.s--] = (uint8_t)(r & 0xFF);
    kernal_call(m, 0xF5AF, 0xF5D2);
}

void c64_tape_trap(c64 *m, const uint8_t *img, size_t len)
{
    if (m->cpu.pc != 0xF533 || !img || !cpu_at_fetch(&m->cpu) || !(m->bank & 0x02) ||
        m->ram[0xBA] != 1) return;
    const uint8_t *k = m->kernal;
    if (kernal_is_own(k) || (k[0x1533] == 0x4A && k[0x1534] == 0xB0 && k[0x1535] == 0x03))
        trap_tape_load(m, img, len);
}

void c64_run_tape(c64 *m, uint64_t cycles, const uint8_t *img, size_t len)
{
    while (cycles--) {
        if (m->cpu.pc == 0xF533) c64_tape_trap(m, img, len);
        c64_tick(m);
    }
}

/* ---------- Snapshots ---------- */

/* Snapshot file (little endian): header of C64_SNAPSHOT_HEADER bytes, then
 * struct c64 without ROMs and pointers.
 *   0 magic, 8 state size, 12 format version, 16 layout fingerprint,
 *   20/24/28 CRC32 of BASIC, KERNAL, CHARGEN, 32 SID model, 33 disk inserted,
 *   34 disk name (16 bytes, ASCII), 50 disk ID (2), 56 time (64 bit),
 *   64 tape inserted, 68 CRC32 of the tape image, 72 tape name (24, ASCII),
 *   96 name of its first program (16, ASCII), rest 0. The tape fields are
 *   set by the host layer (the tape is not part of struct c64); older files
 *   have zeros there, i.e. no tape.
 * Version 1: 16-byte header (magic, size, version). */
#define SNAP_MAGIC     "C64SNAP\0"
#define SNAP_VERSION   2u
#define SNAP_STATE     offsetof(c64, drive)   /* the machine without host pointers */
#define SNAP_HEADER_V1 16

static uint32_t crc32(const uint8_t *p, size_t n);

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put64(uint8_t *p, int64_t v)
{
    put32(p, (uint32_t)((uint64_t)v & 0xFFFFFFFFu));
    put32(p + 4, (uint32_t)((uint64_t)v >> 32));
}

static int64_t get64(const uint8_t *p)
{
    return (int64_t)((uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32);
}

uint32_t c64_snapshot_layout(void)
{
    const uint32_t v[] = {
        SNAP_VERSION,
        (uint32_t)SNAP_STATE, (uint32_t)sizeof(cpu6510), (uint32_t)sizeof(vic6569),
        (uint32_t)sizeof(cia6526), (uint32_t)sizeof(sid6581), (uint32_t)sizeof(sid_voice),
        (uint32_t)offsetof(c64, ram), (uint32_t)offsetof(c64, basic),
        (uint32_t)offsetof(c64, kernal), (uint32_t)offsetof(c64, chargen),
        (uint32_t)offsetof(c64, color), (uint32_t)offsetof(c64, port_ddr),
        (uint32_t)offsetof(c64, vic), (uint32_t)offsetof(c64, cia1),
        (uint32_t)offsetof(c64, cia2), (uint32_t)offsetof(c64, sid),
        (uint32_t)offsetof(c64, keys), (uint32_t)offsetof(c64, joy),
        (uint32_t)offsetof(c64, tod_acc), (uint32_t)offsetof(c64, cycle),
        (uint32_t)offsetof(c64, disk), (uint32_t)offsetof(c64, disk_result),
        (uint32_t)offsetof(sid6581, model), (uint32_t)offsetof(sid6581, buf),
    };
    uint32_t h = 2166136261u;                          /* FNV-1a */
    for (size_t i = 0; i < sizeof v / sizeof v[0]; i++)
        for (int k = 0; k < 4; k++) h = (h ^ ((v[i] >> (8 * k)) & 0xFF)) * 16777619u;
    return h;
}

size_t c64_snapshot_size(void)
{
    return C64_SNAPSHOT_HEADER + SNAP_STATE;
}

int c64_snapshot_save(const c64 *m, uint8_t *out, size_t len)
{
    if (len < c64_snapshot_size()) return -1;
    memset(out, 0, C64_SNAPSHOT_HEADER);
    memcpy(out, SNAP_MAGIC, 8);
    put32(out + 8, (uint32_t)SNAP_STATE);
    put32(out + 12, SNAP_VERSION);
    put32(out + 16, c64_snapshot_layout());
    for (int i = 0; i < 3; i++) put32(out + 20 + 4 * i, c64_rom_crc(m, i));
    out[32] = m->sid.model;
    if (m->disk && m->disk->data) {
        char name[17], id[3];
        d64_disk_name(m->disk, name);
        d64_disk_id(m->disk, id);
        out[33] = 1;
        memcpy(out + 34, name, strlen(name));
        memcpy(out + 50, id, 2);
    }
    put64(out + 56, (int64_t)time(NULL));
    c64 *copy = (c64 *)malloc(sizeof *copy);
    if (!copy) return -1;
    memcpy(copy, m, sizeof *copy);
    /* no ROMs (copyright) and no pointers into the file */
    memset(copy->basic, 0, sizeof copy->basic);
    memset(copy->kernal, 0, sizeof copy->kernal);
    memset(copy->chargen, 0, sizeof copy->chargen);
    if (kernal_is_own(m->kernal)) {             /* what our KERNAL is waiting for, in its place */
        put32(copy->kernal, kernal_state_id());
        memcpy(copy->kernal + 8, &m->k, sizeof m->k);
        memcpy(copy->kernal + 8 + sizeof m->k, &m->k_outer, sizeof m->k_outer);
    }
    copy->cpu.read = NULL; copy->cpu.write = NULL; copy->cpu.ctx = NULL;
    copy->vic.mem = NULL; copy->vic.ctx = NULL; copy->vic.color_ram = NULL;
    copy->cia1.port_in = NULL; copy->cia1.ctx = NULL;
    copy->cia2.port_in = NULL; copy->cia2.ctx = NULL;
    copy->disk = NULL;
    memcpy(out + C64_SNAPSHOT_HEADER, copy, SNAP_STATE);
    free(copy);
    return 0;
}

/* PETSCII name to ASCII: letters, digits and signs stay, the rest becomes '?' */
static void ascii_name(char *out, const uint8_t *in, int n)
{
    for (int i = 0; i < n; i++) out[i] = (in[i] >= 0x20 && in[i] < 0x7F) ? (char)in[i] : '?';
}

void c64_snapshot_set_tape(uint8_t *snap, size_t len, const uint8_t *img, size_t imglen)
{
    t64_entry dir[1];
    if (len < C64_SNAPSHOT_HEADER || !img || t64_dir(img, imglen, dir, 1) < 1) return;
    snap[64] = 1;
    put32(snap + 68, crc32(img, imglen));
    char name[25] = "";
    t64_tape_name(img, imglen, name, sizeof name);
    memset(snap + 72, 0, 40);
    memcpy(snap + 72, name, strlen(name));
    ascii_name((char *)snap + 96, dir[0].name, dir[0].name_len);
}

uint32_t c64_crc32(const uint8_t *p, size_t n)
{
    return crc32(p, n);
}

int c64_snapshot_info(const uint8_t *in, size_t len, c64_snapinfo *info)
{
    memset(info, 0, sizeof *info);
    info->sid_model = -1;
    if (len < SNAP_HEADER_V1 || memcmp(in, SNAP_MAGIC, 8) != 0) return -1;
    uint32_t size = get32(in + 8);
    info->version = (int)get32(in + 12);
    if (info->version == 1) {
        info->compatible = size == SNAP_STATE && len == SNAP_HEADER_V1 + SNAP_STATE;
        return 0;
    }
    if (len < C64_SNAPSHOT_HEADER) return 0;
    info->layout = get32(in + 16);
    for (int i = 0; i < 3; i++) info->rom_crc[i] = get32(in + 20 + 4 * i);
    info->sid_model = in[32];
    info->has_disk = in[33] != 0;
    memcpy(info->disk_name, in + 34, 16);
    info->disk_name[16] = 0;
    memcpy(info->disk_id, in + 50, 2);
    info->disk_id[2] = 0;
    info->time = get64(in + 56);
    info->has_tape = in[64] != 0;
    info->tape_crc = get32(in + 68);
    memcpy(info->tape_name, in + 72, 24);
    info->tape_name[24] = 0;
    memcpy(info->tape_program, in + 96, 16);
    info->tape_program[16] = 0;
    info->compatible = info->version == (int)SNAP_VERSION && size == SNAP_STATE &&
                       info->layout == c64_snapshot_layout() && len == c64_snapshot_size();
    if (info->compatible)
        info->ntsc = in[C64_SNAPSHOT_HEADER + offsetof(c64, vic) + offsetof(vic6569, ntsc)] != 0;
    return 0;
}

int c64_snapshot_load(c64 *m, const uint8_t *in, size_t len)
{
    c64_snapinfo info;
    if (c64_snapshot_info(in, len, &info) != 0 || !info.compatible) return -1;
    size_t off = info.version == 1 ? SNAP_HEADER_V1 : C64_SNAPSHOT_HEADER;
    c64 *s = (c64 *)malloc(sizeof *s);
    if (!s) return -1;
    memcpy(s, in + off, SNAP_STATE);
    kernal_state k = { 0 }, k_outer = { 0 };
    if (kernal_is_own(m->kernal) && get32(s->kernal) == kernal_state_id()) {
        memcpy(&k, s->kernal + 8, sizeof k);
        memcpy(&k_outer, s->kernal + 8 + sizeof k, sizeof k_outer);
        if (k.bit & ~15) k.bit = 0;             /* in a damaged file */
        if (k_outer.bit & ~15) k_outer.bit = 0;
    }
    memcpy(s->basic, m->basic, sizeof s->basic);
    memcpy(s->kernal, m->kernal, sizeof s->kernal);
    memcpy(s->chargen, m->chargen, sizeof s->chargen);
    s->disk = m->disk;
    memcpy((uint8_t *)s + SNAP_STATE, (const uint8_t *)m + SNAP_STATE, sizeof *s - SNAP_STATE);     /* what is plugged in */
    s->k = k;
    s->k_outer = k_outer;
    memcpy(m, s, sizeof *m);
    free(s);
    m->cpu.read = bus_read; m->cpu.write = bus_write; m->cpu.ctx = m;
    m->vic.mem = vic_mem; m->vic.ctx = m; m->vic.color_ram = m->color;
    m->cia1.port_in = cia1_port; m->cia1.ctx = m;
    m->cia2.port_in = cia2_port; m->cia2.ctx = m;
    c64_attach_spare(m, m->spare);              /* what was in it belongs to another program */
    return 0;
}

void c64_tick(c64 *m)
{
    vic_tick(&m->vic);                 /* phase 1: VIC accesses, BA */
    m->cpu.rdy = !m->vic.ba;
    if (m->disk && (m->cpu.pc >> 12) >= 0xE) {
        uint16_t pc = m->cpu.pc;
        if (pc == 0xF4C4 || pc == 0xF605 || pc == 0xED40 || pc == 0xEE13 || pc == 0xEDD6) disk_trap(m);
    }
    if (m->cpu.pc >= 0xE000 && m->kernal[m->cpu.pc & 0x1FFF] == KERNAL_OPCODE && cpu_at_fetch(&m->cpu) &&
        kernal_is_own(m->kernal)) kernal_run(m);
    cpu_step(&m->cpu);                 /* phase 2: CPU */
    cia_tick(&m->cia1);
    cia_tick(&m->cia2);
    sid_tick(&m->sid);
    m->tod_acc += m->vic.ntsc ? 60 : 50;     /* mains frequency */
    if (m->tod_acc >= c64_hz(m)) {
        m->tod_acc -= c64_hz(m);
        cia_tod_pulse(&m->cia1);
        cia_tod_pulse(&m->cia2);
    }
    if (m->tape) {
        uint8_t out = (uint8_t)(m->port_data & m->port_ddr);     /* the motor runs while bit 5 is low */
        if (datasette_tick(m->tape, m->port_ddr & 0x20 && !(out & 0x20), out & 0x08)) cia_flag(&m->cia1);
    }
    if (m->drive) drive_cycle(m);
    else if (m->spare_wait && m->disk) spare_cycle(m);
    cpu_set_irq(&m->cpu, C64_IRQ_CIA1, m->cia1.irq);
    cpu_set_irq(&m->cpu, C64_IRQ_VIC, m->vic.irq);
    cpu_set_nmi(&m->cpu, C64_NMI_CIA2, m->cia2.irq);
    cpu_end_cycle(&m->cpu);
    if (m->mouse_port && !(m->cycle & 511)) read_pots(m);
    m->cycle++;
}

void c64_key(c64 *m, int key, int down)
{
    if (key < 0 || key > 63) return;
    uint8_t bit = (uint8_t)(1 << (key & 7));
    if (down) m->keys[key >> 3] |= bit; else m->keys[key >> 3] &= (uint8_t)~bit;
}

void c64_rxd(c64 *m, int level)
{
    if (!level && !(m->user_low & 1)) cia_flag(&m->cia2);
    m->user_low = (uint8_t)((m->user_low & ~1) | !level);
}

void c64_restore(c64 *m, int down)
{
    cpu_set_nmi(&m->cpu, C64_NMI_RESTORE, down);
}

/* Light pen input = PB4 of CIA1 (joystick 1 fire, or PB4 as output low) */
static void lightpen_update(c64 *m)
{
    uint8_t pb = (uint8_t)((m->cia1.prb | ~m->cia1.ddrb) & ~m->joy[0]);
    vic_lightpen(&m->vic, !(pb & 0x10));
}

void c64_joystick(c64 *m, int port, uint8_t bits)
{
    if (port != 1 && port != 2) return;
    m->stick[port - 1] = bits &= 0x1F;
    if (m->mouse_port == port) {
        if (m->mouse_buttons & C64_MOUSE_LEFT) bits |= C64_JOY_FIRE;
        if (m->mouse_buttons & C64_MOUSE_RIGHT) bits |= C64_JOY_UP;
    }
    m->joy[port - 1] = bits;
    if (port == 1) lightpen_update(m);
}

void c64_mouse(c64 *m, int port, int x, int y, int buttons)
{
    if (port != m->mouse_port) m->pot[0] = m->pot[1] = 0xFF;
    m->mouse_port = (uint8_t)port;
    m->mouse_x = (uint8_t)(x & 63);
    m->mouse_y = (uint8_t)(y & 63);
    m->mouse_buttons = (uint8_t)buttons;
    c64_joystick(m, 1, m->stick[0]);
    c64_joystick(m, 2, m->stick[1]);
}

/* The SID has measured the paddle lines of the selected port. The mouse answers with
 * 64 to 191; bit 0 is noise in a real one. */
static void read_pots(c64 *m)
{
    uint8_t pa = (uint8_t)(m->cia1.pra | ~m->cia1.ddra);
    int on = pa & (m->mouse_port == 1 ? 0x40 : 0x80);
    m->pot[0] = on ? (uint8_t)(64 + 2 * m->mouse_x) : 0xFF;
    m->pot[1] = on ? (uint8_t)(64 + 2 * m->mouse_y) : 0xFF;
}

int c64_load_prg(c64 *m, const uint8_t *data, size_t len, uint16_t *start, uint16_t *end)
{
    if (len < 3) return -1;
    uint32_t s = (uint32_t)(data[0] | data[1] << 8);
    uint32_t e = s + (uint32_t)(len - 2);
    if (e > 0x10000) return -1;
    memcpy(&m->ram[s], data + 2, len - 2);
    if (s == (uint32_t)(m->ram[0x2B] | m->ram[0x2C] << 8)) {
        /* End of program = start of variables (VARTAB, ARYTAB, STREND) */
        for (int p = 0x2D; p <= 0x31; p += 2) {
            m->ram[p] = (uint8_t)(e & 0xFF);
            m->ram[p + 1] = (uint8_t)(e >> 8);
        }
    }
    m->ram[0xAE] = (uint8_t)(e & 0xFF);       /* end of load, like the KERNAL */
    m->ram[0xAF] = (uint8_t)(e >> 8);
    if (start) *start = (uint16_t)s;
    if (end) *end = (uint16_t)e;
    return 0;
}

uint16_t c64_screen_addr(const c64 *m)
{
    uint16_t bank = (uint16_t)((~cia_pa_out(&m->cia2) & 0x03) * 0x4000);
    return (uint16_t)(bank + (m->vic.reg[0x18] >> 4) * 0x0400);
}

void c64_run(c64 *m, uint64_t cycles)
{
    while (cycles--) c64_tick(m);
}

/* ---------- ROMs ---------- */

static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

uint32_t c64_rom_crc(const c64 *m, int which)
{
    switch (which) {
    case 0: return crc32(m->basic, sizeof m->basic);
    case 1: return crc32(m->kernal, sizeof m->kernal);
    case 2: return crc32(m->chargen, sizeof m->chargen);
    default: return 0;
    }
}

static int load_one(const char *dir, const char *const *names, uint8_t *dst, size_t size,
                    char *found, size_t foundlen)
{
    char path[1024];
    for (; *names; names++) {
        snprintf(path, sizeof path, "%s/%s", dir, *names);
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        size_t n = fread(dst, 1, size, f);
        int extra = fgetc(f) != EOF;
        fclose(f);
        if (n == size && !extra) {
            snprintf(found, foundlen, "%s", *names);
            return 1;
        }
    }
    return 0;
}

static int is_kernal(const uint8_t *k)
{
    return (k[0x1FFC] | k[0x1FFD] << 8) >= 0xE000 && memcmp(k + 4, "CBMBASIC", 8) != 0;
}

int c64_rom_kind(const uint8_t *data, size_t len)
{
    if (!data) return C64_ROM_UNKNOWN;
    if (len == 4096) return C64_ROM_CHARGEN;
    if (len == 8192) {
        if (memcmp(data + 4, "CBMBASIC", 8) == 0) return C64_ROM_BASIC;
        return is_kernal(data) ? C64_ROM_KERNAL : C64_ROM_UNKNOWN;
    }
    if (len == 16384 && memcmp(data + 4, "CBMBASIC", 8) == 0 && is_kernal(data + 8192))
        return C64_ROM_BASIC_KERNAL;
    if (len == 16384)
        for (size_t i = 0; i + 9 <= len; i++)
            if (memcmp(data + i, "BM DOS V2", 9) == 0) return C64_ROM_DRIVE1541;
    return C64_ROM_UNKNOWN;
}

void c64_load_demo(c64 *m)
{
    memset(m->basic, 0, sizeof m->basic);
    memcpy(m->kernal, demo_kernal, sizeof m->kernal);
    memcpy(m->chargen, demo_chargen, sizeof m->chargen);
}

void c64_load_builtin_roms(c64 *m)
{
    memcpy(m->basic, builtin_basic, sizeof m->basic);
    memcpy(m->kernal, builtin_kernal, sizeof m->kernal);
    memcpy(m->chargen, builtin_chargen, sizeof m->chargen);
}

int c64_load_roms(c64 *m, const char *dir, char *err, size_t errlen,
                  char *info, size_t infolen)
{
    static const char *const basic_names[] = {
        "basic", "basic.rom", "basic.bin", "basic.901226-01.bin", NULL };
    static const char *const kernal_names[] = {
        "kernal", "kernal.rom", "kernal.bin", "kernal.901227-03.bin", NULL };
    static const char *const char_names[] = {
        "chargen", "chargen.rom", "chargen.bin", "char.bin",
        "characters.901225-01.bin", NULL };
    static const struct { const char *what; uint32_t crc; const char *name; } known[] = {
        { "BASIC",   0xF833D117u, "Original 901226-01" },
        { "KERNAL",  0xDBE3E7C7u, "Original 901227-03" },
        { "KERNAL",  0x39065497u, "Original 901227-02" },
        { "KERNAL",  0xDCE782FAu, "Original 901227-01" },
        { "CHARGEN", 0xEC4272EEu, "Original 901225-01" },
    };
    struct { const char *what; const char *const *names; uint8_t *dst; size_t size; } roms[] = {
        { "BASIC",   basic_names,  m->basic,   sizeof m->basic },
        { "KERNAL",  kernal_names, m->kernal,  sizeof m->kernal },
        { "CHARGEN", char_names,   m->chargen, sizeof m->chargen },
    };
    size_t used = 0;
    int ok = 1;
    if (err && errlen) err[0] = 0;
    if (info && infolen) info[0] = 0;
    for (size_t i = 0; i < sizeof roms / sizeof roms[0]; i++) {
        char found[256];
        if (!load_one(dir, roms[i].names, roms[i].dst, roms[i].size, found, sizeof found)) {
            if (err && errlen) {
                size_t l = strlen(err);
                snprintf(err + l, errlen - l, "%s%s missing (%zu bytes, e.g. %s/%s)",
                         l ? "; " : "", roms[i].what, roms[i].size, dir, roms[i].names[0]);
            }
            ok = 0;
            continue;
        }
        uint32_t crc = crc32(roms[i].dst, roms[i].size);
        const char *name = "unknown";
        for (size_t k = 0; k < sizeof known / sizeof known[0]; k++) {
            if (known[k].crc == crc && strcmp(known[k].what, roms[i].what) == 0) name = known[k].name;
        }
        if (info && used < infolen) {
            int w = snprintf(info + used, infolen - used, "%-8s %-26s CRC32 %08X  %s\n",
                             roms[i].what, found, crc, name);
            if (w > 0) used += (size_t)w;
        }
    }
    return ok ? 0 : -1;
}
