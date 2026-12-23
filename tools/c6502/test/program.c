/* program.c - what the random programs do not have: structures, pointers, recursion,
 * function pointers, strings, assembler, structures of arrays */
#include <stdint.h>
#include <string.h>
#ifdef HOST
#include <stdio.h>
#define OUT(x) printf("%02x\n", (unsigned)(uint8_t)(x))
#else
#define OUT(x) (*(volatile uint8_t *)0xDF00 = (uint8_t)(x))
#endif
#define OUT2(x) { uint16_t o_ = (uint16_t)(x); OUT(o_); OUT(o_ >> 8); }

typedef struct { uint8_t kind; uint16_t size; uint8_t name[5]; } entry;
typedef struct node { uint8_t value; struct node *next; } node;
typedef struct { uint8_t track, sector; uint16_t at; uint8_t used; } slot;
#pragma split slot

static entry list[6];
static node nodes[10];
static slot slots[5];
static uint8_t text[40];
static const char *const words[4] = {"LOAD", "SAVE", "VERIFY", "X"};
static const uint16_t powers[6] = {1, 10, 100, 1000, 10000, 60000};
enum { A = 3, B, C = A * B };

static uint16_t factorial(uint8_t n) { return n < 2 ? 1 : (uint16_t)(n * factorial(n - 1)); }

static uint8_t depth(const node *n) { return n ? (uint8_t)(1 + depth(n->next)) : 0; }

static uint16_t add(uint16_t a, uint16_t b) { return a + b; }
static uint16_t sub(uint16_t a, uint16_t b) { return a - b; }
static uint16_t mul(uint16_t a, uint16_t b) { return (uint16_t)(a * b); }
static uint16_t (*const operations[3])(uint16_t, uint16_t) = {add, sub, mul};

static uint8_t *append(uint8_t *to, const char *s)
{
    while (*s)
        *to++ = (uint8_t)*s++;
    return to;
}

static uint8_t *number(uint8_t *to, uint16_t n)
{
    uint8_t digits[5], k = 0;
    do {
        digits[k++] = '0' + n % 10;
        n /= 10;
    } while (n);
    while (k)
        *to++ = digits[--k];
    return to;
}

static void sort(uint8_t *a, uint8_t n)
{
    for (uint8_t i = 1; i < n; i++) {
        uint8_t x = a[i], j = i;
        while (j && a[j - 1] > x) {
            a[j] = a[j - 1];
            j--;
        }
        a[j] = x;
    }
}

static slot *free_slot(uint8_t track)
{
    for (slot *s = slots; s < slots + 5; s++)
        if (!s->used) {
            s->used = 1;
            s->track = track;
            s->at = (uint16_t)(track * 300);
            return s;
        }
    return 0;
}

static int find(const entry *e, uint8_t kind)
{
    for (int i = 0; i < 6; i++)
        if (e[i].kind == kind)
            return i;
    return -1;
}

static uint8_t top(uint16_t x)
{
#ifdef HOST
    return x >> 8;
#else
    uint8_t r;
    asm("lda {x}+1; sta {r}");
    return r;
#endif
}

static uint8_t steps(uint16_t n)
{
    uint8_t k = 0;
again:
    if (n == 1)
        return k;
    n = n & 1 ? (uint16_t)(3 * n + 1) : n / 2;
    k++;
    goto again;
}

int main(void)
{
    memset(list, 0, sizeof list);
    memset(slots, 0, sizeof slots);
    for (uint8_t i = 0; i < 6; i++) {
        entry *e = &list[i];
        e->kind = (uint8_t)(i * i);
        e->size = powers[i];
        memcpy(e->name, "ABCDE", 5);
        e->name[i % 5] = '*';
    }
    for (uint8_t i = 0; i < 6; i++) {
        OUT(list[i].kind);
        OUT2(list[i].size);
        for (uint8_t j = 0; j < 5; j++)
            OUT(list[i].name[j]);
    }
    list[2] = list[4];
    OUT(memcmp(&list[2], &list[4], sizeof(entry)) == 0);
    OUT(memcmp(&list[2], &list[3], sizeof(entry)) < 0);
    OUT(find(list, 25));
    OUT(find(list, 26));
    node *head = 0;
    for (uint8_t i = 0; i < 10; i++) {
        nodes[i].value = i;
        nodes[i].next = head;
        head = &nodes[i];
    }
    for (node *n = head; n; n = n->next)
        OUT(n->value);
    OUT(depth(head));
    OUT2(factorial(8));
    for (uint8_t i = 0; i < 3; i++)
        OUT2(operations[i](1234, 77));
    uint8_t *p = text;
    for (uint8_t i = 0; i < 4; i++)
        p = append(p, words[i]);
    p = number(p, 0);
    p = number(p, 65535);
    p = number(p, 1984);
    OUT(p - text);
    *p = 0;
    OUT(strlen((char *)text));
    sort(text, (uint8_t)(p - text));
    for (uint8_t *q = text; q < p; q++)
        OUT(*q);
    slot *s = free_slot(18);
    slot *t = free_slot(35);
    OUT(s != t);
    OUT(s->track);
    OUT2(t->at);
    s->used = 0;
    t = free_slot(200);
    OUT(s == t);
    OUT2(s->at);
    for (uint8_t i = 0; i < 6; i++)
        OUT(free_slot(i) != 0);
    OUT(top(0xABCD));
    for (uint16_t i = 1; i < 30; i++)
        OUT(steps(i));
    OUT(C);
    int8_t x = -5;
    OUT(x >> 1);
    OUT(x < 3);
    OUT((uint8_t)x < 3);
    uint32_t big = 1000000;
    big = big * 7 / 3 + 5;
    OUT(big);
    OUT(big >> 8);
    OUT(big >> 16);
    OUT(sizeof(entry) + sizeof(node) * 0);
    switch (list[1].size) {
    case 1:
        OUT(1);
    case 10:
        OUT(2);
    case 60000:
        OUT(3);
        break;
    default:
        OUT(4);
    }
#ifndef HOST
    *(volatile uint8_t *)0xDF01 = 0;
    for (;;)
        ;
#endif
    return 0;
}
