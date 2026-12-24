"""passes.py - work on the trees of the whole program: which functions are needed, copies for
interrupts and for constant parameters, functions in place of calls, and the values that each
variable can have"""
import collections
import re

import ir
from ir import DATA, FUNCS, VARS, Function, Var, all_trees, binary, cast, limits, num, pure, range_of, sequence, within


def rewrite(e, f, fs=lambda s: s):
    """f for every node, the inner ones first; fs for the statements of functions in place"""
    if e[0] == "inl":
        return f(("inl", [rewrite_statement(s, f, fs) for s in e[1]], e[2], e[3]))
    return f(ir.rebuild(e, lambda x: rewrite(x, f, fs)))


def rewrite_statement(s, f, fs=lambda s: s):
    return fs(ir.rebuild_statement(s, lambda e: rewrite(e, f, fs), lambda x: rewrite_statement(x, f, fs)))


def lines(f):
    return ir.statements(f.body)


def all_statements(s):
    """also those of functions in place"""
    for x in ir.statements(s):
        yield x
        for e in own_expressions(x):
            for t in ir.subtrees(e):
                if t[0] == "inl":
                    for y in t[1]:
                        yield from all_statements(y)


def own_expressions(s):
    k = s[0]
    if k in ("expr", "if", "switch", "loop") or k == "return" and s[1] is not None:
        yield s[1]
    if k == "loop" and s[2]:
        yield s[2]


def calls(f):
    for t in all_trees(f):
        if t[0] == "call":
            yield t[1]
        elif t[0] == "sym":
            yield from behind(t[1])
    yield from calls_in_text(f)


def calls_in_text(f):
    for s in all_statements(f.body):
        if s[0] == "asm":
            for line in s[1]:
                w = line.split() if isinstance(line, str) else []
                if len(w) > 1 and w[1] in FUNCS:
                    yield w[1]
                elif len(w) > 1 and w[1][0] == "@":     # a table of functions
                    yield from behind(re.split(r"[-+,]", w[1][1:])[0])


def behind(name, seen=()):
    """the function of this name, or the functions in a table"""
    if name in FUNCS:
        yield name
    elif name in DATA and name not in seen:
        for b in DATA[name]:
            if isinstance(b, tuple) and b[0] == "lo":
                yield from behind(b[1], (*seen, name))


def entrances():
    """Who calls through a pointer puts the parameters into fixed cells. A function whose
    address is taken gets a second entrance that takes them from there."""
    for f in list(FUNCS.values()):
        if not f.address_taken or not f.params or f.body is None:
            continue
        g = Function(f.name + "@", f.ret, [])
        args = []
        for i, p in enumerate(f.params):
            c = f"argument{i}"
            if c not in VARS:
                VARS[c] = Var(c, (4, 0), "cell")
                VARS[c].range = limits((4, 0))
            args.append(cast(VARS[p].T, ("var", c)))
        call = ("call", f.name, args)
        g.body = ("block", [("return", call)] if f.ret else [("expr", call), ("return", None)])
        g.address_taken, f.address_taken = True, False
        g.type = ("func", f.type[1], [])
        FUNCS[g.name] = g
        change = lambda e: ("sym", g.name, e[2]) if e[0] == "sym" and e[1] == f.name else e
        for h in FUNCS.values():
            if h.body is not None:
                h.body = rewrite_statement(h.body, change)
        for n, d in DATA.items():
            DATA[n] = [(b[0], g.name, b[2]) if isinstance(b, tuple) and b[1] == f.name else b for b in d]


def reachable(roots):
    seen, todo = [], list(roots)
    while todo:
        n = todo.pop(0)
        if n in seen:
            continue
        f = FUNCS[n]
        if f.body is None:
            raise ir.Error(f"function {n} has no code")
        seen.append(n)
        todo += calls(f)
    return seen


