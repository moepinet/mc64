/*
 * datasette.c - see datasette.h.
 */
#include "datasette.h"

#include <stdlib.h>
#include <string.h>

enum { HEADER = 20, GAP = 65536, LONGEST = 0xFFFFFF, OVERFLOW = 256 * 8 };

static const char SIGN[] = "C64-TAPE-RAW";

int datasette_insert(datasette *t, const uint8_t *tap, size_t len)
{
    if (tap && (len < HEADER || memcmp(tap, SIGN, 12) || tap[12] > 1)) return -1;
    size_t n = tap ? len : HEADER;
    uint8_t *copy = calloc(1, n + GAP);
    if (!copy) return -2;
    if (tap) memcpy(copy, tap, n);
    else {
        memcpy(copy, SIGN, 12);
        copy[12] = 1;
    }
    datasette_eject(t);
    t->tap = copy;
    t->len = n;
    t->size = n + GAP;
    t->pos = t->old = HEADER;
    return 0;
}

void datasette_eject(datasette *t)
{
    free(t->tap);
    memset(t, 0, sizeof *t);
}

/* no gap between the two parts any more */
static void join(datasette *t)
{
    if (t->old == t->pos) return;
    memmove(t->tap + t->pos, t->tap + t->old, t->len - t->old);
    t->len -= t->old - t->pos;
    t->old = t->pos;
}

const uint8_t *datasette_file(datasette *t, size_t *len)
{
    if (!t->tap) return NULL;
    join(t);
    uint32_t n = (uint32_t)(t->len - HEADER);
    for (int i = 0; i < 4; i++) t->tap[16 + i] = (uint8_t)(n >> 8 * i);
    *len = t->len;
    return t->tap;
}

void datasette_button(datasette *t, int button)
{
    if (!t->tap) return;
    join(t);
    t->button = (uint8_t)button;
    t->left = t->since = t->over = 0;
}

void datasette_rewind(datasette *t)
{
    datasette_button(t, TAPE_STOP);
    t->pos = t->old = HEADER;
    t->moved = 0;
}

/* length of the pulse in front of the head, 0 = end of the tape; it goes on to the next one */
static uint32_t next_pulse(datasette *t, size_t *at)
{
    if (*at >= t->len) return 0;
    uint8_t b = t->tap[(*at)++];
    if (b) return b * 8u;
    if (!t->tap[12]) return OVERFLOW;
    if (*at + 3 > t->len) { *at = t->len; return 0; }
    uint32_t n = t->tap[*at] | (uint32_t)t->tap[*at + 1] << 8 | (uint32_t)t->tap[*at + 2] << 16;
    *at += 3;
    return n ? n : 1;
}

static void record(datasette *t, uint32_t cycles)
{
    /* what has been on this piece of the tape is gone */
    t->over += cycles;
    for (;;) {
        size_t next = t->old;
        uint32_t n = next_pulse(t, &next);
        if (!n || n > t->over) break;
        t->over -= n;
        t->old = next;
    }
    if (t->old >= t->len) t->over = 0;
    if (t->old - t->pos < 4) {                      /* more room between the two parts */
        if (t->size - t->len < GAP) {
            uint8_t *more = realloc(t->tap, t->size * 2);
            if (!more) return;
            t->tap = more;
            t->size *= 2;
        }
        memmove(t->tap + t->old + GAP / 2, t->tap + t->old, t->len - t->old);
        t->old += GAP / 2;
        t->len += GAP / 2;
    }
    uint32_t n = (cycles + 4) / 8;
    if (n > 0 && n < 256) t->tap[t->pos++] = (uint8_t)n;
    else {
        t->tap[t->pos++] = 0;
        if (t->tap[12]) for (int i = 0; i < 3; i++) t->tap[t->pos++] = (uint8_t)(cycles >> 8 * i);
    }
    t->changed = 1;
}

int datasette_tick(datasette *t, int motor_on, int write)
{
    int fell = !t->write && write;                  /* what is recorded comes back upside down */
    t->write = (uint8_t)write;
    if (!motor_on || t->button == TAPE_STOP) return 0;
    t->moved++;
    if (t->button == TAPE_RECORD) {
        if (t->since < LONGEST) t->since++;
        if (fell) {
            record(t, t->since);
            t->since = 0;
        }
        return 0;
    }
    if (!t->left) t->left = next_pulse(t, &t->old), t->pos = t->old;
    return t->left && --t->left == 0;
}
