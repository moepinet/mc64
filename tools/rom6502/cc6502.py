#!/usr/bin/env python3
"""cc6502.py - translates our KERNAL (core/kernal.c) into 6502 machine code.

A small compiler for exactly this file. It knows nothing about the original
ROM: its input is kernal.c, port.c and the entry points in rom/kernal.asm."""
import os, re, subprocess, sys
from pycparser import c_parser, c_ast as A
HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))

# ---------- source ----------
def source():
    s = open(REPO + "/core/kernal.c").read()
    s = s[:s.index("int kernal_is_own(")]
    s = re.sub(r"(?m)^#include.*\n", "", s)
    s = re.sub(r"(?m)^#define (BEGIN|END|UNTIL|PAUSE|DO|LET_IRQ_IN)\b(.*\\\n)*.*\n", "", s)
    n = 0
    def cut(pat, new, text, count):
        text, k = re.subn(pat, new, text)
        assert k == count, (pat, k)
        return text
    s = cut(r"\n\s*m->k = \(kernal_state\)\{ 0 \};", "", s, 2)
    s = cut(r"\n\s*/\* a real drive needs[^\n]*\n[^\n]*", "", s, 1)
    s = cut(r"(m->)?k(\.|->)since = m->cycle;", "", s, 4)
    s = cut(r"UNTIL\((.*?) \|\| m->cycle - (?:m->)?k(?:\.|->)since > (\d+)\);", r"TIMEOUT(\1, \2);", s, 4)
    s = cut(r"!m->vic\.ntsc", "is_pal(m)", s, 1)
    s = cut(r"channel\(m, c->x, function\)", "channel(m, c->x, function == KC_CHKOUT)", s, 1)
    s = cut(r"static int go_on\(c64 \*m\)", "static int go_on(c64 *m, int job)", s, 1)
    s = cut(r"switch \(k->job\)", "switch (job)", s, 1)
    s = s.replace("static int start(c64 *m, int job, int a);", "static int start(c64 *m, int job, int a); static void delay(int n); static void TIMEOUT(int c, int n);")
    h = open(REPO + "/core/kernal.h").read()
    h = re.sub(r"(?m)^#include.*\n", "", h)
    text = open(HERE + "/port.h").read() + h + s + open(HERE + "/port.c").read()
    return subprocess.run(["clang", "-E", "-P", "-x", "c", "-"], input=text, capture_output=True, text=True, check=True).stdout

AST = c_parser.CParser().parse(source(), "kernal.c")
FUNCS, CONST = {}, {}
def const(e):
    if isinstance(e, A.Constant):
        return ord(eval(e.value)) if e.type == "char" else int(e.value.rstrip("uUlL"), 0)
    if isinstance(e, A.ID): return CONST[e.name]
    if isinstance(e, A.BinaryOp): return eval(f"{const(e.left)}{e.op}{const(e.right)}")
    raise ValueError(e)
for d in AST.ext:
    if isinstance(d, A.FuncDef): FUNCS[d.decl.name] = d
    elif isinstance(d, A.Decl) and isinstance(d.type, A.Enum):
        v = 0
        for x in d.type.values.enumerators:
            if x.value is not None: v = const(x.value)
            CONST[x.name] = v; v += 1
    elif isinstance(d, A.Typedef): pass

VALUE = set("row_address begins_line cell cell_color column screen_code petscii key_from_buffer cartridge clk_free data_free "
            "stop_pressed find_file talkative is_pal word".split())
T16 = {"row_address"}
TYPES = {("copy_row", "a"): "u16", ("copy_row", "b"): "u16", ("copy40", "a"): "u16", ("copy40", "b"): "u16",
         ("vectors", "table"): "u16", ("start_timer", "cycles"): "u16", ("message", "text"): "u16",
         ("load_file", "a"): "u16", ("scan_keys", "hook"): "u16", ("find_file", "i"): "s8", ("find_file", "return"): "s8",
         ("close_channel", "i"): "s8", ("channel", "i"): "s8", ("copy40", "i"): "s8", ("clear_row", "i"): "s8",
         ("clear_screen", "row"): "s8", ("scan_keys", "col"): "s8", ("scan_keys", "row"): "s8", ("init_vic", "r"): "s8"}