def assigned(f):
    out = collections.Counter()
    for t in all_trees(f):
        lv = t[1] if t[0] in ("asg", "incdec") else t[2] if t[0] == "opasg" else None
        if lv and lv[0] == "var":
            out[lv[1]] += 1
    for s in all_statements(f.body):
        if s[0] == "asm":
            for line in s[1]:
                if isinstance(line, str) and "@" in line:
                    out[re.split(r"[-+,)]", line.split("@")[1])[0].strip()] += 1
    return out


number = 0


def copy_body(f, fn, tag, constants=None):
    """the body of f with new names for its variables, as part of function fn; returns it and the new parameters"""
    global number
    number += 1
    new = {}
    for name, v in list(VARS.items()):
        if v.fn == f.name and v.kind != "static":
            n = f"{tag}{name}" if tag.endswith(":") else f"{fn}.{name}'{number}"
            w = Var(n, v.T, "local" if v.kind == "param" else v.kind, fn, v.volatile, v.area)
            VARS[n] = w
            new[name] = n
    constants = constants or {}

    def one(e):
        if e[0] == "var" and e[1] in constants:
            return constants[e[1]]
        if e[0] == "var" and e[1] in new:
            return ("var", new[e[1]])
        if e[0] == "sym" and e[1] in new:
            return ("sym", new[e[1]], e[2])
        if e[0] == "inl":                               # it can come twice, see parameters()
            return ("inl", e[1], new.get(e[2], e[2]), e[3] if e[3].endswith(f"'{number}") else f"{e[3]}'{number}")
        return e

    def line(s):
        if s[0] in ("label", "goto"):
            return (s[0], f"{s[1]}'{number}")
        if s[0] == "asm":
            out = []
            for x in s[1]:
                if isinstance(x, str) and "@" in x:
                    for a, b in sorted(new.items(), key=lambda p: -len(p[0])):
                        if "@" + a in x:
                            x = x.replace("@" + a, "@" + b)
                            break
                out.append(x)
            return ("asm", out)
        return s
    return rewrite_statement(f.body, one, line), [new[p] for p in f.params]


def clone(f, name, constants=None):
    g = Function(name, f.ret, [])
    g.body, g.params = copy_body(f, name, name + ":", constants)
    g.params = [q for p, q in zip(f.params, g.params) if p not in (constants or {})]
    for p in g.params:
        VARS[p].kind = "param"
    g.type, g.used, g.keep = f.type, f.used, f.keep
    g.origin = getattr(f, "origin", f.name)
    FUNCS[name] = g
    return g


def through(f):
    """does it call through a pointer?"""
    return any(t[0] == "icall" for t in all_trees(f))


def context(roots, taken):
    """what runs when these functions are called, and whether a call through a pointer is among it.
    Such a call can reach every function whose address is taken."""
    seen, todo, pointers = [], list(roots), False
    while todo:
        n = todo.pop(0)
        if n in seen:
            continue
        f = FUNCS[n]
        if f.body is None:
            raise ir.Error(f"function {n} has no code")
        seen.append(n)
        todo += [t[1] for t in all_trees(f) if t[0] == "call"] + list(calls_in_text(f))
        if not pointers and through(f):
            pointers = True
            todo += taken
    return seen, pointers


