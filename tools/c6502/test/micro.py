"""micro.py - single expressions with many values: clang against the 6502 code"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import fuzz

HEAD = "\n".join(fuzz.Program(0).text().split("\n")[:22]).split("static")[0]
VALUES = {8: [0, 1, 2, 7, 127, 128, 200, 255], 16: [0, 1, 5, 127, 128, 255, 256, 300, 32767, 32768, 40000, 65535]}


def test(name, t, u, ret, e):
    b, c = fuzz.BITS[t], fuzz.BITS[u]
    text = HEAD + f"""static uint32_t raw[8] = {{0}};
static {ret} f({t} a, {u} b) {{ return {e}; }}
static const {t} x[{len(VALUES[min(b, 16)])}] = {{{', '.join(f'({t}){v}' for v in VALUES[min(b, 16)])}}};
static const {u} y[{len(VALUES[min(c, 16)])}] = {{{', '.join(f'({u}){v}' for v in VALUES[min(c, 16)])}}};
int main(void)
{{
    raw[0] = 0;
    for (uint8_t i = 0; i < {len(VALUES[min(b, 16)])}; i++)
        for (uint8_t j = 0; j < {len(VALUES[min(c, 16)])}; j++) {{ {ret} r = f(x[i], y[j]); PUT{fuzz.BITS[ret]}(r) }}
#ifndef HOST
    *(volatile uint8_t *)0xDF01 = 0;
    for (;;);
#endif
    return 0;
}}
"""
    text = text.replace("static uint32_t raw[8] = {0};\n", "").replace("    raw[0] = 0;\n", "")
    r = fuzz.attempt(name, text)
    print("ok " if r[0] == "ok" else "BAD", t, u, ret, e, r if r[0] != "ok" else r[1:], flush=True)
    if r == "DIFFERENT":
        i, a, b = fuzz.check.first
        n = fuzz.BITS[ret] // 8
        k = i // n
        m = len(VALUES[min(c, 16)])
        print("     a, b =", VALUES[min(fuzz.BITS[t], 16)][k // m], VALUES[min(c, 16)][k % m], "want", a[k * n:k * n + n], "got", b[k * n:k * n + n])
    return r


if __name__ == "__main__":
    for line in sys.stdin.read().strip().split("\n"):
        t, u, ret, e = line.split(None, 3)
        test(f"micro{os.getpid()}", t, u, ret, e)
