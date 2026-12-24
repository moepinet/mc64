/* program.c - what the random programs do not have: structures, pointers, recursion,
 * function pointers, strings, assembler, structures of arrays, and the usual ways to
 * write them: results through pointers, a swap through a local structure, tables of
 * functions. handler() is for a run with interrupts (program.py): it calls the same
 * functions, also through the same table, and main() must print the same as without it. */
#include <stdbool.h>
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

/* ---------- results through pointers ---------- */

typedef struct { uint8_t a; uint16_t b; uint8_t c[4]; int16_t d; } rec;
typedef struct { rec r[2]; uint8_t n; rec *p; } box;
typedef uint16_t (*fn)(uint16_t);

static rec recs[5];
static box boxes[2];

static uint8_t hundreds(uint16_t n, uint8_t *tens, uint8_t *ones)
{
    *tens = (uint8_t)(n / 10 % 10);
    *ones = (uint8_t)(n % 10);
    return (uint8_t)(n / 100);
}

static int32_t many(uint8_t a, int16_t b, uint32_t c, const rec *d, uint8_t *h)
{
    *h = (uint8_t)(a + d->a);
    return (int32_t)c - b + d->b - a;
}

/* called once, so they are put in place of their calls: the addresses of t, o and h have to follow */
static void digits(uint16_t n)
{
    uint8_t t, o;
    OUT(hundreds(n, &t, &o));
    OUT(t);
    OUT(o);
    OUT(hundreds((uint16_t)(n + 111), &t, &o));
    OUT(t + o);
}

static void sums(void)
{
    uint8_t h;
    int32_t v = many(200, -300, 100000, &recs[1], &h);
    OUT(v);
    OUT(v >> 8);
    OUT(v >> 16);
    OUT(h);
    v = many(recs[2].a, recs[2].d, 70000, recs + 3, &h);
    OUT2(v);
    OUT(h);
}

static void count(uint8_t *n) { (*n)++; }
static void count3(uint8_t *n) { count(n); count(n); count(n); }

static uint8_t counted(void)
{
    uint8_t n = 40, *p = &n;
    count3(&n);
    count(p);
    *p += n;
    return n;
}

static uint8_t first_digit(uint16_t n)
{
    uint8_t *const places[2] = {0, 0};          /* not a constant table if it held the address of a local variable */
    uint8_t t, o, *both[2] = {&t, &o};
    hundreds(n, both[0], both[1]);
    return (uint8_t)(*both[0] * 10 + o + (places[1] != 0));
}

/* ---------- structures with arrays in them ---------- */

static void fill(rec *r, uint8_t n)
{
    for (uint8_t i = 0; i < n; i++, r++) {
        r->a = (uint8_t)(i + 1);
        r->b = (uint16_t)(i * 1000u + 7);
        for (uint8_t j = 0; j < 4; j++)
            r->c[j] = (uint8_t)(i * 16 + j);
        r->d = (int16_t)(-(int16_t)i * 300);
    }
}

static void swap(rec *x, rec *y)
{
    rec t = *x;
    *x = *y;
    *y = t;
}

static void rotate(void)
{
    rec first = recs[0], copy;
    for (uint8_t i = 0; i < 4; i++)
        recs[i] = recs[i + 1];
    copy = first;
    copy.c[1] ^= 0x80;
    recs[4] = copy;
}

/* C works out where a structure is only once, also if it is copied member by member */
static void pick(void)
{
    uint8_t i = 0;
    rec t = recs[i++];
    recs[i++] = t;
    OUT(i);
    t = recs[t.a & 3];
    OUT(t.a);
    recs[4].a = 2;
    recs[recs[4].a + 2] = t;
    OUT(recs[4].a + recs[4].c[1]);
}

static uint16_t total(const rec *r, const rec *end)
{
    uint16_t s = 0;
    for (; r != end; r++)
        s += r->a + r->b + r->c[0] + r->c[3] + (uint16_t)r->d;
    return s;
}

static void show(const rec *r)
{
    OUT(r->a);
    OUT2(r->b);
    for (uint8_t j = 0; j < 4; j++)
        OUT(r->c[j]);
    OUT2(r->d);
}

static void in_boxes(void)
{
    box local;
    boxes[1].r[0] = recs[3];
    boxes[1].r[1] = recs[0];
    boxes[1].n = 1;
    boxes[1].p = &boxes[1].r[1];
    boxes[0] = boxes[1];
    local = boxes[0];                           /* structures in a structure, to a local one and back */
    local.r[0].c[2]++;
    local.r[local.n] = *local.p;
    local.r[1].c[3] += 5;
    boxes[0] = local;
    show(&boxes[0].r[0]);
    show(&boxes[0].r[1]);
    show(boxes[1].p);
    OUT(boxes[0].p == boxes[1].p);
    OUT(local.n);
}