def separate(main, interrupt):
    """functions that both use: the interrupt gets its own ones, with its own variables"""
    taken = [n for n in reachable(list(main) + list(interrupt)) if FUNCS[n].address_taken]
    a, main_calls = context(main, taken)
    b, interrupt_calls = context(interrupt, taken)
    names = {n: n + "_i" for n in b if n in a}
    copies = {n: clone(FUNCS[n], names[n]) for n in names}
    tables, twice = {}, interrupt_calls and main_calls
    if twice:
        # Both sides call through pointers. An address says which copy runs, so the interrupt needs
        # its own addresses: its own copies of the constant tables, too.
        for n in names:
            copies[n].address_taken = FUNCS[n].address_taken
        for d in DATA:
            if any(f in names for f in behind(d)):
                tables[d] = d + "_i"
        for d, e in tables.items():
            DATA[e] = [(x[0], names.get(x[1], tables.get(x[1], x[1])), x[2]) if isinstance(x, tuple) else x for x in DATA[d]]
    elif interrupt_calls:
        # Only the interrupt calls through pointers: every address means the interrupt's copy.
        for n in names:
            copies[n].address_taken = FUNCS[n].address_taken
        change = lambda e: ("sym", names[e[1]], e[2]) if e[0] == "sym" and e[1] in names else e
        for h in FUNCS.values():
            if h.body is not None:
                h.body = rewrite_statement(h.body, change)
        for d in DATA:
            DATA[d] = [(x[0], names.get(x[1], x[1]), x[2]) if isinstance(x, tuple) else x for x in DATA[d]]

    def one(e):
        if e[0] == "call":
            return ("call", names.get(e[1], e[1]), e[2])
        if e[0] == "sym" and twice:
            return ("sym", names.get(e[1], tables.get(e[1], e[1])), e[2])
        if e[0] == "var" and e[1] in cells:
            return ("var", cells[e[1]])
        return e
    cells = {}                                      # the parameters of a call through a pointer
    for v in [v for v in VARS.values() if v.kind == "cell" and v.name.startswith("argument")]:
        cells[v.name] = v.name + "_i"
        VARS[v.name + "_i"] = w = Var(v.name + "_i", v.T, "cell")
        w.range, w.interrupt = v.range, True
    second = []
    for n in b:
        f = copies.get(n, FUNCS[n])
        if n not in a or n in copies:
            f.body = rewrite_statement(f.body, one)
            f.interrupt = True
            second.append(f)
    if twice:
        own_addresses(second, interrupt, set(tables.values()))
    for v in VARS.values():
        if v.fn in FUNCS and FUNCS[v.fn].interrupt:
            v.interrupt = True


def own_addresses(fs, roots, tables):
    """The main program and the interrupt both call through pointers, and each has its own copy of
    the functions. That is only right if the interrupt calls no address but those that it takes
    itself, and if none of them gets to the main program. We follow the addresses through local
    variables and parameters; whatever else happens to them is refused."""
    names = {f.name for f in fs}
    values, dirty = collections.defaultdict(list), set()
    for f in fs:
        if f.name in roots:
            dirty |= set(f.params)
        text = " ".join(x for s in all_statements(f.body) if s[0] == "asm" for x in s[1] if isinstance(x, str))
        dirty |= {n for n in VARS if "@" + n in text}
        for t in all_trees(f):
            if t[0] == "asg" and t[1][0] == "var":
                values[t[1][1]].append(t[2])
            elif t[0] in ("opasg", "incdec"):
                lv = t[2] if t[0] == "opasg" else t[1]
                if lv[0] == "var":
                    dirty.add(lv[1])
            elif t[0] == "call":
                for p, x in zip(FUNCS[t[1]].params, t[2]):
                    values[p].append(x)
    local = {n for n, v in VARS.items() if v.fn in names and v.kind in ("local", "param") and not v.area and not v.volatile} - dirty

    def address(e, known, every):
        """is this the address of a function or of a table, or read from such a table?"""
        k = e[0]
        if k == "sym":
            return e[1] in names or e[1] in tables
        if k == "var":
            return e[1] in known
        if k == "mem":
            return e[2][0] == 2 and address(e[1], known, every)
        if k == "bin":
            return e[1] in "+-" and (address(e[2], known, every) or address(e[3], known, every))
        if k == "cast":
            return e[1][0] >= 2 and address(e[2], known, every)
        if k == "cond":
            return (all if every else any)(address(x, known, every) for x in e[2:4])
        if k in ("seq", "asg"):
            return address(e[2], known, every)
        return False
    sure = set(local)                               # variables that hold nothing but such addresses
    while True:
        bad = {n for n in sure if not all(address(x, sure, True) for x in values[n])}
        if not bad:
            break
        sure -= bad
    maybe = set()                                   # variables that can hold one
    while True:
        new = {n for n in values if n not in maybe and any(address(x, maybe, False) for x in values[n])}
        if not new:
            break
        maybe |= new
    for f in fs:
        why = None
        for t in all_trees(f):
            if t[0] == "icall" and not address(t[1], sure, True):
                why = "calls through a pointer that the main program may have set"
            elif t[0] == "icall" and any(address(x, maybe, False) for x in t[2]):
                why = "passes the address of a function through a pointer"
            elif t[0] == "asg" and not (t[1][0] == "var" and t[1][1] in local) and address(t[2], maybe, False):
                why = "stores the address of a function where the main program can find it"
            elif t[0] == "copy" and address(t[2], maybe, False):
                why = "copies a table of functions"
            if why:
                break
        if not why and any(s[0] == "return" and s[1] is not None and address(s[1], maybe, False) for s in all_statements(f.body)):
            why = "returns the address of a function"
        if why:
            raise ir.Error(f"{getattr(f, 'origin', f.name).split('@')[0]} runs in the interrupt and {why}: the main program calls through pointers, too, "
                           "and the two have different copies of the functions")


