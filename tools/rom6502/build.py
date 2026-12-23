#!/usr/bin/env python3
"""build.py - optimizes, places and assembles; writes build/rom6502/kernal.rom and kernal6502.asm"""
import collections, os, re, sys
import cc6502 as F, backend as B
from cc6502 import *
from backend import INV
os.chdir(F.REPO); sys.path[:0] = ["tools"]
import mkroms
OUT = F.REPO + "/build/rom6502"; os.makedirs(OUT, exist_ok=True)
VERBOSE = "-v" in sys.argv

# ---------- entry points from rom/kernal.asm ----------
asm = re.sub(r"(?m);.*$", "", open("rom/kernal.asm").read())
groups, cur = [], None
for line in asm.splitlines():
    if line.startswith("* ="): cur = [line[4:].strip(), []]; groups.append(cur)
    elif line.strip() and cur: cur[1].append(line.strip())
SPECIAL = {"$e50a", "$e50c", "$e510", "$ea31", "$ea34", "$f6ed", "$f6ef", "$f6fb", "$fe47", "$ff43", "$ff48", "$e4f0", "$edd5"}
entry, verbatim = {}, []            # address -> function
key = lambda n: ("call", (("function", CONST["KC_" + n]),), F.CTX.get("KC_" + n, "m"))
for at, code in groups:
    if at.startswith("KERNAL_AT"): continue
    if at in SPECIAL: continue
    if at == "$e56c": entry[0xE56C] = "LOCATE"; continue
    calls = [c.split()[1] for c in code if c.startswith(".call")]
    if not calls: verbatim.append((at, code)); continue
    assert len(calls) == 1 and set(c for c in code if not c.startswith(".call")) <= {"rts", "nop"}, (at, code)
    entry[int(at[1:], 16)] = calls[0]
entry.update({0xE510: "LOCATE", 0xE513: "PLOT", 0xEDD6: "TAKEN"})
frame = ["; frame: fixed parts", "* = $e4f0", '        .asc "MOEPC64 6502 ROM"']
for at, code in verbatim: frame += [f"* = {at}"] + ["        " + c for c in code]
frame += """* = $e50a
        bcs $e513
        jmp E_KC_PLOTSET
* = $ea31
        jsr KC_CLOCK_i
        jsr KC_CURSOR_i
        jsr $ea87
        jmp $ea7e
* = $edd5
        nop
* = $f6ed
        lda $91
        jmp E_KC_STOP
* = $f6fb
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
        jsr ERRGATE
* = $fe47
        pha
        txa
        pha
        tya
        pha
        jmp KC_NMI_n
* = $ff43
        php
        jmp FAKEIRQ
* = $ff48
        pha
        txa
        pha
        tya
        pha
        tsx
        lda $0104,x
        and #$10
        beq irq
        jmp ($0316)
irq:    jmp ($0314)""".splitlines()

# ---------- code of all functions ----------
roots = [key(n) for n in list(entry.values()) + ["PLOTSET", "CLOCK", "CURSOR", "STOP", "NMI", "ERROR", "READY"]]
B.ENTERED = {k for k in roots if label(k).split("_n")[0].split("_i")[0] not in F.NOENTER}

def leaf(k):
    """registers stay in registers, for very small functions"""
    body = Conv(k).body
    out = [("label", label(k))]
    R = {"A_": "a", "X_": "x", "Y_": "y"}
    g = B.Gen.__new__(B.Gen); g.code = out; g.name = label(k); g.key = k; g.nl = 0
    fl = lambda e: e[0] == "flag" and e[2][0] == "num" and e[1] in (1, 4)
    def walk(s):
        if s[0] == "block": return all(walk(x) for x in s[1])
        if s[0] == "ret": out.append(("rts", "imp", None, 0)); return True
        if s[0] == "jump" and s[1][0] == "mem16" and s[1][1][0] == "num": out.append(("jmp", "ind", s[1][1][1], 0)); return True
        if s[0] == "if" and s[1] == ("bin", "&", ("var", "P_", "u8"), num(1)) and s[3] is None:
            out.append(("bcc", "lab", g.name + ".n", 0)); ok = walk(s[2]); out.append(("label", g.name + ".n")); return ok
        if s[0] != "expr": return False
        e = s[1]
        if e[0] == "num": return True
        if e[0] == "seq": return all(walk(("expr", x)) for x in e[1]) and walk(("expr", e[2]))
        if e[0] == "asg":
            lv, v = e[1], e[2]
            if v[0] == "var" and v[1] in R and lv[0] == "mem" and lv[1][0] == "num": out.append(("st" + R[v[1]], "mem", lv[1][1], 0)); return True
            if lv[0] == "var" and lv[1] in ("X_", "Y_") and B.simple(v) and v[0] != "var": out.append(("ld" + R[lv[1]], *g.operand(v))); return True
            return False
        if e[0] == "result" and B.simple(e[1]) and e[1][0] != "var": out.append(("lda", *g.operand(e[1]))); return True
        if fl(e): out.append(({1: "clc", 4: "cli"}[e[1]] if not e[2][1] else {1: "sec", 4: "sei"}[e[1]], "imp", None, 0)); return True
        return False
    return out if walk(body) else None

