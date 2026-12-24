#!/usr/bin/env python3
"""romsim.py - looks for passages that our ROMs share with other ROMs, at any
place: runs of equal bytes with at least MIN bytes. Local check, needs the
originals in roms/.  usage: romsim.py [MIN]"""
import sys

MIN = int(sys.argv[1]) if len(sys.argv) > 1 else 8
ours = {n: open(f"build/free/{n}.rom", "rb").read() for n in ("kernal", "basic", "chargen")}
orig = {n: open(f"roms/{n}.rom", "rb").read() for n in ("kernal", "basic", "chargen")}
names = {}
for line in open("build/free/symbols.txt"):
    a, n = line.split()
    names[int(a, 16)] = n


def near(a):
    k = max((x for x in names if x <= a), default=None)
    return f"{names[k]}+{a - k}" if k and a - k < 80 else ""


theirs = orig["basic"] + b"\0" * 64 + orig["kernal"]
for name, base in (("basic", 0xA000), ("kernal", 0xE000)):
    d, i, total, used = ours[name], 0, 0, sum(b != 0 for b in ours[name])
    print(f"{name}:")
    while i < len(d) - MIN:
        n = 0
        while i + n < len(d) and n < 8192 and len(set(d[i:i + n + 1])) > (0 if n < 4 else 1) and d[i:i + n + 1] in theirs:
            n += 1
        if n >= MIN and any(d[i:i + n]):
            at = theirs.find(d[i:i + n])
            at = at + 0xA000 if at < 8192 else at - 8256 + 0xE000
            print(f"  ${base + i:04X} {near(base + i):14} {n:3} bytes, there ${at:04X}  {d[i:i + min(n, 14)].hex(' ')}")
            total += n
            i += n
        else:
            i += 1
    print(f"  {total} of about {used} bytes in runs of {MIN} or more")
same = [c for c in range(512) if ours["chargen"][c * 8:c * 8 + 8] == orig["chargen"][c * 8:c * 8 + 8]]
half = [c for c in same if c % 256 < 128]
print(f"chargen: {len(half)} of 256 characters equal:", " ".join(f"{c // 256}:{c % 256:02X}" for c in half))