def specialize(special, roots):
    """a copy for each constant value of the parameters that #pragma specialize names"""
    changed = True
    while changed:
        changed = False
        for n in reachable(roots):
            f = FUNCS[n]

            def one(e):
                nonlocal changed
                if e[0] != "call":
                    return e
                g = FUNCS[e[1]]
                wanted = special.get(getattr(g, "origin", g.name))
                if not wanted or getattr(g, "special", False):
                    return e
                at = [i for i, p in enumerate(g.params) if p.split(".")[-1].split("'")[0] in wanted and e[2][i][0] == "num"]
                if not at:
                    return e
                name = g.name + "".join(f"_{e[2][i][1]}" for i in at)
                if name not in FUNCS:
                    changed = True
                    h = clone(g, name, {g.params[i]: e[2][i] for i in at})
                    h.special = True
                    h.interrupt = g.interrupt
                return ("call", name, [x for i, x in enumerate(e[2]) if i not in at])
            f.body = rewrite_statement(f.body, one)


def weight(f):
    return sum(1 for t in all_trees(f)) + sum(3 for s in all_statements(f.body) if s[0] in ("if", "loop", "return", "asm", "switch"))


def recursive(names):
    """functions that can come to themselves again, also through a pointer"""
    taken = {n for n in names if FUNCS[n].address_taken}
    direct = {n: set(calls(FUNCS[n])) | {m for t in all_trees(FUNCS[n]) if t[0] == "icall" for m in pointed(t[1], taken)} for n in names}
    out = set()
    for n in names:
        seen, todo = set(), list(direct[n])
        while todo:
            m = todo.pop()
            if m == n:
                out.add(n)
                break
            if m not in seen:
                seen.add(m)
                todo += direct.get(m, ())
    return out


def pointed(e, taken):
    """the functions that this pointer can be: those of a constant table if it is read from one,
    otherwise every function whose address is taken"""
    k = e[0]
    if k == "sym" and e[1] in FUNCS:
        return {e[1]}
    if k == "mem":
        a = e[1][2] if e[1][0] == "bin" and e[1][1] == "+" else e[1]
        if a[0] == "sym" and a[1] in DATA:
            return set(behind(a[1]))
    if k == "cast":
        return pointed(e[2], taken)
    if k == "cond":
        return pointed(e[2], taken) | pointed(e[3], taken)
    if k == "seq":
        return pointed(e[2], taken)
    return taken


def single(body):
    """(effects, value) if the function is only this"""
    items = body[1]
    while len(items) == 1 and items[0][0] == "block":
        items = items[0][1]
    effects = []
    for i, s in enumerate(items):
        if s[0] == "expr":
            effects.append(s[1])
        elif s[0] == "return" and i == len(items) - 1:
            return effects, s[1]
        else:
            return None
    return effects, None