funcs, todo, need = {}, list(roots), {}
leaves = set()
while todo:
    k = todo.pop(0)
    if k in need: continue
    l = leaf(k) if k in B.ENTERED else None
    if l:
        leaves.add(k); need[k] = []
        funcs[label(k)] = [("label", "E." + label(k))] + l
        continue
    g = B.Gen(k)
    need[k] = g.calls
    code = g.code
    if k in B.ENTERED: code = [("label", "E." + label(k)), ("jsr", "lab", "ENTER", 0)] + code
    funcs[label(k)] = code
    todo += g.calls
# an entered function that others go to as well needs its plain label, too
RT = B.runtime(B.RUNTIME)

# ---------- small optimizations ----------
IMPLIED_A = {"clc", "sec", "cli", "sei", "nop", "cld"}
def volatile(ins): return ins[1] == "mem" and isinstance(ins[2], int) and 0xD000 <= ins[2] < 0xE000
def loc(ins): return ("m", ins[2], ins[3]) if ins[1] == "mem" and not volatile(ins) else ("i", ins[2]) if ins[1] == "imm" else None

def tidy(code):
    changed = True
    while changed:
        changed = False
        used = {x[2] for x in code if x[0] != "label" and x[1] in ("lab", "lo", "hi")}
        glob = lambda n: "." not in n or n.startswith("E.")
        out, dead = [], False
        for x in code:                                  # unreachable code, labels without use
            if x[0] == "label":
                if x[1] in used or glob(x[1]): out.append(x); dead = False
                else: changed = True
            elif dead: changed = True
            else:
                out.append(x)
                dead = x[0] in ("jmp", "rts", "rti")
        code = out
        where = {x[1]: i for i, x in enumerate(code) if x[0] == "label"}
        def after(i):
            while i < len(code) and code[i][0] == "label": i += 1
            return code[i] if i < len(code) else None
        out, i = [], 0
        while i < len(code):
            x = code[i]
            nxt = code[i + 1] if i + 1 < len(code) else None
            if x[0] != "label" and x[1] == "lab" and x[2] in where and x[0] != "jsr":
                here = i + 1
                while here < len(code) and code[here][0] == "label":
                    if code[here][1] == x[2]: break
                    here += 1
                if here < len(code) and code[here] == ("label", x[2]): i += 1; changed = True; continue     # to the next one
                t = after(where[x[2]])
                if t and t[0] == "jmp" and t[1] == "lab" and t[2] != x[2] and (x[0] == "jmp" or t[2] in where): code[i] = (x[0], "lab", t[2], 0); changed = True; continue
                if t and x[0] == "jmp" and t[0] == "rts": code[i] = t; changed = True; continue
                if x[0] in INV and nxt and nxt[0] == "jmp" and nxt[1] == "lab" and nxt[2] in where and i + 2 < len(code):
                    j = i + 2
                    while j < len(code) and code[j][0] == "label" and code[j][1] != x[2]: j += 1
                    if j < len(code) and code[j] == ("label", x[2]): out.append((INV[x[0]], "lab", nxt[2], 0)); i += 2; changed = True; continue
            if x[0] == "jsr" and nxt and nxt[0] == "rts": out.append(("jmp", *x[1:])); i += 2; changed = True; continue
            if x[0] == "lda" and x[1] == "imm" and nxt and nxt[0] == "jmp" and nxt[1] == "lab" and nxt[2] in where:
                out += [x, ("bne" if x[2] else "beq", "lab", nxt[2], 0)]; i += 2; changed = True; continue
            out.append(x); i += 1
        code = out
    return code

