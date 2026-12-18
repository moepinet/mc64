/*
 * c64.c – Speicher und Banking des C64 (PAL), ROM-Laden.
 *
 * Banking ohne Modul (EXROM = GAME = 1), Leitungen vom Prozessorport $01:
 *   $A000-$BFFF  BASIC, wenn LORAM und HIRAM
 *   $D000-$DFFF  I/O (CHAREN = 1) oder Zeichensatz (CHAREN = 0),
 *                wenn LORAM oder HIRAM; sonst RAM
 *   $E000-$FFFF  KERNAL, wenn HIRAM
 * Schreibzugriffe gehen immer ins RAM, außer auf sichtbares I/O.
 * Eingänge des Ports ziehen Widerstände auf 1.
 */
#include "c64.h"

#include <stdio.h>
#include <string.h>

/* ---------- Prozessorport ---------- */

static void port_update(c64 *m)
{
    m->bank = (uint8_t)((m->port_data | (uint8_t)~m->port_ddr) & 0x07);
}

static uint8_t port_read(const c64 *m)
{
    /* Eingänge: Bits 0-2 hochgezogen, Bit 4 (Kassettentaste) = 1 = keine Taste */
    return (uint8_t)((m->port_data & m->port_ddr) | ((uint8_t)~m->port_ddr & 0x17));
}

/* ---------- VIC-II-Stummel ---------- */

static void vic_update_irq(c64 *m)
{
    cpu_set_irq(&m->cpu, C64_IRQ_VIC, (m->vic_irq & m->vic_irq_mask & 0x0F) != 0);
}

static uint8_t vic_read(const c64 *m, uint8_t r)
{
    switch (r) {
    case 0x11: return (uint8_t)((m->vic[0x11] & 0x7F) | ((m->raster & 0x100) >> 1));
    case 0x12: return (uint8_t)(m->raster & 0xFF);
    case 0x19: return (uint8_t)(0x70 | m->vic_irq
                                | ((m->vic_irq & m->vic_irq_mask & 0x0F) ? 0x80 : 0));
    case 0x1A: return (uint8_t)(0xF0 | m->vic_irq_mask);
    default:
        if (r >= 0x2F) return 0xFF;
        return m->vic[r];
    }
}

static void vic_write(c64 *m, uint8_t r, uint8_t v)
{
    switch (r) {
    case 0x11:
        m->vic[r] = v;
        m->raster_cmp = (uint16_t)((m->raster_cmp & 0xFF) | ((v & 0x80) << 1));
        break;
    case 0x12:
        m->raster_cmp = (uint16_t)((m->raster_cmp & 0x100) | v);
        break;
    case 0x19:
        m->vic_irq &= (uint8_t)~(v & 0x0F);   /* 1 schreiben = quittieren */
        vic_update_irq(m);
        break;
    case 0x1A:
        m->vic_irq_mask = v & 0x0F;
        vic_update_irq(m);
        break;
    default:
        if (r < 0x2F) m->vic[r] = v;
        break;
    }
}

static void vic_tick(c64 *m)
{
    if (++m->raster_x < C64_PAL_LINE_CYCLES) return;
    m->raster_x = 0;
    if (++m->raster >= C64_PAL_LINES) m->raster = 0;
    if (m->raster == m->raster_cmp) {
        m->vic_irq |= 0x01;
        vic_update_irq(m);
    }
}

/* ---------- I/O-Bereich $D000-$DFFF ---------- */

static uint8_t io_read(const c64 *m, uint16_t a)
{
    switch ((a >> 8) & 0x0F) {
    case 0x0: case 0x1: case 0x2: case 0x3:
        return vic_read(m, a & 0x3F);
    case 0x4: case 0x5: case 0x6: case 0x7: {
        uint8_t r = a & 0x1F;
        if (r == 0x19 || r == 0x1A) return 0xFF;   /* Paddles */
        return 0x00;                                /* SID: nur schreibbar */
    }
    case 0x8: case 0x9: case 0xA: case 0xB:
        return m->color[a & 0x3FF] & 0x0F;
    case 0xC:
        return cia_peek(&m->cia1, a & 0x0F);
    case 0xD:
        return cia_peek(&m->cia2, a & 0x0F);
    default:
        return 0xFF;                                /* I/O 1/2: offen */
    }
}

static void io_write(c64 *m, uint16_t a, uint8_t v)
{
    switch ((a >> 8) & 0x0F) {
    case 0x0: case 0x1: case 0x2: case 0x3:
        vic_write(m, a & 0x3F, v);
        break;
    case 0x4: case 0x5: case 0x6: case 0x7:
        m->sid[a & 0x1F] = v;
        break;
    case 0x8: case 0x9: case 0xA: case 0xB:
        m->color[a & 0x3FF] = v & 0x0F;
        break;
    case 0xC:
        cia_write(&m->cia1, a & 0x0F, v);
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
        m->ram[a] = v;     /* das RAM darunter bekommt den Wert ebenfalls */
        return;
    }
    if ((a >> 12) == 0xD && (m->bank & 0x03) && (m->bank & 0x04)) {
        io_write(m, a, v);
        return;
    }
    m->ram[a] = v;
}

uint8_t c64_peek(const c64 *m, uint16_t a)
{
    if (a >= 0xD000 && a < 0xE000 && (m->bank & 0x03) && (m->bank & 0x04)) {
        return io_read(m, a);
    }
    return bus_read((void *)m, a);
}