def inline(roots, no, small=10):
    """puts functions in place that are called once or are very small"""
    global number
    while True:
        names = reachable(roots)
        count = collections.Counter(c for n in names for c in calls(FUNCS[n]))
        loops = recursive(names) | {c for n in names for c in calls_in_text(FUNCS[n])}
        chosen = {}
        for n in names:
            f = FUNCS[n]
            if n in roots or n in loops or f.address_taken or f.keep or getattr(f, "origin", n) in no:
                continue
            s = single(f.body)
            if count[n] == 1 and not (f.ret and any(x[0] == "asm" for x in all_statements(f.body))) or s and weight(f) <= small:
                chosen[n] = s
        # only functions that do not call others to put in place, then again
        chosen = {n: s for n, s in chosen.items() if not any(c in chosen for c in calls(FUNCS[n]))}
        if not chosen:
            return
        for n in names:
            f = FUNCS[n]
            if not any(c in chosen for c in calls(f)):
                continue

            def one(e):
                global number
                if e[0] != "call" or e[1] not in chosen:
                    return e
                g = FUNCS[e[1]]
                s = chosen[e[1]]
                changes = assigned(g)
                constants, before, keep = {}, [], []
                quiet = s and all(pure(x) for x in s[0]) and (s[1] is None or pure(s[1]))
                uses = collections.Counter(t[1] for t in all_trees(g) if t[0] == "var")
                for p, x in zip(g.params, e[2]):
                    own = x[0] == "var" and VARS[x[1]].kind != "static" and VARS[x[1]].fn == n and not any(x == y[1] for a in e[2] for y in ir.subtrees(a) if y[0] in ("asg", "incdec"))
                    fits = within(range_of(x), limits(VARS[p].T))
                    if not changes[p] and fits and (x[0] in ("num", "sym") or own or quiet and pure(x) and (uses[p] <= 1 or x[0] in ("var", "mem") and uses[p] <= 2)):
                        constants[p] = x
                    else:
                        keep.append((p, x))
                body, params = copy_body(g, n, "", constants)
                where = dict(zip(g.params, params))
                before = [("asg", ("var", where[p]), x) for p, x in keep]
                if s:
                    effects, value = single(body)
                    return ("seq", before + effects, value if value is not None else num(0)) if before or effects else value if value is not None else num(0)
                number += 1
                label, result = f"{n}.end'{number}", None
                if g.ret:
                    result = f"{n}.result'{number}"
                    VARS[result] = Var(result, g.ret, "local", n)

                def leave(s):
                    if s[0] != "return":
                        return s
                    out = [("expr", ("asg", ("var", result), s[1]))] if s[1] is not None and result else [("expr", s[1])] if s[1] is not None else []
                    return ("block", out + [("goto", label)])
                body = rewrite_statement(body, lambda e: e, leave)
                return ("inl", [("expr", x) for x in before] + [body], result, label)
            f.body = rewrite_statement(f.body, one)


