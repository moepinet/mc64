"""ir.py - the trees between the C source and the 6502 code, and what is known about their values

Expressions (tuples):
  ("num", n)  ("sym", name, offset)  ("var", name)  ("mem", address, T, stride)
  ("bin", op, a, b, T)  ("inv", a, T)  ("cast", T, a)
  ("cmp", op, a, b)  ("not", a)  ("land", a, b)  ("lor", a, b)  ("cond", c, a, b, T)
  ("asg", place, a)  ("opasg", op, place, a, T)  ("incdec", place, n, post)
  ("call", function, [args])  ("icall", pointer, [args], T or None, sizes)  ("seq", [effects], a)
  ("inl", [statements], variable or None, label)     a call with the function in place
  ("copy", to, from, n)  ("fill", to, value, n)
T = (size, signed). A tree stands for the number that C says, as an integer of any size:
range_of() says between which limits it is. Byte n of a mem is at address + n * stride.

Statements:
  ("expr", e)  ("block", [s])  ("if", c, s, s or None)  ("loop", c, step, body, how)
  ("switch", e, [s]) with ("case", n) and ("default",) in it
  ("break",) ("continue",) ("return", e or None) ("label", l) ("goto", l) ("asm", [instructions])
  how: "top" the test comes first, "bottom" at the end, "once" first, but it is true for sure
"""

U8, S8, U16, S16, U32, S32 = (1, 0), (1, 1), (2, 0), (2, 1), (4, 0), (4, 1)


class Error(Exception):
    pass


class Var:
    """a variable of one, two or four bytes, or with "bytes" an area of memory"""
    def __init__(self, name, T, kind, fn=None, volatile=False, size=0):
        self.name, self.T, self.kind, self.fn, self.volatile = name, T, kind, fn, volatile
        self.area = size                # an array or something whose address is taken
        self.range = None               # what it can hold, see ranges()
        self.pointer = False            # has to be in the zero page
        self.at = None                  # fixed address

    def limits(self):
        return self.range or limits(self.T)

    def size(self):
        return self.area or need(self.limits())


VARS, FUNCS, DATA = {}, {}, {}          # Var; Function; name -> list of bytes and ("lo"/"hi", symbol, offset)
VOLATILE = set()                        # fixed addresses behind a volatile pointer


class Function:
    def __init__(self, name, ret, params):
        self.name, self.ret, self.params = name, ret, params    # ret: T or None, params: variable names
        self.body = None
        self.range = None
        self.address_taken = self.interrupt = self.keep = False
        self.used = False


