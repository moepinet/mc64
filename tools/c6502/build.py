"""build.py - from C source to bytes"""
import os

import front
import gen
import ir
import link
import opt
import passes
import runtime
from ir import DATA, FUNCS, VARS, Error


class Target:
    """where code and variables may be, and which functions are called from outside"""
    def __init__(self, roots, zero_page, memory, regions, interrupt=(), volatile=(), entries=None, fixed=None, raw=(), fast=()):
        self.roots, self.interrupt = list(roots), list(interrupt)
        self.zero_page, self.memory, self.regions = list(zero_page), list(memory), regions
        self.volatile, self.entry_points, self.fixed = list(volatile), entries or {}, fixed or {}
        self.raw, self.fast = set(raw), set(fast)
        self.helpers, self.routines, self.recursive = set(), {}, set()
        self.returning = set()
        self.ends = set()               # addresses: whoever jumps there does not need the registers any more
        self.promised = set()           # raw functions that return with Z and N of A
        self.carry = False              # functions also return C, as asm() has left it
        self.lent, self.lender = set(), None    # addresses that are only free after a call of this function, until its caller ends; there are no interrupts then
        self.no_memory = set()          # these functions, and what they call, must do with registers and fixed addresses
        self.scratch = set()            # global variables that nobody needs after a function called from outside has ended
        self.seed = int(os.environ.get("C6502_SEED", 0))
        self.entries = set(self.roots) | set(self.interrupt)


def reset():
    VARS.clear()
    FUNCS.clear()
    DATA.clear()
    ir.VOLATILE.clear()


def compile_c(files, target, defines=(), include=(), startup=None, show=None):
    """returns the linker with the bytes in .memory"""
    f = front.Front.__new__(front.Front)
    f.startup = []
    f.__init__(front.preprocess(files, defines, include))
    if f.startup:
        if not startup:
            raise Error("variables with first values need a place where that happens")
        FUNCS[startup].body = ("block", f.startup + [FUNCS[startup].body])
    for v in VARS.values():
        v.interrupt = False
    target.scratch = {v for v in VARS if v.split(".")[0] in f.scratch}
    target.raw |= {n for n in FUNCS if getattr(FUNCS[n], "raw", False)}
    names = passes.prepare(target.roots, target.interrupt, f)
    target.recursive = passes.recursive(names)
    for n in target.recursive:
        FUNCS[n].keep = True
    code = {}
    for n in names:
        code[n] = gen.Gen(FUNCS[n], target).code
    for n in [n for n in code if getattr(FUNCS[n], "origin", n) in f.inline_yes]:       # a few instructions of assembler text in place of the call
        body = [x for x in code.pop(n) if x[0] != "start"][1:]
        for m, c in code.items():
            code[m] = [y for x in c for y in (body[:-1] if x[:3] == ("jsr", "lab", n) else body if x[:3] == ("jmp", "lab", n) else [x])]
    code.update(runtime.routines(sorted(target.helpers, reverse=True)))
    for n, c in runtime.routines(sorted(target.helpers, reverse=True)).items():
        base = n[:-2] if n.endswith("_i") else n
        context = "_i" if n.endswith("_i") else ""
        target.routines[n] = 0, (opt.A | opt.X if base == "CALLF" else 0), [r + context for r in runtime.RESULT[base]]
    save(code, target)
    if show:
        show("code", code)
    o = opt.Optimizer(code, target)
    o.run()
    place, memory = link.allocate(o, target)
    code = o.finish(link.resolve(o.code, place))
    keep = {n for n in code if getattr(FUNCS.get(n), "origin", n) in f.no_outline or n in target.raw} | set(target.fast)
    made = link.outline(code, keep) if not os.environ.get("C6502_PLAIN") else 0
    o.branches(code)
    if not os.environ.get("C6502_PLAIN"):
        link.shorter_jumps(code)
    data = used_data(code)
    for n in data:
        code[n] = [("label", n), (".byte", "byte", resolve_data(DATA[n], place), 0)]
    linker = link.Linker(code, target.regions, target.fixed, target.entry_points)
    linker.symbols = place
    linker.variables, linker.cells, linker.made = place, memory, made
    linker.code_bytes = {n: link.total(c) for n, c in code.items()}
    try:
        linker.memory = linker.link()
    except Error as e:
        e.linker = linker
        raise
    return linker


def resolve_data(d, place):
    return tuple(d)


def used_data(code):
    """constant arrays that somebody uses"""
    out, todo = [], []
    for c in code.values():
        todo += [x[2] for x in c if x[0] != "label" and isinstance(x[2], str) and x[2] in DATA]
    while todo:
        n = todo.pop()
        if n in out:
            continue
        out.append(n)
        todo += [b[1] for b in DATA[n] if isinstance(b, tuple) and b[1] in DATA]
    return out


def save(code, target):
    """Variables of functions that call themselves go to the stack for the time of the call,
    if they are needed afterwards."""
    if not any(x[0] == "save" for c in code.values() for x in c):
        return
    o = opt.Optimizer(code, target)
    o.number()
    o.graph()
    lives = o.liveness()
    # A pointer to a variable keeps pointing to the same cell, whichever call is the active one.
    # Arrays that are only read and written by index can go to the stack like other variables.
    fixed = {x[2] for c in code.values() for x in c if x[0] not in ("label", "save", "restore") and x[1] in ("lo", "hi")}
    plain = lambda n: n.split(".")[-1].split("'")[0]
    for name, c in code.items():
        own = [n for n in o.bit if VARS[n].kind in ("local", "param") and (VARS[n].fn == name or n in FUNCS[name].params if name in FUNCS else False)]
        ends = [i for i, x in enumerate(c) if x[0] == "restore"]
        out, k = [], 0
        for i, x in enumerate(c):
            if x[0] == "save":
                live = lives[name][ends[k]]
                k += 1
                cells = [(n, j) for n in own for j in range(link.size_of(VARS[n])) if live & o.mask(n, j)]
                if len(cells) > 60:
                    raise Error(f"{name} calls itself and has too many variables for the stack")
                for n in dict(cells):
                    if n in fixed:
                        raise Error(f"{name} calls itself, and the address of its variable {plain(n)} is used. Every call would need "
                                    "its own one, and there is no stack for variables: make it static, or keep it in the caller")
                for n, j in cells:
                    out += [("lda", "mem", n, j), ("pha", "imp", None, 0)]
            elif x[0] == "restore":
                ret = x[2]
                r = "S" + ("_i" if FUNCS[name].interrupt else "")
                if r not in VARS:
                    VARS[r] = ir.Var(r, (4, 0), "cell")
                    VARS[r].interrupt = FUNCS[name].interrupt
                keep = cells and ret and ret[0] <= 2
                if keep:
                    out.append(("sta", "mem", r, 0))
                    if ret[0] == 2:
                        out.append(("stx", "mem", r, 1))
                for n, j in reversed(cells):
                    out += [("pla", "imp", None, 0), ("sta", "mem", n, j)]
                if keep:
                    if ret[0] == 2:
                        out.append(("ldx", "mem", r, 1))
                    out.append(("lda", "mem", r, 0))
            else:
                out.append(x)
        code[name] = out
