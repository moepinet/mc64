"""interrupt.py - an interrupt function must not share memory with the rest, whatever is put in place of its calls"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import build
import fuzz

SOURCE = """
typedef unsigned char uint8_t;
#define IO(a) (*(volatile uint8_t *)(a))
static uint8_t both(uint8_t n)
{
    uint8_t s = 1, i, k;
    for (i = 0; i < n; i++) for (k = 0; k < 5; k++) { s ^= IO(0xD000 + i); s += k ^ i; }
    return s;
}
static void once(uint8_t a)
{
    uint8_t row, rows, code;
    for (row = 0; row < 8; row++) {
        rows = IO(0xD100 + row);
        for (code = a; code; code--) if (rows & code) IO(0xD200 + code) = both(row) ^ rows;
    }
}
void handler(void) { once(IO(0xD300)); IO(0xD301) = both(3); }
void main(void)
{
    uint8_t x, y, z = 0;
    for (x = 0; x < 9; x++) for (y = x; y; y--) { z += both(y) ^ x; IO(0xD400 + y) = z; }
}
"""

if __name__ == "__main__":
    os.makedirs(fuzz.OUT, exist_ok=True)
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x400), [(0x4000, 0xBFFF)], interrupt=["handler"], volatile=[(0xD000, 0xDFFF)])
    linker = build.compile_c([(fuzz.OUT + "/interrupt.c", SOURCE), f"{HERE}/../lib.c"], t)
    cells = {True: set(), False: set()}
    for v, a in linker.variables.items():
        w = build.VARS[v]
        cells[bool(getattr(w, "interrupt", False) or v.startswith(("handler", "once")))] |= set(range(a, a + build.link.size_of(w)))
    shared = cells[True] & cells[False]
    print("interrupt:", f"DIFFERENT, both use {sorted(map(hex, shared))}" if shared else f"ok, {len(cells[True])} and {len(cells[False])} bytes")
    sys.exit(bool(shared) or not cells[True])