/* first values: what has none is zero */
static uint16_t firsts(void)
{
    rec one = {7}, two = {1, 2, {3, 4}};
    box b = {0};
    uint16_t w[5] = {300, 400}, s = 0;
    for (uint8_t i = 0; i < 4; i++)
        s += one.c[i] + two.c[i] * 16 + b.r[1].c[i];
    for (uint8_t i = 0; i < 5; i++)
        s += w[i];
    return (uint16_t)(s + one.a + one.d + two.b + b.n + (b.p == 0));
}

/* ---------- functions that call themselves ---------- */

static void hanoi(uint8_t n, uint8_t from, uint8_t to, uint8_t over, uint16_t *moves)
{
    if (!n)
        return;
    hanoi((uint8_t)(n - 1), from, over, to, moves);
    *moves += from * 4 + to;
    hanoi((uint8_t)(n - 1), over, to, from, moves);
}

static uint8_t longest(const node *n, uint8_t *sum)
{
    uint8_t rest;
    if (!n)
        return 0;
    *sum += n->value;
    rest = longest(n->next, sum);
    return (uint8_t)(rest + (n->value & 1));
}

/* an array of its own that it needs after the call: it goes to the stack */
static uint16_t weights(uint8_t n, uint8_t k)
{
    uint16_t w[2];
    w[0] = powers[n] + k;
    w[1] = k;
    if (!n)
        return 1;
    for (uint8_t i = 0; i < 2; i++)
        w[i] += weights((uint8_t)(n - 1), i) + w[i ^ 1];
    return w[0] ^ w[1];
}

/* ---------- tables of functions ---------- */

static uint16_t inc(uint16_t x) { return x + 1; }
static uint16_t twice(uint16_t x) { return (uint16_t)(x * 2); }
static uint16_t apply(fn f, uint16_t x, uint8_t n)
{
    while (n--)
        x = f(x);
    return x;
}
static uint16_t thrice(uint16_t x) { return apply(inc, x, 3); }    /* apply() comes to itself through the pointer */
static uint16_t later(uint16_t x) { return x > 2000 ? x : apply(later, (uint16_t)(x + 700), 1); }
static const fn functions[4] = {inc, twice, thrice, later};
static const struct { const char *name; fn f; } commands[3] = {{"INC", inc}, {"TWICE", twice}, {"LATER", later}};
static fn chosen;

static uint16_t command(uint8_t key, uint16_t x)
{
    for (uint8_t i = 0; i < 3; i++)
        if (commands[i].name[0] == key)
            return commands[i].f(x);
    return 0;
}

static bool odd(uint16_t x) { return x & 0x101; }

/* ---------- the interrupt ---------- */

static uint16_t ticks;
static rec spare[2];

void handler(void)
{
    uint8_t t, o, sum = 0;
    uint16_t moves = 0;
    ticks = (uint16_t)(apply(functions[ticks & 3], ticks, 2) + hundreds(ticks, &t, &o) + t + o);
    ticks += command('L', ticks & 1023);
    swap(&spare[0], &spare[1]);
    spare[ticks & 1].c[ticks & 3] += longest(0, &sum);
    hanoi(2, 1, 3, 2, &moves);
    ticks += moves + weights(1, 1) + odd(ticks);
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
    fill(recs, 5);
    digits(1984);
    sums();
    OUT(counted());
    OUT(first_digit(472));
    swap(&recs[1], &recs[3]);
    rotate();
    for (uint8_t i = 0; i < 5; i++)
        show(&recs[i]);
    OUT2(total(recs, recs + 5));
    in_boxes();
    OUT2(firsts());
    pick();
    show(&recs[1]);
    uint16_t moves = 0;
    hanoi(6, 1, 3, 2, &moves);
    OUT2(moves);
    uint8_t sum = 0;
    OUT(longest(head, &sum));
    OUT(sum);
    OUT2(weights(4, 1));
    for (uint8_t i = 0; i < 4; i++)
        OUT2(apply(functions[i], (uint16_t)(1000 + i), 4));
    OUT2(command('T', 300) + command('I', 1) + command('L', 5) + command('?', 9));
    chosen = odd(moves) ? twice : thrice;
    OUT2(chosen(77));
    OUT2((odd(0x100) ? inc : twice)(21));
    bool flag = (bool)0x100, set = moves, none = (bool)(uint8_t)0x100;
    OUT(flag + set * 2 + none * 4);
    OUT(odd(0x8000) + odd(0x8100) * 2 + odd(2) * 4 + odd(3) * 8);
    flag = moves & 0x400;
    set &= moves >> 3;
    OUT(flag + set * 2 + sizeof(bool) * 4);
#ifndef HOST
    *(volatile uint8_t *)0xDF01 = 0;
    for (;;)
        ;
#endif
    return 0;
}
