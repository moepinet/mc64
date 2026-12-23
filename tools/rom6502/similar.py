"""similar.py - equal byte sequences between our machine code (KERNAL, DOS) and the original ROMs in roms/ (local check)"""
import os
import re

os.chdir(os.path.dirname(os.path.abspath(__file__)) + "/../..")
RUNS = 4, 6, 8, 12, 16, 24


def rom(*names):
    return b"".join(open("roms/" + n, "rb").read() for n in names)


ORIGINALS = {"KERNAL": rom("kernal.rom"), "BASIC": rom("basic.rom"),
             "1541": rom("1541-c000.325302-01.bin", "1541-e000.901229-05.bin")}


def listing(name):
    """address -> (function, is it a table) for each byte of the compiled code"""
    out, function = {}, None
    for l in open(name):
        m = re.match(r"([A-Za-z_][\w.']*):", l)
        if m:
            function = m[1] if "." not in m[1] else function
            continue
        m = re.match(r"  ([0-9A-F]{4})  (\S+) ?([^;]*)", l)
        if not m:
            continue
        a, op, arg = int(m[1], 16), m[2], m[3].strip()
        n = arg.count(",") + 1 if op == ".byte" else 1 if arg in ("", "a") else 2 if op[0] == "b" and op != "bit" else 3 if re.search(r"\$[0-9A-F]{4}", arg) else 2
        n += 3 * ("*+5; jmp" in l)                      # a branch over a jump, on one line
        for i in range(n):
            out[a + i] = function, op == ".byte"
    return out


def runs(rom, base, code, other, least):
    """(address, length) of the sequences of our code that are anywhere in the other ROM"""
    out, a, end = [], min(code), max(code)
    while a <= end:
        n = 0
        while a + n in code and rom[a - base:a - base + n + 1] in other:
            n += 1
        if n >= least:
            out.append((a, n))
        a += n if n >= least else 1
    return out


def report(name, file, asm, base, original):
    ours, code = open(file, "rb").read(), listing(asm)
    print(f"{name}: {len(code)} bytes from the compiler, {sum(t for _, t in code.values())} of them tables and texts")
    for n, other in ORIGINALS.items():
        found = [sum(k for _, k in runs(ours, base, code, other, least)) for least in RUNS]
        print(f"  {n:6s}", ", ".join(f">= {least}: {f} ({100 * f / len(code):.1f} %)" for least, f in zip(RUNS, found)))
    other = ORIGINALS[original]
    eight = runs(ours, base, code, other, 8)
    print(f"  {len(eight)} sequences of >= 8 bytes, {sum(code[a + i][1] for a, n in eight for i in range(n))} of their bytes are tables and texts")
    print("  the longest:")
    for a, n in sorted(runs(ours, base, code, other, 8), key=lambda r: -r[1])[:12]:
        f, table = code[a]
        same = other[a - base:a - base + n] == ours[a - base:a - base + n]
        print(f"    ${a:04X} {n:3d}  {f}{' (table)' if table else ''}{', same address' if same else ''}: {ours[a - base:a - base + n].hex(' ')}")


report("KERNAL", "build/rom6502/kernal.rom", "build/rom6502/kernal6502.asm", 0xE000, "KERNAL")
if os.path.exists("build/rom6502/dos1541.rom"):
    report("DOS", "build/rom6502/dos1541.rom", "build/rom6502/dos1541.asm", 0xC000, "1541")