def parameters(roots):
    """drops parameters that nobody reads or that are always the same, and results without use"""
    while True:
        names = reachable(roots)
        fixed = lambda f: f.name in roots or f.address_taken or f.keep
        args = {n: [None] * len(FUNCS[n].params) for n in names}
        needed = {n: fixed(FUNCS[n]) for n in names}
        for n in names:
            for e in own(FUNCS[n]):
                for t in ir.subtrees(e):
                    if t[0] == "call":
                        for i, x in enumerate(t[2]):
                            old = args[t[1]][i]
                            args[t[1]][i] = x if old in (None, x) and (x[0] == "num" or x[0] == "sym" and not moves(x[1])) else False
            for t in used_calls(FUNCS[n].body):
                needed[t] = True
        drop, lose, always = {}, set(), {}
        for n in names:
            f = FUNCS[n]
            if fixed(f):
                continue
            changes, reads = assigned(f), {t[1] for t in all_trees(f) if t[0] in ("var", "sym")}
            texts = " ".join(x for s in all_statements(f.body) if s[0] == "asm" for x in s[1] if isinstance(x, str))
            for i, p in enumerate(f.params):
                if args[n][i] and not changes[p]:
                    drop[n, i] = args[n][i]
                elif p not in reads and "@" + p not in texts:
                    drop[n, i] = None
            if f.ret:
                values = [s[1] for s in all_statements(f.body) if s[0] == "return"]
                if not needed[n]:
                    lose.add(n)
                elif values and None not in values and values[0][0] == "num" and all(v == values[0] for v in values) and ir.ends(f.body):
                    always[n] = values[0]
                    lose.add(n)
        if not drop and not lose:
            return

        done = {}

        def one(e):
            # A tree that becomes its only part (a condition that is known now, a cast that is not
            # needed) is handed to us again: a call must lose its arguments only once.
            if e[0] != "call" or done.get(id(e)) is e:
                return e
            n = e[1]
            keep = [x for i, x in enumerate(e[2]) if (n, i) not in drop]
            out = ("call", n, keep)
            done[id(out)] = out
            lost = [x for i, x in enumerate(e[2]) if (n, i) in drop and not pure(x)]
            if n in always:
                return ("seq", lost + [out], always[n])
            return ("seq", lost, out) if lost else out
        for n in names:
            f = FUNCS[n]
            constants = {f.params[i]: x for (m, i), x in drop.items() if m == n and x}

            def values(e):
                return constants.get(e[1], e) if e[0] == "var" else one(e)
            f.body = rewrite_statement(f.body, values)
            f.params = [p for i, p in enumerate(f.params) if (n, i) not in drop]
        for n in lose:
            f = FUNCS[n]
            f.ret = None
            f.body = rewrite_statement(f.body, lambda e: e, lambda s: s if s[0] != "return" or s[1] is None else
                                       ("return", None) if pure(s[1]) else ("block", [("expr", effect(s[1])), ("return", None)]))


def moves(name):
    """A local variable gets a new name when its function is copied or put in place of a call.
    Its address must not be written into another function."""
    return name in VARS and VARS[name].kind != "static"


def effect(e):
    return e[1][0] if e[0] == "seq" and pure(e[2]) and len(e[1]) == 1 else e


def own(f):
    yield from ir.expressions(f.body)


def used_calls(s):
    """calls whose value somebody needs"""
    def value(e):
        if e[0] == "call":
            yield e[1]
        yield from inner(e)

    def inner(e):
        k = e[0]
        if k == "seq":
            for x in e[1]:
                yield from nothing(x)
            yield from value(e[2])
        elif k == "inl":
            for x in e[1]:
                yield from used_calls(x)
        else:
            for x in e[1:]:
                if isinstance(x, tuple) and x and isinstance(x[0], str) and len(x) > 1:
                    yield from value(x)
                elif isinstance(x, list):
                    for y in x:
                        yield from value(y)

    def nothing(e):
        if e[0] == "seq":
            for x in e[1]:
                yield from nothing(x)
            yield from nothing(e[2])
        else:
            yield from inner(e)
    k = s[0]
    if k == "expr":
        yield from nothing(s[1])
    elif k == "loop":
        yield from value(s[1])
        if s[2]:
            yield from nothing(s[2])
    else:
        for e in own_expressions(s):
            yield from value(e)
    for x in ir.children(s):
        yield from used_calls(x)


# ---------- values ----------

STEPS = [-32768, -256, -128, -1, 0, 1, 127, 255, 256, 32767, 65535]


def wider(r, old, T, turn):
    """what still grows after some rounds goes in large steps"""
    (lo, hi) = r
    if turn > 6 and lo < old[0]:
        lo = max([T[0]] + [s for s in STEPS if s <= lo] if turn < 24 else [T[0]])
    if turn > 6 and hi > old[1]:
        hi = min([T[1]] + [s for s in STEPS if s >= hi] if turn < 24 else [T[1]])
    return max(lo, T[0]), min(hi, T[1])


def ends_with_asm(s):
    while s[0] == "block" and s[1]:
        s = s[1][-1]
    return s[0] == "asm"