SPECPAR = {"call": ["function"], "start": ["job"], "go_on": ["job"], "flag": ["f", "on"]}
INLINE = set("begins_line cell cell_color column clk_free data_free talkative stop_pressed scan_stop fine carry interrupts "
             "row_address_ keys_done second fail loaded".split()) - {"fail"}
NOENTER = {"KC_RESET", "KC_RESET2", "KC_READY", "KC_NMI", "KC_WARM", "KC_CLOCK", "KC_CURSOR", "KC_SCNKEY", "KC_KEYTABLE",
           "KC_KEYDECODE", "KC_UDTIM", "KC_STOPSCAN", "KC_RAMTAS"}
CTX = {"KC_CLOCK": "i", "KC_CURSOR": "i", "KC_SCNKEY": "i", "KC_KEYTABLE": "i", "KC_KEYDECODE": "i", "KC_UDTIM": "i",
       "KC_STOPSCAN": "i", "KC_NMI": "n"}
SHARED = {"cartridge": "n"}             # only at a reset, where nothing interrupts it

DATA = {}
def data(name, bytes_):
    DATA[name] = bytes(bytes_)
    return ("sym", name, 0)

# ---------- C -> tree ----------
num = lambda n: ("num", n)
NEXT, WAIT, JUMP = 0, 1, 2
def rng(e):
    k = e[0]
    if k == "num": return e[1], e[1]
    if k == "var": return {"u8": (0, 255), "s8": (-128, 127), "u16": (0, 65535)}[e[2]]
    if k in ("mem", "vb"): return 0, 255
    if k in ("not", "land", "lor"): return 0, 1
    if k == "bin":
        op, (a, b), (c, d) = e[1], rng(e[2]), rng(e[3])
        if op in "== != < > <= >=".split(): return 0, 1
        if op == "+": return a + c, b + d
        if op == "-": return a - d, b - c
        if op == "*": return a * c, b * d
        if op == "&": return 0, min([x for x, lo in ((b, a), (d, c)) if lo >= 0] or [65535])
        if op in "|^":
            m = 1
            while m <= max(b, d): m *= 2
            return 0, m - 1
        c, d = max(c, 0), max(d, 0)
        if op == "<<": return (a << c, b << d) if d <= 8 else (0, 255)
        if op == ">>": return a >> d, b >> c
        if op == "%": return 0, d - 1
    if k == "cond":
        (a, b), (c, d) = rng(e[2]), rng(e[3]); return min(a, c), max(b, d)
    if k == "call": return rng(("var", "", e[3] or "u8"))
    if k in ("asg", "opasg", "pre", "post"): return rng(e[1] if k != "opasg" else e[2])
    if k == "seq": return rng(e[2])
    if k == "inv": return 0, 255
    if k == "neg": return -255, 255
    return 0, 65535

def wide(e):
    lo, hi = rng(e)
    return not (0 <= lo and hi <= 255 or -128 <= lo and hi <= 127)