def track(code):
    """what is in A, X and Y? leaves out what is there already"""
    out, regs, zn = [], {"a": set(), "x": set(), "y": set()}, None
    changed = False
    def kill(pred):
        for r in regs: regs[r] = {k for k in regs[r] if not pred(k)}
    def flags_used(i):
        for y in code[i + 1:]:
            if y[0] == "label": return True
            if y[0] in ("beq", "bne", "bmi", "bpl", "php"): return True
            if y[0] in ("sta", "stx", "sty", "clc", "sec", "cli", "sei", "bcc", "bcs", "bvc", "bvs"): continue
            return y[0] in ("rts", "jmp", "rti") and False
        return False
    i = 0
    while i < len(code):
        x = code[i]; mn = x[0]; k = loc(x) if mn != "label" and x[1] in ("mem", "imm") else None
        if mn == "label": regs = {"a": set(), "x": set(), "y": set()}; zn = None
        elif mn in ("lda", "ldx", "ldy"):
            r = mn[2]
            if k and k in regs[r] and (zn == r or not flags_used(i)): changed = True; i += 1; continue
            alt = None
            if k and x[1] == "mem":
                if r == "a": alt = "txa" if k in regs["x"] else "tya" if k in regs["y"] else None
                elif k in regs["a"]: alt = "ta" + r
            if alt: x = (alt, "imp", None, 0); mn = alt; changed = True
            else:
                regs[r] = {k} if k else set(); zn = r
        if mn in ("tax", "tay"): regs[mn[2]] = set(regs["a"]); zn = mn[2]
        elif mn in ("txa", "tya"): regs["a"] = set(regs[mn[1]]); zn = "a"
        elif mn in ("sta", "stx", "sty"):
            r = mn[2]
            if k and k in regs[r] and x[1] == "mem": changed = True; i += 1; continue
            if k: kill(lambda q: q == k); regs[r].add(k)
            elif x[1] == "x": kill(lambda q: q[0] == "m" and (isinstance(q[1], int) and isinstance(x[2], int) and x[2] <= q[1] < x[2] + 256))
            elif x[1] == "iny": kill(lambda q: q[0] == "m" and isinstance(q[1], int) and q[1] >= 0x200)
        elif mn in ("inc", "dec", "asl", "lsr", "rol", "ror") and x[1] != "acc":
            if k: kill(lambda q: q == k)
            else: kill(lambda q: q[0] == "m" and isinstance(q[1], int))
            zn = None
        elif mn in ("and", "ora", "eor", "adc", "sbc", "pla") or x[1:2] == ("acc",): regs["a"] = set(); zn = "a"
        elif mn in ("inx", "dex"): regs["x"] = set(); zn = "x"
        elif mn in ("iny", "dey"): regs["y"] = set(); zn = "y"
        elif mn == "tsx": regs["x"] = set(); zn = "x"
        elif mn in ("cmp", "cpx", "cpy", "bit"):
            zn = None
            if x[1] == "imm" and i + 1 < len(code) and code[i + 1][0] == "bne":
                out += [x, code[i + 1]]; regs[{"cmp": "a", "cpx": "x", "cpy": "y"}[mn]].add(("i", x[2])); i += 2; continue
        elif mn == "beq" and zn: pass
        elif mn == "bne" and zn: regs[zn].add(("i", 0))
        elif mn == "jsr": regs = {"a": set(), "x": set(), "y": set()}; zn = None
        out.append(x); i += 1
    return out, changed

READS = {"lda", "ldx", "ldy", "adc", "sbc", "and", "ora", "eor", "cmp", "cpx", "cpy", "bit", "inc", "dec", "asl", "lsr", "rol", "ror", "jmp"}
def dead_stores(fs):
    read = set()
    for c in fs.values():
        for x in c:
            if x[0] == "label" or not isinstance(x[2], str): continue
            if x[0] in READS or x[1] == "iny": read.add(x[2])
    n = 0
    for name, c in fs.items():
        new = [x for x in c if not (x[0] in ("sta", "stx", "sty") and x[1] == "mem" and isinstance(x[2], str) and x[2] not in read)]
        n += len(c) - len(new); fs[name] = new
    return n

def improve(fs):
    while True:
        again = False
        for n in fs:
            c = tidy(fs[n]); c, ch = track(c); fs[n] = c; again |= ch
        if not dead_stores(fs) and not again: return

improve(funcs)

