"""link.py - places for variables, repeated code taken out, addresses for functions, bytes"""
import collections
import zlib

import ir
from ir import DATA, FUNCS, VARS, Error
from opt import ALL, INV, STORES, A, C, V, X, Y, Z

OPCODES = {}
for text in """
adc imm:69 zp:65 zpx:75 abs:6d absx:7d absy:79 inx:61 iny:71 | and imm:29 zp:25 zpx:35 abs:2d absx:3d absy:39 inx:21 iny:31
asl acc:0a zp:06 zpx:16 abs:0e absx:1e | bcc rel:90 | bcs rel:b0 | beq rel:f0 | bit zp:24 abs:2c | bmi rel:30 | bne rel:d0
bpl rel:10 | brk imp:00 | bvc rel:50 | bvs rel:70 | clc imp:18 | cld imp:d8 | cli imp:58 | clv imp:b8
cmp imm:c9 zp:c5 zpx:d5 abs:cd absx:dd absy:d9 inx:c1 iny:d1 | cpx imm:e0 zp:e4 abs:ec | cpy imm:c0 zp:c4 abs:cc
dec zp:c6 zpx:d6 abs:ce absx:de | dex imp:ca | dey imp:88 | eor imm:49 zp:45 zpx:55 abs:4d absx:5d absy:59 inx:41 iny:51
inc zp:e6 zpx:f6 abs:ee absx:fe | inx imp:e8 | iny imp:c8 | jmp abs:4c ind:6c | jsr abs:20
lda imm:a9 zp:a5 zpx:b5 abs:ad absx:bd absy:b9 inx:a1 iny:b1 | ldx imm:a2 zp:a6 zpy:b6 abs:ae absy:be
ldy imm:a0 zp:a4 zpx:b4 abs:ac absx:bc | lsr acc:4a zp:46 zpx:56 abs:4e absx:5e | nop imp:ea
ora imm:09 zp:05 zpx:15 abs:0d absx:1d absy:19 inx:01 iny:11 | pha imp:48 | php imp:08 | pla imp:68 | plp imp:28
rol acc:2a zp:26 zpx:36 abs:2e absx:3e | ror acc:6a zp:66 zpx:76 abs:6e absx:7e | rti imp:40 | rts imp:60
sbc imm:e9 zp:e5 zpx:f5 abs:ed absx:fd absy:f9 inx:e1 iny:f1 | sec imp:38 | sed imp:f8 | sei imp:78
sta zp:85 zpx:95 abs:8d absx:9d absy:99 inx:81 iny:91 | stx zp:86 zpy:96 abs:8e | sty zp:84 zpx:94 abs:8c
tax imp:aa | tay imp:a8 | tsx imp:ba | txa imp:8a | txs imp:9a | tya imp:98
""".replace("\n", "|").split("|"):
    w = text.split()
    if w:
        OPCODES[w[0]] = {m: int(c, 16) for m, c in (x.split(":") for x in w[1:])}


# ---------- places for variables ----------

def places(code, target):
    """Where the lent addresses are free: function -> index of the first instruction"""
    begin = {}
    for name, c in code.items():
        at = [i for i, x in enumerate(c) if x[0] == "jsr" and x[2] == target.lender]
        if not at:
            continue
        back = {x[1] for x in c[:at[0] + 1] if x[0] == "label"}
        if any(x[1] == "lab" and x[2] in back for x in c[at[0] + 1:] if x[0] != "label"):
            raise Error(f"{name}: a jump back to before {target.lender}()")
        begin[name] = at[0] + 1
    callers = collections.defaultdict(set)
    for name, c in code.items():
        for i, x in enumerate(c):
            if x[0] not in ("label", "start") and isinstance(x[2], str) and x[2] in code and x[2] != name:
                callers[x[2]].add((name, i))
    outside = target.entries | {target.lender}
    inside = {n: 0 for n in code if n not in begin and n not in outside and callers[n]}
    while True:
        wrong = [n for n in inside if any(i < {**inside, **begin}.get(m, len(code[m])) for m, i in callers[n])]
        if not wrong:
            return {**inside, **begin}
        for n in wrong:
            del inside[n]


