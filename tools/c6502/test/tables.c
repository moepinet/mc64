/* tables.c - cases in which the optimizer has once been wrong */
#include <stdint.h>
#include <string.h>
#ifdef HOST
#include <stdio.h>
#define OUT(x) printf("%02x\n", (unsigned)(uint8_t)(x))
#else
#define OUT(x) (*(volatile uint8_t *)0xDF00 = (uint8_t)(x))
#endif

typedef struct { uint8_t a, b; uint16_t c; uint8_t rest[6]; } thing;

static const uint8_t code[16] = {10, 11, 18, 19, 14, 15, 22, 23, 9, 25, 26, 27, 13, 29, 30, 21};
static uint8_t in[4] = {0x08, 0x5A, 0xC3, 0x7E}, out[5], back[8];
static uint8_t modes[8], used[4];
static thing things[3];

/* the same table twice, with another index */
static uint8_t pair(uint8_t x) { return code[x >> 4] ^ code[x & 15]; }

static void encode(void)
{
    uint8_t h, l;
    h = code[in[0] >> 4];
    l = code[in[0] & 15];
    out[0] = (uint8_t)(h << 3 | l >> 2);
    h = code[in[1] >> 4];
    out[1] = (uint8_t)(l << 6 | h << 1);
    l = code[in[1] & 15];
    out[1] |= l >> 4;
    h = code[in[2] >> 4];
    out[2] = (uint8_t)(l << 4 | h >> 1);
    l = code[in[2] & 15];
    out[3] = (uint8_t)(h << 7 | l << 2);
    h = code[in[3] >> 4];
    out[3] |= h >> 3;
    out[4] = (uint8_t)(h << 5 | code[in[3] & 15]);
}

/* small functions in small functions, with an early way out */
static uint8_t is_free(uint8_t b)
{
    if (used[b] == 2 && !modes[0])
        used[b] = 0;
    return !used[b];
}

static int take(int from_top)
{
    for (uint8_t i = 0; i < 4; i++) {
        uint8_t b = from_top ? 3 - i : (i + 1) & 3;
        if (!is_free(b))
            continue;
        used[b] = 1;
        return b;
    }
    return -1;
}

static int take_two(void)
{
    int a = take(0), b = 0;
    if (a >= 0 && (b = take(1)) < 0) {
        used[a] = 0;
        a = -1;
    }
    return a < 0 ? -1 : a * 16 + b;
}

/* memset and memcpy with addresses that are only known at run time */
static void empty(thing *t, uint8_t n) { memset(t, n, sizeof *t); }
static void copy(thing *to, const thing *from) { *to = *from; }

/* the sum of a page through a pointer; the index comes back to 0 */
static uint8_t page_sum(const uint8_t *p)
{
    uint8_t sum = 0, i = 0;
    do
        sum ^= p[i];
    while (++i);
    return sum;
}

static uint8_t page[256];

#ifndef HOST
#pragma noinline clear_v
static void clear_v(void) { asm("clv"); }
#endif

int main(void)
{
    for (int i = 0; i < 256; i += 17)
        OUT(pair((uint8_t)i));
    OUT(pair(0x3C));
    OUT(pair(0xC3));
    encode();
    for (uint8_t i = 0; i < 5; i++)
        OUT(out[i]);
    in[0] = 0x07;
    in[3] = 0x01;
    encode();
    for (uint8_t i = 0; i < 5; i++)
        OUT(out[i]);
    used[1] = 2;
    for (uint8_t i = 0; i < 4; i++) {
        OUT(take_two());
        if (i == 2) {
            modes[0] = 1;
            used[3] = 2;
            used[0] = 0;
        }
    }
    for (uint8_t i = 0; i < 4; i++)
        OUT(used[i]);
    empty(&things[0], 0x11);
    things[0].c = 0x1234;
    copy(&things[2], &things[0]);
    empty(&things[page[3]], 0x22);
    copy(&things[1 + page[9]], &things[0]);
    things[1].b++;
    for (uint8_t i = 0; i < 3; i++) {
        OUT(things[i].a);
        OUT(things[i].b);
        OUT(things[i].c);
        OUT(things[i].c >> 8);
        OUT(things[i].rest[5]);
    }
    for (int i = 0; i < 256; i++)
        page[i] = (uint8_t)(i * 7 + (i >> 3));
    OUT(page_sum(page));
#ifndef HOST
    /* V is an input line in a disk drive: the compiler must not remove these */
    asm("lda #$64; pha; plp");                    /* V and I set, no decimal mode */
    clear_v();
    asm("bvc a; lda #1; sta {back}; a: nop");
#endif
    OUT(back[0]);
#ifndef HOST
    *(volatile uint8_t *)0xDF01 = 0;
#endif
    return 0;
}
