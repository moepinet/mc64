"""similar.py - equal byte sequences between the machine code KERNAL and the original ROMs in roms/ (local check)"""
import os, sys
os.chdir(os.path.dirname(os.path.abspath(__file__)) + "/../.."); sys.path[:0] = ["tools"]
import mkroms as mk
o = open("roms/kernal.rom", "rb").read(); u = open("build/rom6502/kernal.rom", "rb").read()
r = mk.RomAssembler(open("build/rom6502/kernal6502.asm").read(), "k"); r.run()
used = {a for a in r.used if a >= 0xE500}
f = mk.RomAssembler("* = $eb79\n.keys\n", "t"); f.run()
tab = set(f.used) | set(range(0xFD30, 0xFD50)) | set(range(0xFF80, 0xFFF6)) | set(range(0xFFFA, 0x10000))
code = sorted(used - tab)
sym = r.sym
print("used", len(used), "tables", len(used & tab), "code", len(code))
def share(mem, codeset, ref, mn, detail=False):
    """bytes of code in runs of at least mn bytes that occur anywhere in ref"""
    x, tot, out = min(codeset), 0, []
    top = max(codeset)
    while x <= top:
        n = 0
        while x + n in codeset and bytes(mem[x + i] for i in range(n + 1)) in ref: n += 1
        if n >= mn: tot += n; out.append((x, n)); x += n
        else: x += 1
    return (tot, out) if detail else tot
mem = {0xE000 + i: b for i, b in enumerate(u)}
cs = set(code)
refs = {"KERNAL": o, "BASIC": open("roms/basic.rom", "rb").read(), "1541": open("roms/1541-c000.325302-01.bin", "rb").read() + open("roms/1541-e000.901229-05.bin", "rb").read()}
for name, ref in refs.items():
    print(name, " ".join(f">={mn}: {share(mem, cs, ref, mn)} ({100 * share(mem, cs, ref, mn) / len(cs):.1f} %)" for mn in (4, 6, 8, 12, 16, 24)))
back = {v: k for k, v in sorted(sym.items(), reverse=True)}
near = lambda a: max((v, k) for k, v in sym.items() if v and v <= a and "_L" not in k)
for a, n in share(mem, cs, o, 8, True)[1]:
    v, k = near(a); print(f"  ${a:04X} {n:3d}  {k}+{a - v}  {'same address' if o[a - 0xE000:a - 0xE000 + n] == bytes(mem[a + i] for i in range(n)) else ''}  {bytes(mem[a + i] for i in range(n)).hex(' ')}")
print("equal at the same address", sum(mem[a] == o[a - 0xE000] for a in code))
data = set()
t = open("build/rom6502/kernal6502.asm").read().splitlines()
for i, l in enumerate(t):
    if ".byte" in l and l.count(",") > 2:
        n = l.count(",") + 1
        data |= set(range(sym[t[i - 1].rstrip(":")], sym[t[i - 1].rstrip(":")] + n))
runs = share(mem, cs, o, 8, True)[1]
print("tables and texts", len(data), "of them in runs >= 8:", sum(a + i in data for a, n in runs for i in range(n)), "all", sum(n for a, n in runs), "runs", len(runs))
