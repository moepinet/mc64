"""interrupt.py - an interrupt function must not share memory with the rest, whatever is put in
place of its calls, and also when both sides call the same functions through pointers.

Each program is checked twice: no cell belongs to both sides, and what main() prints is the
same when one interrupt comes, at many different cycles."""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import build
import fuzz
from ir import Error

SOURCE = """
typedef unsigned char uint8_t;
#define IO(a) (*(volatile uint8_t *)(a))
typedef uint8_t (*fn)(uint8_t);
static uint8_t both(uint8_t n)
{
    uint8_t s = 1, i, k;
    for (i = 0; i < n; i++) for (k = 0; k < 5; k++) { s ^= IO(0xD000 + i); s += k ^ i; }
    return s;
}
static uint8_t other(uint8_t n) { return n + IO(0xD005); }
static uint8_t again(uint8_t n) { return n > 5 ? both(n) : again(n + 3) ^ n; }
static uint8_t apply(fn f, uint8_t n) { return f(n) ^ f(n + 1); }
static const fn table[3] = { both, other, again };
static const fn *const tables[2] = { table, table + 1 };
static fn hook;
static fn pick(uint8_t n) { return table[n]; }
static void once(uint8_t a)
{
    uint8_t row, rows, code;
    for (row = 0; row < 8; row++) {
        rows = IO(0xD100 + row);
        for (code = a; code; code--) if (rows & code) IO(0xD200 + code) = both(row) ^ rows;
    }
}
void handler(void) { IO(0xD301) = HANDLER; }
void main(void)
{
    uint8_t x, y, z = 0;
    SETUP;
    for (x = 0; x < 9; x++) for (y = x; y; y--) { z += MAIN ^ x; IO(0xDF00) = z; }
    IO(0xDF01) = 0;
    for (;;) ;
}
"""

# name, what the interrupt does, what main() does, what main() does first; a last True: it has to be refused
CASES = [
    ("calls", "(once(IO(0xD300)), both(3))", "both(y)", ""),
    ("a table on both sides", "table[IO(0xD300) & 1](3)", "table[y % 3](y)", ""),
    ("a table in the interrupt", "table[IO(0xD300) & 1](3)", "both(y)", ""),
    ("a table in main", "both(3) ^ other(2)", "table[y & 1](y)", ""),
    ("pointers as parameters", "apply(table[2], 3) ^ apply(both, 2)", "apply(y & 1 ? both : again, y)", ""),
    ("pointers without a table", "apply(both, 3)", "apply(y & 1 ? other : again, y)", ""),
    ("tables of tables", "tables[1][IO(0xD300) & 1](4)", "tables[y & 1][1](y)", ""),
    ("a pointer that main sets", "hook(3)", "both(y) ^ again(x)", "hook = both"),
    ("a pointer of main, called by both", "hook(3)", "table[y & 1](y)", "hook = other", True),
    ("a pointer that the interrupt sets", "(hook = table[1], both(3))", "hook(y)", "hook = other"),
    ("a pointer of the interrupt, called by both", "(hook = table[1], table[0](3))", "hook(y)", "hook = other", True),
    ("a pointer as a result", "apply(pick(1), 3)", "table[y & 1](y)", "", True),
]


def check(name, handler, main, setup="", refused=False):
    source = SOURCE.replace("HANDLER", handler).replace("MAIN", main).replace("SETUP", setup)
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x400), [(0x4000, 0xBFFF)], interrupt=["handler"], volatile=[(0xD000, 0xDFFF)])
    try:
        linker = build.compile_c([(fuzz.OUT + "/interrupt.c", source), f"{HERE}/../lib.c"], t)
    except Error as e:
        print(f"interrupt, {name}:", "ok, refused" if refused else f"DIFFERENT, {e}")
        return not refused
    if refused:
        print(f"interrupt, {name}: DIFFERENT, it should have been refused")
        return True
    cells = {True: set(), False: set()}
    for v, a in linker.variables.items():
        w = build.VARS[v]
        cells[bool(getattr(w, "interrupt", False))] |= set(range(a, a + build.link.size_of(w)))
    shared = cells[True] & cells[False]
    if shared or not cells[True]:
        print(f"interrupt, {name}: DIFFERENT, both use {sorted(map(hex, shared))}")
        return True
    run = [fuzz.runner(), fuzz.image(linker, fuzz.OUT + "/interrupt"), f"{linker.where['main']:x}", "5000000"]
    alone = subprocess.run(run, capture_output=True, text=True)
    end = int(alone.stderr.split()[0])
    bad = taken = 0
    for at in range(60, end, 37):                       # main() has set its pointer by then
        got = subprocess.run(run + [f"{linker.where['handler']:x}", str(at)], capture_output=True, text=True)
        taken += int(got.stderr.split()[2])
        if got.stdout != alone.stdout:
            bad += 1
            if bad == 1:
                print(f"interrupt, {name}: DIFFERENT with the interrupt at cycle {at}")
    if not bad:
        print(f"interrupt, {name}: ok, {len(cells[True])} and {len(cells[False])} bytes, {taken} interrupts")
    return bad or not taken


if __name__ == "__main__":
    os.makedirs(fuzz.OUT, exist_ok=True)
    sys.exit(sum(bool(check(*c)) for c in CASES))