def limits(T):
    n = 1 << 8 * T[0]
    return (-n // 2, n // 2 - 1) if T[1] else (0, n - 1)


def within(r, s):
    return s[0] <= r[0] and r[1] <= s[1]


def need(r):
    """bytes for values in this range"""
    for n in (1, 2, 3):
        if within(r, (0, (1 << 8 * n) - 1)) or within(r, (-(1 << 8 * n - 1), (1 << 8 * n - 1) - 1)):
            return n
    return 4


def num(n):
    return ("num", n)


def type_of(e):
    """T of a place"""
    return VARS[e[1]].T if e[0] == "var" else e[2]


def wrap(n, T):
    n &= (1 << 8 * T[0]) - 1
    return n - (1 << 8 * T[0]) if T[1] and n >> 8 * T[0] - 1 else n


def trunc_div(a, b):
    q = abs(a) // abs(b)
    return q if (a < 0) == (b < 0) else -q


def range_of(e):
    k = e[0]
    if k == "num":
        return e[1], e[1]
    if k == "var":
        return VARS[e[1]].limits()
    if k == "mem":
        return limits(e[2])
    if k in ("cmp", "not", "land", "lor"):
        return 0, 1
    if k == "cast":
        r = range_of(e[2])
        return r if within(r, limits(e[1])) else limits(e[1])
    if k == "bin":
        r = bin_range(e[1], range_of(e[2]), range_of(e[3]), e[4])
        return r if r and within(r, limits(e[4])) else limits(e[4])
    if k == "inv":
        a, b = range_of(e[1])
        return (-b - 1, -a - 1) if e[2][1] else limits(e[2])
    if k == "cond":
        (a, b), (c, d) = range_of(e[2]), range_of(e[3])
        return min(a, c), max(b, d)
    if k == "asg":
        r, t = range_of(e[2]), limits(type_of(e[1]))
        return r if within(r, t) else t
    if k in ("opasg", "incdec"):
        lv = e[2] if k == "opasg" else e[1]
        return VARS[lv[1]].limits() if lv[0] == "var" else limits(type_of(lv))
    if k == "seq":
        return range_of(e[2])
    if k == "call":
        f = FUNCS[e[1]]
        return f.range or (limits(f.ret) if f.ret else (0, 0))
    if k == "icall":
        return limits(e[3]) if e[3] else (0, 0)
    if k == "inl":
        return VARS[e[2]].limits() if e[2] else (0, 0)
    return 0, 65535


def bin_range(op, x, y, T):
    (a, b), (c, d) = x, y
    if op == "+":
        return a + c, b + d
    if op == "-":
        return a - d, b - c
    if op == "*":
        p = (a * c, a * d, b * c, b * d)
        return min(p), max(p)
    if op == "&":
        tops = [h for l, h in (x, y) if l >= 0]
        return (0, min(tops)) if tops else None
    if op in "|^":
        if a < 0 or c < 0:
            return None
        m = 1
        while m <= max(b, d):
            m *= 2
        return (max(a, c) if op == "|" else 0), m - 1
    if op == "<<":
        return (a << c, b << d) if 0 <= c and d < 32 and a >= 0 else None
    if op == ">>":
        return (min(a >> c, a >> d), max(b >> c, b >> d)) if 0 <= c and d < 64 else None
    if op == "/":
        return (a // max(d, 1), b // max(c, 1)) if a >= 0 and c >= 0 else None
    if op == "%":
        return (0, min(b, max(d - 1, 0))) if a >= 0 and c >= 0 else None


# ---------- building trees, constants are worked out at once ----------

def binary(op, a, b, T):
    if a[0] == b[0] == "num":
        x, y = wrap(a[1], T), b[1] if op in ("<<", ">>") else wrap(b[1], T)
        if op in "/%" and not y:
            raise Error("division by zero")
        v = {"+": lambda: x + y, "-": lambda: x - y, "*": lambda: x * y, "&": lambda: x & y, "|": lambda: x | y,
             "^": lambda: x ^ y, "<<": lambda: x << y, ">>": lambda: x >> y, "/": lambda: trunc_div(x, y),
             "%": lambda: x - y * trunc_div(x, y)}[op]()
        return num(wrap(v, T))
    if a[0] == "num" and op in "+*&|^":
        a, b = b, a
    if b[0] == "num":
        n = b[1]
        if op in "+-":
            n = wrap(n, (T[0], 1))
            b = num(n)
        if n == 0 and op in ("+", "-", "|", "^", "<<", ">>"):
            return cast(T, a)
        if n == 1 and op in "*/":
            return cast(T, a)
        if n == 0 and op in "*&":
            return sequence([a], num(0))
        if a[0] == "sym" and op in "+-":
            return ("sym", a[1], a[2] + (n if op == "+" else -n))
        if op == "-" and n > 0:
            if a[0] == "bin" and a[1] in "+-" and a[4] == T and a[3][0] == "num":
                return binary("+", a[2], num((a[3][1] if a[1] == "+" else -a[3][1]) - n), T)
        if op == "+":
            if a[0] == "bin" and a[1] in "+-" and a[4] == T and a[3][0] == "num":
                return binary("+", a[2], num(wrap((a[3][1] if a[1] == "+" else -a[3][1]) + n, (T[0], 1))), T)
            if a[0] == "bin" and a[1] == "+" and a[4] == T and a[2][0] == "sym":
                return ("bin", "+", binary("+", a[2], b, T), a[3], T)
            if n < 0:
                return ("bin", "-", a, num(-n), T)
        if op == "&":
            if a[0] == "bin" and a[1] == "&" and a[3][0] == "num":
                return binary("&", a[2], num(a[3][1] & n), T)
            r = range_of(a)
            if r[0] >= 0 and n >= 0 and n & n + 1 == 0 and r[1] <= n:
                return a
        if op == ">>" and range_of(a)[0] >= 0 and range_of(a)[1] >> n == 0:
            return sequence([a], num(0))
        if op in "/%" and n > 0 and 0 <= range_of(a)[0] and range_of(a)[1] < n:
            return a if op == "%" else sequence([a], num(0))
        if op in "*/%" and n > 0 and n & n - 1 == 0:
            s = n.bit_length() - 1
            if op == "*":
                return binary("<<", a, num(s), T)
            if range_of(a)[0] >= 0:
                return binary(">>", a, num(s), T) if op == "/" else binary("&", a, num(n - 1), T)
        if op == "<<" and a[0] == "bin" and a[1] == "<<" and a[3][0] == "num" and a[4] == T:
            return binary("<<", a[2], num(a[3][1] + n), T)
        if op in ("<<", ">>") and n >= 8 * T[0]:
            if op == ">>" and range_of(a)[0] < 0:
                raise Error("shift by too many bits")
            return sequence([a], num(0))
    if op == "+" and b[0] == "sym" and a[0] != "sym":
        a, b = b, a
    if op == "+" and b[0] == "bin" and b[1] == "+" and b[4] == T and b[3][0] == "num":
        return binary("+", ("bin", "+", a, b[2], T), b[3], T)
    return ("bin", op, a, b, T)


def cast(T, a):
    if a[0] == "num":
        return num(wrap(a[1], T))
    if a[0] == "cast" and a[1][0] >= T[0]:
        return cast(T, a[2])
    if within(range_of(a), limits(T)):
        return a
    return ("cast", T, a)


def compare(op, a, b):
    if a[0] == b[0] == "num":
        x, y = a[1], b[1]
        return num(int({"==": x == y, "!=": x != y, "<": x < y, ">": x > y, "<=": x <= y, ">=": x >= y}[op]))
    if a[0] == "num":
        a, b, op = b, a, {"<": ">", ">": "<", "<=": ">=", ">=": "<="}.get(op, op)
    (p, q), (r, s) = range_of(a), range_of(b)
    if a == b and all(t[0] in ("var", "num", "bin", "cast") and (t[0] != "var" or not VARS[t[1]].volatile) for t in subtrees(a)):
        return num(int(op in ("==", "<=", ">=")))
    if pure(a) and pure(b):
        yes = {"==": p == q == r == s, "!=": q < r or p > s, "<": q < r, "<=": q <= r, ">": p > s, ">=": p >= s}[op]
        no = {"==": q < r or p > s, "!=": p == q == r == s, "<": p >= s, "<=": p > s, ">": q <= r, ">=": q < r}[op]
        if yes or no:
            return num(int(yes))
    if b == num(0) and op in ("==", "!=") and a[0] in ("cmp", "not", "land", "lor"):
        return a if op == "!=" else negate(a)
    return ("cmp", op, a, b)


OPPOSITE = {"==": "!=", "!=": "==", "<": ">=", ">=": "<", ">": "<=", "<=": ">"}


def negate(a):
    if a[0] == "num":
        return num(int(not a[1]))
    if a[0] == "cmp":
        return ("cmp", OPPOSITE[a[1]], a[2], a[3])
    if a[0] == "not" and a[1][0] in ("cmp", "not", "land", "lor"):
        return a[1]
    return ("not", a)


def both(k, a, b):
    """land, lor"""
    if a[0] == "num":
        if bool(a[1]) == (k == "lor"):
            return num(int(k == "lor"))
        return truth(b)
    if b[0] == "num" and bool(b[1]) == (k == "land"):
        return truth(a)
    return (k, a, b)


def truth(a):
    if a[0] == "num":
        return num(int(bool(a[1])))
    return a if a[0] in ("cmp", "not", "land", "lor") else ("cmp", "!=", a, num(0))


def choose(c, a, b, T):
    if c[0] == "num":
        return a if c[1] else b
    return ("cond", c, a, b, T)


def sequence(effects, a):
    effects = [e for e in effects if not pure(e)]
    return ("seq", effects, a) if effects else a


def pure(e):
    if e[0] in ("asg", "opasg", "incdec", "call", "icall", "inl", "copy", "fill"):
        return False
    return all(pure(x) for x in e[1:] if isinstance(x, tuple) and x and isinstance(x[0], str)) and \
        all(pure(y) for x in e[1:] if isinstance(x, list) for y in x)


# ---------- walking and rebuilding ----------

def rebuild(e, f):
    """the same node with f applied to the expressions in it"""
    k = e[0]
    if k in ("num", "sym", "var"):
        return e
    if k == "mem":
        return ("mem", f(e[1]), e[2], e[3])
    if k == "bin":
        return binary(e[1], f(e[2]), f(e[3]), e[4])
    if k == "inv":
        a = f(e[1])
        return num(wrap(~a[1], e[2])) if a[0] == "num" else ("inv", a, e[2])
    if k == "cast":
        return cast(e[1], f(e[2]))
    if k == "cmp":
        return compare(e[1], f(e[2]), f(e[3]))
    if k == "not":
        return negate(f(e[1]))
    if k in ("land", "lor"):
        a = f(e[1])
        if a[0] == "num" and bool(a[1]) == (k == "lor"):
            return num(int(k == "lor"))
        return both(k, a, f(e[2]))
    if k == "cond":
        c = f(e[1])
        if c[0] == "num":
            return f(e[2] if c[1] else e[3])
        return choose(c, f(e[2]), f(e[3]), e[4])
    if k == "asg":
        return ("asg", f(e[1]), f(e[2]))
    if k == "opasg":
        return ("opasg", e[1], f(e[2]), f(e[3]), e[4])
    if k == "incdec":
        return ("incdec", f(e[1]), e[2], e[3])
    if k == "call":
        return ("call", e[1], [f(x) for x in e[2]])
    if k == "icall":
        return ("icall", f(e[1]), [f(x) for x in e[2]], e[3], e[4])
    if k == "seq":
        return sequence([f(x) for x in e[1]], f(e[2]))
    if k == "inl":
        return e
    if k == "copy":
        return ("copy", f(e[1]), f(e[2]), f(e[3]))
    if k == "fill":
        return ("fill", f(e[1]), f(e[2]), f(e[3]))
    raise Error(f"unknown tree {k}")


def rebuild_statement(s, fe, fs):
    k = s[0]
    if k == "expr":
        return ("expr", fe(s[1]))
    if k == "block":
        return ("block", [fs(x) for x in s[1]])
    if k == "if":
        c = fe(s[1])
        if c[0] == "num":
            keep, other = (s[2], s[3]) if c[1] else (s[3], s[2])
            if other is None or not has_label(other):
                return fs(keep) if keep is not None else ("block", [])
        return ("if", c, fs(s[2]), fs(s[3]) if s[3] is not None else None)
    if k == "loop":
        c = fe(s[1])
        if c == num(0) and s[4] == "top" and not has_label(s[3]):
            return ("block", [])
        return ("loop", c, fe(s[2]) if s[2] else None, fs(s[3]), s[4])
    if k == "switch":
        c = fe(s[1])
        if c[0] == "num":
            chosen = pick_case(s[2], c[1])
            if chosen is not None:
                return fs(chosen)
        return ("switch", c, [fs(x) for x in s[2]])
    if k == "return":
        return ("return", fe(s[1]) if s[1] is not None else None)
    return s


def pick_case(body, v):
    """the part of a switch for this value, if it is simple"""
    at = [i for i, x in enumerate(body) if x == ("case", v)] or [i for i, x in enumerate(body) if x == ("default",)]
    out = []
    for x in body[at[0]:] if at else []:
        if x[0] in ("case", "default"):
            continue
        if x == ("break",):
            break
        if has_break(x):
            return None
        out.append(x)
        if ends(x):
            break
    return ("block", out)


def children(s):
    k = s[0]
    return s[1] if k == "block" else [x for x in s[2:4] if x] if k == "if" else [s[3]] if k == "loop" else s[2] if k == "switch" else []


def has_label(s):
    return s[0] == "label" or any(has_label(x) for x in children(s))


def has_break(s):
    return s[0] == "break" or s[0] not in ("loop", "switch") and any(has_break(x) for x in children(s))


def ends(s):
    """does nothing come after it?"""
    k = s[0]
    if k in ("return", "break", "continue", "goto"):
        return True
    if k == "block":
        for x in reversed(s[1]):
            if x[0] == "label":
                return False
            if ends(x):
                return True
        return False
    if k == "if":
        return s[3] is not None and ends(s[2]) and ends(s[3])
    if k == "loop":
        return s[1][0] == "num" and s[1][1] != 0 and not has_break(s[3])
    return False


def expressions(s):
    """all expressions of a statement, the outer ones"""
    k = s[0]
    if k == "expr":
        yield s[1]
    elif k in ("if", "switch"):
        yield s[1]
    elif k == "loop":
        yield s[1]
        if s[2]:
            yield s[2]
    elif k == "return" and s[1] is not None:
        yield s[1]
    for x in children(s):
        yield from expressions(x)


def subtrees(e):
    yield e
    for x in e[1:]:
        if isinstance(x, tuple) and x and isinstance(x[0], str) and len(x) > 1:
            yield from subtrees(x)
        elif isinstance(x, list):
            for y in x:
                if e[0] == "inl":
                    for z in expressions(y):
                        yield from subtrees(z)
                else:
                    yield from subtrees(y)


def all_trees(f):
    for e in expressions(f.body):
        yield from subtrees(e)


def statements(s):
    yield s
    for x in children(s):
        yield from statements(x)