def fold(e):
    if e[0] == "bin":
        op, a, b = e[1:]
        if a[0] == b[0] == "num":
            r = eval(f"({a[1]}){'//' if op == '/' else op}({b[1]})"); return num(int(r))
        if op == "+":
            if a == num(0): return b
            if a[0] == "num": a, b = b, a
            if b == num(0): return a
            if b[0] == "num" and a[0] == "sym": return ("sym", a[1], a[2] + b[1])
            if b[0] == "num" and a[0] == "bin" and a[1] == "+" and a[3][0] == "num": return fold(("bin", "+", a[2], num(a[3][1] + b[1])))
            if b[0] == "num" and b[1] < 0: return fold(("bin", "-", a, num(-b[1])))
            return ("bin", "+", a, b)
        if op == "-" and b[0] == "num":
            if b[1] == 0: return a
            if a[0] == "bin" and a[1] == "+" and a[3][0] == "num": return fold(("bin", "+", a[2], num(a[3][1] - b[1])))
            if a[0] == "sym": return ("sym", a[1], a[2] - b[1])
        if op == "|" and b == num(0): return a
        if op == "|" and a == num(0): return b
        if op == "&" and a[0] == "num": a, b = b, a; e = ("bin", op, a, b)
        if op == "&" and b[0] == "num":
            if a[0] == "bin" and a[1] == "&" and a[3][0] == "num": return fold(("bin", "&", a[2], num(a[3][1] & b[1])))
            if not wide(a) and b[1] & 255 == 255 and rng(a)[0] >= 0: return a
        if op == "|":                               # V(P) | V(P + 1) << 8
            for x, y in ((a, b), (b, a)):
                if y[0] == "bin" and y[1] == "<<" and y[3] == num(8):
                    if x[0] == "mem" and y[2][0] == "mem" and fold(("bin", "+", x[1], num(1))) == y[2][1]: return ("mem16", x[1])
                    if x == ("var", "X_", "u8") and y[2] == ("var", "Y_", "u8"): return ("var", "X_", "u16")
        return e
    if e[0] == "not":
        if e[1][0] == "num": return num(int(not e[1][1]))
    if e[0] == "inv" and e[1][0] == "num": return num(~e[1][1])
    if e[0] == "neg" and e[1][0] == "num": return num(-e[1][1])
    if e[0] in ("land", "lor"):
        a, b = e[1:]
        stop = 0 if e[0] == "land" else 1
        if a[0] == "num": return num(stop) if bool(a[1]) == bool(stop) else (b if b[0] != "num" else num(int(bool(b[1]))))
    if e[0] == "cond" and e[1][0] == "num": return e[2] if e[1][1] else e[3]
    return e

def assigned(node):
    out = set()
    class V(A.NodeVisitor):
        def visit_Assignment(self, n):
            if isinstance(n.lvalue, A.ID): out.add(n.lvalue.name)
            self.generic_visit(n)
        def visit_UnaryOp(self, n):
            if n.op in ("p++", "p--", "++", "--") and isinstance(n.expr, A.ID): out.add(n.expr.name)
            self.generic_visit(n)
    V().visit(node)
    return out

