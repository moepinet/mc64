"""front.py - C source to trees (see ir.py)

int has 16 bits, long 32, char is unsigned. What is missing: float, bit fields,
unions, functions with "..." and structures as parameters or results."""
import os
import re
import subprocess

from pycparser import c_parser, c_ast as A

import ir
from ir import (DATA, FUNCS, S16, S32, U8, U16, U32, VARS, VOLATILE, Error, Function, Var, binary, both, cast, choose, range_of,
                compare, limits, negate, num, pure, sequence, truth)

HERE = os.path.dirname(os.path.abspath(__file__))
PRELUDE = """
typedef unsigned char uint8_t; typedef signed char int8_t; typedef unsigned short uint16_t; typedef short int16_t;
typedef unsigned long uint32_t; typedef long int32_t; typedef unsigned int size_t; typedef unsigned int uintptr_t;
"""
VOID = ("void",)
INT, UINT, CHAR = ("int", 2, 1), ("int", 2, 0), ("int", 1, 0)
BOOL = ("int", 1, 0, "bool")            # a byte that is 0 or 1: every value that goes into it is compared with 0


def preprocess(files, defines=(), include=()):
    """files: names or (name, text)"""
    out = [PRELUDE]
    for f in files:
        name, text = f if isinstance(f, tuple) else (f, open(f).read())
        cmd = ["clang", "-E", "-P", "-undef", "-nostdinc", "-x", "c", "-I", HERE + "/include", "-I", os.path.dirname(name) or "."]
        cmd += [x for d in include for x in ("-I", d)] + ["-D" + d for d in defines] + ["-D__C6502__", "-"]
        r = subprocess.run(cmd, input=text, capture_output=True, text=True)
        if r.returncode:
            raise Error(r.stderr)
        out.append(r.stdout)
    return "\n".join(out)


class Place:
    """something that can be read or assigned: a variable, part of a structure that is
    split into variables, or memory"""
    def __init__(self, kind, at, type, volatile=False):
        self.kind, self.at, self.type, self.volatile = kind, at, type, volatile     # kind: "var", "parts", "mem", "split"
        self.stride = 1


