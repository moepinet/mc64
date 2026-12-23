/* demo.c - a small C program for the C64: prime numbers, a sorted list, a CRC and stars */
#include <stdint.h>
#include <string.h>

#define SCREEN ((uint8_t *)0x0400)
#define COLOR ((uint8_t *)0xD800)

typedef struct { const char *name; uint16_t year; } machine;

static const machine list[] = {
    { "C64", 1982 }, { "PET", 1977 }, { "VIC 20", 1980 }, { "C128", 1985 }, { "PLUS/4", 1984 }, { "AMIGA", 1985 },
};
#define COUNT (sizeof list / sizeof *list)

static uint8_t sieve[1000];

static void put(char c) { asm("lda {c}; jsr $FFD2"); }
static void text(const char *s) { while (*s) put(*s++); }

static void number(uint16_t n)
{
    if (n > 9) number(n / 10);
    put('0' + n % 10);
}

static uint16_t primes(void)
{
    uint16_t n = 0;
    memset(sieve, 1, sizeof sieve);
    for (uint16_t i = 2; i < sizeof sieve; i++) {
        if (!sieve[i]) continue;
        n++;
        for (uint16_t k = i + i; k < sizeof sieve; k += i) sieve[k] = 0;
    }
    return n;
}

static int by_year(const machine *a, const machine *b) { return (int)a->year - (int)b->year; }
static int by_name(const machine *a, const machine *b)
{
    const char *p = a->name, *q = b->name;
    while (*p && *p == *q) p++, q++;
    return *p - *q;
}

static void sort(const machine **a, uint8_t n, int (*compare)(const machine *, const machine *))
{
    for (uint8_t i = 1; i < n; i++) {
        const machine *x = a[i];
        uint8_t k = i;
        for (; k && compare(a[k - 1], x) > 0; k--) a[k] = a[k - 1];
        a[k] = x;
    }
}

static uint32_t crc(const uint8_t *p, uint16_t n)
{
    uint32_t c = 0xFFFFFFFF;
    while (n--) {
        c ^= *p++;
        for (uint8_t i = 0; i < 8; i++) c = c & 1 ? c >> 1 ^ 0xEDB88320 : c >> 1;
    }
    return ~c;
}

static void hex(uint32_t n)
{
    for (uint8_t i = 0; i < 8; i++, n <<= 4) put("0123456789ABCDEF"[n >> 28]);
}

int main(void)
{
    const machine *sorted[COUNT];
    put(147);
    text("HELLO FROM C\r\rPRIMES BELOW 1000: ");
    number(primes());
    for (uint8_t i = 0; i < COUNT; i++) sorted[i] = &list[i];
    for (uint8_t round = 0; round < 2; round++) {
        sort(sorted, COUNT, round ? by_name : by_year);
        text(round ? "\r\rBY NAME:" : "\r\rBY YEAR:");
        for (uint8_t i = 0; i < COUNT; i++) {
            put(' ');
            text(sorted[i]->name);
            if (!round) { put(' '); number(sorted[i]->year); }
        }
    }
    text("\r\rCRC32 OF 123456789: ");
    hex(crc((const uint8_t *)"123456789", 9));
    put('\r');
    for (uint8_t i = 0; i < 40; i++) {
        uint8_t y = i < 20 ? i / 3 : (39 - i) / 3;
        SCREEN[(16 + y) * 40 + i] = 42;
        COLOR[(16 + y) * 40 + i] = 1 + i % 15;
    }
    return 7;
}