def allocate(opt, target):
    """two variables may share a place if they are never needed at the same time"""
    opt.sharing = True
    opt.number()
    opt.graph()
    lives = opt.liveness()
    opt.sharing = False
    code = opt.code
    n = len(opt.names)
    conflict = [0] * n
    everything = (1 << n) - 1

    def clash(bits, others):
        while bits:
            low = bits & -bits
            conflict[low.bit_length() - 1] |= others
            bits ^= low
    closure = opt.all
    for name, c in code.items():
        for i, x in enumerate(c):
            if x[0] == "label":
                continue
            out = lives[name][i]
            u, d = opt.variables(x)
            if x[0] in STORES or x[0] == "start" or u and x[1] in ("x", "y"):
                clash(u | d, out)
            if x[0] in ("jsr", "jmp") and x[1] == "lab" and x[2] in code:
                inside = closure[x[2]]
                if x[2].startswith("CALLF"):
                    for t in opt.direct[name]:
                        inside |= closure[t]
                clash(out, inside)
                clash(out, opt.entry[x[2]])
        clash(opt.entry[name], opt.entry[name])
    areas = {v for v in opt.bit if VARS[v].area}
    for name, c in code.items():                    # an area is there as long as its function and what it calls
        own = opt.own[name]
        for v in areas:
            if own & opt.mask(v):
                clash(opt.mask(v), closure[name])
    not_lent = set()                                    # variables that are needed at other times, too
    if target.lent:
        free = places(code, target)
        for name, c in code.items():
            for i, x in enumerate(c):
                if x[0] != "label" and i < free.get(name, len(c)):
                    not_lent.add(x[1] if x[0] == "start" else x[2])
    second = quiet = 0
    for v in opt.bit:
        if getattr(VARS[v], "interrupt", False):
            second |= opt.mask(v)
        elif target.lent and v not in not_lent:
            quiet |= opt.mask(v)
    for i in range(n):                              # both directions; an interrupt shares only with what is needed while there are none
        if not quiet >> i & 1:
            conflict[i] |= second if not second >> i & 1 else everything & ~second & ~quiet
    for i in range(n):
        bits = conflict[i]
        while bits:
            low = bits & -bits
            conflict[low.bit_length() - 1] |= 1 << i
            bits ^= low

    count = collections.Counter(x[2] for c in code.values() for x in c if x[0] not in ("label", "start") and isinstance(x[2], str) and x[2] in VARS)
    zero, high = list(target.zero_page), list(target.memory)
    for name in target.no_memory:
        seen, todo = {name}, [name]
        while todo:
            more = opt.direct[todo.pop()] - seen
            seen |= more
            todo += more
        for n in seen:
            for x in code[n]:
                if x[0] not in ("label", "start") and isinstance(x[2], str) and x[2] in VARS and VARS[x[2]].at is None:
                    raise Error(f"{n} is part of {name} and needs memory for {x[2]}")
    place, taken = {}, collections.defaultdict(int)     # address -> bits of the variables there, -1: a fixed one
    for v in VARS.values():
        if v.at is not None:
            place[v.name] = v.at
            for j in range(size_of(v)):
                taken[v.at + j] = -1
    pointer = {x[2] for c in code.values() for x in c if x[0] not in ("label", "start") and x[1] == "iny" and isinstance(x[2], str)}

    friends = collections.defaultdict(collections.Counter)     # copied from one to the other: the same place if possible
    for c in code.values():
        for x, y in zip(c, c[1:]):
            if x[0] in ("lda", "ldx", "ldy") and y[0] == "st" + x[0][2] and x[1] == y[1] == "mem" and x[3] == y[3] and x[2] in VARS and y[2] in VARS:
                friends[x[2]][y[2]] += 1
                friends[y[2]][x[2]] += 1

    def order(v):
        w = VARS[v]
        n = count[v] / (size_of(w) if w.area else 1)
        if target.seed:                                 # another order, perhaps with more equal sequences
            n *= 1 + (zlib.crc32(f"{target.seed} {v}".encode()) % 100 - 50) / 250
        return v not in pointer, bool(w.area) and w.area > 8, -n, v
    for v in sorted((v for v in count if v not in place), key=order):
        w = VARS[v]
        size = size_of(w)
        bits = 0
        if v in opt.bit:
            bits = opt.mask(v)
            k = opt.bit[v][0]
            against = 0
            for j in range(opt.bit[v][1]):
                against |= conflict[k + j]
            against &= ~bits
        spots = zero if v in pointer else zero + high if not w.area or w.area <= 8 else high + zero
        known = set(spots)
        spots = [place[w] for w, _ in friends[v].most_common() if w in place and place[w] in known] + spots
        for a in spots:
            if any(a + j not in known or v in pointer and a + j > 255 or v in not_lent and a + j in target.lent for j in range(size)):
                continue
            if a < 256 <= a + size:
                continue
            if all(taken[a + j] == 0 or bits and taken[a + j] != -1 and not taken[a + j] & against for j in range(size)):
                break
        else:
            raise Error(f"no place for {v} ({size} bytes{', zero page' if v in pointer else ''})")
        for j in range(size):
            taken[a + j] = taken[a + j] | bits if bits else -1
        place[v] = a
    return place, sorted(a for a in taken if taken[a])


