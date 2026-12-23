"""program.py - the C programs of this directory: clang against the 6502 code"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import build
import fuzz


def check(name):
    base = f"{fuzz.OUT}/{name}"
    subprocess.run(["clang", "-Wno-everything", "-fpack-struct=1", "-DHOST", "-o", base, f"{HERE}/{name}.c"], check=True)
    want = subprocess.run([base], capture_output=True, text=True).stdout.split()
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x4000), [(0x4000, 0xBFFF)], volatile=[(0xD000, 0xDFFF)])
    linker = build.compile_c([f"{HERE}/{name}.c", f"{HERE}/../lib.c"], t, startup="main")
    image = bytearray(65536)
    for a, b in linker.memory.items():
        image[a] = b
    open(base + ".bin", "wb").write(image)
    open(base + ".asm", "w").write(linker.listing)
    got = subprocess.run([f"{fuzz.OUT}/run", base + ".bin", f"{linker.where['main']:x}"], capture_output=True, text=True)
    out = got.stdout.split()
    if out != want:
        print(f"{name}: DIFFERENT", [(i, x, y) for i, (x, y) in enumerate(zip(want, out)) if x != y][:12], len(want), len(out))
        return 1
    print(f"{name}: ok, {len(want)} values, {sum(linker.code_bytes.values())} bytes, {got.stderr.strip()}")
    return 0


if __name__ == "__main__":
    sys.exit(sum(check(n) for n in sys.argv[1:] or ["program", "tables"]))
