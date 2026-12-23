/*
 * geos.c - see geos.h
 */
#include "geos.h"

#include <string.h>

typedef struct places {
    uint8_t x, y, on;           /* zero page: x (low, high), y, bit 7 = pointer on */
    uint16_t top, bottom;       /* its limits for y */
} places;

static const places *find(const c64 *m)
{
    static const places first = { 0x31, 0x33, 0x2C, 0x3A, 0x3B },
                        later = { 0x3A, 0x3C, 0x30, 0x84B8, 0x84B9 };
    /* the end of the routine that moves the pointer to the left and right in the version of
     * 1985 without input drivers: LDX $19, STX $32, LDX $18, STX $31 */
    static const uint8_t code[] = { 0xA6, 0x19, 0x86, 0x32, 0xA6, 0x18, 0x86, 0x31 };
    const uint8_t *r = m->ram;
    if ((m->bank & 0x02) || memcmp(r + 0xC006, "GEOS BOOT", 9) != 0) return NULL;
    const places *p = r[0xC00F] >= 0x12 && r[0xC00F] <= 0x2F ? &later       /* version number */
                    : memcmp(r + 0xE8C1, code, sizeof code) == 0 ? &first : NULL;
    return p && (r[p->on] & 0x80) ? p : NULL;
}

int geos_pointer(const c64 *m, int *x, int *y)
{
    const places *p = find(m);
    if (!p) return 0;
    if (x) *x = m->ram[p->x] | m->ram[p->x + 1] << 8;
    if (y) *y = m->ram[p->y];
    return 1;
}

int geos_move_pointer(c64 *m, int x, int y)
{
    const places *p = find(m);
    if (!p || (m->cpu.p & CPU_FLAG_I)) return 0;
    if (x < 0) x = -1;
    if (x > 320) x = 320;                       /* GEOS brings x back, but not always y */
    if (y > m->ram[p->bottom]) y = m->ram[p->bottom];
    if (y < m->ram[p->top]) y = m->ram[p->top];
    m->ram[p->x] = (uint8_t)x;
    m->ram[p->x + 1] = (uint8_t)(x >> 8);
    m->ram[p->y] = (uint8_t)y;
    return 1;
}