def size_of(v):
    return v.area or (4 if v.kind == "cell" else v.size())


# ---------- instructions with addresses ----------

def resolve(code, place):
    """variables become numbers"""
    out = {}
    for name, c in code.items():
        new = []
        for x in c:
            if x[0] == "start":
                continue
            if x[0] != "label" and isinstance(x[2], str) and x[2] in place:
                a = place[x[2]] + x[3]
                if x[1] in ("lo", "hi"):
                    x = (x[0], "imm", a & 255 if x[1] == "lo" else a >> 8 & 255, 0)
                else:
                    x = (x[0], x[1], a, 0)
            elif x[0] != "label" and isinstance(x[2], int) and x[3]:
                x = (x[0], x[1], x[2] + x[3], 0)
            new.append(x)
        out[name] = new
    return out


def form(x):
    """addressing mode of the opcode table"""
    mn, m, a = x[0], x[1], x[2]
    if m in ("imp", "acc", "imm", "iny", "ind"):
        return m
    if m in ("lo", "hi"):
        return "imm"
    if m == "lab":
        return "abs" if mn in ("jmp", "jsr") else "rel"
    if m == "abs":
        return "abs" if mn in ("jmp", "jsr") else "rel"
    small = isinstance(a, int) and a < 256 and not (len(x) > 4 and x[4] == "wide")
    k = {"mem": ("zp", "abs"), "x": ("zpx", "absx"), "y": ("zpy", "absy")}[m]
    return k[0] if small and k[0] in OPCODES[mn] else k[1]


def length(x):
    if x[0] == "label":
        return 0
    if x[0] == ".byte":
        return len(x[2])
    f = form(x)
    if x[0] == "bra":                                   # a jump that can be a branch
        return 3 if len(x) > 4 else 2
    if f == "rel":
        return 5 if len(x) > 4 else 2
    return 1 if f in ("imp", "acc") else 2 if f in ("imm", "zp", "zpx", "zpy", "iny", "inx") else 3


def total(c):
    return sum(map(length, c))


# ---------- the same code several times ----------

def loops_in_asm(c):
    """the places inside of loops that were written in assembler: they count cycles"""
    where = collections.defaultdict(list)
    for i, x in enumerate(c):
        for y in x[1:]:
            if isinstance(y, str) and ".asm" in y:
                where[y[:y.rindex(".")]].append(i)
    return {i for at in where.values() for i in range(at[0], at[-1] + 1)}


