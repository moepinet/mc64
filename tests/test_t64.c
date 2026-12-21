/*
 * test_t64.c – tape images without a C64: signatures, directory, padding
 * in names, wrong end addresses, free slots, name search as on tape.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "t64.h"

static int errors;

static void check(int ok, const char *what)
{
    printf("%-58s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) errors++;
}

/* Image with room for slots entries; files are added with add() */
typedef struct {
    uint8_t buf[4096];
    size_t len;
    int slots;
} image;

static void start(image *t, const char *sig, int slots, const char *tape)
{
    memset(t, 0, sizeof *t);
    memcpy(t->buf, sig, strlen(sig));
    t->buf[0x20] = 0x00;
    t->buf[0x21] = 0x01;
    t->buf[0x22] = (uint8_t)slots;
    memset(t->buf + 0x28, ' ', 24);
    memcpy(t->buf + 0x28, tape, strlen(tape));
    t->slots = slots;
    t->len = 64 + 32 * (size_t)slots;
}

static void add(image *t, int slot, const char *name, uint8_t pad, uint16_t start, uint16_t end,
                size_t size)
{
    uint8_t *d = t->buf + 64 + 32 * slot;
    d[0] = 1;
    d[1] = 0x82;
    d[2] = (uint8_t)(start & 0xFF);
    d[3] = (uint8_t)(start >> 8);
    d[4] = (uint8_t)(end & 0xFF);
    d[5] = (uint8_t)(end >> 8);
    uint32_t off = (uint32_t)t->len;
    d[8] = (uint8_t)(off & 0xFF);
    d[9] = (uint8_t)(off >> 8);
    memset(d + 16, pad, 16);
    memcpy(d + 16, name, strlen(name));
    for (size_t i = 0; i < size; i++) t->buf[t->len++] = (uint8_t)(i * 3 + slot);
}

int main(void)
{
    image t;
    t64_entry dir[T64_MAX_ENTRIES];
    char name[32];

    check(t64_dir((const uint8_t *)"not a tape", 10, dir, 8) == -1, "short data: not a tape");
    uint8_t zero[200] = { 0 };
    check(t64_dir(zero, sizeof zero, dir, 8) == -1, "no signature: not a tape");

    start(&t, "C64 tape image file", 4, "TESTBAND");
    check(t64_dir(t.buf, t.len, dir, 8) == -1, "tape without programs: rejected");
    add(&t, 0, "HALLO", ' ', 0x0801, 0x0801 + 100, 100);
    add(&t, 2, "SPIEL TEIL2", 0xA0, 0xC000, 0xC000 + 50, 50);
    int n = t64_dir(t.buf, t.len, dir, 8);
    check(n == 2, "two programs, free slot in between skipped");
    check(dir[0].start == 0x0801 && dir[0].size == 100 && dir[0].offset == 64 + 4 * 32,
          "first program: start, size, offset");
    check(dir[0].name_len == 5 && memcmp(dir[0].name, "HALLO", 5) == 0, "name without space padding");
    check(dir[1].name_len == 11 && memcmp(dir[1].name, "SPIEL TEIL2", 11) == 0 && dir[1].start == 0xC000 &&
          dir[1].size == 50, "second program, name without $A0 padding");
    check(t64_tape_name(t.buf, t.len, name, sizeof name) && strcmp(name, "TESTBAND") == 0, "tape name");

    check(t64_find(dir, n, NULL, 0) == 0, "empty name: first program");
    check(t64_find(dir, n, (const uint8_t *)"SPIEL", 5) == 1, "start of a name finds it (tape)");
    check(t64_find(dir, n, (const uint8_t *)"SP?EL*", 6) == 1, "? and * as on disk");
    check(t64_find(dir, n, (const uint8_t *)"HALLO WELT", 10) == -1, "longer name: not found");
    check(t64_find(dir, n, (const uint8_t *)"X", 1) == -1, "other name: not found");

    /* wrong end addresses: too large ($C3C6 is common), or before the start */
    start(&t, "C64S tape file", 2, "");
    add(&t, 0, "A", ' ', 0x0801, 0xC3C6, 300);
    add(&t, 1, "B", ' ', 0x1000, 0x0FFF, 40);
    n = t64_dir(t.buf, t.len, dir, 8);
    check(n == 2 && dir[0].size == 300 && dir[1].size == 40, "wrong end addresses: size from the offsets");
    check(t64_tape_name(t.buf, t.len, name, sizeof name) && name[0] == 0, "empty tape name");

    /* directory says 0 entries but has one (seen in the wild); offset outside */
    start(&t, "C64 tape image file", 1, "NULL");
    add(&t, 0, "EINS", ' ', 0x0801, 0x0811, 16);
    t.buf[0x22] = 0;
    check(t64_dir(t.buf, t.len, dir, 8) == 1 && dir[0].size == 16, "0 entries in the header: first slot read");
    t.buf[64 + 9] = 0x40;
    check(t64_dir(t.buf, t.len, dir, 8) == -1, "data offset outside the image: skipped");

    /* program would run past $FFFF: cut at the end of memory */
    start(&t, "C64 tape image file", 1, "");
    add(&t, 0, "OBEN", ' ', 0xFFF0, 0x0000, 40);
    check(t64_dir(t.buf, t.len, dir, 8) == 1 && dir[0].size == 16, "cut at the end of memory");

    printf("%d failed\n", errors);
    return errors != 0;
}