class Conv:
    """one function, for given constant parameters and one context"""
    def __init__(self, key):
        self.key = key
        self.fn, self.spec, self.ctx = key
        self.env, self.n = {}, 0
        self.params, self.status = [], self.fn not in VALUE
        self.jumps = False
        node = FUNCS[self.fn]
        self.cfn = self.fn
        self.assigned = assigned(node.body)
        spec = dict(self.spec)
        for p in (node.decl.type.args.params if node.decl.type.args else []):
            if p.name in (None, "m"): continue
            if p.name in spec: self.env[p.name] = num(spec[p.name]); continue
            v = self.newvar(p.name); self.env[p.name] = v; self.params.append(v)
        if self.fn == "call":
            name = [n for n, v in CONST.items() if n.startswith("KC_") and v == spec["function"]][0]
            self.kc = name
            if "port_" + name in FUNCS:
                node = FUNCS["port_" + name]; self.assigned = assigned(node.body)
        self.body = self.block(node.body)

    def newvar(self, name, t=None):
        t = t or TYPES.get((self.cfn, name), "u8")
        self.n += 1
        full = f"{label(self.key)}.{name}" + (f"_{self.n}" if any(v == ("var", f"{label(self.key)}.{name}", t) for v in self.env.values()) or self.cfn != self.fn else "")
        return ("var", full, t)

    # expressions
    def e(self, n):
        return fold(self.e1(n))

    def e1(self, n):
        t = type(n).__name__
        if t == "Constant":
            if n.type == "string":
                s = eval(n.value).encode("latin1") + b"\0"
                return data("s" + re.sub(r"\W", "_", eval(n.value)).strip("_").lower() + str(len(s)), s)
            return num(const(n))
        if t == "ID":
            if n.name in self.env: return self.env[n.name]
            return num(CONST[n.name])
        if t == "StructRef": return self.field(n)
        if t == "ArrayRef":
            base = n.name
            if isinstance(base, A.StructRef) and base.field.name == "ram": return ("mem", self.e(n.subscript))
            return ("mem", fold(("bin", "+", self.env[base.name], self.e(n.subscript))))
        if t == "Cast": 
            x = self.e(n.expr)
            return num(x[1] & 255) if x[0] == "num" and n.to_type.type.type.names == ["uint8_t"] else x
        if t == "UnaryOp":
            if n.op == "*": return ("mem", self.e(n.expr))
            x = self.e(n.expr)
            if n.op == "!": return ("not", x)
            if n.op == "~": return ("inv", x)
            if n.op == "-": return ("neg", x)
            if n.op in ("++", "--"): return ("pre", x, 1 if n.op == "++" else -1)
            if n.op in ("p++", "p--"): return ("post", x, 1 if n.op == "p++" else -1)
            raise ValueError(n.op)
        if t == "BinaryOp":
            if n.op in ("==", "!=") and isinstance(n.left, A.FuncCall) and n.left.name.name not in VALUE | {"rd"}:
                r = self.e(n.right); assert r[0] == "num"
                return ("seq", [self.e(n.left)], num(int((r[1] == NEXT) == (n.op == "=="))))
            if n.op == "&&":
                a = self.e(n.left)
                return num(0) if a == num(0) else fold(("land", a, self.e(n.right)))
            if n.op == "||":
                a = self.e(n.left)
                return num(1) if a[0] == "num" and a[1] else fold(("lor", a, self.e(n.right)))
            return ("bin", n.op, self.e(n.left), self.e(n.right))
        if t == "TernaryOp":
            c = self.e(n.cond)
            if c[0] == "num": return self.e(n.iftrue if c[1] else n.iffalse)
            return ("cond", c, self.e(n.iftrue), self.e(n.iffalse))
        if t == "Assignment":
            lv = self.e(n.lvalue)
            v = self.e(n.rvalue)
            return ("asg", lv, v) if n.op == "=" else ("opasg", n.op[:-1], lv, v)
        if t == "ExprList":
            x = [self.e(y) for y in n.exprs]
            return ("seq", x[:-1], x[-1])
        if t == "FuncCall": return self.call(n.name.name, [y for y in (n.args.exprs if n.args else [])])
        raise ValueError(t)

    def field(self, n):
        f = n.field.name
        base = n.name
        if f in ("disk", "drive"): return num(0)
        if isinstance(base, A.StructRef):
            base = base.field.name
        else: base = base.name
        if base in ("cpu", "c"): return ("var", {"a": "A_", "x": "X_", "y": "Y_", "p": "P_", "s": "S_"}[f], "u8")
        if base == "k": return ("var", "k." + f, "u8")
        raise ValueError((base, f))

    def call(self, f, args):
        a = [self.e(x) for x in args if not (isinstance(x, A.ID) and x.name == "m") and not (isinstance(x, A.UnaryOp) and x.op == "&")]
        if f == "rd": return ("mem", a[0])
        if f == "word": return ("mem16", a[0])
        if f == "wr": return ("asg", ("mem", a[0]), a[1])
        if f == "set_word": return ("store16", a[0], a[1])
        if f == "takes": return ("ctrl",) if a[0] == num(460000) else num(0)
        if f == "still_busy": return num(0)
        if f in ("delay", "TIMEOUT", "result", "jump", "push"): return ("push",) if f == "push" else (f, *a)
        if f in ("memset", "memcpy", "memmove"):
            p = []
            for x in args:
                if isinstance(x, A.UnaryOp): p.append(self.e(x.expr)[1])
                else: p.append(self.e(x))
            return (f, *p)
        if f in ("c64_image_send", "c64_image_receive"): raise ValueError(f)
        if f == "flag": 
            if a[1][0] != "num" and a[1][0] != "x": return ("flag", a[0][1], a[1])
            return ("flag", a[0][1], a[1])
        if f in INLINE: return self.inline(f, a)
        node = FUNCS[f]
        names = [p.name for p in (node.decl.type.args.params if node.decl.type.args else []) if p.name != "m"]
        spec = []
        if f in SPECPAR:
            for i in reversed(range(len(names))):
                if names[i] in SPECPAR[f]:
                    assert a[i][0] == "num", (f, a)
                    spec.append((names[i], a[i][1])); del a[i]
        key = (f, tuple(spec), SHARED.get(f, self.ctx))
        rt = None if f not in VALUE else "u16" if f in T16 else TYPES.get((f, "return"), "u8")
        return ("call", key, a, rt)

    def inline(self, f, a):
        node = FUNCS[f]
        names = [p.name for p in node.decl.type.args.params if p.name != "m"]
        old, cfn, asg = dict(self.env), self.cfn, self.assigned
        self.cfn, self.assigned = f, assigned(node.body)
        pre = []
        for nme, x in zip(names, a):
            if x[0] != "num" and not (x[0] in ("var", "bin", "not", "land", "lor", "mem") and nme not in self.assigned and pure(x)):
                v = self.newvar(nme); pre.append(("asg", v, x)); x = v
            self.env[nme] = x
        items = node.body.block_items
        out, val = pre, num(0)
        for it in items:
            if isinstance(it, A.Return): val = self.e(it.expr)
            elif isinstance(it, A.If): 
                x = self.stmt(it)
                out.append(("stmt", x))
            else: out.append(self.e(it))
        self.env, self.cfn, self.assigned = old, cfn, asg
        return ("seq", out, val) if out else val

    # statements
    def block(self, n):
        old = dict(self.env)
        out = [self.stmt(x) for x in (n.block_items or [])]
        self.env = {k: self.env[k] for k in old} | {k: v for k, v in self.env.items() if k not in old and False}
        return ("block", out)

    def ret(self, n):
        if not self.status: return ("ret", self.e(n))
        t = type(n).__name__
        if t == "ID" and n.name in ("NEXT", "WAIT", "JUMP"):
            return {"NEXT": ("ret", None), "WAIT": ("restart",), "JUMP": ("never",)}[n.name]
        if t == "TernaryOp":
            c = self.e(n.cond)
            if c[0] == "num": return self.ret(n.iftrue if c[1] else n.iffalse)
            return ("if", c, self.ret(n.iftrue), self.ret(n.iffalse))
        x = self.e(n)
        if x[0] == "jump":
            self.jumps = True
            return self.jump(x[1])
        if x[0] == "call": return ("tail", x)
        if x[0] == "seq":
            v = x[2]
            return ("block", [("expr", y) for y in x[1]] + [("ret", None) if v[0] == "num" else ("tail", v)])
        raise ValueError((t, x))

    def jump(self, x):
        if x[0] == "cond": return ("if", x[1], self.jump(x[2]), self.jump(x[3]))
        if x == num(CONST["KERNAL_AT_RTS"]): return ("ret", None)
        if x == num(CONST["KERNAL_AT_READY"]): return ("tail", ("call", ("call", (("function", CONST["KC_READY"]),), "m"), [], None))
        if x == num(CONST["KERNAL_AT_TAPE"]): x = num(0xF533)
        return ("jump", x)

    def stmt(self, n):
        t = type(n).__name__
        if t == "Compound": return self.block(n)
        if t == "EmptyStatement": return ("block", [])
        if t == "Decl": return self.decl(n)
        if t == "DeclList": return ("block", [self.decl(d) for d in n.decls])
        if t == "Return":
            return ("ret", None) if n.expr is None else self.ret(n.expr)
        if t == "If":
            c = self.e(n.cond)
            pre = []
            if c[0] == "seq" and c[2][0] == "num": pre, c = [("expr", y) for y in c[1]], c[2]
            if c[0] == "num":
                s = n.iftrue if c[1] else n.iffalse
                return ("block", pre + ([self.stmt(s)] if s is not None else []))
            return ("if", c, self.stmt(n.iftrue), self.stmt(n.iffalse) if n.iffalse is not None else None)
        if t == "While": return ("loop", self.e(n.cond), None, self.stmt(n.stmt), False)
        if t == "DoWhile": return ("loop", self.e(n.cond), None, self.stmt(n.stmt), True)
        if t == "For":
            init = self.stmt(n.init) if n.init is not None else ("block", [])
            return ("block", [init, ("loop", self.e(n.cond), self.e(n.next), self.stmt(n.stmt), self.first(n))])
        if t == "Break": return ("break",)
        if t == "Continue": return ("cont",)
        if t == "Switch": return self.switch(n)
        return ("expr", self.e(n))

    def first(self, n):
        """is the condition surely true the first time?"""
        try:
            d = n.init.decls[0]
            v = const(d.init)
            c = n.cond
            return c.left.name == d.name and bool(eval(f"{v}{c.op}{const(c.right)}"))
        except (AttributeError, ValueError, KeyError): return False

    def decl(self, d):
        if isinstance(d.type, A.ArrayDecl):
            self.env[d.name] = data(f"{self.fn}_{d.name}", [const(x) for x in d.init.exprs])
            return ("block", [])
        if isinstance(d.type, A.PtrDecl): return ("block", [])
        x = self.e(d.init) if d.init is not None else None
        if x is not None and x[0] == "num" and d.name not in self.assigned:
            self.env[d.name] = x
            return ("block", [])
        v = self.newvar(d.name)
        self.env[d.name] = v
        return ("expr", ("asg", v, x)) if x is not None else ("block", [])

    def switch(self, n):
        c = self.e(n.cond)
        cases = n.stmt.block_items
        if c[0] == "num":
            at = [i for i, x in enumerate(cases) if isinstance(x, A.Case) and const(x.expr) == c[1]]
            if not at: at = [i for i, x in enumerate(cases) if isinstance(x, A.Default)]
            i, out = at[0], []
            while i < len(cases) and not cases[i].stmts: i += 1
            for x in cases[i].stmts:
                if isinstance(x, A.Break): return ("block", out)
                out.append(self.stmt(x))
                if ends(out[-1]): return ("block", out)
            out.append(("tail", ("call", ("call", (("function", const(cases[i + 1].expr)),), self.ctx), [], None)))
            return ("block", out)
        out, default = [], None
        vals = []
        for x in cases:
            if isinstance(x, A.Default): default = [self.stmt(y) for y in x.stmts if not isinstance(y, A.Break)]; continue
            vals.append(const(x.expr))
            if not x.stmts: continue
            assert isinstance(x.stmts[-1], (A.Break, A.Return))
            out.append((vals, [self.stmt(y) for y in x.stmts if not isinstance(y, A.Break)])); vals = []
        return ("switch", c, out, default)

def pure(x):
    if x[0] in ("call", "asg", "opasg", "pre", "post", "seq"): return False
    return all(pure(y) for y in x[1:] if isinstance(y, tuple))

def ends(s):
    if s[0] in ("ret", "tail", "jump", "restart", "never", "break", "cont"): return True
    if s[0] == "block": return any(ends(x) for x in s[1])
    if s[0] == "if": return s[3] is not None and ends(s[2]) and ends(s[3])
    return False

def label(key):
    fn, spec, ctx = key
    if fn == "call": return [n for n, v in CONST.items() if n.startswith("KC_") and v == spec[0][1]][0] + ("" if ctx == "m" else "_" + ctx)
    s = fn + "".join("_" + str(v) for _, v in spec) + ("" if ctx == "m" else "_" + ctx)
    if fn in ("start", "go_on"): s = fn + "_" + [n for n, v in CONST.items() if n.startswith("KC_") and v == spec[0][1]][0]
    return s