def outline(code, keep, minimum=4):
    """sequences that occur several times become subroutines, equal ends are shared"""
    made = 0
    while True:
        seen = collections.defaultdict(list)
        for name, c in code.items():
            if name in keep:
                continue
            locked = loops_in_asm(c)
            for i in range(len(c)):
                n = 0
                for j in range(i, min(i + 40, len(c))):
                    x = c[j]
                    if j in locked or x[0] in ("label", ".byte", "pha", "pla", "php", "plp", "tsx", "txs", "rti") or x[0] in INV or x[0] == "jsr" and x[2] in keep:
                        break
                    n += length(x)
                    last = x[0] in ("rts", "jmp")
                    if n >= (4 if last else minimum) and j > i:
                        seen[tuple(c[i:j + 1])].append((name, i, j + 1))
                    if last:
                        break
        best, gain = None, 0
        for s, at in seen.items():
            if len(at) < 2:
                continue
            spots, end = [], {}
            for name, i, j in at:                       # no overlaps
                if i >= end.get(name, 0):
                    spots.append((name, i, j))
                    end[name] = j
            if len(spots) < 2:
                continue
            n = total(s)
            tail = s[-1][0] in ("rts", "jmp")
            g = len(spots) * (n - 3) - n - (0 if tail or s[-1][0] == "jsr" else 1)
            if g > gain:
                best, gain = (s, spots, tail), g
        if not best:
            for name, c in code.items():                # a call at the end is a jump, also for the new subroutines
                if name not in keep:
                    code[name] = [("jmp", *x[1:]) if x[0] == "jsr" and x[1] == "lab" and x[2] not in keep and y and y[0] == "rts" else x
                                  for x, y in zip(c, c[1:] + [None])]
                    code[name] = [x for x, y in zip(code[name], [None] + code[name]) if not (x[0] == "rts" and y and y[0] == "jmp")]
            return made
        s, spots, tail = best
        made += 1
        label = f"SAME{made}"
        while label in code:
            label += "_"
        for name in dict.fromkeys(n for n, _, _ in spots):
            c = code[name]
            for _, i, j in sorted((p for p in spots if p[0] == name), key=lambda p: -p[1]):
                c = c[:i] + [("jmp" if tail else "jsr", "lab", label, 0)] + c[j:]
            code[name] = c
        body = list(s)
        if not tail:
            body = body[:-1] + [("jmp", *body[-1][1:])] if body[-1][0] == "jsr" else body + [("rts", "imp", None, 0)]
        code[label] = [("label", label)] + body


def shorter_jumps(code):
    """after everything else: a branch over an RTS goes to another RTS nearby; BIT hides an instruction of two bytes"""
    for name, c in code.items():
        if any(x[0] in ("jsr", "jmp") and x[1] == "back" for x in c):
            continue
        again = True
        while again:
            again = False
            at, places = 0, []
            for x in c:
                places.append(at)
                at += 0 if x[0] == "label" else length(x)
            for i in range(len(c) - 2):
                b, r, l = c[i:i + 3]
                if b[0] in INV and r[0] == "rts" and l == ("label", b[2]):
                    near = [j for j in range(len(c)) if c[j][0] == "rts" and j != i + 1 and abs(places[j] - places[i]) < 118]
                    if near:
                        j = min(near, key=lambda j: abs(places[j] - places[i]))
                        label = f"{name}.rts{sum(x[0] == 'label' for x in c)}"
                        c = c[:j] + [("label", label)] + c[j:]
                        k = i + (j < i)
                        c[k:k + 2] = [(INV[b[0]], "lab", label, 0)]
                        again = True
                        break
                if b[0] == "bra" and r[0] == "label" and r[1] != b[2] and i + 3 < len(c) and l[0] in ("lda", "ldx", "ldy") and l[1] == "imm" and \
                        c[i + 3] == ("label", b[2]) and isinstance(l[2], int) and not 0xD0 <= l[2] <= 0xDF and skipped(c, i + 3):
                    c[i] = (".byte", "byte", (0x2C,), 0)
                    again = True
                    break
        code[name] = c


def skipped(c, i):
    """nobody needs the flags at the label"""
    while i < len(c) and c[i][0] in ("label", "sta", "stx", "sty"):
        i += 1
    return i < len(c) and (c[i][0] in ("lda", "ldx", "ldy", "and", "ora", "eor", "tax", "tay", "jsr", "txa", "tya") or c[i][0] == "jmp" and c[i][1] == "lab")


# ---------- places for functions ----------

ATTEMPTS = [(share, small) for small in (0, 5, 8, 12, 20) for share in (0.6, 0.5, 0.7, 0.4, 0.8, 0.3, 0.9, 2)]