/* ---------- Ports der CIAs ---------- */

/* CIA1: Tastaturmatrix zwischen PA (Spalten) und PB (Zeilen),
 * Joystick 2 an PA, Joystick 1 an PB. Eine gedrückte Taste verbindet ihre
 * Spalten- und Zeilenleitung: ist eine davon 0, sind beide 0. */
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

/* CIA2: serieller Bus. Ausgänge PA3-5 gehen invertiert auf den Bus,
 * PA6 (CLK IN) und PA7 (DATA IN) lesen die Leitungen. Ohne Geräte zieht
 * nur der C64 selbst die Leitungen auf 0. */
static uint8_t cia2_port(void *ctx, int port, uint8_t pa, uint8_t pb)
{
    (void)ctx; (void)pb;
    if (port == 1) return 0xFF;
    return (uint8_t)(0x3F | ((pa & 0x10) ? 0 : 0x40) | ((pa & 0x20) ? 0 : 0x80));
}

/* ---------- Maschine ---------- */

void c64_init(c64 *m)
{
    memset(m, 0, sizeof *m);
    c64_reset(m);
}

void c64_reset(c64 *m)
{
    /* Einschaltmuster des RAMs: abwechselnd 64 Byte $00 und $FF */
    for (unsigned i = 0; i < sizeof m->ram; i++) m->ram[i] = (i & 0x40) ? 0xFF : 0x00;
    memset(m->color, 0, sizeof m->color);
    memset(m->vic, 0, sizeof m->vic);
    cia_init(&m->cia1, cia1_port, m);
    cia_init(&m->cia2, cia2_port, m);
    memset(m->sid, 0, sizeof m->sid);
    memset(m->keys, 0, sizeof m->keys);
    m->tod_acc = 0;
    m->port_ddr = 0;
    m->port_data = 0;
    port_update(m);
    m->raster = 0;
    m->raster_x = 0;
    m->raster_cmp = 0;
    m->vic_irq = 0;
    m->vic_irq_mask = 0;
    m->cycle = 0;
    cpu_init(&m->cpu, bus_read, bus_write, m);
}

void c64_tick(c64 *m)
{
    cpu_step(&m->cpu);
    cia_tick(&m->cia1);
    cia_tick(&m->cia2);
    vic_tick(m);
    m->tod_acc += 50;
    if (m->tod_acc >= C64_PAL_HZ) {          /* 50-Hz-Netzfrequenz */
        m->tod_acc -= C64_PAL_HZ;
        cia_tod_pulse(&m->cia1);
        cia_tod_pulse(&m->cia2);
    }
    cpu_set_irq(&m->cpu, C64_IRQ_CIA1, m->cia1.irq);
    cpu_set_nmi(&m->cpu, C64_NMI_CIA2, m->cia2.irq);
    cpu_end_cycle(&m->cpu);
    m->cycle++;
}

void c64_key(c64 *m, int key, int down)
{
    if (key < 0 || key > 63) return;
    uint8_t bit = (uint8_t)(1 << (key & 7));
    if (down) m->keys[key >> 3] |= bit; else m->keys[key >> 3] &= (uint8_t)~bit;
}

void c64_restore(c64 *m, int down)
{
    cpu_set_nmi(&m->cpu, C64_NMI_RESTORE, down);
}

void c64_joystick(c64 *m, int port, uint8_t bits)
{
    if (port == 1 || port == 2) m->joy[port - 1] = bits & 0x1F;
}

int c64_load_prg(c64 *m, const uint8_t *data, size_t len, uint16_t *start, uint16_t *end)
{
    if (len < 3) return -1;
    uint32_t s = (uint32_t)(data[0] | data[1] << 8);
    uint32_t e = s + (uint32_t)(len - 2);
    if (e > 0x10000) return -1;
    memcpy(&m->ram[s], data + 2, len - 2);
    if (s == (uint32_t)(m->ram[0x2B] | m->ram[0x2C] << 8)) {
        /* Ende des Programms = Beginn der Variablen (VARTAB, ARYTAB, STREND) */
        for (int p = 0x2D; p <= 0x31; p += 2) {
            m->ram[p] = (uint8_t)(e & 0xFF);
            m->ram[p + 1] = (uint8_t)(e >> 8);
        }
    }
    m->ram[0xAE] = (uint8_t)(e & 0xFF);       /* Ende des Ladens, wie KERNAL */
    m->ram[0xAF] = (uint8_t)(e >> 8);
    if (start) *start = (uint16_t)s;
    if (end) *end = (uint16_t)e;
    return 0;
}

uint16_t c64_screen_addr(const c64 *m)
{
    uint16_t bank = (uint16_t)((~cia_pa_out(&m->cia2) & 0x03) * 0x4000);
    return (uint16_t)(bank + (m->vic[0x18] >> 4) * 0x0400);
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
                snprintf(err + l, errlen - l, "%s%s fehlt (%zu Byte, z. B. %s/%s)",
                         l ? "; " : "", roms[i].what, roms[i].size, dir, roms[i].names[0]);
            }
            ok = 0;
            continue;
        }
        uint32_t crc = crc32(roms[i].dst, roms[i].size);
        const char *name = "unbekannt";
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
