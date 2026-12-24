"""program.py - the C programs of this directory: clang against the 6502 code; program.c also
with its handler() as an interrupt that comes all the time"""
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import build
import fuzz


def check(name, handler=None, every=7919):
    """with handler: the same program, and this function as an interrupt every so many cycles"""
    base = f"{fuzz.OUT}/{name}"
    subprocess.run(["clang", "-Wno-everything", "-fpack-struct=1", "-DHOST", "-o", base, f"{HERE}/{name}.c"], check=True)
    want = subprocess.run([base], capture_output=True, text=True).stdout.split()
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x4000), [(0x4000, 0xBFFF)], interrupt=[handler] if handler else [],
                     volatile=[(0xD000, 0xDFFF)])
    linker = build.compile_c([f"{HERE}/{name}.c", f"{HERE}/../lib.c"], t, startup="main")
    how = [str(50000000), f"{linker.where[handler]:x}", "1000", str(every)] if handler else []
    got = subprocess.run([fuzz.runner(), fuzz.image(linker, base), f"{linker.where['main']:x}", *how], capture_output=True, text=True)
    out = got.stdout.split()
    name += " with interrupts" if handler else ""
    if out != want:
        print(f"{name}: DIFFERENT", [(i, x, y) for i, (x, y) in enumerate(zip(want, out)) if x != y][:12], len(want), len(out))
        return 1
    if handler and int(got.stderr.split()[2]) < 10:
        print(f"{name}: DIFFERENT, only {got.stderr.split()[2]} interrupts")
        return 1
    print(f"{name}: ok, {len(want)} values, {sum(linker.code_bytes.values())} bytes, {got.stderr.strip()}")
    return 0


if __name__ == "__main__":
    os.makedirs(fuzz.OUT, exist_ok=True)
    if sys.argv[1:]:
        sys.exit(sum(check(n) for n in sys.argv[1:]))
    sys.exit(check("program") + check("program", "handler") + check("tables"))
