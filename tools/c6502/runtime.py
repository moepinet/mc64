"""runtime.py - what the 6502 cannot do by itself: multiplication, division, calls through a
pointer. R and S hold the numbers, R the result, Q the rest of a division."""
import re

import ir
from ir import Var, VARS
from opt import A, X, INV

TEXT = """
MUL8: lda #0; ldx #8; 1: lsr R; bcc 2; clc; adc S; 2: ror a; ror R+1; dex; bne 1; ldx R+1; stx R; sta R+1; rts
MUL16: lda #0; sta Q; sta Q+1; ldx #16; 1: lsr R+1; ror R; bcc 2; clc; lda Q; adc S; sta Q; lda Q+1; adc S+1; sta Q+1; 2: asl S; rol S+1; dex; bne 1; lda Q; sta R; lda Q+1; sta R+1; rts
MUL32: lda #0; sta Q; sta Q+1; sta Q+2; sta Q+3; ldx #32; 1: lsr R+3; ror R+2; ror R+1; ror R; bcc 2; clc; lda Q; adc S; sta Q; lda Q+1; adc S+1; sta Q+1; lda Q+2; adc S+2; sta Q+2; lda Q+3; adc S+3; sta Q+3; 2: asl S; rol S+1; rol S+2; rol S+3; dex; bne 1; lda Q; sta R; lda Q+1; sta R+1; lda Q+2; sta R+2; lda Q+3; sta R+3; rts
DIV16: lda #0; sta Q; sta Q+1; ldx #16; 1: asl R; rol R+1; rol Q; rol Q+1; sec; lda Q; sbc S; tay; lda Q+1; sbc S+1; bcc 2; sty Q; sta Q+1; inc R; 2: dex; bne 1; rts
DIV32: lda #0; sta Q; sta Q+1; sta Q+2; sta Q+3; ldx #32; 1: asl R; rol R+1; rol R+2; rol R+3; rol Q; rol Q+1; rol Q+2; rol Q+3; lda Q; cmp S; lda Q+1; sbc S+1; lda Q+2; sbc S+2; lda Q+3; sbc S+3; bcc 2; lda Q; sbc S; sta Q; lda Q+1; sbc S+1; sta Q+1; lda Q+2; sbc S+2; sta Q+2; lda Q+3; sbc S+3; sta Q+3; inc R; 2: dex; bne 1; rts
SDIV16: lda R+1; pha; eor S+1; pha; bit R+1; bpl 1; ldx #R; jsr NEG16; 1: bit S+1; bpl 2; ldx #S; jsr NEG16; 2: jsr DIV16; pla; bpl 3; ldx #R; jsr NEG16; 3: pla; bpl 4; ldx #Q; jsr NEG16; 4: rts
SDIV32: lda R+3; pha; eor S+3; pha; bit R+3; bpl 1; ldx #R; jsr NEG32; 1: bit S+3; bpl 2; ldx #S; jsr NEG32; 2: jsr DIV32; pla; bpl 3; ldx #R; jsr NEG32; 3: pla; bpl 4; ldx #Q; jsr NEG32; 4: rts
CALLF: jmp (F)
"""
NEEDS = {"SDIV16": ["DIV16"], "SDIV32": ["DIV32"]}
RESULT = {"MUL8": ["R"], "MUL16": ["R"], "MUL32": ["R"], "DIV16": ["R", "Q"], "DIV32": ["R", "Q"], "SDIV16": ["R", "Q"],
          "SDIV32": ["R", "Q"], "CALLF": ["R"]}


def negate(name, n, tag):
    """the number in a cell, in place of the calls of NEG"""
    out = [("sec", "imp", None, 0)]
    for i in range(n):
        out += [("lda", "imm", 0, 0), ("sbc", "mem", name, i), ("sta", "mem", name, i)]
    return out


def routines(wanted):
    """name -> instructions, for the names in wanted: (routine, context)"""
    text = dict(line.split(": ", 1) for line in TEXT.strip().splitlines())
    out, todo = {}, list(wanted)
    while todo:
        name, context = todo.pop()
        full = name + context
        if full in out:
            continue
        todo += [(n, context) for n in NEEDS.get(name, [])]
        code = [("label", full)]

        def cell(a):
            m = re.fullmatch(r"([RSQF])(?:\+(\d))?", a)
            n = m[1] + context
            if n not in VARS:
                VARS[n] = Var(n, (4, 0), "cell")
                VARS[n].interrupt = bool(context)
            return n, int(m[2] or 0)
        parts = text[name].split("; ")
        k = 0
        while k < len(parts):
            x = parts[k]
            m = re.match(r"(\d): (.*)", x)
            if m:
                code.append(("label", f"{full}.{m[1]}"))
                x = m[2]
            mn, _, a = x.partition(" ")
            if mn == "ldx" and a[1:] in "RSQ" and a[0] == "#":
                code += negate(cell(a[1:])[0], int(parts[k + 1][-2:]) // 8, full)
                k += 2
                continue
            if not a:
                code.append((mn, "imp", None, 0))
            elif a == "a":
                code.append((mn, "acc", None, 0))
            elif a[0] == "#":
                code.append((mn, "imm", int(a[1:]), 0))
            elif a[0] == "(":
                code.append((mn, "ind", *cell(a[1:-1])))
            elif a.isdigit():
                code.append((mn, "lab", f"{full}.{a}", 0))
            elif mn == "jsr":
                code.append((mn, "lab", a + context, 0))
            else:
                code.append((mn, "mem", *cell(a)))
            k += 1
        out[full] = code
    return out