class Front:
    def __init__(self, text, options=None):
        self.ast = c_parser.CParser().parse(text, "C")
        self.types = [{}]
        self.scopes = [{}]
        self.structs = {}               # tag -> [(field, type, offset)], size
        self.split = set()              # structures that exist only in one array: pointers to them are numbers
        self.arrays = {}                # tag -> name and length of this array
        self.fn, self.strings, self.count = None, {}, {}
        self.taken, self.whole = set(), set()
        self.nodes, self.special = {}, {}
        self.inline_no, self.inline_yes, self.no_outline, self.scratch = set(), set(), set(), set()
        self.run()

    # ---------- declarations ----------

    def run(self):
        for d in self.ast.ext:
            if isinstance(d, A.Pragma):
                w = d.string.replace(",", " ").split()
                if w[0] == "split":
                    self.split |= {("struct", x) for x in w[1:]}
                elif w[0] == "specialize":
                    self.special[w[1]] = w[2:]
                elif w[0] == "noinline":
                    self.inline_no |= set(w[1:])
                elif w[0] == "inline":
                    self.inline_yes |= set(w[1:])
                elif w[0] == "scratch":
                    self.scratch |= set(w[1:])
                elif w[0] == "fast":
                    self.no_outline |= set(w[1:])
        bodies = {}
        for d in self.ast.ext:
            if isinstance(d, A.FuncDef):
                bodies[d.decl.name] = d         # the last one counts
        self.find_taken(self.ast)
        for d in self.ast.ext:
            if isinstance(d, A.Typedef):
                self.types[0][d.name] = self.type(d.type)
            elif isinstance(d, A.FuncDef):
                self.declare_function(d.decl)
            elif isinstance(d, A.Decl):
                if isinstance(d.type, A.FuncDecl):
                    self.declare_function(d)
                elif d.name is None:
                    self.type(d.type)
                else:
                    self.object(d, "global")
        for name, d in bodies.items():
            self.function(d)

    def find_taken(self, tree):
        """names whose address is taken with &, and the function where that happens: another
        function may have a variable of the same name"""
        front = self

        class Visit(A.NodeVisitor):
            fn = None

            def visit_FuncDef(self, n):
                self.fn = n.decl.name
                self.generic_visit(n)
                self.fn = None

            def visit_UnaryOp(self, n):
                if n.op == "&":
                    x = n.expr
                    while isinstance(x, A.StructRef) and x.type == "." or isinstance(x, A.ArrayRef):
                        x = x.name
                    if isinstance(x, A.ID):
                        front.taken.add((self.fn, x.name))
                        if isinstance(n.expr, A.ID) or isinstance(n.expr, A.StructRef):
                            front.whole.add((self.fn, x.name))
                self.generic_visit(n)
        Visit().visit(tree)

    def is_taken(self, name, kind, names=None):
        """is the address of this variable taken? A global one: in any function."""
        names = self.taken if names is None else names
        if kind == "global":
            return any(n == name for _, n in names)
        return (self.fn.name, name) in names

    def lookup(self, stack, name):
        for s in reversed(stack):
            if name in s:
                return s[name]

    def type(self, n):
        t = type(n)
        if t is A.TypeDecl or t is A.Typename:
            return self.type(n.type)
        if t is A.PtrDecl:
            return ("ptr", self.type(n.type))
        if t is A.ArrayDecl:
            return ("array", self.type(n.type), self.constant(n.dim) if n.dim is not None else None)
        if t is A.FuncDecl:
            return ("func", self.type(n.type), [self.decay(self.type(p.type)) for p in self.parameters(n)])
        if t is A.Struct:
            tag = n.name or f"anonymous{id(n)}"
            if n.decls is not None:
                fields, at = [], 0
                for d in n.decls:
                    ft = self.type(d.type)
                    fields.append((d.name, ft, at))
                    at += self.sizeof(ft)
                self.structs[tag] = (fields, at)
            return ("struct", tag)
        if t is A.Enum:
            v = 0
            for x in n.values.enumerators if n.values else ():
                if x.value is not None:
                    v = self.constant(x.value)
                self.scopes[-1][x.name] = ("enum", v)
                v += 1
            return INT
        if t is A.IdentifierType:
            names = list(n.names)
            if len(names) == 1:
                known = self.lookup(self.types, names[0])
                if known:
                    return known
            if "void" in names:
                return VOID
            signed = "unsigned" not in names
            if "char" in names:
                return ("int", 1, int("signed" in names))
            if "_Bool" in names:
                return BOOL
            if "long" in names:
                return ("int", 4, int(signed))
            if set(names) <= {"int", "short", "signed", "unsigned"}:
                return ("int", 2, int(signed))
            raise Error(f"{n.coord}: unknown type {' '.join(names)}")
        raise Error(f"{n.coord}: type {t.__name__} is not supported")

    @staticmethod
    def parameters(n):
        ps = n.args.params if n.args else []
        if any(isinstance(p, A.EllipsisParam) for p in ps):
            raise Error(f"{n.coord}: functions with ... are not supported")
        return [p for p in ps if not (isinstance(p, A.Typename) and isinstance(p.type, A.TypeDecl)
                                      and getattr(p.type.type, "names", None) == ["void"])]

    @staticmethod
    def decay(t):
        return ("ptr", t[1]) if t[0] == "array" else ("ptr", t) if t[0] == "func" else t

    def is_split(self, t):
        return t[0] == "struct" and t in self.split

    def sizeof(self, t):
        if t[0] == "int":
            return t[1]
        if t[0] == "ptr":
            return 1 if self.is_split(t[1]) else 2
        if t[0] == "array":
            return self.sizeof(t[1]) * (t[2] or 0)
        if t[0] == "struct":
            return self.structs[t[1]][1]
        return 1

    def T(self, t):
        """how a value of this type is stored"""
        if t[0] == "int":
            return t[1], t[2]
        if t[0] == "ptr":
            return U8 if self.is_split(t[1]) else U16
        return U16

    def constant(self, n):
        e, _ = self.value(n)
        if e[0] != "num":
            raise Error(f"{n.coord}: a constant is needed here")
        return e[1]

    def unique(self, name):
        k = self.count.get(name, 0)
        self.count[name] = k + 1
        return name if not k else f"{name}~{k}"

    def declare_function(self, d):
        t = d.type
        ret = self.type(t.type)
        f = FUNCS.get(d.name) or Function(d.name, None if ret == VOID else self.T(ret), [])
        f.type = ("func", ret, [self.decay(self.type(p.type)) for p in self.parameters(t)])
        FUNCS[d.name] = f
        self.scopes[0][d.name] = ("func", d.name, f.type)

    def object(self, d, kind):
        """a variable: declares it and returns the statements that set its first value"""
        t = self.type(d.type)
        static = kind == "global" or "static" in (d.storage or [])
        if "extern" in (d.storage or []) and d.init is None and d.name in self.scopes[0]:
            return []
        if t[0] == "array" and t[2] is None and d.init is not None:
            init = d.init
            n = len(self.string(init)) if isinstance(init, A.Constant) else len(init.exprs)
            t = ("array", t[1], n)
        name = self.unique(d.name if kind == "global" else f"{self.fn.name}.{d.name}")
        constant = self.is_constant(d.type)
        volatile = "volatile" in str(self.qualifiers(d.type))
        if t[0] == "array" and constant and static and not self.is_split(t[1]) or t[0] == "array" and constant and d.init is not None and self.all_constant(d.init):
            self.scopes[-1][d.name] = ("obj", Place("mem", ("sym", name, 0), t))
            DATA[name] = self.image(t, d.init) if d.init is not None else [0] * self.sizeof(t)
            if t[1][0] in ("int", "ptr") and self.sizeof(t[1]) == 2 and not self.is_taken(d.name, kind) and self.only_indexed(d.name):
                p = self.scopes[-1][d.name][1]                      # low bytes, then high bytes
                p.stride = t[2]
                DATA[name] = DATA[name][::2] + DATA[name][1::2]
            return []
        p = self.make(name, t, static, volatile, self.is_taken(d.name, kind), self.is_taken(d.name, kind, self.whole), d.name)
        self.scopes[-1][d.name] = ("obj", p)
        if d.init is None:
            return []
        if static:
            self.startup += self.initialize(p, d.init) if not self.zero(d.init) else []
            return []
        return self.initialize(p, d.init, True)

    startup = []

    def zero(self, n):
        if isinstance(n, A.InitList):
            return all(self.zero(x) for x in n.exprs)
        return isinstance(n, A.Constant) and n.type != "string" and self.constant(n) == 0

    def make(self, name, t, static, volatile=False, taken=False, whole=False, plain=None):
        kind, fn = ("static", None) if static else ("local", self.fn.name)
        if t[0] in ("int", "ptr"):
            size = self.sizeof(t) if taken else 0
            VARS[name] = Var(name, self.T(t), kind, fn, volatile, size)
            return Place("mem", ("sym", name, 0), t) if taken else Place("var", name, t)
        if t[0] == "struct" and not whole:
            for field, ft, _ in self.structs[t[1]][0]:
                self.make(f"{name}.{field}", ft, static, volatile)
            return Place("parts", name, t)
        if t[0] == "array" and self.is_split(t[1]):
            for field, ft, _ in self.structs[t[1][1]][0]:
                if ft[0] not in ("int", "ptr"):         # one array per byte: there is no layout for these
                    raise Error(f"#pragma split {t[1][1]}: the member {field} is an array or a structure, only numbers and pointers can be split")
            self.arrays[t[1]] = (name, t[2])
            for field, ft, _ in self.structs[t[1][1]][0]:
                VARS[f"{name}.{field}"] = Var(f"{name}.{field}", U8, kind, fn, volatile, self.sizeof(ft) * t[2])
            return Place("split", name, t)
        VARS[name] = Var(name, U8, kind, fn, volatile, self.sizeof(t))
        p = Place("mem", ("sym", name, 0), t)
        if t[0] == "array" and t[1][0] in ("int", "ptr") and self.sizeof(t[1]) == 2 and not taken and plain and t[2] <= 256 and self.only_indexed(plain):
            p.stride = t[2]
        return p

    def only_indexed(self, name):
        """is an array of this name used only as name[i]?"""
        if name not in self.nodes:
            bad = []

            def visit(n, inside):
                if isinstance(n, A.ID) and n.name == name and not inside:
                    bad.append(n)
                for part, c in n.children():
                    visit(c, isinstance(n, A.ArrayRef) and part == "name" or isinstance(n, A.UnaryOp) and n.op == "sizeof")
            visit(self.ast, False)
            self.nodes[name] = not bad
        return self.nodes[name]

    def qualifiers(self, n):
        out = []
        while n is not None and not isinstance(n, (A.Struct, A.Enum, A.IdentifierType)):
            out += getattr(n, "quals", None) or []
            n = getattr(n, "type", None)
        return out

    def is_constant(self, n):
        """is what the array holds constant?"""
        while isinstance(n, A.ArrayDecl):
            n = n.type
        return "const" in (getattr(n, "quals", None) or [])

    def all_constant(self, n):
        try:
            self.image(None, n)
            return True
        except (Error, KeyError):
            return False

    def image(self, t, n):
        """the bytes of something constant"""
        if t is None:
            for x in n.exprs if isinstance(n, A.InitList) else []:
                self.image(None, x)
            if not isinstance(n, A.InitList) and not (isinstance(n, A.Constant)):
                e, _ = self.value(n)
                if e[0] not in ("num", "sym") or self.moves(e):
                    raise Error("not constant")
            return []
        if t[0] in ("array", "struct") and not isinstance(n, A.InitList) and not (isinstance(n, A.Constant) and n.type == "string"):
            if self.zero(n):                            # {0} for all of it
                return [0] * self.sizeof(t)
            raise Error(f"{n.coord}: the values of an array or a structure have to be in braces of their own")
        if t[0] == "array":
            if isinstance(n, A.Constant):
                b = self.string(n)[:t[2]]
                return b + [0] * (t[2] - len(b))
            out = []
            for x in n.exprs:
                if isinstance(x, A.NamedInitializer):
                    i = self.constant(x.name[0])
                    out += [0] * (i * self.sizeof(t[1]) - len(out))
                    if i * self.sizeof(t[1]) != len(out):
                        raise Error(f"{n.coord}: elements have to be in order")
                    x = x.expr
                out += self.image(t[1], x)
            return out + [0] * (self.sizeof(t) - len(out))
        if t[0] == "struct":
            fields = self.structs[t[1]][0]
            out = []
            for i, (_, ft, _) in enumerate(fields):
                out += self.image(ft, n.exprs[i]) if i < len(n.exprs) else [0] * self.sizeof(ft)
            return out
        e, et = self.value(n)
        e = self.convert(e, et, t)
        if self.moves(e):
            raise Error(f"{n.coord}: the address of a local variable is not constant")
        if e[0] == "sym":
            return [("lo", e[1], e[2]), ("hi", e[1], e[2])]
        if e[0] != "num":
            raise Error(f"{n.coord}: not constant")
        return [e[1] >> 8 * i & 255 for i in range(self.sizeof(t))]

    @staticmethod
    def moves(e):
        """The address of a local variable: it changes when the function is copied or put in
        place of a call, so it cannot be part of a constant table."""
        return e[0] == "sym" and e[1] in VARS and VARS[e[1]].kind != "static"

    def initialize(self, p, n, zeros=False):
        t = p.type
        if t[0] in ("array", "struct") and isinstance(n, A.Constant) and n.type != "string":
            if not self.zero(n):
                raise Error(f"{n.coord}: the values of an array or a structure have to be in braces of their own")
            n = A.InitList([])                          # {0} for all of it
        if t[0] == "array":
            if p.kind == "mem" and p.stride != 1 and isinstance(n, A.InitList):
                # low and high bytes are apart: there is no address to fill from, so one by one
                rest = [A.Constant("int", "0")] * (t[2] - len(n.exprs))
                return [s for i, x in enumerate(n.exprs + rest) for s in self.initialize(self.element(p, num(i)), x)]
            if isinstance(n, A.InitList) and self.zero(n):
                return [("expr", ("fill", self.address(p), num(0), num(self.sizeof(t))))]
            if p.stride == 1 and self.all_constant(n):
                name = self.unique("init")
                DATA[name] = self.image(t, n)
                return [("expr", ("copy", self.address(p), ("sym", name, 0), num(self.sizeof(t))))]
            out = []
            if len(n.exprs) < t[2]:
                out.append(("expr", ("fill", self.address(p), num(0), num(self.sizeof(t)))))
            for i, x in enumerate(n.exprs):
                if out and self.zero(x) and len(n.exprs) < t[2]:
                    continue
                q = self.element(p, num(i))
                out += self.initialize(q, x)
            return out
        if t[0] == "struct" and isinstance(n, A.InitList):
            out = []
            for i, (field, ft, _) in enumerate(self.structs[t[1]][0]):
                # a member without a value is zero, all of it
                x = n.exprs[i] if i < len(n.exprs) else A.InitList([]) if ft[0] in ("array", "struct") else A.Constant("int", "0")
                out += self.initialize(self.member(p, field), x)
            return out
        if t[0] == "struct":
            q = self.place(n)
            return [("expr", self.copy(p, q))]
        e, et = self.value(n)
        return [("expr", self.assign(p, self.convert(e, et, t)))]

    # ---------- functions ----------

    def function(self, d):
        f = self.fn = FUNCS[d.decl.name]
        self.scopes.append({})
        self.types.append({})
        self.labels = 0
        f.params, start = [], []
        for p, t in zip(self.parameters(d.decl.type), f.type[2]):
            name = self.unique(f"{f.name}.{p.name}")
            VARS[name] = Var(name, self.T(t), "param", f.name)
            if self.is_taken(p.name, "param"):          # its address is needed: a copy in memory
                q = self.make(name + "'", t, False, taken=True)
                start.append(("expr", self.assign(q, ("var", name))))
            else:
                q = Place("var", name, t)
            self.scopes[-1][p.name] = ("obj", q)
            f.params.append(name)
        body = self.compound(d.body)
        f.body = ("block", start + body[1])
        self.scopes.pop()
        self.types.pop()

    def compound(self, n):
        self.scopes.append({})
        self.types.append({})
        out = []
        for x in n.block_items or []:
            out += self.statement(x)
        self.scopes.pop()
        self.types.pop()
        return ("block", out)

    def one(self, n):
        if n is None:
            return ("block", [])
        s = self.statement(n)
        return s[0] if len(s) == 1 else ("block", s)

    def statement(self, n):
        t = type(n).__name__
        if t == "Compound":
            return [self.compound(n)]
        if t == "Decl":
            if n.name is None:
                self.type(n.type)
                return []
            if isinstance(n.type, A.FuncDecl):
                self.declare_function(n)
                return []
            return self.object(n, "local")
        if t == "DeclList":
            return [s for d in n.decls for s in self.object(d, "local")]
        if t == "Typedef":
            self.types[-1][n.name] = self.type(n.type)
            return []
        if t in ("EmptyStatement", "Pragma"):
            return []
        if t == "If":
            c = self.truth(n.cond)
            return self.lift(c, lambda c: ("if", c, self.one(n.iftrue), self.one(n.iffalse) if n.iffalse is not None else None))
        if t == "While":
            return [("loop", self.truth(n.cond), None, self.one(n.stmt), "top")]
        if t == "DoWhile":
            return [("loop", self.truth(n.cond), None, self.one(n.stmt), "bottom")]
        if t == "For":
            self.scopes.append({})
            init = self.statement(n.init) if n.init is not None else []
            c = self.truth(n.cond) if n.cond is not None else num(1)
            step = self.effect(n.next) if n.next is not None else None
            body = self.one(n.stmt)
            self.scopes.pop()
            return [("block", init + [("loop", c, step, body, "once" if self.first(init, c) else "top")])]
        if t == "Break":
            return [("break",)]
        if t == "Continue":
            return [("continue",)]
        if t == "Return":
            if n.expr is None:
                return [("return", None)]
            if self.fn.ret is None:
                return [("expr", self.effect(n.expr)), ("return", None)]
            e, et = self.value(n.expr)
            return [("return", self.convert(e, et, self.fn.type[1]))]
        if t == "Switch":
            e, _ = self.promoted(n.cond)
            return [("switch", e, self.cases(n.stmt))]
        if t == "Label":
            return [("label", f"{self.fn.name}.{n.name}")] + self.statement(n.stmt)
        if t == "Goto":
            return [("goto", f"{self.fn.name}.{n.name}")]
        if t == "FuncCall" and isinstance(n.name, A.ID) and n.name.name in ("__asm__", "asm"):
            text = "".join(chr(c) for c in self.string(n.args.exprs[0])[:-1])
            return [("asm", self.assembler(text))]
        e = self.effect(n)
        return [("expr", e)] if not pure(e) or e[0] == "mem" else []

    def lift(self, c, f):
        """effects of a condition that is known: before the statement"""
        if c[0] == "seq" and c[2][0] == "num":
            return [("expr", x) for x in c[1]] + [f(c[2])]
        return [f(c)]

    @staticmethod
    def first(init, c):
        """is the condition of this loop surely true at the first test?"""
        if init and init[-1][0] == "expr" and init[-1][1][0] == "asg" and c[0] == "cmp":
            _, var, v = init[-1][1]
            if c[2] == var and v[0] == c[3][0] == "num":
                return compare(c[1], v, c[3])[1] == 1
        return False

    def cases(self, n):
        out = []
        self.scopes.append({})
        for x in n.block_items if isinstance(n, A.Compound) else [n]:
            while isinstance(x, (A.Case, A.Default)):
                out.append(("case", self.constant(x.expr)) if isinstance(x, A.Case) else ("default",))
                rest = x.stmts or []
                if len(rest) == 1 and isinstance(rest[0], (A.Case, A.Default)):
                    x = rest[0]
                    continue
                for y in rest:
                    out += self.statement(y)
                break
            else:
                out += self.statement(x)
        self.scopes.pop()
        return out

    def assembler(self, text):
        """instructions; {name} is a C variable"""
        out = []

        def name(m):
            first, *fields = m[1].split(".")
            p = self.lookup(self.scopes, first)
            for f in fields:
                p = ("obj", self.member(p[1], f))
            if not p:
                raise Error(f"asm: unknown name {m[1]}")
            if p[0] == "enum":
                return str(p[1])
            if p[0] == "func":
                return m[1]
            return "@" + (p[1].at if p[1].kind == "var" else p[1].at[1])
        for line in re.split(r"[;\n]", text):
            line = re.sub(r"\{([\w.]+)\}", name, line).strip()
            if not line:
                continue
            m = re.match(r"(\w+):\s*(.*)", line)
            if m:
                out.append(("label", ".asm." + m[1]))
                line = m[2]
            if line:
                out.append(line)
        return out

    # ---------- expressions: (tree, type) ----------

    def string(self, n):
        import ast
        text = n.value
        return [b for b in ast.literal_eval("b" + text)] + [0] if text[0] == '"' else [ord(ast.literal_eval(text))]

    def place(self, n):
        t = type(n)
        if t is A.ID:
            o = self.lookup(self.scopes, n.name)
            if not o:
                raise Error(f"{n.coord}: {n.name} is not declared")
            if o[0] != "obj":
                raise Error(f"{n.coord}: {n.name} is not a variable")
            return o[1]
        if t is A.StructRef:
            if n.type == ".":
                return self.member(self.place(n.name), n.field.name)
            e, et = self.value(n.name)
            return self.member(self.target(e, et), n.field.name)
        if t is A.ArrayRef:
            i, it = self.promoted(n.subscript)
            if self.is_array(n.name):
                return self.element(self.place(n.name), i)
            e, et = self.value(n.name)
            if et[0] != "ptr":
                raise Error(f"{n.coord}: not an array")
            return self.target(self.move(e, et, i, "+"), et)
        if t is A.UnaryOp and n.op == "*":
            e, et = self.value(n.expr)
            if et[0] != "ptr":
                raise Error(f"{n.coord}: not a pointer")
            p = self.target(e, et)
            if isinstance(n.expr, A.Cast) and "volatile" in str(self.qualifiers(n.expr.to_type)):
                p.volatile = True
                if e[0] == "num":
                    VOLATILE.add(e[1])
            return p
        if t is A.Cast:
            return self.place(n.expr)
        if t is A.Constant and n.type == "string":
            e, et = self.value(n)
            return Place("mem", e, ("array", CHAR, len(self.string(n))))
        raise Error(f"{n.coord}: {t.__name__} has no place")

    def is_array(self, n):
        try:
            return self.place(n).type[0] == "array"
        except Error:
            return False

    def target(self, e, et):
        if self.is_split(et[1]):
            return Place("split", self.arrays[et[1]][0], et[1]).at_index(e, self.arrays[et[1]][1])
        return Place("mem", e, et[1])

    def member(self, p, field):
        for name, ft, at in self.structs[p.type[1]][0]:
            if name == field:
                break
        else:
            raise Error(f"no field {field} in {p.type[1]}")
        if p.kind == "parts":
            x = f"{p.at}.{field}"
            if ft[0] in ("int", "ptr"):
                return Place("var", x, ft)
            if ft[0] == "struct":
                return Place("parts", x, ft)
            if self.is_split(ft[1]):
                return Place("split", x, ft)
            return Place("mem", ("sym", x, 0), ft)
        if p.kind == "split":
            q = Place("mem", binary("+", ("sym", f"{p.at}.{field}", 0), p.index, U16), ft)
            q.stride = p.count
            return q
        return Place("mem", binary("+", p.at, num(at), U16), ft)

    def element(self, p, i):
        t = p.type
        if p.kind == "split":
            j = i
            while j[0] == "cast" and j[1][0] == 2:
                j = j[2]
            if j[0] == "bin" and j[1] == "-" and j[3][0] == "num" and 0 < j[3][1] < 16 and 0 <= range_of(j[2])[0] <= range_of(j[2])[1] <= 255:
                i = ("bin", "-", cast(U16, j[2]), j[3], U16)            # the constant goes to the address
            else:
                i = cast(U8, i)
            return Place("split", p.at, t[1]).at_index(i, t[2])
        if p.stride != 1:
            q = Place("mem", binary("+", p.at, cast(U8, i), U16), t[1])
            q.stride = p.stride
            return q
        return Place("mem", binary("+", p.at, binary("*", cast(U16, i), num(self.sizeof(t[1])), U16), U16), t[1])

    def read(self, p):
        t = p.type
        if t[0] == "array":
            return self.address(p), ("ptr", t[1])
        if t[0] == "func":
            return p.at, ("ptr", t)
        if t[0] == "struct":
            raise Error(f"a structure ({t[1]}) as a value")
        if p.kind == "var":
            return ("var", p.at), t
        return ("mem", p.at, self.T(t), p.stride), t

    def address(self, p):
        if p.kind == "split":
            return cast(U8, p.index) if hasattr(p, "index") else num(0)
        if p.kind != "mem" or p.stride != 1:
            raise Error(f"the address of {p.at} is not available")
        return p.at

    def assign(self, p, e):
        if p.kind == "var":
            return ("asg", ("var", p.at), e)
        return ("asg", ("mem", p.at, self.T(p.type), p.stride), e)

    def copy(self, p, q):
        """a structure to another one, or an array in it: all its bytes"""
        if p.kind == "mem" and q.kind == "mem" and p.stride == q.stride == 1:
            return ("copy", p.at, q.at, num(self.sizeof(p.type)))
        if p.type[0] != "struct":
            raise Error(f"the array {p.at} has no bytes in a row and cannot be copied as a whole")
        first = []
        p, q = self.once(p, None, first), self.once(q, p, first)
        return ("seq", first + self.members(p, q), num(0))

    def members(self, p, q):
        out = []
        for field, ft, _ in self.structs[p.type[1]][0]:
            a, b = self.member(p, field), self.member(q, field)
            if ft[0] == "struct" and not (a.kind == b.kind == "mem"):
                out += self.members(a, b)
            elif ft[0] in ("struct", "array"):          # an array as a value would be its address
                out.append(self.copy(a, b))
            else:
                out.append(self.assign(a, self.read(b)[0]))
        return out

    def once(self, p, to, first):
        """A copy member by member names the address of the structure for each member. C works it
        out once: so it goes to a variable before, if it has effects or reads something that the
        copy changes. to: where the copy goes if p is its source."""
        e = p.at if p.kind == "mem" else getattr(p, "index", None) if p.kind == "split" else None
        if e is None:
            return p
        inside = lambda t: t[0] in ("var", "sym") and to.kind != "mem" and (t[1] + ".").startswith(to.at + ".")
        if pure(e) and not any(t[0] == "mem" or to is not None and inside(t) for t in ir.subtrees(e)):
            return p
        if p.kind == "split":
            raise Error(f"#pragma split {p.type[1]}: a copy with an index that has effects or reads memory is not supported, put the index into a variable first")
        if self.fn is None:
            raise Error(f"a copy of a structure ({p.type[1]}) outside of a function needs a constant address")
        name = self.unique(f"{self.fn.name}.at")
        VARS[name] = Var(name, U16, "local", self.fn.name)
        first.append(("asg", ("var", name), e))
        return Place("mem", ("var", name), p.type, p.volatile)

    def convert(self, e, a, b):
        if b == VOID:
            return e
        if b == BOOL:
            return e if a == BOOL else truth(e)
        return cast(self.T(b), e)

    def promoted(self, n):
        e, t = self.value(n)
        return self.promote(e, t)

    def promote(self, e, t):
        return (e, INT) if t[0] == "int" and t[1] == 1 else (e, t)

    def truth(self, n):
        t = type(n)
        if t is A.UnaryOp and n.op == "!":
            return negate(self.truth(n.expr))
        if t is A.BinaryOp and n.op in ("&&", "||"):
            a = self.truth(n.left)
            if a[0] == "num" and bool(a[1]) == (n.op == "||"):
                return a
            return both("land" if n.op == "&&" else "lor", a, self.truth(n.right))
        return truth(self.value(n)[0])

    def move(self, p, pt, i, op):
        if self.is_split(pt[1]):
            return binary(op, p, cast(U8, i), U8)
        return binary(op, p, binary("*", cast(U16, i), num(self.sizeof(pt[1])), U16), U16)

    def value(self, n):
        t = type(n).__name__
        if t == "Constant":
            if n.type == "string":
                b = tuple(self.string(n))
                if b not in self.strings:
                    self.strings[b] = self.unique("s_" + re.sub(r"\W+", "_", "".join(map(chr, b[:-1])))[:24])
                    DATA[self.strings[b]] = list(b)
                return ("sym", self.strings[b], 0), ("ptr", CHAR)
            if n.type == "char":
                return num(self.string(n)[0]), INT
            if "float" in n.type or "double" in n.type:
                raise Error(f"{n.coord}: no floating point numbers")
            text = n.value.lower()
            digits = text.rstrip("ul")
            v = int(digits, 0) if not re.fullmatch(r"0[0-7]+", digits) else int(digits, 8)
            u, l = "u" in text[len(digits):], "l" in text[len(digits):]
            if l or v > 65535:
                return num(v), ("int", 4, int(not u and v < 1 << 31))
            return num(v), UINT if u or v > 32767 else INT
        if t == "ID":
            o = self.lookup(self.scopes, n.name)
            if not o:
                raise Error(f"{n.coord}: {n.name} is not declared")
            if o[0] == "enum":
                return num(o[1]), INT
            if o[0] == "func":
                FUNCS[n.name].address_taken = True
                return ("sym", n.name, 0), ("ptr", o[2])
            return self.read(o[1])
        if t in ("StructRef", "ArrayRef"):
            return self.read(self.place(n))
        if t == "Cast":
            e, et = self.value(n.expr)
            to = self.type(n.to_type)
            return self.convert(e, et, to), to
        if t == "UnaryOp":
            return self.unary(n)
        if t == "BinaryOp":
            if n.op in ("&&", "||"):
                return self.truth(n), INT
            a, at = self.promoted(n.left)
            b, bt = self.promoted(n.right)
            return self.arithmetic(n.op, a, at, b, bt, n)
        if t == "TernaryOp":
            c = self.truth(n.cond)
            if c[0] == "num":
                return self.value(n.iftrue if c[1] else n.iffalse)
            a, at = self.promoted(n.iftrue)
            b, bt = self.promoted(n.iffalse)
            if VOID in (at, bt):
                return ("cond", c, sequence([a], num(0)), sequence([b], num(0)), S16), VOID
            if at[0] == bt[0] == "int":
                to = self.common(at, bt)
                a, b = self.convert(a, at, to), self.convert(b, bt, to)
            else:
                to = at if at[0] == "ptr" else bt
            return choose(c, a, b, self.T(to)), to
        if t == "Assignment":
            return self.assignment(n)
        if t == "ExprList":
            x = [self.effect(y) for y in n.exprs[:-1]]
            e, et = self.value(n.exprs[-1])
            return sequence(x, e), et
        if t == "FuncCall":
            return self.call(n)
        if t == "CompoundLiteral":
            raise Error(f"{n.coord}: literals of structures are not supported")
        raise Error(f"{n.coord}: {t} is not supported")

    @staticmethod
    def common(a, b):
        if a[1] == b[1]:
            return ("int", a[1], a[2] & b[2])
        return a if a[1] > b[1] else b

    def arithmetic(self, op, a, at, b, bt, n):
        rel = op in ir.OPPOSITE
        if "ptr" in (at[0], bt[0]):
            if rel:
                return compare(op, cast(U16, a), cast(U16, b)), INT
            if at[0] == bt[0]:
                d = binary("-", a, b, S16)
                return binary("/", d, num(self.sizeof(at[1])), S16) if self.sizeof(at[1]) > 1 else d, INT
            if at[0] == "ptr":
                return self.move(a, at, b, op), at
            return self.move(b, bt, a, op), bt
        if op in ("<<", ">>"):
            return binary(op, a, b, self.T(at)), at
        to = self.common(at, bt)
        a, b = self.convert(a, at, to), self.convert(b, bt, to)
        if rel:
            return compare(op, a, b), INT
        if op == "-" and a == num(0) and b[0] == "num":
            return num(ir.wrap(-b[1], self.T(to))), to
        return binary(op, a, b, self.T(to)), to

    def unary(self, n):
        op = n.op
        if op == "sizeof":
            if isinstance(n.expr, A.Typename):
                return num(self.sizeof(self.type(n.expr))), UINT
            if isinstance(n.expr, A.Constant) and n.expr.type == "string":
                return num(len(self.string(n.expr))), UINT
            try:
                return num(self.sizeof(self.place(n.expr).type)), UINT
            except Error:
                return num(self.sizeof(self.value(n.expr)[1])), UINT
        if op == "&":
            if isinstance(n.expr, A.ID) and self.lookup(self.scopes, n.expr.name)[0] == "func":
                return self.value(n.expr)
            p = self.place(n.expr)
            if p.volatile and p.at[0] == "num":
                VOLATILE.discard(None)
            return self.address(p), ("ptr", p.type)
        if op == "*":
            return self.read(self.place(n))
        if op in ("++", "--", "p++", "p--"):
            p = self.place(n.expr)
            lv, t = self.read(p)
            if t == BOOL:
                raise Error(f"{n.coord}: ++ and -- of a _Bool are not supported")
            step = self.sizeof(t[1]) if t[0] == "ptr" and not self.is_split(t[1]) else 1
            return ("incdec", lv, step if "+" in op else -step, op[0] == "p"), t
        if op == "!":
            return negate(self.truth(n.expr)), INT
        e, t = self.promoted(n.expr)
        if op == "+":
            return e, t
        if op == "-":
            return binary("-", num(0), e, self.T(t)), t
        if op == "~":
            return (num(ir.wrap(~e[1], self.T(t))) if e[0] == "num" else ("inv", e, self.T(t))), t
        raise Error(f"{n.coord}: operator {op}")

    def assignment(self, n):
        p = self.place(n.lvalue)
        if p.type[0] == "struct":
            return self.copy(p, self.place(n.rvalue)), VOID
        lv, t = self.read(p)
        if n.op == "=":
            e, et = self.value(n.rvalue)
            return self.assign(p, self.convert(e, et, t)), t
        op = n.op[:-1]
        e, et = self.promoted(n.rvalue)
        if t[0] == "ptr":
            if self.is_split(t[1]):
                return ("opasg", op, lv, cast(U8, e), U8), t
            return ("opasg", op, lv, binary("*", cast(U16, e), num(self.sizeof(t[1])), U16), U16), t
        _, wide = self.promote(lv, t)
        if op not in ("<<", ">>"):
            wide = self.common(wide, et)
            e = self.convert(e, et, wide)
        T = self.T(wide)
        if t == BOOL:                                   # the result is compared with 0, so the place is named twice
            if p.kind != "var" and not pure(p.at):
                raise Error(f"{n.coord}: {n.op} of a _Bool at an address that has effects is not supported")
            return self.assign(p, truth(binary(op, lv, e, T))), t
        if e[0] == "num" and op in "+-" and e[1] in (1, -1):
            return ("incdec", lv, e[1] if op == "+" else -e[1], False), t
        return ("opasg", op, lv, e, T), t

    def effect(self, n):
        """an expression whose value nobody needs"""
        e, _ = self.value(n)
        return self.only_effect(e)

    def only_effect(self, e):
        if e[0] == "seq" and pure(e[2]):
            return e[1][0] if len(e[1]) == 1 else ("seq", e[1], num(0))
        if e[0] == "incdec":
            return ("incdec", e[1], e[2], False)
        if e[0] == "cast":
            return self.only_effect(e[2])
        return e

    def call(self, n):
        args = n.args.exprs if n.args else []
        name = n.name.name if isinstance(n.name, A.ID) else None
        o = self.lookup(self.scopes, name) if name else None
        if name in ("memset", "memcpy") and (not o or FUNCS[name].body is None):
            to, tt = self.value(args[0])
            x, _ = self.value(args[1])
            k = cast(U16, self.value(args[2])[0])
            if tt[0] == "ptr" and self.is_split(tt[1]) and name == "memset":
                return self.clear_split(tt[1], to, x), tt
            return (("fill", to, cast(U8, x), k) if name == "memset" else ("copy", to, x, k)), VOID
        if o and o[0] == "func":
            f = FUNCS[name]
            if len(args) != len(f.type[2]):
                raise Error(f"{n.coord}: {name} needs {len(f.type[2])} parameters")
            return ("call", name, [self.convert(*self.value(x), t) for x, t in zip(args, f.type[2])]), f.type[1]
        if not o and name:
            raise Error(f"{n.coord}: {name} is not declared")
        e, t = self.value(n.name)
        while t[0] == "ptr":
            t = t[1]
        if t[0] != "func":
            raise Error(f"{n.coord}: not a function")
        ret = None if t[1] == VOID else self.T(t[1])
        return ("icall", e, [self.convert(*self.value(x), u) for x, u in zip(args, t[2])], ret, tuple(self.T(u) for u in t[2])), t[1]

    def clear_split(self, t, index, v):
        name, count = self.arrays[t]
        p = Place("split", name, t).at_index(index, count)
        out = []
        for field, ft, _ in self.structs[t[1]][0]:
            out.append(self.assign(self.member(p, field), num(0)))
        return ("seq", out, num(0))


def at_index(self, e, count):
    self.index, self.count = e, count
    return self


Place.at_index = at_index