def ranges(names, roots):
    """between which limits is each variable? Looks at all assignments, in no order; the
    counter of a loop stays inside of what the loop's condition says"""
    rules = []

    def bounded(s):
        """counters of this loop: name -> (step, comparison, limit)"""
        out = {}
        if s[4] == "bottom" or any(ir.has_label(x) for x in [s[3]]):
            return out
        inside = [t for x in [s[3]] for e in ir.expressions(x) for t in ir.subtrees(e)] + (list(ir.subtrees(s[2])) if s[2] else [])
        deep = [t for x in all_statements(s[3]) if x[0] == "loop" for e in ir.expressions(x) for t in ir.subtrees(e)]
        writes = collections.Counter(place(t)[1] for t in inside if place(t) and place(t)[0] == "var")
        deeper = {place(t)[1] for t in deep if place(t) and place(t)[0] == "var"}
        if any(x[0] == "asm" for x in all_statements(s[3])):
            return out

        def conditions(c):
            if c[0] == "land":
                yield from conditions(c[1])
                yield from conditions(c[2])
            else:
                yield c
        for c in conditions(s[1]):
            if c[0] == "cmp" and c[2][0] == "var" and pure(c[3]):
                i = c[2][1]
                step = [t for t in inside if t[0] == "incdec" and t[1] == ("var", i)]
                if len(step) == 1 and writes[i] == 1 and i not in deeper:
                    out[i] = (step[0][2], c[1], c[3])
        return out

    def place(t):
        return t[1] if t[0] in ("asg", "incdec") else t[2] if t[0] == "opasg" else None

    def step(i, n, op, e):
        lo, hi = VARS[i].range
        a, b = range_of(e)
        if n > 0 and op in ("<", "<="):
            top = b + n - (op == "<")
            return min(lo + n, top), top
        if n < 0 and op in (">", ">="):
            bottom = a + n + (op == ">")
            return bottom, max(hi + n, bottom)
        if n == -1 and op == "!=" and e == num(0) and lo >= 0:
            return 0, max(hi - 1, 0)
        return lo + n, hi + n

    def walk(s, known):
        k = s[0]
        if k == "loop":
            inner = {**known, **bounded(s)}
            parts(s[1], known)
            if s[2]:
                parts(s[2], inner)
            walk(s[3], inner)
            return
        if k == "asm":
            for line in s[1]:
                if isinstance(line, str) and "@" in line:
                    for n in VARS:
                        if "@" + n in line:
                            rules.append((n, lambda n=n: limits(VARS[n].T)))
        for e in own_expressions(s):
            parts(e, known)
            if k == "return":
                returns.append(lambda e=e: range_of(e))
        for x in ir.children(s):
            walk(x, known)

    def parts(e, known):
        """a tree; functions in place are walked as statements"""
        def find(t):
            if t[0] == "inl":
                for x in t[1]:
                    walk(x, known)
                return
            node(t, known)
            for x in t[1:]:
                if isinstance(x, tuple) and x and isinstance(x[0], str) and len(x) > 1:
                    find(x)
                elif isinstance(x, list):
                    for y in x:
                        find(y)
        find(e)

    def node(t, known):
        if t[0] == "asg" and t[1][0] == "var":
            rules.append((t[1][1], lambda: range_of(t[2])))
        elif t[0] == "opasg" and t[2][0] == "var":
            rules.append((t[2][1], lambda: range_of(("bin", t[1], t[2], t[3], t[4]))))
        elif t[0] == "incdec" and t[1][0] == "var":
            i = t[1][1]
            if i in known:
                rules.append((i, lambda: step(i, *known[i])))
            else:
                rules.append((i, lambda: tuple(x + t[2] for x in range_of(t[1]))))
        elif t[0] == "call":
            for p, x in zip(FUNCS[t[1]].params, t[2]):
                rules.append((p, lambda x=x: range_of(x)))

    results = {}
    for n in names:
        returns = []
        walk(FUNCS[n].body, {})
        if FUNCS[n].ret and (not returns or ends_with_asm(FUNCS[n].body)):      # the result is what the asm() leaves in A and X
            returns.append(lambda n=n: limits(FUNCS[n].ret))
        results[n] = returns
        if n in roots or FUNCS[n].address_taken:
            for p in FUNCS[n].params:
                rules.append((p, lambda p=p: limits(VARS[p].T)))
    for v in VARS.values():
        v.range = None if not v.area and v.kind != "cell" and (v.kind != "static" or not v.volatile) else limits(v.T)
        if v.kind == "static" and v.range is None:
            v.range = (0, 0)
    start = {n: VARS[n].range for n in VARS}
    for n in names:
        FUNCS[n].range = None
    group = collections.defaultdict(list)
    for n, r in rules:
        group[n].append(r)
    nothing = (0, 0)
    for n in group:                                         # a variable is not read before it has a value
        if VARS[n].range is None:
            VARS[n].range = nothing
    for n in names:
        if FUNCS[n].ret:
            FUNCS[n].range = nothing
    reached = {n for n in VARS if start[n] is not None}
    for turn in range(60):
        changed = False
        for n, rs in group.items():
            v, T = VARS[n], limits(VARS[n].T)
            old = v.range if n in reached else None
            r = old
            for f in rs:
                x = f()
                x = x if within(x, T) else T
                r = x if r is None else (min(r[0], x[0]), max(r[1], x[1]))
            if r != old:
                v.range = wider(r, old, T, turn) if old else r
                reached.add(n)
                changed = True
        for n, rs in results.items():
            f = FUNCS[n]
            if f.ret and rs:
                xs = [r() for r in rs]
                r = min(x[0] for x in xs), max(x[1] for x in xs)
                r = r if within(r, limits(f.ret)) else limits(f.ret)
                r = (min(r[0], f.range[0]), max(r[1], f.range[1])) if turn else r
                if r != f.range:
                    f.range, changed = wider(r, f.range, limits(f.ret), turn), True
        if not changed:
            break
    else:
        raise ir.Error("values do not settle")
    for v in VARS.values():
        if v.range is None:
            v.range = (0, 0) if not v.area else limits(v.T)