# ---------- memory for variables: two may share a place if they never hold a value at the same time ----------
def is_store(x): return x[0] in ("sta", "stx", "sty") and x[1] == "mem"
def private(x): return x[0] != "label" and x[1] in ("mem", "iny", "ind") and isinstance(x[2], str) and x[2] in B.VARS
def allocate(fs):
    """place of each variable; fs: all functions"""
    use, clos, entrylive, code = {}, {}, collections.defaultdict(set), fs
    callee = lambda x: x[2] if x[0] in ("jsr", "jmp") and x[1] == "lab" else None
    alias = {}
    for n, c in fs.items():
        for x in c:
            if x[0] == "label" and ".L" not in x[1]: alias[x[1]] = n
    used = {n: {x[2] for x in c if private(x)} for n, c in fs.items()}
    calls = {n: {alias[callee(x)] for x in c if x[0] != "label" and callee(x) in alias and alias[callee(x)] != n} for n, c in fs.items()}
    def closure(n):
        if n not in clos:
            clos[n] = set(used[n])
            for m in calls[n]: clos[n] |= closure(m)
        return clos[n]
    conflict = collections.defaultdict(set)
    def clash(a, others):
        for o in others:
            if o != a: conflict[a].add(o); conflict[o].add(a)
    for rnd in range(12):
        before = {n: set(v) for n, v in entrylive.items()}
        for n, c in fs.items():
            where = {x[1]: i for i, x in enumerate(c) if x[0] == "label"}
            live = [set() for _ in range(len(c) + 1)]
            again = True
            while again:
                again = False
                for i in range(len(c) - 1, -1, -1):
                    x = c[i]
                    if x[0] in ("rts", "rti") or x[0] == "jmp" and x[1] != "lab": out = set()
                    elif x[0] == "jmp": out = set(live[where[x[2]]]) if x[2] in where else set(entrylive[alias.get(x[2])])
                    else:
                        out = set(live[i + 1])
                        if x[0] != "label" and x[1] == "lab" and x[2] in where and x[0] != "jsr": out |= live[where[x[2]]]
                    if x[0] == "jsr" and x[2] in alias: out |= entrylive[alias[x[2]]]
                    if private(x):
                        if is_store(x):
                            if x[3] == 0: out.discard(x[2])
                        else: out.add(x[2])
                    if out != live[i]: live[i] = out; again = True
            entrylive[n] = live[0]
            if rnd < 1: continue
            for i, x in enumerate(c):
                if x[0] == "label": continue
                out = live[i + 1]
                if private(x) and x[1] == "mem": clash(x[2], out)
                if x[0] == "jsr" and x[2] in alias:
                    for v in out: clash(v, closure(alias[x[2]]))
                    for v in out: clash(v, entrylive[alias[x[2]]])
        for n in fs:
            for v in entrylive[n]: clash(v, entrylive[n])
        if rnd > 1 and before == {n: set(v) for n, v in entrylive.items()}: break
    ctx = {v: B.VARS[v][1][2] for v in B.VARS}
    count = collections.Counter(x[2] for c in fs.values() for x in c if private(x))
    zp = [0xA5, 0xA6, 0xA7, 0xA8, 0xA9, 0xAA, 0xAB, 0xB4, 0xB5, 0xB6, 0xBD, 0xBE, 0xBF, 0x9B, 0x9C, 0x9E, 0x9F, 0xB0, 0xB1, 0x92, 0x96, 0xF7, 0xF8, 0xF9, 0xFA]
    high = list(range(0x293, 0x2A1))
    place = {v: zp.pop() for v in ("A_", "X_", "Y_", "P_", "T_")}
    for v in sorted({x[2] for c in fs.values() for x in c if x[0] != "label" and isinstance(x[2], str) and x[2].startswith("k.")}): place[v] = high.pop(0)
    taken = collections.defaultdict(set)
    size = lambda v: 2 if B.VARS[v][0] == "u16" else 1
    for v in sorted(count, key=lambda v: (-size(v), -count[v], v)):
        for a in zp + high:
            if size(v) == 2 and (a > 255 or a + 1 not in zp): continue
            if all(o not in conflict[v] and ctx[o] == ctx[v] for j in range(size(v)) for o in taken[a + j]): break
        else: sys.exit(f"no place for {v}")
        for j in range(size(v)): taken[a + j].add(v)
        place[v] = a
    return place, sorted(a for a in taken if taken[a])
place, memory = allocate(funcs)
nmem = f"{len(memory)} + {5 + sum(v.startswith('k.') for v in place)}"