class Linker:
    def __init__(self, code, regions, fixed=None, entries=None):
        """regions: free areas (from, to); fixed: address -> byte that is there already;
        entries: address -> function that has to be reachable there"""
        self.code = {n: list(c) for n, c in code.items()}
        self.regions, self.fixed, self.entries = regions, dict(fixed or {}), dict(entries or {})

    def place(self):
        try:
            return self.place_all(False)
        except Error:
            return self.place_all(True)

    def place_all(self, heads):
        """heads: the first instructions of a function may fill the gap behind its entry"""
        used = set(self.fixed)
        reserved = set(used)
        for a in self.entries:
            if {a, a + 1, a + 2} & reserved:
                raise Error(f"entry ${a:04X} has no room")
            reserved |= {a, a + 1, a + 2}
        inside = lambda a: any(lo <= a <= hi for lo, hi in self.regions)
        out = []
        units = dict(self.code)

        def gap(a):
            b = a
            while inside(b) and (b < a + 3 or b not in reserved):
                b += 1
            return b - a

        def next_one(c):
            x = c[-1]
            return x[2] if x[0] == "jmp" and x[1] == "lab" and x[2] in units and units[x[2]][0] == ("label", x[2]) else None
        doubles = collections.defaultdict(list)
        for a, n in self.entries.items():
            doubles[n].append(a)
        for a, n in sorted(self.entries.items(), key=lambda p: gap(p[0])):
            if n in units and total(units[n]) <= gap(a) and units[n][0] == ("label", n):
                c = units.pop(n)
                while next_one(c) and next_one(c) not in self.entries.values() and total(c) - 3 + total(units[next_one(c)]) <= gap(a):
                    c = c[:-1] + units.pop(next_one(c))
                out.append((a, c))
            else:
                c, i = units.get(n), 1
                if heads and c and c[0] == ("label", n):
                    while c[i][0] not in ("label", ".byte", "bra", "jmp", "rts", "rti") and c[i][0] not in INV and total(c[1:i + 1]) + 3 <= gap(a):
                        i += 1
                if i > 1:
                    out.append((a, c[:i] + [("jmp", "lab", n + ".rest", 0)]))
                    units[n] = [("label", n + ".rest")] + c[i:]
                else:
                    out.append((a, [("jmp", "lab", n, 0)]))
        for a, c in out:
            used |= set(range(a, a + total(c)))
        for n in list(units):                           # who jumps to somebody else at the end: put him there
            if n not in units:
                continue
            c = units[n]
            while next_one(c) and next_one(c) != n and total(c) + total(units[next_one(c)]) < 1500:
                m = next_one(c)
                c = c[:-1] + units.pop(m)
            units[n] = c
        pending = list(units.values())
        free = []
        for lo, hi in self.regions:
            a = lo
            while a <= hi:
                if a in used:
                    a += 1
                    continue
                b = a
                while b <= hi and b not in used:
                    b += 1
                free.append([b - a, a])
                a = b
        # in a full memory, the last pieces fit or not depending on where the others are cut: several attempts
        for attempt in ATTEMPTS:
            try:
                more, gaps, cut = self.fill(list(pending), [list(g) for g in free], *attempt)
                break
            except Error:
                if attempt == ATTEMPTS[-1]:
                    raise
        self.left = sum(g[0] for g in gaps)
        self.cuts = cut
        return out + more

    def fill(self, pending, gaps, share, small):
        """the functions go into the gaps, those up to "small" bytes first, then the largest;
        a jump at more than this share of a gap is a good place to cut"""
        out, cut = [], 0
        while pending:
            pending.sort(key=lambda c: (total(c) <= small, total(c)), reverse=True)
            c = pending.pop(0)
            n = total(c)
            fit = [g for g in gaps if g[0] >= n]
            if fit:
                g = min(fit)
            else:                                       # cut in two
                g = max(gaps)
                if g[0] < 6:
                    raise Error(f"does not fit: {n + sum(map(total, pending))} bytes for {sum(x[0] for x in gaps)}, gaps {sorted((x[0] for x in gaps if x[0] > 2), reverse=True)}, left {[n] + [total(x) for x in pending]}")
                i, k, best = 0, 0, None
                while k + length(c[i]) + 3 <= g[0]:
                    k += length(c[i])
                    i += 1
                    if c[i - 1][0] in ("jmp", "rts", "bra") and k >= g[0] * share:
                        best = i
                if best:
                    head, rest = c[:best], c[best:]
                else:
                    cut += 1
                    head, rest = c[:i] + [("jmp", "lab", f"cut{cut}", 0)], [("label", f"cut{cut}")] + c[i:]
                pending.append(rest)
                c, n = head, total(head)
            out.append((g[1], c))
            g[0] -= n
            g[1] += n
        return out, gaps, cut

    def link(self):
        for _ in range(60):
            out = self.place()
            where = {}
            for a, c in out:
                for x in c:
                    if x[0] == "label":
                        if x[1] in where:
                            raise Error(f"label {x[1]} twice")
                        where[x[1]] = a
                    a += length(x)
            far = set()
            for a, c in out:
                for x in c:
                    if (x[0] in INV or x[0] == "bra") and len(x) == 4:
                        t = where[x[2]] if x[1] == "lab" else x[2]
                        if not -128 <= t - a - 2 <= 127:
                            far.add((x[0], x[2]))
                    a += length(x)
            if not far:
                self.where = where
                return self.bytes(out, where)
            for n, c in self.code.items():
                self.code[n] = [(*x, "far") if (x[0] in INV or x[0] == "bra") and len(x) == 4 and (x[0], x[2]) in far else x for x in c]
        raise Error("branches do not settle")

    def bytes(self, out, where):
        memory, lines = dict(self.fixed), []

        def put(a, *data):
            for i, b in enumerate(data):
                if a + i in memory:
                    raise Error(f"${a + i:04X} is used twice")
                memory[a + i] = b & 255
        for a, c in sorted(out, key=lambda p: p[0]):
            for x in c:
                if x[0] == "label":
                    lines.append(f"{x[1]}:")
                    continue
                n = length(x)
                if x[0] == ".byte":
                    data = []
                    for b in x[2]:
                        if isinstance(b, tuple):
                            v = where[b[1]] + b[2] if b[1] in where else self.symbols[b[1]] + b[2]
                            b = v & 255 if b[0] == "lo" else v >> 8
                        data.append(b)
                    put(a, *data)
                    lines.append(f"  {a:04X}  " + ".byte " + ",".join(f"${b:02X}" for b in data))
                    a += n
                    continue
                mn, mode, base, off = x[:4]
                if mn == "bra":
                    mn, off = off if n == 2 else "jmp", 0
                    x = (mn, *x[1:3], 0)
                f = form(x)
                if mode == "lab":
                    base, name = where[base], base
                elif isinstance(base, str):
                    if base not in where:
                        raise Error(f"{base} has no address ({x})")
                    base, name = where[base], base
                else:
                    name = None
                v = base + off if base is not None else 0
                if f == "rel" and n == 5:
                    put(a, OPCODES[INV[mn]]["rel"], 3, 0x4C, v, v >> 8)
                    lines.append(f"  {a:04X}  {INV[mn]} *+5; jmp {name or hex(v)}")
                elif f == "rel":
                    put(a, OPCODES[mn]["rel"], v - a - 2)
                    lines.append(f"  {a:04X}  {mn} {name or hex(v)}")
                else:
                    if mode in ("lo", "hi"):
                        v = v & 255 if mode == "lo" else v >> 8
                    if f not in OPCODES[mn]:
                        raise Error(f"{mn} has no mode {f}")
                    put(a, OPCODES[mn][f], *([] if n == 1 else [v] if n == 2 else [v, v >> 8]))
                    text = {"imp": "", "acc": "a", "imm": f"#${v & 255:02X}", "zp": f"${v:02X}", "abs": f"${v:04X}", "zpx": f"${v:02X},x", "zpy": f"${v:02X},y",
                            "absx": f"${v:04X},x", "absy": f"${v:04X},y", "iny": f"(${v:02X}),y", "inx": f"(${v:02X},x)", "ind": f"(${v:04X})"}[f]
                    lines.append(f"  {a:04X}  {mn} {text}" + (f"    ; {name}" if name else ""))
                a += n
        self.listing = "\n".join(lines) + "\n"
        return memory
