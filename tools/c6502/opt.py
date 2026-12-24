"""opt.py - makes the instructions shorter, finds places for variables, and takes out
what occurs several times"""
import collections

import ir
from ir import FUNCS, VARS

INV = {"beq": "bne", "bne": "beq", "bcc": "bcs", "bcs": "bcc", "bmi": "bpl", "bpl": "bmi", "bvc": "bvs", "bvs": "bvc"}
A, X, Y, C, Z, V = 1, 2, 4, 8, 16, 32                   # Z: Z and N
ALL = 63
EFFECTS = {                                             # mnemonic: (what it needs, what it changes)
    "lda": (0, A | Z), "ldx": (0, X | Z), "ldy": (0, Y | Z), "sta": (A, 0), "stx": (X, 0), "sty": (Y, 0),
    "tax": (A, X | Z), "tay": (A, Y | Z), "txa": (X, A | Z), "tya": (Y, A | Z), "tsx": (0, X | Z), "txs": (X, 0),
    "adc": (A | C, A | C | Z | V), "sbc": (A | C, A | C | Z | V), "cmp": (A, C | Z), "cpx": (X, C | Z), "cpy": (Y, C | Z),
    "and": (A, A | Z), "ora": (A, A | Z), "eor": (A, A | Z), "bit": (A, Z | V), "inc": (0, Z), "dec": (0, Z),
    "asl": (0, C | Z), "lsr": (0, C | Z), "rol": (C, C | Z), "ror": (C, C | Z), "inx": (X, X | Z), "dex": (X, X | Z),
    "iny": (Y, Y | Z), "dey": (Y, Y | Z), "clc": (0, C), "sec": (0, C), "clv": (0, V), "cli": (0, 0), "sei": (0, 0),
    "cld": (0, 0), "sed": (0, 0), "nop": (0, 0), "pha": (A, 0), "pla": (0, A | Z), "php": (C | Z | V, 0), "plp": (0, C | Z | V),
    "bcc": (C, 0), "bcs": (C, 0), "beq": (Z, 0), "bne": (Z, 0), "bmi": (Z, 0), "bpl": (Z, 0), "bvc": (V, 0), "bvs": (V, 0),
    "brk": (ALL, 0), "rti": (ALL, 0)}
QUIET = {"lda", "ldx", "ldy", "tax", "tay", "txa", "tya", "adc", "sbc", "cmp", "cpx", "cpy", "and", "ora", "eor", "bit",
         "inx", "dex", "iny", "dey", "clc", "sec", "tsx"}      # clv only comes from asm, and there V is an input line
CHANGES = {"inc", "dec", "asl", "lsr", "rol", "ror"}
STORES = {"sta", "stx", "sty"}


