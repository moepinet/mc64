#!/usr/bin/env python3
"""mktests.py - builds romdiff, basicdiff, tapediff, rs232diff, c64cli and speed with the
machine code KERNAL in place of our normal one, in build/rom6502. Needs build.py first."""
import json, os, subprocess, glob
HERE = os.path.dirname(os.path.abspath(__file__))
os.chdir(HERE + "/../..")
OUT = "build/rom6502/"

s, k = open("core/builtin_rom.c").read(), open(OUT + "kernal.rom", "rb").read()
i = s.index("const uint8_t builtin_kernal"); j = s.index("};", i)
body = ",\n".join("    " + ", ".join(f"0x{b:02X}" for b in k[n:n + 16]) for n in range(0, 8192, 16))
open(OUT + "builtin_rom.c", "w").write(s[:i] + "const uint8_t builtin_kernal[8192] = {\n" + body + "\n" + s[j:])

def change(text, *pairs):
    for a, b in pairs:
        assert text.count(a) == 1, a
        text = text.replace(a, b)
    return text
# the cells for its variables (free without the tape) are different, of course
cells = " || ".join(f"a == {a}" for a in json.load(open(OUT + "memory.json")) + [0xA4])   # $A4: the last byte from a drive, CR if nothing came
# the key hook test: the start takes a different time, so the timers would be in a different phase
hook = "        memcpy(&M[k]->ram[0xC410], hook, sizeof hook);"
open(OUT + "romdiff.c", "w").write(change(open("tests/romdiff.c").read(),
    ("if (u == v) continue;", f"if (u == v || {cells}) continue;"), (hook, "        if (k) same_state();\n" + hook)))
# a long LIST scrolls more slowly
open(OUT + "basicdiff.c", "w").write(change(open("tests/basicdiff.c").read(),
    ("    return a == 9 ||", f"    if ({cells}) return 1;\n    return a == 9 ||"), ("limit = 3000000;", "limit = 9000000;")))

core = [c for c in glob.glob("core/*.c") if "builtin_rom" not in c] + [OUT + "builtin_rom.c"]
cc = ["clang", "-O2", "-std=c11", "-w", "-Icore", "-Itools"]
jobs = [subprocess.Popen(cc + ["-o", OUT + name] + files + core + ["-lm", "-lz"]) for name, files in
        (("romdiff", [OUT + "romdiff.c"]), ("basicdiff", [OUT + "basicdiff.c"]), ("speed", ["tools/rom6502/speed.c"]),
         ("tapediff", ["tests/tapediff.c"]), ("rs232diff", ["tests/rs232diff.c"]),
         ("c64cli", ["tools/c64cli.c", "tools/png.c"]))]
raise SystemExit(max([j.wait() for j in jobs]))