# ---------- sizes ----------
ZPX = {"lda", "sta", "ldy", "sty", "inc", "dec", "adc", "sbc", "and", "ora", "eor", "cmp", "asl", "lsr", "rol", "ror"}
def addr(x): return (place[x[2]] if isinstance(x[2], str) and x[2] in place else x[2]) , x[3]
def length(x):
    if x[0] == "label": return 0
    m = x[1]
    if m in ("imp", "acc"): return 1
    if m in ("imm", "lo", "hi", "iny"): return 2
    if m == "lab": return 3 if x[0] in ("jmp", "jsr") else x[4] if len(x) > 4 else 2
    if m in ("abs", "ind"): return 3
    a, o = addr(x)
    if m == "byte": return len(x[2])
    small = isinstance(a, int) and a + o < 256
    return 2 if small and (m == "mem" or x[0] in ZPX) else 3
total_len = lambda c: sum(map(length, c))
for name, d in F.DATA.items(): RT[name] = [("label", name), (".byte", "byte", d, 0)]
def alive(fs):
    """runtime parts and data that nobody needs go away"""
    seen, todo = set(), ["ERRGATE", "FAKEIRQ", "LEAVE"] + list(fs)
    while todo:
        n = todo.pop()
        if n in seen: continue
        seen.add(n)
        for x in fs.get(n) or RT.get(n) or []:
            if x[0] != "label" and isinstance(x[2], str) and x[2] in RT: todo.append(x[2])
    return {n: RT[n] for n in RT if n in seen}

# ---------- placing ----------
san = lambda n: n.replace(".", "_")
def link(funcs):
    rt = alive(funcs)
    units = {n: list(c) for n, c in list(funcs.items()) + list(rt.items())}
    names = {san(x[1]) for c in units.values() for x in c if x[0] == "label"} | {"irq"}
    probe = mkroms.RomAssembler("\n".join([f"{n} = $e600" for n in names if n != "irq"] + frame), "frame")
    probe.run()
    used = {a for a in probe.used if a >= 0xE500} | set(range(0xFFFA, 0x10000))
    fixed = set(used)
    for a in entry:
        assert not {a, a + 1, a + 2} & fixed, hex(a); fixed |= {a, a + 1, a + 2}
    lens = lambda c: sum(map(length, c))
    out = []                                            # (address, code)
    at = {}
    target = lambda n: ("E." + label(key(n))) if key(n) in B.ENTERED else label(key(n))
    unit_of = {x[1]: n for n, c in units.items() for x in c if x[0] == "label"}
    def gap(a):
        b = a
        while b < 0x10000 and (b < a + 3 or b not in fixed): b += 1
        return b - a
    # the code itself at its entry if it fits there, otherwise a jump
    free_units = dict(units)
    tails = lambda c: c[-1][2] if c and c[-1][0] == "jmp" and c[-1][1] == "lab" and c[-1][2] in free_units and free_units[c[-1][2]][0] == ("label", c[-1][2]) else None
    for a, n in sorted(entry.items(), key=lambda x: gap(x[0])):
        u = unit_of[target(n)]
        if u in free_units and units[u][0] == ("label", target(n)) and lens(units[u]) <= gap(a):
            c = free_units.pop(u)
            while tails(c) and lens(c) - 3 + lens(free_units[tails(c)]) <= gap(a): c = c[:-1] + free_units.pop(tails(c))
            out.append((a, c))
        else: out.append((a, [("jmp", "lab", target(n), 0)]))
    for a, c in out: used |= set(range(a, a + lens(c)))
    for u in list(free_units):                          # a function that ends with a jump: the target follows
        if u not in free_units: continue
        c = free_units[u]
        while tails(c) and tails(c) != u and lens(c) + lens(free_units[tails(c)]) < 250: c = c[:-1] + free_units.pop(tails(c))
        free_units[u] = c
    pending = list(free_units.values()); cut = 0
    while pending:
        pending.sort(key=lens, reverse=True)
        c = pending.pop(0); n = lens(c)
        gaps, a = [], 0xE500
        while a < 0xFFFA:
            if a in used: a += 1; continue
            b = a
            while b < 0xFFFA and b not in used: b += 1
            gaps.append((b - a, a)); a = b
        fit = [g for g in gaps if g[0] >= n]
        if not fit:
            size, a = max(gaps)
            if size < 12: return None, sum(g[0] for g in gaps), n + sum(map(lens, pending)), 0
            i, k, best = 0, 0, None
            while k + length(c[i]) + 3 <= size:
                k += length(c[i]); i += 1
                if c[i - 1][0] in ("jmp", "rts") and k >= size * 0.6: best = i
            if best: head, rest = c[:best], c[best:]
            else:
                cut += 1; l = f"cut{cut}"
                head, rest = c[:i] + [("jmp", "lab", l, 0)], [("label", l)] + c[i:]
            pending.append(rest); c = head; n = lens(c)
        else: a = min(fit)[1]
        out.append((a, c)); used |= set(range(a, a + n))
    where = {}
    for a, c in out:
        for x in c:
            if x[0] == "label": where[x[1]] = a
            a += length(x)
    far = set()
    for a, c in out:
        for x in c:
            if x[0] in INV and len(x) == 4 and not -128 <= where[x[2]] - a - 2 <= 127: far.add((x[0], x[2]))
            a += length(x)
    return out, 0x1AFA - len([a for a in used if a < 0xFFFA]), cut, far

