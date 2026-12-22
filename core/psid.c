/*
 * psid.c – play SID music files, see psid.h.
 */
#include "psid.h"

#include <string.h>

static unsigned be16(const uint8_t *p)
{
    return (unsigned)(p[0] << 8 | p[1]);
}

static void text(char *out, const uint8_t *in)
{
    int n = 0;
    for (int i = 0; i < 32 && in[i]; i++) {
        uint8_t c = in[i];
        out[n++] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = 0;
}

int psid_parse(const uint8_t *data, size_t len, psid_info *info)
{
    if (!data || len < 0x7C || (memcmp(data, "PSID", 4) != 0 && memcmp(data, "RSID", 4) != 0))
        return -1;
    memset(info, 0, sizeof *info);
    info->rsid = data[0] == 'R';
    info->version = (int)be16(data + 4);
    unsigned off = be16(data + 6);
    if (off < 0x76 || off + 2 > len) return -1;
    unsigned load = be16(data + 8);
    const uint8_t *body = data + off;
    size_t blen = len - off;
    if (load == 0) {                    /* load address precedes the data */
        load = (unsigned)(body[0] | body[1] << 8);
        blen -= 2;
    }
    if (load + blen > 0x10000 || blen == 0) return -1;
    info->load = (uint16_t)load;
    info->end = (uint16_t)(load + blen);
    info->init = (uint16_t)be16(data + 10);
    if (info->init == 0) info->init = info->load;
    info->play = (uint16_t)be16(data + 12);
    info->songs = (int)be16(data + 14);
    info->start_song = (int)be16(data + 16);
    if (info->songs < 1) info->songs = 1;
    if (info->start_song < 1 || info->start_song > info->songs) info->start_song = 1;
    info->speed = (uint32_t)data[18] << 24 | (uint32_t)data[19] << 16 | (uint32_t)data[20] << 8 | data[21];
    text(info->name, data + 0x16);
    text(info->author, data + 0x36);
    text(info->released, data + 0x56);
    if (info->version >= 2 && off >= 0x7C) {
        info->basic = info->rsid && (data[0x77] & 0x02);
        info->ntsc = ((data[0x77] >> 2) & 3) == 2;
    }
    return 0;
}

/* Value for $01 so that the routine at addr is visible (I/O stays on,
 * unless the routine itself lies under the I/O area) */
static uint8_t bank_for(uint16_t addr)
{
    if (addr < 0xA000) return 0x37;
    if (addr < 0xD000) return 0x36;
    if (addr < 0xE000) return 0x34;
    return 0x35;
}

static int overlaps(unsigned a, unsigned len, const psid_info *i)
{
    return a < i->end && a + len > i->load;
}

int c64_play_psid(c64 *m, const uint8_t *data, size_t len, int song)
{
    psid_info info;
    if (psid_parse(data, len, &info) != 0 || info.basic) return -1;
    if (song < 1 || song > info.songs) song = info.start_song;

    /* data straight into RAM, also under the ROMs */
    unsigned off = be16(data + 6);
    const uint8_t *body = data + off + (be16(data + 8) == 0 ? 2 : 0);
    memcpy(&m->ram[info.load], body, (size_t)(info.end - info.load));

    /* room for the driver (at most 96 bytes) */
    enum { DRIVER_LEN = 96 };
    unsigned drv = 0;
    if (info.version >= 2 && off >= 0x7C && data[0x78] != 0 && data[0x78] != 0xFF && data[0x79] >= 1)
        drv = (unsigned)data[0x78] << 8;
    static const unsigned spots[] = { 0x0334, 0xC000, 0xCF00, 0x0200, 0x8000, 0x4000 };
    for (size_t i = 0; !drv && i < sizeof spots / sizeof spots[0]; i++)
        if (!overlaps(spots[i], DRIVER_LEN, &info)) drv = spots[i];
    if (!drv) return -1;

    int bit = song - 1 < 32 ? song - 1 : 31;
    int cia = info.rsid || ((info.speed >> bit) & 1);
    int own_irq = info.rsid || info.play == 0;      /* song sets up its own interrupt */

    uint8_t code[DRIVER_LEN];
    unsigned n = 0;
#define B(x) (code[n++] = (uint8_t)(x))
#define W(x) (B((x) & 0xFF), B((x) >> 8))
    B(0x78);                                        /* SEI */
    if (!own_irq) {
        if (!cia) {
            B(0xA9); B(0x7F); B(0x8D); W(0xDC0D);   /* CIA1 interrupts off */
            B(0xAD); W(0xDC0D);
        }
        unsigned irq_lo = n + 1, irq_hi;            /* fill in the address of irq below */
        B(0xA9); B(0x00); B(0x8D); W(0x0314);
        irq_hi = n + 1;
        B(0xA9); B(0x00); B(0x8D); W(0x0315);
        if (!cia) {
            B(0xA9); B(0x00); B(0x8D); W(0xD012);   /* raster IRQ in line 0, 50 Hz */
            B(0xA9); B(0x01); B(0x8D); W(0xD01A);
            B(0x8D); W(0xD019);
        }
        B(0xA9); B(bank_for(info.init)); B(0x85); B(0x01);
        B(0xA9); B(song - 1);                       /* LDA #song */
        B(0x20); W(info.init);                      /* JSR init */
        B(0xA9); B(0x37); B(0x85); B(0x01);
        B(0x58);                                    /* CLI */
        unsigned loop = drv + n;
        B(0x4C); W(loop);                           /* JMP * */
        unsigned irq = drv + n;
        code[irq_lo] = (uint8_t)(irq & 0xFF);
        code[irq_hi] = (uint8_t)(irq >> 8);
        if (cia) { B(0xAD); W(0xDC0D); }            /* acknowledge CIA */
        else { B(0xA9); B(0x01); B(0x8D); W(0xD019); }  /* acknowledge raster */
        B(0xA9); B(bank_for(info.play)); B(0x85); B(0x01);
        B(0x20); W(info.play);                      /* JSR play */
        B(0xA9); B(0x37); B(0x85); B(0x01);
        B(0x4C); W(0xEA81);                         /* restore registers, RTI */
    } else {
        B(0xA9); B(bank_for(info.init)); B(0x85); B(0x01);
        B(0xA9); B(song - 1);
        B(0x20); W(info.init);
        if (!info.rsid) { B(0xA9); B(0x37); B(0x85); B(0x01); }
        B(0x58);
        unsigned loop = drv + n;
        B(0x4C); W(loop);
    }
#undef B
#undef W
    memcpy(&m->ram[drv], code, n);

    /* silence SID, acknowledge raster IRQ, then jump to the driver */
    for (uint8_t r = 0; r < 0x19; r++) sid_write(&m->sid, r, 0);
    m->vic.irq_latch = 0;
    c64_poke(m, 0x0000, 0x2F);
    c64_poke(m, 0x0001, 0x37);
    cpu_set_pc(&m->cpu, (uint16_t)drv);
    return 0;
}