def simplify(names):
    for n in names:
        FUNCS[n].body = rewrite_statement(FUNCS[n].body, lambda e: e)


def library(names):
    """memset() and memcpy() with addresses that are only known at run time become calls"""
    from gen import split

    def constant(a):
        c, sym, ptr, i = split(a)
        return not ptr and i is None
    for n in names:
        f = FUNCS[n]

        def one(e):
            if e[0] not in ("fill", "copy") or e[3][0] == "num" and (e[3][1] == 0 or constant(e[1]) and (e[0] == "fill" or constant(e[2])) or
                                                                     e[0] == "copy" and e[3][1] <= 8):
                return e
            name = "memset" if e[0] == "fill" else "memcpy"
            if name not in FUNCS or FUNCS[name].body is None:
                raise ir.Error(f"{name} is needed: add lib.c")
            if f.interrupt and not FUNCS[name].interrupt:
                if name + "_i" not in FUNCS:
                    g = clone(FUNCS[name], name + "_i")
                    g.interrupt = True
                    for v in VARS.values():
                        if v.fn == g.name:
                            v.interrupt = True
                name += "_i"
            if len(FUNCS[name].params) != 3:            # parameters() has taken one out for the calls so far
                raise ir.Error(f"{name} has lost a parameter before all its calls were known")
            return ("call", name, [cast(VARS[p].T, x) for p, x in zip(FUNCS[name].params, e[1:])])
        f.body = rewrite_statement(f.body, one)


def prepare(roots, interrupt=(), front=None):
    entrances()
    if interrupt:
        separate(roots, interrupt)
    every = list(roots) + list(interrupt)
    if front and front.special:
        specialize(front.special, every)
    parameters(every)
    simplify(reachable(every))
    inline(every, front.inline_no if front else ())
    for _ in range(4):
        names = reachable(every)
        parameters(every)
        ranges(names, every)
        simplify(names)
        library(names)
    names = reachable(every)
    ranges(names, every)
    for v in VARS.values():                             # those of functions in place of calls, too
        if v.fn in names and FUNCS[v.fn].interrupt:
            v.interrupt = True
    return names