class Optimizer:
    def __init__(self, code, target):
        self.code, self.target = code, target           # name -> instructions
        self.raw = target.raw                           # functions with a result in registers or flags
        self.volatile = target.volatile
        self.late = False
        self.last = False
        self.entered = set()                            # labels with a jump from another piece of code (see branches)
        self.held = {}
        self.promised = set(target.promised)            # functions that return with Z and N of their result

    def is_volatile(self, x):
        if isinstance(x[2], int):
            return x[2] + x[3] in ir.VOLATILE or any(a <= x[2] + x[3] <= b for a, b in self.volatile)
        return x[2] in VARS and VARS[x[2]].volatile

    sharing = False                 # link.allocate(): scratch variables count as private ones, too

    def private(self, name):
        return name in VARS and (VARS[name].kind != "static" or self.sharing and name in self.target.scratch)

    # ---------- registers ----------

    def registers(self, x, name):
        """(needs, changes) of an instruction"""
        mn, mode = x[0], x[1]
        if mn in ("jsr", "jmp"):
            if mode == "lab" and (x[2] in FUNCS or x[2] in self.target.routines):
                need = self.inputs(x[2])
                changes = self.changing.get(x[2], (ALL, None))[0]
                return (need, changes) if mn == "jsr" else (need | self.outputs(name) & ~changes, 0)
            if mn == "jmp" and x[2] in self.target.ends:
                return 0, 0
            return ALL, ALL if mn == "jsr" else 0
        if mn == "rts":
            return self.outputs(name), 0
        n, c = EFFECTS[mn]
        if len(x) > 4 and x[4] == "sign":               # BIT, but only for N
            n = 0
        if mode == "x":
            n |= X
        elif mode in ("y", "iny"):
            n |= Y
        elif mode == "acc":
            n |= A
            c |= A
        return n, c

    changing = {}                   # function: registers that it may change, addresses that it may change (None: any)

    def what_changes(self, code):
        """Late, when all variables have addresses and no function gets more registers"""
        home = {x[1]: n for n, c in code.items() for x in c if x[0] == "label"}
        own, calls = {}, {n: set() for n in code}
        for n, c in code.items():
            regs, places = 0, set()
            for x in c:
                if x[0] == "label":
                    continue
                if x[0] == ".byte":
                    regs, places = ALL, None
                elif x[0] in ("jsr", "jmp") and not (x[1] == "lab" and x[2] in home):
                    regs, places = ALL, None
                elif x[0] in ("jsr", "jmp") or x[0] in INV or x[0] == "bra":
                    if home.get(x[2], n) != n:
                        calls[n].add(home[x[2]])
                elif x[0] in ("rts", "rti", "brk"):
                    if x[0] != "rts":
                        regs, places = ALL, None
                else:
                    regs |= self.registers(x, n)[1]
                    if places is not None and (x[0] in STORES or x[0] in ("inc", "dec", "asl", "lsr", "rol", "ror") and x[1] != "acc"):
                        if x[1] == "mem" and isinstance(x[2], int):
                            places.add(x[2] + x[3])
                        else:
                            places = None
            own[n] = regs, places
        out = {}
        for n in code:
            seen, todo, regs, places = {n}, [n], 0, set()
            while todo:
                a = todo.pop()
                regs |= own[a][0]
                places = None if places is None or own[a][1] is None else places | own[a][1]
                for b in calls[a] - seen:
                    seen.add(b)
                    todo.append(b)
            out[n] = regs, places
        return out

    def inputs(self, name):
        if name in self.target.routines:
            return self.target.routines[name][0]
        from gen import assign_registers
        f = FUNCS[name]
        if name in self.raw:
            return ALL
        if self.target.recursive and name in self.target.recursive:
            return 0
        out = 0
        for r in assign_registers(f.params):
            out |= {"a": A, "x": X, "y": Y, "ax": A | X, None: 0}[r]
        return out

    def outputs(self, name):
        if name in self.target.routines:
            return self.target.routines[name][1]
        if name in self.raw:
            return ALL
        ret = FUNCS[name].ret if name in FUNCS else None
        flags = C if self.target.carry else 0
        return flags if not ret or ret[0] > 2 else flags | (A | Z if name in self.promised else A) if ret[0] == 1 else flags | A | X

    def promise(self):
        """Which functions have set the flags for their result at the end anyway? A test after the call is not necessary then."""
        good = {n for n in self.code if n in FUNCS and FUNCS[n].ret and FUNCS[n].ret[0] == 1 and n not in self.raw and n not in self.target.routines and
                not FUNCS[n].address_taken}
        ends = {}
        for n in good:
            self.track(n, self.code[n])
            ends[n] = None if self.known is None else self.exits
        while True:
            bad = {n for n in good if ends[n] is None or not all(e is True or e in good for e in ends[n])}
            if not bad:
                break
            good -= bad
        new = good - self.promised
        self.promised |= good
        return bool(new)

    def flow(self, name, code):
        """registers that are needed after each instruction"""
        where = {x[1]: i for i, x in enumerate(code) if x[0] == "label"}
        live = [0] * (len(code) + 1)
        info = [None if x[0] in ("label", "start") else self.registers(x, name) for x in code]
        again = True
        out = [0] * len(code)
        while again:
            again = False
            for i in range(len(code) - 1, -1, -1):
                x = code[i]
                o = live[i + 1]
                if info[i] is None:
                    v = o
                else:
                    if x[0] in ("rts", "rti", "brk"):
                        o = 0
                    elif x[0] == "jmp":
                        o = live[where[x[2]]] if x[1] == "lab" and x[2] in where else 0
                    elif x[0] in INV and x[2] in where:
                        o |= live[where[x[2]]]
                    if x[0] == "jmp" and x[1] == "lab" and x[2] in where:
                        v = o
                    else:
                        v = o & ~info[i][1] | info[i][0]
                if out[i] != o or live[i] != v:
                    again |= live[i] != v
                    out[i], live[i] = o, v
        return out

    # ---------- small steps ----------

    def tidy(self, name, code):
        entries = self.target.entries
        changed = True
        while changed:
            changed = False
            used = {x[2] for x in code if x[0] not in ("label", "start") and x[1] in ("lab", "lo", "hi")}
            out, dead = [], False
            for x in code:                              # what cannot be reached, labels without use
                if x[0] == "label":
                    if x[1] in used or x[1] == name or x[1] in entries:
                        out.append(x)
                        dead = False
                    else:
                        changed = True
                elif dead:
                    changed = True
                else:
                    out.append(x)
                    dead = x[0] in ("jmp", "rts", "rti")
            code = out
            where = {x[1]: i for i, x in enumerate(code) if x[0] == "label"}

            def after(i):
                while i < len(code) and code[i][0] in ("label", "start"):
                    i += 1
                return code[i] if i < len(code) else None
            out, i = [], 0
            while i < len(code):
                x = code[i]
                nxt = code[i + 1] if i + 1 < len(code) else None
                if x[0] not in ("label", "start") and x[1] == "lab" and x[2] in where and x[0] != "jsr":
                    here = i + 1
                    while here < len(code) and code[here][0] == "label" and code[here][1] != x[2]:
                        here += 1
                    if here < len(code) and code[here] == ("label", x[2]):      # to the next one
                        i += 1
                        changed = True
                        continue
                    t = after(where[x[2]])
                    if t and t[0] == "jmp" and t[1] == "lab" and t[2] != x[2] and (x[0] == "jmp" or t[2] in where):
                        code[i] = (x[0], "lab", t[2], 0)
                        changed = True
                        continue
                    if t and x[0] == "jmp" and t[0] == "rts":
                        code[i] = t
                        changed = True
                        continue
                    if t and x[0] == "jmp" and t[1] in ("imp", "acc") and t[0] in QUIET | {"cli", "sei"}:
                        j = code.index(t, where[x[2]])
                        if j + 1 < len(code) and code[j + 1][0] == "rts":
                            code[i:i + 1] = code[j:j + 2]
                            where = {y[1]: k for k, y in enumerate(code) if y[0] == "label"}
                            changed = True
                            continue
                    if t and t[0] in INV and x[0] in INV and t[2] in where and (t[0] == x[0]) and t[2] != x[2]:
                        code[i] = (x[0], "lab", t[2], 0)
                        changed = True
                        continue
                    if x[0] in INV and nxt and nxt[0] == "jmp" and nxt[1] == "lab" and nxt[2] in where:
                        j = i + 2
                        while j < len(code) and code[j][0] == "label" and code[j][1] != x[2]:
                            j += 1
                        if j < len(code) and code[j] == ("label", x[2]):
                            out.append((INV[x[0]], "lab", nxt[2], 0))
                            i += 2
                            changed = True
                            continue
                if x[0] in ("jmp", "rts") and nxt and nxt[0] == "label" and after(i + 1) == x:      # the same follows
                    i += 1
                    changed = True
                    continue
                if x[0] == "jsr" and x[1] == "lab" and nxt and nxt[0] == "rts" and x[2] not in self.target.returning:
                    out.append(("jmp", *x[1:]))
                    i += 2
                    changed = True
                    continue
                out.append(x)
                i += 1
            code = out
        return code

    def track(self, name, code):
        """what is in A, X and Y? leaves out what is there already, and what nobody needs"""
        live = [ALL] * len(code) if self.last else self.flow(name, code)
        where = {x[1] for x in code if x[0] == "label"}
        taken = {x[2] for x in code if x[0] not in ("label", "start") and x[1] in ("lab", "lo", "hi") and x[0] not in INV and x[0] != "jmp"}
        taken |= self.entered
        self.known = {}                                 # label: what all jumps to it have in common
        for turn in range(60):
            before = {n: s[1:] for n, s in self.known.items()}
            out, changed = self.track_once(name, code, live, where, taken)
            if before == {n: s[1:] for n, s in self.known.items()}:
                return out, changed
        self.known = None                               # does not come to an end: every label is a new start
        return self.track_once(name, code, live, where, taken)

    def arrive(self, label, state):
        """a jump to the label with these contents"""
        if self.known is None:
            return
        regs, zn, carry = state
        now, same = self.new.get(label), self.same
        if now:
            regs = {r: now[1][r] & regs[r] for r in regs}
            zn, carry, same = zn if zn == now[2] else None, carry if carry == now[3] else None, same if same == now[4] else None
            count = now[0] + 1
        else:
            regs, count = {r: frozenset(v) for r, v in regs.items()}, 1
        self.new[label] = count, regs, zn, carry, same

    @staticmethod
    def unnamed(regs, r, i):
        """what the instruction number i copies gets a name"""
        for q in regs:
            regs[q] = regs[q] - {("v", i)}
        regs[r] = {("v", i)}

    def track_once(self, name, code, live, where, taken):
        out, regs, zn, changed = [], {"a": set(), "x": set(), "y": set()}, None, False
        code = list(code)                               # index_in_y() changes it, and this turn may not be the last one
        carry, falls = None, True
        surely = None                                   # this branch would be taken, as the opposite one was not
        self.new, self.exits = {}, []
        self.same = None                                # C, Z and N come from this comparison

        def kill(pred):
            for r in regs:
                regs[r] = {k for k in regs[r] if not pred(k)}

        def key(x):
            if x[1] == "imm":
                return ("i", x[2])
            if x[1] == "mem" and not self.is_volatile(x):
                return ("m", x[2], x[3])
            if x[1] == "x" and mn in ("lda", "sta") and not self.is_volatile(x):
                return ("x", x[2], x[3])                # as long as X stays the same
        i = 0
        while i < len(code):
            x = code[i]
            mn = x[0]
            if mn == "label":
                if self.known is None or x[1] == name or x[1] in taken or x[1] in self.target.entries or x[1] in self.target.entry_points.values():
                    regs, zn, carry = {"a": set(), "x": set(), "y": set()}, None, None
                    self.same = None
                else:
                    if falls:
                        self.arrive(x[1], (regs, zn, carry))
                    # jumps from further down: what they brought in the last turn, nothing yet = anything
                    s = self.known.get(x[1])
                    now = self.new.get(x[1])
                    if s and now:
                        regs = {r: set(s[1][r] & now[1][r]) for r in regs}
                        zn, carry = s[2] if s[2] == now[2] else None, s[3] if s[3] == now[3] else None
                        self.same = s[4] if s[4] == now[4] else None
                    elif s or now:
                        s = s or now
                        regs, zn, carry, self.same = {r: set(s[1][r]) for r in regs}, s[2], s[3], s[4]
                    else:
                        regs, zn, carry, self.same = {"a": set(), "x": set(), "y": set()}, None, None, None
                falls, surely = True, None
                out.append(x)
                i += 1
                continue
            if surely and mn not in INV and mn != "jmp" and (mn == "start" or self.registers(x, name)[1] & (V if surely[:2] == "bv" else Z)):
                surely = None
            if mn == "start":
                out.append(x)
                i += 1
                continue
            k = key(x)
            self.held[i] = frozenset(regs["a"])
            if mn in QUIET and not live[i] & self.registers(x, name)[1] and not (x[1] in ("mem", "x", "y", "iny") and
                                                                              (x[1] == "iny" or self.is_volatile(x))):
                changed = True
                i += 1
                continue
            flags = live[i] & Z
            if mn in ("cmp", "cpx", "cpy") and k and self.same == (mn, k):
                changed = True
                i += 1
                continue
            if mn == "bit" and x[1] == "mem" and self.same == ("bit", ("m", *x[2:4])) and not self.is_volatile(x) and not live[i] & Z:
                changed = True                          # N and V are still there
                i += 1
                continue
            if mn not in INV and mn != "jmp" and (self.registers(x, name)[1] & (C | Z) or mn in STORES and self.same and self.same[1][0] == "m" and
                                                  (x[1] != "mem" or self.same[1][1:] == x[2:4])):
                self.same = (mn, k) if mn in ("cmp", "cpx", "cpy") and k else ("bit", ("m", *x[2:4])) if mn == "bit" and x[1] == "mem" else None
            if mn not in ("bne", "beq") and self.registers(x, name)[1] & X:
                kill(lambda q: q[0] == "x")
            if mn == "lda" and x[1] == "mem" and not live[i] & A and i + 1 < len(code) and code[i + 1][0] in ("bmi", "bpl") and \
                    not live[i + 1] & Z and not (k and k in regs["a"]) and regs["a"]:
                out.append(("bit", *x[1:4], "sign"))    # what is in A stays there
                zn, changed = None, True
                i += 1
                continue
            if mn in ("lda", "ldx", "ldy"):
                r = mn[2]
                if k and k in regs[r] and (zn == r or not flags) and (self.late or x[:3] != ("lda", "imm", 0) or
                                                                      code[i + 1:i + 2] != [("rol", "acc", None, 0)]):      # from_carry() looks for it
                    changed = True
                    i += 1
                    continue
                alt = None
                if k:
                    if r == "a":
                        alt = "txa" if k in regs["x"] else "tya" if k in regs["y"] else None
                    elif k in regs["a"]:
                        alt = "ta" + r
                    elif k[0] == "i":                   # one more or less than what is there
                        for q in regs[r]:
                            if q[0] == "i" and (q[1] + 1 & 255) == k[1]:
                                alt = "in" + r
                            elif q[0] == "i" and (q[1] - 1 & 255) == k[1]:
                                alt = "de" + r
                if alt:
                    x = (alt, "imp", None, 0)
                    mn, changed = alt, True
                    if alt[:2] in ("in", "de"):
                        regs[r], zn = {k}, r
                        out.append(x)
                        i += 1
                        continue
                else:
                    regs[r], zn = {k} if k else set(), r
            if mn in ("txa", "tya") and zn == mn[1] and not live[i] & A:
                changed = True
                i += 1
                continue
            if mn in ("tax", "tay") and zn == "a" and not live[i] & (X if mn == "tax" else Y):
                changed = True                          # only for the flags, and they are right
                i += 1
                continue
            if mn in ("tax", "tay"):
                if regs["a"] & regs[mn[2]] and (not flags or zn in ("a", mn[2])):
                    changed = True
                    i += 1
                    continue
                if not regs["a"]:
                    self.unnamed(regs, "a", i)
                if mn == "tax" and regs["a"] & regs["y"] and not flags and self.index_in_y(code, i - 1, live):
                    changed = True
                    i += 1
                    continue
                regs[mn[2]], zn = set(regs["a"]), mn[2]
            elif mn in ("txa", "tya"):
                if regs["a"] & regs[mn[1]] and (not flags or zn in ("a", mn[1])):
                    changed = True
                    i += 1
                    continue
                if not regs[mn[1]]:
                    self.unnamed(regs, mn[1], i)
                regs["a"], zn = set(regs[mn[1]]), "a"
            elif mn in STORES:
                r = mn[2]
                if k and k in regs[r]:
                    changed = True
                    i += 1
                    continue
                if mn == "sta" and x[1] == "mem" and not live[i] & A:
                    for q in "xy":
                        if regs["a"] & regs[q]:         # then A may not be necessary at all
                            x, mn, r, changed = ("st" + q, *x[1:]), "st" + q, q, True
                            break
                far = lambda q: q[0] == "x" and (x[1] == "iny" or q[1] == x[2] or isinstance(q[1], int) or isinstance(x[2], int))
                if k and k[0] == "m":
                    kill(lambda q: q == k or far(q))
                    regs[r].add(k)
                elif x[1] == "mem":
                    kill(lambda q: q[0] == "m" and q[1:] == x[2:4] or far(q))
                elif x[1] in ("x", "y"):
                    kill(far)
                    if isinstance(x[2], int):
                        kill(lambda q: q[0] == "m" and isinstance(q[1], int) and x[2] <= q[1] < x[2] + 256)
                    else:
                        kill(lambda q: q[0] == "m" and q[1] == x[2])
                    if k:
                        regs[r].add(k)
                elif x[1] == "iny":
                    kill(far)
                    kill(lambda q: q[0] == "m" and (self.late or q[1] >= 0x200 if isinstance(q[1], int) else bool(q[1] in VARS and VARS[q[1]].area)))
            elif mn in CHANGES and x[1] != "acc":
                kill(lambda q: q[0] == "x")
                if x[1] == "mem":
                    kill(lambda q: q[0] == "m" and q[1:] == x[2:4])
                else:
                    kill(lambda q: q[0] == "m" and (isinstance(q[1], int) if isinstance(x[2], int) else q[1] == x[2]))
                zn = None
                if mn not in ("inc", "dec"):
                    carry = None
            elif mn in ("and", "ora", "eor") and x[1] == "imm":
                n = x[2]
                known = [q[1] for q in regs["a"] if q[0] == "i"]
                if n == {"and": 255, "ora": 0, "eor": 0}[mn] and (not flags or zn == "a"):
                    changed = True
                    i += 1
                    continue
                if known:
                    v = {"and": known[0] & n, "ora": known[0] | n, "eor": known[0] ^ n}[mn]
                    out.append(("lda", "imm", v, 0))
                    regs["a"], zn, changed = {("i", v)}, "a", True
                    i += 1
                    continue
                regs["a"], zn = set(), "a"
            elif mn in ("and", "ora", "eor", "adc", "sbc", "pla") or x[1] == "acc":
                regs["a"], zn = set(), "a"
                carry = None
            elif mn in ("inx", "dex", "iny", "dey"):
                r, d = mn[2], 1 if mn[0] == "i" else -1
                regs[r], zn = {("i", q[1] + d & 255) for q in regs[r] if q[0] == "i"}, r
            elif mn == "tsx":
                regs["x"], zn = set(), "x"
            elif mn in ("cmp", "cpx", "cpy", "bit"):
                r = {"cmp": "a", "cpx": "x", "cpy": "y", "bit": None}[mn]
                if x[1] == "imm" and x[2] == 0 and r and not live[i] & C and zn == r:
                    changed = True
                    i += 1
                    continue
                zn, carry = None, carry if mn == "bit" else None
                if x[1] == "imm" and i + 1 < len(code) and code[i + 1][0] in ("bne", "beq"):
                    same = {**regs, r: regs[r] | {("i", x[2])}}
                    out += [x, code[i + 1]]
                    self.arrive(code[i + 1][2], (same if code[i + 1][0] == "beq" else regs, None, None))
                    if code[i + 1][0] == "bne":
                        regs = same
                    i += 2
                    continue
            elif mn in ("clc", "sec"):
                if carry == mn:
                    changed = True
                    i += 1
                    continue
                carry = mn
            elif mn == "bcc":
                self.arrive(x[2], (regs, zn, "clc"))
                carry = "sec"
                out.append(x)
                i += 1
                continue
            elif mn == "bcs":
                self.arrive(x[2], (regs, zn, "sec"))
                carry = "clc"
                out.append(x)
                i += 1
                continue
            elif mn == "bne":
                self.arrive(x[2], (regs, zn, carry))
                surely = "beq"
                if zn:
                    regs[zn].add(("i", 0))
            elif mn == "beq":
                self.arrive(x[2], ({**regs, zn: regs[zn] | {("i", 0)}} if zn else regs, zn, carry))
                surely = "bne"
            elif mn in INV:
                self.arrive(x[2], (regs, zn, carry))
                surely = INV[mn]
            elif mn == "jmp":
                if self.last and x[1] == "lab" and x[2] in where:       # a branch is shorter if we know that it is taken
                    known = [q[1] for q in regs[zn] if q[0] == "i"] if zn else []
                    b = {"clc": "bcc", "sec": "bcs", None: None}[carry] or known and ("bne" if known[0] else "beq") or surely
                    if b:
                        self.arrive(x[2], (regs, zn, carry))
                        out.append(("bra", "lab", x[2], b))
                        falls = False
                        i += 1
                        continue
                if x[1] == "lab":
                    self.arrive(x[2], (regs, zn, carry))
                if x[1] != "lab" or x[2] not in where:
                    self.exits.append(x[2] if x[1] == "lab" else False)
                falls = False
            elif mn in ("rts", "rti", "brk"):
                self.exits.append(zn == "a")
                falls = False
            elif mn == "jsr":
                changes, places = self.changing.get(x[2], (ALL, None)) if x[1] == "lab" else (ALL, None)
                for r, bit in (("a", A), ("x", X), ("y", Y)):
                    regs[r] = set() if changes & bit else {k for k in regs[r] if k[0] in "iv" or
                                                           k[0] == "m" and places is not None and k[1] + k[2] not in places}
                zn, carry = "a" if x[2] in self.promised else None, None
            elif mn == "plp":
                zn, carry = None, None
            out.append(x)
            i += 1
        if self.known is not None:
            self.known = self.new
        return out, changed

    # ---------- which variable is needed where ----------

    def number(self):
        """a bit for every byte of a private variable, one for an area"""
        self.bit = {}
        for c in self.code.values():
            for x in c:
                if x[0] not in ("label",) and len(x) > 2 and isinstance(x[2], str) and self.private(x[2]) or x[0] == "start" and self.private(x[1]):
                    n = x[1] if x[0] == "start" else x[2]
                    if n not in self.bit:
                        self.bit[n] = None
        k = 0
        for n in self.bit:
            size = 1 if VARS[n].area else 4 if VARS[n].kind == "cell" else VARS[n].size()
            self.bit[n] = (k, size)
            k += size
        self.names = [None] * k
        for n, (a, s) in self.bit.items():
            for i in range(s):
                self.names[a + i] = n

    def mask(self, name, i=None):
        a, s = self.bit[name]
        if i is None:
            return (1 << s) - 1 << a
        return 1 << a + min(i, s - 1)

    def variables(self, x):
        """(uses, definitions) as bits"""
        if x[0] == "start":
            return 0, self.mask(x[1]) if x[1] in self.bit else 0
        if x[0] in ("label", "save", "restore") or not isinstance(x[2], str) or x[2] not in self.bit:
            return 0, 0
        n, mode = x[2], x[1]
        if VARS[n].area or mode in ("iny", "ind", "lo", "hi", "x", "y"):
            return self.mask(n), 0
        if x[0] in STORES:
            return 0, self.mask(n, x[3])
        return self.mask(n, x[3]), 0

    @staticmethod
    def in_tables(c):
        """functions in the tables that these instructions use"""
        import passes
        from ir import DATA
        return {f for x in c if x[0] not in ("label", "start") and len(x) > 2 and isinstance(x[2], str) and x[2] in DATA for f in passes.behind(x[2])}

    def graph(self):
        """who calls whom, and which variables that touches"""
        code = self.code
        self.direct = {n: {x[2] for x in c if x[0] in ("jsr", "jmp", "lo", "hi") + tuple(INV) and x[1] == "lab" and x[2] in code and x[2] != n} for n, c in code.items()}
        for n, c in code.items():
            if any(x[0] == "rti" for x in c):           # PHA, PHA, PHP, RTI: a jump with a table of functions
                self.direct[n] |= self.in_tables(c) & set(code)
        taken = {f.name for f in FUNCS.values() if f.address_taken and f.name in code}
        for n, c in code.items():
            # also as the last thing of a function, where the call has become a jump
            if any(x[2].startswith("CALLF") for x in c if x[0] in ("jsr", "jmp") and x[1] == "lab" and isinstance(x[2], str)):
                self.direct[n] |= taken
        own = {}
        for n, c in code.items():
            m = 0
            for x in c:
                if x[0] != "label":
                    u, d = self.variables(x)
                    m |= u | d
            own[n] = m
        self.own = own
        self.all = {}
        for n in code:
            seen, todo, m = {n}, [n], 0
            while todo:
                a = todo.pop()
                m |= own[a]
                for b in self.direct[a]:
                    if b not in seen:
                        seen.add(b)
                        todo.append(b)
            self.all[n] = m

    def result(self, name):
        """variables that are the result of a function"""
        if name in self.target.routines:
            names = self.target.routines[name][2]
        else:
            f = FUNCS.get(name)
            names = ["R" + ("_i" if f.interrupt else "")] if f and f.ret and f.ret[0] > 2 else []
        m = 0
        for n in names:
            if n in self.bit:
                m |= self.mask(n)
        return m

    def liveness(self):
        """variables that are needed after each instruction"""
        code = self.code
        params = {}
        for n in code:
            m = 0
            for p in FUNCS[n].params if n in FUNCS else []:
                if p in self.bit:
                    m |= self.mask(p)
            for p in VARS:
                if VARS[p].kind == "cell" and p in self.bit:
                    m |= self.mask(p)
            params[n] = m
        scratch = 0                                     # no parameters, but they pass values from one function to the other
        for p in self.bit:
            if VARS[p].kind == "static":
                scratch |= self.mask(p)
        params = {n: m | scratch for n, m in params.items()}
        needed = {n: 0 for n in code}                   # scratch variables that a caller reads after the function
        entry = {n: 0 for n in code}
        results = {n: self.result(n) for n in code}
        escaped = {}
        for n, c in code.items():
            m = 0
            for x in c:
                if x[0] not in ("label", "save", "restore") and x[1] in ("lo", "hi") and x[2] in self.bit:
                    m |= self.mask(x[2])
            escaped[n] = m
        lives = {}
        prepared = {}
        for n, c in code.items():
            where = {x[1]: i for i, x in enumerate(c) if x[0] == "label"}
            prepared[n] = where, [self.variables(x) for x in c]
        callers = collections.defaultdict(set)
        for n in code:
            for m in self.direct[n]:
                callers[m].add(n)
        todo = list(code)
        while todo:
            n = todo.pop()
            c = code[n]
            where, info = prepared[n]
            live, out = [0] * (len(c) + 1), [0] * len(c)
            again = True
            while again:
                again = False
                for i in range(len(c) - 1, -1, -1):
                    x = c[i]
                    o = live[i + 1]
                    mn = x[0]
                    if mn in ("rts", "rti"):
                        o = results[n] | needed[n]
                    elif mn == "jmp":
                        o = live[where[x[2]]] if x[1] == "lab" and x[2] in where else results[n] | needed[n]
                    elif mn in INV:
                        o |= live[where[x[2]]] if x[2] in where else 0
                    o |= escaped[n]
                    u, d = info[i]
                    v = o & ~d
                    if mn in ("jsr", "jmp") and x[1] == "lab" and x[2] in code and (mn == "jsr" or x[2] not in where):
                        v = v & ~results[x[2]] & ~scratch | entry[x[2]]
                        if x[2].startswith("CALLF"):
                            for t in self.direct[n]:
                                if FUNCS.get(t) and FUNCS[t].address_taken:
                                    v |= entry[t]
                    v |= u
                    if v != live[i] or o != out[i]:
                        again |= v != live[i]
                        live[i], out[i] = v, o
            lives[n] = out
            if scratch:
                for i, x in enumerate(c):
                    if x[0] in ("jsr", "jmp") and x[1] == "lab" and x[2] in code:
                        for t in [x[2]] + (list(self.direct[n]) if x[2].startswith("CALLF") else []):
                            if out[i] & scratch & ~needed[t]:
                                needed[t] |= out[i] & scratch
                                if t not in todo:
                                    todo.append(t)
            e = live[0] & params[n]
            if e != entry[n]:
                entry[n] = e
                todo += [m for m in {*callers[n], n} if m not in todo]
        self.entry = entry
        return lives

    def dead_stores(self):
        self.number()
        self.graph()
        lives = self.liveness()
        n = 0
        read = {x[2] for c in self.code.values() for x in c if x[0] not in ("label", "start") and x[0] not in STORES and isinstance(x[2], str)}
        for name, c in self.code.items():
            keep = []
            for i, x in enumerate(c):
                if x[0] in STORES and x[1] == "mem" and isinstance(x[2], str) and x[2] in VARS:
                    v = VARS[x[2]]
                    if v.kind == "static" and not v.volatile and not v.area and x[2] not in read or \
                       x[2] in self.bit and not v.area and not lives[name][i] & self.mask(x[2], x[3]):
                        n += 1
                        continue
                keep.append(x)
            self.code[name] = keep
        return n

    def run(self):
        for turn in range(40):
            again = False
            for n in self.code:
                c = self.tidy(n, self.code[n])
                c, ch = self.track(n, c)
                self.code[n] = c
                again |= ch
            again |= self.windows()
            if not self.dead_stores() and not again:
                break
        if self.promote() | self.promise():
            self.run()

    def finish(self, code):
        """again when all variables have addresses: moves from a place to itself disappear"""
        self.code, self.late = code, True
        for turn in range(10):
            again = False
            now = self.what_changes(code)
            assert not self.changing or all(not now[n][0] & ~r for n, (r, p) in self.changing.items()), "a function changes more registers now"
            self.changing = now
            for n in code:
                c = self.tidy(n, code[n])
                c, ch = self.track(n, c)
                code[n] = c
                again |= ch
            if not again and not self.windows():
                break
        return self.code

    def branches(self, code):
        """after everything else: jumps that could be branches"""
        self.last, self.changing = True, self.what_changes(code)
        home = {x[1]: n for n, c in code.items() for x in c if x[0] == "label"}
        # the end of a function can be in a shared piece, which jumps back into the function
        self.entered = {x[2] for n, c in code.items() for x in c
                        if x[0] not in ("label", "start") and len(x) > 2 and x[1] in ("lab", "lo", "hi") and home.get(x[2]) != n}
        for n, c in code.items():
            if c[0][0] == "label" and not any(x[0] == ".byte" for x in c):
                code[n], _ = self.track(n, c)

    def truth(self, c, live, n):
        """1 or 0 from the carry: without branches"""
        out, i = [], 0
        uses = collections.Counter(x[2] for x in c if x[0] != "label" and x[1] in ("lab", "lo", "hi"))
        while i < len(c):
            w = c[i:i + 6]
            if len(w) == 6 and w[0][0] in ("bcc", "bcs", "beq", "bne") and w[1][:3] in (("lda", "imm", 1), ("lda", "imm", 0)) and w[2][0] == "jmp" and \
               w[3] == ("label", w[0][2]) and w[4][:2] == ("lda", "imm") and w[4][2] == 1 - w[1][2] and w[5] == ("label", w[2][2]) and \
               uses[w[0][2]] == 1 and not live[i + 4] & C and not (w[0][0] in ("beq", "bne") and not (out and out[-1][0] in ("lda", "and", "ora", "eor", "txa", "tya"))):
                one = w[1][2] == 1                      # not taken: this value
                if w[0][0] in ("beq", "bne"):
                    out.append(("cmp", "imm", 1, 0))    # carry: not zero
                    keep = one == (w[0][0] == "beq")
                else:
                    keep = one == (w[0][0] == "bcc")
                out += [("lda", "imm", 0, 0), ("rol", "acc", None, 0)] + ([] if keep else [("eor", "imm", 1, 0)]) + [w[5]]
                i += 6
                self.found = True
                continue
            out.append(c[i])
            i += 1
        return out

    def windows(self):
        """a few patterns"""
        self.found = False
        for n, c in self.code.items():
            self.code[n] = self.truth(c, self.flow(n, c), n)
        return self.pairs() or self.found

    def pairs(self):
        changed = False
        for n, c in self.code.items():
            live = self.flow(n, c)
            out, i = [], 0
            while i < len(c):
                x = c[i]
                y = c[i + 1] if i + 1 < len(c) else ("label", "")
                z = c[i + 2] if i + 2 < len(c) else ("label", "")
                if x[0] in ("txa", "tya") and y[0] == "cmp" and y[1] in ("imm", "mem") and not live[i + 1] & A:
                    out.append(("cp" + x[0][1], *y[1:]))
                    i += 2
                elif x[0] in ("txa", "tya") and y[0] == "sta" and y[1] == "mem" and not live[i + 1] & (A | Z):
                    out.append(("st" + x[0][1], *y[1:]))
                    i += 2
                elif x[0] in CHANGES and x[1] == "mem" and y[0] == "bit" and y[1:4] == x[1:4] and len(y) > 4 and not self.is_volatile(x):
                    out.append(x)                       # N is there already
                    i += 2
                elif x[0] == "lda" and x[1] in ("imm", "mem") and y[0] in ("tax", "tay") and not live[i + 1] & A:
                    out.append(("ld" + y[0][2], *x[1:]))
                    i += 2
                elif x[0] == "lda" and x[1] in ("imm", "mem") and y[0] == "sta" and y[1] == "mem" and z[0] in ("ldx", "ldy") and z[1:] == y[1:] and not live[i + 2] & A and not self.is_volatile(y):
                    out += [("ld" + z[0][2], *x[1:]), ("st" + z[0][2], *y[1:])]
                    i += 3
                elif (x[0] == "lda" and x[1] in ("imm", "mem") or x[0] in ("txa", "tya")) and (y[0], z[0]) in (("clc", "adc"), ("sec", "sbc")) and \
                        z[1:3] == ("imm", 1) and not live[i + 2] & (C | V) and self.one_more(c, i, live, out):   # counting leaves V as it is
                    i += 4 if c[i + 3][0] in ("tax", "tay") and not live[i + 3] & A else 3
                elif x[:3] == ("lda", "imm", 0) and y[:2] == ("rol", "acc") and (used := self.from_carry(c, i, live, out)):
                    i += used
                elif x[0] == "cmp" and x[1:3] == ("imm", 1) and y[0] in ("bcc", "bcs") and not live[i + 1] & (C | Z) and out and \
                        out[-1][0] in ("lda", "and", "ora", "eor", "txa", "tya"):
                    out.append(({"bcc": "beq", "bcs": "bne"}[y[0]], *y[1:]))
                    i += 2
                elif x[0] == "tya" and y[0] == "tax" and self.index_in_y(c, i, live):
                    out.append(x)
                    i += 2
                elif x[0] in INV and y[0] in INV and x[2] == y[2] and INV[x[0]] == y[0]:
                    out.append(("jmp", "lab", x[2], 0))
                    i += 2
                elif x[0] in CHANGES and x[1] == "mem" and y[0] in ("lda", "ldx", "ldy") and y[1:] == x[1:] and not self.is_volatile(x) and \
                        not live[i + 1] & {"a": A, "x": X, "y": Y}[y[0][2]]:
                    out.append(x)                       # the flags are right already
                    i += 2
                elif x[0] == "eor" and x[1:3] == ("imm", 255) and y[0] == "eor" and y[1:3] == ("imm", 255) and not live[i + 1] & Z:
                    i += 2
                else:
                    out.append(x)
                    i += 1
                    continue
                changed = True
            self.code[n] = out
        return changed

    @staticmethod
    def index_in_y(c, i, live):
        """TYA, TAX, and then X is only an index: Y can do that, too"""
        j, at = i + 2, []
        while j < len(c) and live[j - 1] & X:
            x = c[j]
            if x[0] in ("label", "jsr", "jmp", "rts", "start", "tay", "ldy", "iny", "dey", "txa", "stx", "inx", "dex", "cpx", "txs", "ldx", "tax", "tsx") or x[0] in INV or x[0] == "bra":
                return False
            if x[1] == "x":
                if x[0] not in ("lda", "sta", "adc", "sbc", "and", "ora", "eor", "cmp"):
                    return False
                at.append(j)
            j += 1
        if j >= len(c) or live[j - 1] & X or not at:
            return False
        for j in at:
            c[j] = (c[j][0], "y", *c[j][2:])
        return True

    def from_carry(self, c, i, live, out):
        """A = carry, and then a branch if A is 0 or not"""
        turn = c[i + 2][:3] == ("eor", "imm", 1)
        copy = c[i + 2 + turn][0] in ("tax", "tay") and not live[i + 2 + turn] & (X if c[i + 2 + turn][0] == "tax" else Y)     # only for the flags
        b = c[i + 2 + turn + copy] if i + 2 + turn + copy < len(c) else ("label", "")
        if b[0] not in ("beq", "bne") or live[i + 2 + turn + copy] & (A | Z):
            return False
        out.append(("bcs" if (b[0] == "bne") != turn else "bcc", *b[1:]))
        return 3 + turn + copy

    def one_more(self, c, i, live, out):
        """A = value + 1 or - 1, perhaps on the way to X or Y: counted there"""
        x, step = c[i], "in" if c[i + 1][0] == "clc" else "de"
        after = c[i + 3] if i + 3 < len(c) else ("label", "")
        if after[0] in ("tax", "tay") and not live[i + 3] & A:
            r = after[0][2]
            if x[0] == "lda":
                out.append(("ld" + r, *x[1:]))
            elif x[0][1] != r:
                out += [x, after]
            out.append((step + r, "imp", None, 0))
            return True
        for r, R in (("x", X), ("y", Y)):               # one byte less with a free register
            if x[0] == "lda" and not live[i + 2] & R:
                out += [("ld" + r, *x[1:]), (step + r, "imp", None, 0), (f"t{r}a", "imp", None, 0)]
                return True
        return False

    # ---------- variables in X or Y ----------

    def promote(self):
        """Keeps a variable of one byte in X or Y instead of memory. Allowed if nobody else
        changes the register while the variable is needed, and nobody needs another value
        in the register when the variable changes."""
        done = 0
        for name in self.code:
            while name not in self.raw:
                self.number()
                self.graph()
                lives = self.liveness()
                c, best = self.code[name], None
                regs = self.flow(name, c)
                self.held = {}                          # what A has before each instruction
                self.track(name, c)
                info = [None if x[0] in ("label", "start") else self.registers(x, name) for x in c]
                uses = collections.defaultdict(list)
                for i, x in enumerate(c):
                    if info[i] and isinstance(x[2], str) and x[2] in self.bit:
                        uses[x[2]].append(i)
                others = 0
                for m in self.code:
                    others |= self.own[m] if m != name else 0
                for v, at in uses.items():
                    bit = self.mask(v)
                    if VARS[v].area or VARS[v].kind == "cell" or VARS[v].volatile or self.bit[v][1] != 1 or \
                       self.entry[name] & bit or others & bit or any(c[i][1] != "mem" for i in at):
                        continue
                    changing = 0
                    for i, x in enumerate(c):
                        if info[i] and lives[name][i] & bit and i not in at:
                            changing |= info[i][1] & (~{"tax": X, "tay": Y}.get(x[0], 0) if ("m", v, 0) in self.held.get(i, ()) else ALL)
                    for r, R in (("x", X), ("y", Y)):
                        if changing & R:
                            continue
                        gain = self.replace(c, v, r, R, set(at), regs, lives[name], bit)
                        if gain and (best is None or gain[0] > best[0]):
                            best = gain
                if not best or best[0] <= 0:
                    break
                self.code[name] = best[1]
                done += 1
        return done

    def replace(self, c, v, r, R, at, regs, lives, bit):
        """(bytes saved, new code) or None"""
        other = "y" if r == "x" else "x"
        out, gain, other_mode = [], 0, None
        for i, x in enumerate(c):
            if i == other_mode:
                x = (x[0], "y", *x[2:])
            if x[0] == "ta" + r and ("m", v, 0) in self.held.get(i, ()) and lives[i] & bit:
                if regs[i] & Z:
                    return None
                gain += 1                               # the register has it already
                continue
            if i not in at:
                out.append(x)
                continue
            mn = x[0]
            if mn == "ldx" and r == "y" and i + 1 < len(c) and c[i + 1][1] == "x" and i + 1 not in at and not regs[i + 1] & X and \
                    c[i + 1][0] in ("lda", "sta", "adc", "sbc", "and", "ora", "eor", "cmp"):
                other_mode = i + 1
                gain += 2
                continue
            if mn == "ld" + r:
                if regs[i] & Z:
                    if regs[i] & C:
                        return None
                    out.append(("cp" + r, "imm", 0, 0))
                else:
                    gain += 2
            elif mn == "st" + r:
                gain += 2
            elif mn == "lda":
                out.append(("t" + r + "a", "imp", None, 0))
                gain += 1
            elif mn == "ld" + other and not regs[i] & A:
                out += [("t" + r + "a", "imp", None, 0), ("ta" + other, "imp", None, 0)]
            elif mn in ("sta", "inc", "dec"):
                if regs[i] & R:
                    return None
                if mn == "sta" and regs[i] & Z and (not i or c[i - 1][0] not in ("lda", "txa", "tya", "and", "ora", "eor", "adc", "sbc", "pla")):
                    return None
                out.append(("ta" + r if mn == "sta" else mn[:2] + r, "imp", None, 0))
                gain += 1
            else:
                return None
        return gain, out
