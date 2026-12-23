"""backend.py - code generation, small optimizations and placing for cc6502.py"""
import re, sys
from cc6502 import *
import cc6502 as F

# an instruction: (mnemonic, mode, base, offset); a label: ("label", name)
# modes: imp acc imm lo hi mem x y ind(irect jump) iny lab
INV = {"beq": "bne", "bne": "beq", "bcc": "bcs", "bcs": "bcc", "bmi": "bpl", "bpl": "bmi", "bvc": "bvs", "bvs": "bvc"}
PRIVATE = {"A_", "X_", "Y_", "P_"}
VARS = {}                               # name -> (type, function key)

def simple(e): return e[0] in ("num", "var", "vb") or e[0] == "mem" and e[1][0] in ("num", "sym")

class Gen:
    def __init__(self, key, leaf=False):
        self.key, self.name = key, label(key)
        self.conv = Conv(key)
        self.code, self.nl, self.tmps, self.calls = [], 0, [], []
        self.loops = []
        self.regs = self.assign_regs(self.conv.params)
        self.need16 = set()
        self.o("label", self.name)
        for v, r in zip(self.conv.params, self.regs):
            self.var(v)
            if r == "ax": self.op("sta", v); self.i("stx", "mem", v[1], 1)
            elif r: self.op("st" + r, v)
        if any(True for _ in self.find(self.conv.body, "restart")): self.o("label", self.name + ".again")
        self.stmt(self.conv.body)
        if self.conv.status and not ends(self.conv.body): self.i("rts")

    def find(self, t, k):
        if isinstance(t, tuple):
            if t and t[0] == k: yield t
            for x in t: yield from self.find(x, k)
        elif isinstance(t, list):
            for x in t: yield from self.find(x, k)

    @staticmethod
    def assign_regs(params):
        free, out = ["a", "x", "y"], []
        for v in reversed(params):
            if v[2] == "u16":
                if free == ["a", "x", "y"]: out.append("ax"); free = ["y"]
                else: out.append(None)
            else: out.append(free.pop(0) if free else None)
        return out[::-1]

    # emit
    def o(self, *x): self.code.append(x)
    def i(self, mn, mode="imp", base=None, off=0): self.code.append((mn, mode, base, off))
    def lab(self): self.nl += 1; return f"{self.name}.L{self.nl}"
    def L(self, l): self.o("label", l)
    def b(self, mn, l): self.i(mn, "lab", l)
    def op(self, mn, e): self.i(mn, *self.operand(e))
    def var(self, v):
        if v[1] not in PRIVATE and not v[1].startswith("k."):
            VARS[v[1]] = (v[2], self.key)
        return v
    def tmp(self, t="u8"):
        for n in range(20):
            name = f"{self.name}.t{n}{'p' if t == 'u16' else ''}"
            if name not in self.tmps:
                self.tmps.append(name); return self.var(("var", name, t))
    def free(self, v): self.tmps.remove(v[1])

    def operand(self, e):
        """simple e as (mode, base, offset)"""
        k = e[0]
        if k == "num": return "imm", e[1] & 255, 0
        if k == "var": self.var(e); return "mem", e[1], 0
        if k == "vb": self.var(e[1]); return "mem", e[1][1], e[2]
        if k == "mem" and e[1][0] == "num": return "mem", e[1][1], 0
        if k == "mem" and e[1][0] == "sym": return "mem", e[1][1], e[1][2]
        raise ValueError(e)

    # addresses
    def split(self, a):
        """constant, 16-bit pointer, 8-bit index"""
        terms, c, sym, ptr, idx = [], 0, None, [], []
        def walk(x):
            nonlocal c, sym
            if x[0] == "bin" and x[1] == "+": walk(x[2]); walk(x[3])
            elif x[0] == "bin" and x[1] == "-" and x[3][0] == "num": walk(x[2]); c -= x[3][1]
            elif x[0] == "num": c += x[1]
            elif x[0] == "sym": sym = x[1]; c += x[2]
            elif wide(x) and rng(x)[1] > 510: ptr.append(x)
            else: idx.append(x)
        walk(a)
        i = None
        for x in idx: i = x if i is None else ("bin", "+", i, x)
        if ptr and i is not None and c < 0: i, c = ("bin", "-", i, num(-c)), 0
        return c, sym, ptr, i

    def prep(self, e, keep=False):
        """code for the index; returns an operand, or None if A would be needed"""
        if simple(e): return self.operand(e)
        assert e[0] == "mem", e
        c, sym, ptr, i = self.split(e[1])
        if not ptr:
            if not self.index("x", i, keep): return None
            return "x", sym or c, c if sym else 0
        if len(ptr) == 1 and not sym and ptr[0][0] in ("var", "mem16") and (ptr[0][0] == "var" or ptr[0][1][0] == "num" and ptr[0][1][1] < 256) and 0 <= c < 256:
            p = ptr[0]
            if c: i = num(c) if i is None else ("bin", "+", i, num(c))
            if not self.index("y", i or num(0), keep): return None
            if p[0] == "var": self.var(p); return "iny", p[1], 0
            return "iny", p[1][1], 0
        if keep: return None
        t = self.tmp("u16")
        self.gen16(e[1], t)
        self.i("ldy", "imm", 0)
        self.free(t)
        return "iny", t[1], 0

    def index(self, r, e, keep):
        if simple(e): self.op("ld" + r, e); return True
        if e[0] == "post" and simple(e[1]): self.op("ld" + r, e[1]); self.op("inc" if e[2] > 0 else "dec", e[1]); return True
        if e[0] == "pre" and simple(e[1]): self.op("inc" if e[2] > 0 else "dec", e[1]); self.op("ld" + r, e[1]); return True
        if e[0] == "bin" and e[1] in "+-" and e[3][0] == "num" and abs(e[3][1]) <= 2 and simple(e[2]):
            self.op("ld" + r, e[2])
            for _ in range(e[3][1]): self.i(("in" if e[1] == "+" else "de") + r)
            return True
        if keep: return False
        if e[0] == "mem" and r == "y":
            c, sym, ptr, i = self.split(e[1])
            if not ptr and simple(i): self.i("ldy", *self.prep(e)); return True
        self.a(e)
        self.i("ta" + r)
        return True

    def easy(self, e):
        """can be an operand while A is in use"""
        if simple(e): return True
        if e[0] != "mem": return False
        n = len(self.code)
        c, sym, ptr, i = self.split(e[1])
        if len(ptr) > 1 or ptr and not (ptr[0][0] == "var" or ptr[0][0] == "mem16" and ptr[0][1][0] == "num" and ptr[0][1][1] < 256): return False
        if ptr and not 0 <= c < 256: return False
        if i is None: return True
        if ptr and c: i = ("bin", "+", i, num(c))
        return simple(i) or i[0] in ("post", "pre") and simple(i[1]) or i[0] == "bin" and i[1] in "+-" and i[3][0] == "num" and abs(i[3][1]) <= 2 and simple(i[2])

    def byte(self, e, n):
        """byte n of a 16-bit expression as an 8-bit one, or None"""
        k = e[0]
        if k == "num": return num(e[1] >> 8 * n & 255)
        if k == "var" and e[2] == "u16": return ("vb", e, n)
        if k == "sym": return ("symb", e, n)
        if k == "mem16": return ("mem", fold(("bin", "+", e[1], num(n))))
        lo, hi = rng(e)
        if lo >= 0 and hi <= 255: return num(0) if n else e
        if k == "bin":
            op, a, b = e[1:]
            if op in "|&^":
                x, y = self.byte(a, n), self.byte(b, n)
                if x is None or y is None: return None
                if op == "&" and num(0) in (x, y): return num(0)
                if op == "&" and num(255) in (x, y): return y if x == num(255) else x
                return fold(("bin", op, x, y))
            if op == "<<" and b == num(8): return num(0) if n == 0 else self.byte(a, 0)
            if op == ">>" and b == num(8): return num(0) if n else self.byte(a, 1)
        return None

    # 8-bit values
    def a(self, e):
        k = e[0]
        if simple(e): self.op("lda", e); return
        if k == "symb": self.i("lda", "hi" if e[2] else "lo", e[1][1], e[1][2]); return
        if k == "mem": self.i("lda", *self.prep(e)); return
        if k == "mem16": self.a(("mem", e[1])); return
        if k == "asg": self.assign(e, True); return
        if k == "opasg": self.a(("asg", e[2], fold(("bin", e[1], e[2], e[3])))); return
        if k == "pre": self.op("inc" if e[2] > 0 else "dec", e[1]); self.op("lda", e[1]); return
        if k == "post": self.op("lda", e[1]); self.op("inc" if e[2] > 0 else "dec", e[1]); return
        if k == "seq":
            for x in e[1]: self.effect(x)
            self.a(e[2]); return
        if k == "call": self.call(e); return
        if k == "inv": self.a(e[1]); self.i("eor", "imm", 255); return
        if k == "cond":
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(e[1], t, f, t)
            self.L(t); self.a(e[2]); self.b("jmp", end); self.L(f); self.a(e[3]); self.L(end); return
        if k in ("not", "land", "lor") or k == "bin" and e[1] in "== != < > <= >=".split():
            return self.a(("cond", e, num(1), num(0)))
        if k == "bin":
            op, x, y = e[1:]
            if op == ">>" and y == num(8) and wide(x):
                b = self.byte(x, 1)
                if b is not None: return self.a(b)
                self.ax(x); self.i("txa"); return
            if op in ("<<", ">>") and y[0] == "num":
                self.a(x)
                for _ in range(y[1]): self.i("asl" if op == "<<" else "lsr", "acc")
                return
            if op == "<<" and x == num(1):
                l = self.lab()
                self.op("ldx", y); self.i("lda", "imm", 0); self.i("sec"); self.L(l); self.i("rol", "acc"); self.i("dex"); self.b("bpl", l); return
            if op == "*" and y[0] == "num":
                self.a(x); n = y[1]
                if n & (n - 1): raise ValueError(e)
                while n > 1: self.i("asl", "acc"); n //= 2
                return
            if op == "*" and x[0] == "num": return self.a(("bin", "*", y, x))
            if op == "%":
                l, end = self.lab(), self.lab()
                self.a(x); self.L(l); self.i("cmp", "imm", y[1]); self.b("bcc", end); self.i("sbc", "imm", y[1]); self.b("bcs", l); self.L(end); return
            mn = {"+": "adc", "-": "sbc", "&": "and", "|": "ora", "^": "eor"}[op]
            if op == "&" and y == num(255): return self.a(x)
            if not self.easy(y) and op != "-" and self.easy(x): x, y = y, x
            if self.easy(y):
                self.a(x)
                o = self.prep(y, True)
                if op in "+-": self.i("clc" if op == "+" else "sec")
                self.i(mn, *o); return
            self.a(y); t = self.tmp(); self.op("sta", t)
            self.a(x)
            if op in "+-": self.i("clc" if op == "+" else "sec")
            self.op(mn, t); self.free(t); return
        raise ValueError(e)

    # 16-bit values
    def ax(self, e):
        lo, hi = self.byte(e, 0), self.byte(e, 1)
        if lo is not None and hi is not None:
            if hi[0] == "symb": self.a(lo); self.i("ldx", "hi", hi[1][1], hi[1][2]); return
            if simple(hi): self.a(lo); self.op("ldx", hi); return
            if simple(lo): self.a(hi); self.i("tax"); self.a(lo); return
        if e[0] == "call": self.call(e); return
        if e[0] == "bin" and e[1] == "*" and num(40) in e: self.a(e[2] if e[3] == num(40) else e[3]); self.i("jsr", "lab", "TIMES40"); return
        if e[0] == "bin" and e[1] == "+" and e[2][0] == "bin" and e[2][1:4:2] == ("<<", num(8)) and simple(e[2][2]):
            self.ax(e[3]); t = self.tmp(); self.op("sta", t); self.i("txa"); self.i("clc"); self.op("adc", e[2][2]); self.i("tax"); self.op("lda", t); self.free(t); return
        t = self.tmp("u16"); self.gen16(e, t); self.op("lda", ("vb", t, 0)); self.op("ldx", ("vb", t, 1)); self.free(t)

    def part(self, d, n): return ("vb", d, n) if d[0] == "var" else ("mem", fold(("bin", "+", d[1], num(n))))

    def gen16(self, e, d):
        if d[0] == "var": self.var(d)
        lo, hi = self.byte(e, 0), self.byte(e, 1)
        if lo is not None and hi is not None:
            self.a(lo); self.op("sta", self.part(d, 0)); self.a(hi); self.op("sta", self.part(d, 1)); return
        if e[0] == "cond":
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(e[1], t, f, t); self.L(t); self.gen16(e[2], d); self.b("jmp", end); self.L(f); self.gen16(e[3], d); self.L(end); return
        if e[0] == "bin" and e[1] in "+-":
            x, y = e[2], e[3]
            if self.byte(x, 0) is None or self.byte(x, 1) is None: self.gen16(x, d); x = d if d[0] == "var" else ("mem16", d[1])
            p, q = [self.byte(x, n) for n in (0, 1)], [self.byte(y, n) for n in (0, 1)]
            assert None not in q, e
            self.a(("bin", e[1], p[0], q[0])); self.op("sta", self.part(d, 0))
            self.a(p[1]); self.i("adc" if e[1] == "+" else "sbc", *self.prep(q[1], True)); self.op("sta", self.part(d, 1)); return
        self.ax(e); self.op("sta", self.part(d, 0)); self.op("stx", self.part(d, 1))

    # assignments
    def assign(self, e, value=False):
        lv, v = e[1], e[2]
        if lv[0] == "var" and lv[2] == "u16": self.gen16(v, lv); return
        if lv == ("var", "S_", "u8"): self.op("ldx", v); self.i("txs"); return
        if lv[0] == "mem" and not self.easy(lv):
            c, sym, ptr, i = self.split(lv[1])
            if ptr and not (len(ptr) == 1 and ptr[0][0] in ("var", "mem16")) or ptr and not 0 <= c < 256:
                t = self.tmp("u16"); self.gen16(lv[1], t); self.a(v); self.op("ldy", num(0)); self.i("sta", "iny", t[1]); self.free(t); return
            t = self.tmp(); self.a(i); self.op("sta", t)
            base = ("sym", sym, c) if sym else num(c)
            self.a(v); self.i("sta", *self.prep(("mem", fold(("bin", "+", ("bin", "+", ptr[0], t) if ptr else t, base))), True)); self.free(t); return
        self.a(v)
        if lv[0] == "var": self.var(lv)
        self.i("sta", *self.prep(lv, True))

    def effect(self, e):
        k = e[0]
        if k in ("num", "var"): return
        if k == "stmt": self.stmt(e[1]); return
        if k == "asg": self.assign(e); return
        if k == "opasg":
            if e[1] == ">>" and e[3] == num(1) and simple(e[2]): self.op("lsr", e[2]); return
            if e[1] == "<<" and e[3] == num(1) and simple(e[2]): self.op("asl", e[2]); return
            self.assign(("asg", e[2], fold(("bin", e[1], e[2], e[3])))); return
        if k in ("pre", "post"):
            lv, mn = e[1], "inc" if e[2] > 0 else "dec"
            if lv[0] == "var" and lv[2] == "u16":
                l = self.lab(); self.op("inc", ("vb", lv, 0)); self.b("bne", l); self.op("inc", ("vb", lv, 1)); self.L(l); return
            self.i(mn, *self.prep(lv)); return
        if k == "store16": self.gen16(e[2], ("mem", e[1])); return
        if k == "seq":
            for x in e[1]: self.effect(x)
            self.effect(e[2]); return
        if k == "call": self.call(e); return
        if k == "mem": self.i("lda", *self.prep(e)); return
        if k == "result": self.a(e[1]); self.i("jsr", "lab", "RESULT"); return
        if k == "delay": self.i("ldx", "imm", e[1][1] // 5); self.i("jsr", "lab", "DELAY"); return
        if k == "ctrl": self.i("jsr", "lab", "SLOW"); return
        if k == "push": return
        if k == "flag":
            f, on = e[1], e[2]
            n = {1: "C", 2: "Z", 4: "I", 8: "D", 128: "N"}[f]
            if n == "D": self.i("cld"); return
            if on[0] == "num": self.i("jsr", "lab", f"FLAG_{n}{int(bool(on[1]))}"); return
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(on, t, f, t); self.L(t); self.i("jsr", "lab", f"FLAG_{n}1"); self.b("jmp", end); self.L(f); self.i("jsr", "lab", f"FLAG_{n}0"); self.L(end); return
        if k == "TIMEOUT":
            n = e[2][1] // 22
            top, on, end = self.lab(), self.lab(), self.lab()
            t = self.tmp("u8")
            if n > 255:
                u = self.tmp("u8"); self.a(num(n >> 8)); self.op("sta", u)
            self.a(num(n & 255)); self.op("sta", t)
            self.L(top); self.cond(e[1], end, on, on); self.L(on)
            self.op("dec", t); self.b("bne", top)
            if n > 255: self.op("dec", u); self.b("bne", top); self.free(u)
            self.L(end); self.free(t); return
        if k == "memset":
            a, v, n = e[1], e[2], e[3][1]
            a = a[1]; l = self.lab(); self.a(v)
            if n <= 256: self.i("ldx", "imm", n & 255); self.L(l); self.i("sta", "x", a - 1); self.i("dex"); self.b("bne", l)
            else:
                assert n % 256 == 0
                self.i("ldx", "imm", 0); self.L(l)
                for p in range(n // 256): self.i("sta", "x", a + 256 * p)
                self.i("inx"); self.b("bne", l)
            return
        if k == "memcpy":
            n = e[3][1]
            if n == 2: self.gen16(("mem16", e[2]), ("mem", e[1])); return
            l = self.lab(); self.i("ldx", "imm", n); self.L(l)
            d = e[2]
            self.i("lda", "x", d[1] if d[0] == "sym" else d[1] - 1, d[2] - 1 if d[0] == "sym" else 0); self.i("sta", "x", e[1][1] - 1); self.i("dex"); self.b("bne", l); return
        if k == "memmove":
            l = self.lab(); self.i("ldx", "imm", 0); self.L(l)
            self.i("lda", "x", e[2][1]); self.i("sta", "x", e[1][1]); self.i("inx"); self.op("cpx", e[3]); self.b("bne", l); return
        raise ValueError(e)

    def call(self, e):
        _, key, args, rt = e
        self.calls.append(key)
        params = Conv(key).params
        regs = self.assign_regs(params)
        has = lambda x: any(True for _ in self.find(x, "call"))
        args, hold = list(args), []
        for i, r in enumerate(regs):
            if r is None:
                assert not any(has(x) for j, x in enumerate(args) if regs[j]), key
                VARS.setdefault(params[i][1], (params[i][2], key))
                if params[i][2] == "u16": self.gen16(args[i], params[i])
                else: self.a(args[i]); self.op("sta", params[i])
                VARS[params[i][1]] = (params[i][2], key)
        hard = [i for i, r in enumerate(regs) if r and (r == "ax" or not simple(args[i]))]
        for i in hard[:-1]:
            t = self.tmp(); hold.append(t); self.a(args[i]); self.op("sta", t); args[i] = t
        if hard:
            i = hard[-1]
            if regs[i] == "ax": self.ax(args[i])
            else:
                self.a(args[i])
                if regs[i] != "a": self.i("ta" + regs[i])
        for i, r in enumerate(regs):
            if r and (not hard or i != hard[-1]): self.op("ld" + r, args[i])
        for t in hold: self.free(t)
        self.i("jsr", "lab", label(key))

    # conditions
    def cond(self, e, T, F, nxt):
        def br(mn):                     # mn: branch if true
            if nxt == T: self.b(INV[mn], F)
            else:
                self.b(mn, T)
                if nxt != F: self.b("jmp", F)
        k = e[0]
        if k == "num":
            l = T if e[1] else F
            if l != nxt: self.b("jmp", l)
            return
        if k == "not": return self.cond(e[1], F, T, nxt)
        if k == "land": l = self.lab(); self.cond(e[1], l, F, l); self.L(l); return self.cond(e[2], T, F, nxt)
        if k == "lor": l = self.lab(); self.cond(e[1], T, l, l); self.L(l); return self.cond(e[2], T, F, nxt)
        if k == "cond":
            a, b = self.lab(), self.lab()
            self.cond(e[1], a, b, a); self.L(a); self.cond(e[2], T, F, b); self.L(b); return self.cond(e[3], T, F, nxt)
        if k == "seq":
            for x in e[1]: self.effect(x)
            return self.cond(e[2], T, F, nxt)
        if k == "bin" and e[1] in ("==", "!="):
            x, y = e[2], e[3]
            if x[0] == "num": x, y = y, x
            if wide(x) or wide(y):
                if y[0] == "num" or True:
                    end = F if e[1] == "==" else T
                    for n in (0, 1):
                        p, q = self.byte(x, n), self.byte(y, n)
                        if not simple(q): p, q = q, p
                        self.a(p)
                        if q != num(0): self.i("cmp", *self.prep(q, True))
                        if n == 0: self.b("bne", end)
                    return br("beq" if e[1] == "==" else "bne")
            if y == num(0):
                if x[0] == "pre" and simple(x[1]): self.effect(x)
                else: self.flags(x)
            else:
                if not self.easy(y) and self.easy(x): x, y = y, x
                self.compare(x, y)
            return br("beq" if e[1] == "==" else "bne")
        if k == "bin" and e[1] in ("<", ">", "<=", ">="):
            op, x, y = e[1:]
            if wide(x) or wide(y):
                if op in (">", "<="): x, y, op = y, x, {">": "<", "<=": ">="}[op]
                self.a(self.byte(x, 0)); self.i("cmp", *self.prep(self.byte(y, 0), True))
                self.a(self.byte(x, 1)); self.i("sbc", *self.prep(self.byte(y, 1), True))
                return br("bcc" if op == "<" else "bcs")
            if y == num(0):
                s = rng(x)[0] < 0
                if op == ">=": assert s; self.flags(x); return br("bpl")
                if op == "<": assert s; self.flags(x); return br("bmi")
                if op == ">": assert x[2] == "u8", x; self.flags(x); return br("bne")
            if op in (">", "<="):
                if y[0] == "num": y = num(y[1] + 1); op = {">": ">=", "<=": "<"}[op]
                else: x, y, op = y, x, {">": "<", "<=": ">="}[op]
            self.compare(x, y)
            return br("bcc" if op == "<" else "bcs")
        if k == "bin" and e[1] == "&":
            x, y = e[2], e[3]
            if y == num(1) and x[0] == "bin" and x[1] == ">>" and x[3][0] != "num":
                l = self.lab(); self.a(x[2]); self.op("ldx", x[3]); self.L(l); self.i("lsr", "acc"); self.i("dex"); self.b("bpl", l); return br("bcs")
            if y == num(0x80) and rng(x)[1] <= 255: self.flags(x); return br("bmi")
            if y == num(0x40) and simple(x) and x[0] != "num": self.op("bit", x); return br("bvs")
            if y == num(1) and rng(x)[1] <= 255: self.a(x); self.i("lsr", "acc"); return br("bcs")
        if k == "pre" and simple(e[1]): self.effect(e); return br("bne")
        self.flags(e)
        br("bne")

    def compare(self, x, y):
        if self.easy(y): self.a(x); self.i("cmp", *self.prep(y, True))
        else: self.a(y); t = self.tmp(); self.op("sta", t); self.a(x); self.op("cmp", t); self.free(t)

    def flags(self, e):
        """e in A, N and Z tell about it"""
        self.a(e)
        while e[0] == "seq": e = e[2]
        if e[0] in ("call", "cond", "post", "asg", "land", "lor", "not") or e[0] == "bin" and (e[1] in "% == != < > <= >=".split()) or \
           e[0] == "bin" and e[1] == ">>" and wide(e[2]): self.i("tax")

    # statements
    def stmt(self, s):
        k = s[0]
        if k == "block":
            for x in s[1]:
                self.stmt(x)
                if ends(x): return
        elif k == "expr": self.effect(s[1])
        elif k == "if":
            t, f = self.lab(), self.lab()
            self.cond(s[1], t, f, t); self.L(t); self.stmt(s[2])
            if s[3] is not None:
                end = self.lab()
                if not ends(s[2]): self.b("jmp", end)
                self.L(f); self.stmt(s[3]); self.L(end)
            else: self.L(f)
        elif k == "loop":
            _, c, step, body, bottom = s
            top, test, cont, end = self.lab(), self.lab(), self.lab(), self.lab()
            self.loops.append((cont, end))
            if not bottom and c != num(1): self.b("jmp", test) if body != ("block", []) and body != ("expr", num(0)) or step else self.L(test + "x")
            if (body == ("block", []) or body == ("expr", num(0))) and not step and not bottom:
                self.L(test); self.cond(c, test, end, end); self.L(end); self.loops.pop(); return
            self.L(top); self.stmt(body); self.L(cont)
            if step: self.effect(step)
            self.L(test); self.cond(c, top, end, end); self.L(end); self.loops.pop()
        elif k == "break": self.b("jmp", self.loops[-1][1])
        elif k == "cont": self.b("jmp", self.loops[-1][0])
        elif k == "restart": self.b("jmp", self.name + ".again")
        elif k == "never": raise ValueError("JUMP without a target in " + self.name)
        elif k == "ret":
            if s[1] is not None:
                if self.conv.fn in F.T16: self.ax(s[1])
                else: self.a(s[1])
            self.i("rts")
        elif k == "tail":
            self.call(s[1]) if s[1][0] == "call" else self.effect(s[1])
            self.i("rts")
        elif k == "jump": self.jump(s[1])
        elif k == "switch":
            end = self.lab()
            self.a(s[1]); ls = []
            for vals, body in s[2]:
                l = self.lab(); ls.append(l)
                for v in vals: self.i("cmp", "imm", v); self.b("beq", l)
            if s[3]:
                for x in s[3]: self.stmt(x)
            self.b("jmp", end)
            for (vals, body), l in zip(s[2], ls):
                self.L(l)
                for x in body: self.stmt(x)
                self.b("jmp", end)
            self.L(end)
        else: raise ValueError(s)

    def jump(self, x):
        entered = self.key in ENTERED
        if not entered:
            if x[0] == "num": self.i("jmp", "abs", x[1])
            elif x[0] == "mem16" and x[1][0] == "num": self.i("jmp", "ind", x[1][1])
            elif x[0] == "var": self.var(x); self.need16.add(x[1]); self.i("jmp", "ind", x[1])
            else: raise ValueError(x)
        else: self.ax(x); self.i("jmp", "lab", "JUMPOUT")

ENTERED = set()

RUNTIME = """
ENTER: sta A_; stx X_; sty Y_; php; pla; sta P_; pla; tax; pla; tay; lda #>LEAVE-1; pha; lda #<LEAVE-1; pha; tya; pha; txa; pha; rts
LEAVE: ldx X_; ldy Y_; lda P_; pha; lda A_; plp; rts
JUMPOUT: tay; pla; pla; txa; pha; tya; pha; ldx X_; ldy Y_; lda P_; pha; lda A_; rti
RESULT: sta A_; tax; php; pla; and #$82; sta T_; lda P_; and #$7D; ora T_; sta P_; rts
FLAG_C1: lda P_; ora #$01; sta P_; rts
FLAG_C0: lda P_; and #$FE; sta P_; rts
FLAG_Z1: lda P_; ora #$02; sta P_; rts
FLAG_Z0: lda P_; and #$FD; sta P_; rts
FLAG_I1: sei; lda P_; ora #$04; sta P_; rts
FLAG_I0: cli; lda P_; and #$FB; sta P_; rts
TIMES40: sta T_; asl a; asl a; adc T_; asl a; ldx #0; stx T_; asl a; rol T_; asl a; rol T_; ldx T_; rts
DELAY: dex; bne DELAY; rts
SLOW: ldy #0; ldx #0; SLOW1: dex; bne SLOW1; dey; bne SLOW1; rts
FAKEIRQ: pla; and #$EF; pha; jmp $FF48
ERRGATE: pla; tax; pla; txa; jmp E.KC_ERROR
"""
def runtime(text):
    out = {}
    for line in text.strip().splitlines():
        name, code = line.split(": ", 1)
        cur = [("label", name)]
        for ins in code.split("; "):
            m = re.match(r"(\w+): (.*)", ins)
            if m: cur.append(("label", m[1])); ins = m[2]
            mn, _, a = ins.partition(" ")
            if not a: cur.append((mn, "imp", None, 0))
            elif a == "a": cur.append((mn, "acc", None, 0))
            elif a.startswith("#>"): cur.append((mn, "hi", "LEAVE", -1))
            elif a.startswith("#<"): cur.append((mn, "lo", "LEAVE", -1))
            elif a.startswith("#"): cur.append((mn, "imm", int(a[1:].replace("$", ""), 16 if "$" in a else 10), 0))
            elif mn[0] == "b" and mn != "bit": cur.append((mn, "lab", a, 0))
            elif mn in ("jmp", "jsr"): cur.append((mn, "abs", int(a[1:], 16), 0) if a[0] == "$" else (mn, "lab", a, 0))
            else: cur.append((mn, "mem", a, 0))
        out[name] = cur
    return out