def final(funcs):
    funcs = {n: list(c) for n, c in funcs.items()}
    for n in range(40):
        out, left, cut, far = link(funcs)
        if out is None: return None, f"does not fit: {cut} bytes for {left}", None
        if not far: return out, left, cut
        for d in (funcs, RT):
            for u in d: d[u] = [(*x, 5) if x[0] in INV and len(x) == 4 and (x[0], x[2]) in far else x for x in d[u]]
    sys.exit("branches do not settle")

def text(out):
    lines = list(frame)
    for a, c in sorted(out, key=lambda x: x[0]):
        lines.append(f"* = ${a:04x}")
        for no, x in enumerate(c):
            if x[0] == "label": lines.append(san(x[1]) + ":"); continue
            m = x[1]; o = ""
            if m == "acc": o = " a"
            elif m == "imm": o = f" #${x[2]:02x}"
            elif m in ("lo", "hi"): o = f" #{'<' if m == 'lo' else '>'}{san(x[2])}{x[3]:+d}"
            elif m == "byte": o = " " + ",".join(str(b) for b in x[2])
            elif m == "lab":
                if len(x) > 4: lines += [f"        {INV[x[0]]} *+5", f"        jmp {san(x[2])}"]; continue
                o = " " + san(x[2])
            elif m == "abs": o = f" ${x[2]:04x}"
            elif m != "imp":
                b, k = addr(x)
                t = f"${b + k:04x}" if isinstance(b, int) else f"{san(b)}{k:+d}"
                o = {"mem": " %s", "x": " %s,x", "y": " %s,y", "ind": " (%s)", "iny": " (%s),y"}[m] % t
            lines.append("        " + x[0] + o)
    # "*+5" without help of the assembler
    n, res = 0, []
    for l in lines:
        if "*+5" in l: n += 1; res.append(l.replace("*+5", f"far{n}")); pend = f"far{n}:"; continue
        res.append(l)
        if n and pend: res.append(pend); pend = None
    return "\n".join(res) + "\n"

def write(out, base="kernal"):
    t = text(out); open(f"{OUT}/{base}6502.asm", "w").write(t)
    r = mkroms.RomAssembler(t, base + "6502.asm"); rom = r.run()
    low = open("build/free/kernal.rom", "rb").read()
    k = bytearray(rom[0x4000:])
    k[:0x4F0] = low[:0x4F0]
    for a in range(0xE500, 0xFFFA):
        if a not in r.used: k[a - 0xE000] = 0x60
    open(f"{OUT}/{base}.rom", "wb").write(k)
    return r, k

if __name__ == "__main__":
    r = alive(funcs)
    print("functions", len(funcs), "bytes", sum(map(total_len, funcs.values())), "runtime + data", sum(map(total_len, r.values())), "memory", nmem, "leaves", len(leaves))
    for n, c in sorted(funcs.items(), key=lambda x: -total_len(x[1]))[:25]: print(f"{total_len(c):5d} {n}")
    out, left, cut = final(funcs)
    if out is None: sys.exit(left)
    r, k = write(out)
    import json; json.dump(sorted(set(memory) | {place[v] for v in ("A_", "X_", "Y_", "P_", "T_")} | {place[v] for v in place if v.startswith("k.")}), open(OUT + "/memory.json", "w"))
    print("free bytes left", left, "cuts", cut, "used", len([a for a in r.used if a >= 0xE500]))
