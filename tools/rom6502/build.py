#!/usr/bin/env python3
"""build.py - our KERNAL (core/kernal.c) as a ROM of 6502 code

Takes the functions of core/kernal.c as they are, with some names replaced, and
port.c for the rest. Writes build/rom6502/kernal.rom, kernal6502.c and kernal6502.asm."""
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(HERE + "/../..")
sys.path[:0] = [REPO + "/tools/c6502", REPO + "/tools"]
import build
import mkroms

OUT = REPO + "/build/rom6502"

HEAD = '''#include <stdint.h>
#include <string.h>
#define V(a) (*(uint8_t *)(a))
#define AT(a) (*(uint8_t **)(a))
#define rd(m, a) V(a)
#define wr(m, a, v) (V(a) = (uint8_t)(v))
#define word(m, a) (*(uint16_t *)(a))
#define set_word(m, a, v) (*(uint16_t *)(a) = (uint16_t)(v))
#define BEGIN(level)
#define END
#define UNTIL(cond) while (!(cond)) {}
#define WITHIN(cond, type, n) do { type t = n; while (!(cond) && --t) {} } while (0)      /* 11 cycles each */
#define PAUSE(n) pause((n) / 5)
#define DO(function) function
#define LET_IRQ_IN
#define flag(m, f, on)
#define carry(m, on) do { if (on) set_carry(); else clear_carry(); } while (0)
#define interrupts(m, on) do { if (on) allow_interrupts(); else no_interrupts(); } while (0)
enum { CPU_FLAG_C = 1, CPU_FLAG_Z = 2, CPU_FLAG_I = 4, CPU_FLAG_D = 8, CPU_FLAG_B = 16, CPU_FLAG_N = 128 };
typedef struct { uint8_t a, sa, out, in, pos; } kernal_state;
static uint8_t A_, X_, Y_, S_;          /* registers of the program that calls us; the stack pointer */
#pragma split kernal_state
#pragma scratch K
#pragma noinline control control_in delete_char insert_char advance end_of_input petscii input_from_drive output_to_drive screen_code
static kernal_state K;
'''

VALUES = {"row_address", "begins_line", "cell", "cell_color", "column", "screen_code", "petscii", "key_from_buffer", "cartridge",
          "clk_free", "to_byte", "has_parity", "from_rs232", "data_free", "stop_pressed", "find_file", "talkative", "row_address"}
# entries where port.c or FRAME has something of its own
OWN = {0xE513: "plot", 0xE510: "KC_LOCATE", 0xE56C: "KC_LOCATE", 0xEDD6: "taken", 0xEEB3: "wait", 0xF5DD: "save", 0xFCE2: "reset", 0xFCEF: "reset2",
       0xFD50: "ramtas", 0xFD8C: "memory", 0xFE66: "warm", 0xF6E1: "nostop", 0xF6EA: "nostop", 0xFE25: "memtop", 0xFE34: "membot", 0xFD02: "cartridge",
       0xFCD1: "atend", 0xEEA9: "busin", 0xFE1C: "orst", 0xEE13: "acptr", 0xFD1A: "vector"}
IN_FRAME = {"PLOT", "PLOTSET", "CLOCK", "CURSOR", "STOP", "ERROR", "NMI", "FAKE", "INTERRUPT"}
PORT = ["entry_stop", "entry_error", "entry_nmi", "entry_KC_PLOTSET", "entry_KC_READY"]
IRQ = ["KC_UDTIM", "cursor", "KC_SCNKEY", "KC_KEYTABLE", "KC_KEYDECODE", "KC_STOPSCAN"]
SMALL = {"KC_UDTIM", "KC_SCNKEY", "KC_KEYTABLE", "KC_KEYDECODE", "KC_STOPSCAN"}      # they change the registers, like the original
# These change A, X and Y, as the manuals say for the original, and no flag is a result
LOOSE = set("SCREENINIT CLEAR HOME LOCATE DEVICES SCROLL COLORPTR RESTOR IOINIT TIMER CINT FILENAME SEARCHING LOADING SAVING COPYPTR INCPTR".split())
# These leave X and Y as they are (see keeps_x_and_y), and get A as a parameter
DIRECT = set("ATNHI CLKHI CLKLO DATHI DATLO LISTEN TALK SECOND TKSA CIOUT ATTENTION TURN SENDBYTE UNLSN UNTLK".split())
FRAME = """* = $e4f0
        .asc "MOEPC64"
* = $e50a
        bcs $e513
        jmp entry_KC_PLOTSET
* = $ea31
        jsr entry_KC_UDTIM
        jsr entry_cursor
        jsr $ea87
        jmp $ea7e
* = $f6ed
        lda $91
        jmp entry_stop
* = $f6fb
""" + "        jsr entry_error\n" * 9 + """* = $fe47
        pha
        txa
        pha
        tya
        pha
        jmp entry_nmi
* = $ff43
        php
        jmp entry_fake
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
irq:    jmp ($0314)
"""


def replace(s, old, new, count=1):
    n = s.count(old)
    if n != count:
        raise SystemExit(f"core/kernal.c has changed: {old!r} is there {n} times")
    return s.replace(old, new)


def functions(s):
    """name -> (begin, end) of the definitions"""
    out = {}
    for x in re.finditer(r"(?m)^(?:static |void )[\w *]*?(\w+)\([^;{}]*\)\s*(?:/\*[^\n]*\*/)?\s*\{", s):
        i, depth = x.end(), 1
        while depth:
            depth += {"{": 1, "}": -1}.get(s[i], 0)
            i += 1
        out[x[1]] = x.start(), i
    return out


def source():
    s = open(REPO + "/core/kernal.c").read()
    port = open(HERE + "/port.c").read()
    s = s[s.index("/* ---------- Variables of the C64"):s.index("int kernal_is_own(")]
    s = s[:s.index("/* ---------- Tape ----------")] + s[s.index("/* ---------- Functions that wait ----------"):]
    s = re.sub(r"(?m)^#define (V|BEGIN|END|UNTIL|PAUSE|DO|LET_IRQ_IN)\b(.*\\\n)*.*\n", "", s)
    own = set(functions(port)) | {"rd", "wr", "word", "set_word", "flag", "carry", "interrupts", "jump", "push", "takes", "still_busy", "from_start",
                                  "reset", "warm_start", "nmi", "channel", "input_from_drive", "output_to_drive", "remove_file", "interrupt", "busy", "message", "report_error", "vectors", "start", "go_on", "job_done"}
    for name, (a, b) in sorted(functions(s).items(), key=lambda p: -p[1][0]):
        if name in own:
            s = s[:a] + s[b:]
    s = re.sub(r"static int start\(c64 \*m, int job, int a\);\n", "", s)

    s = re.sub(r"/\* Calls the STOP routine of a program.*?(?=/\* ---------- |\Z)", "", s, flags=re.S)
    # what only the emulator needs
    s = re.sub(r"\n *takes\([^;]*;", "", s)
    s = re.sub(r"(;|\{) takes\([^;]*;", r"\1", s)
    s = re.sub(r" *UNTIL\(!still_busy\(m\)\);\n| *if \(still_busy\(m\)\) return WAIT;\n", "", s)
    s = re.sub(r"\n    if \(m->disk && [^\n]*\{\n.*?\n    \}", "", s, flags=re.S)
    s = re.sub(r"\n *kernal_state \*k = &m->k;", "", s)
    s = re.sub(r"\n *(m->)?k(\.|->)since = m->cycle;", "", s)
    s = re.sub(r"    V\(BITS\) = 0;.*\n", "", s)              # here, the bits are counted in this cell
    s = replace(s, "    if (V(ENABL)) {                                 /* the NMIs of RS-232 would disturb */\n        UNTIL(!(V(ENABL) & (SENDING | RECEIVING)));\n        rs232_off(m);\n    }\n", "    rs232_end();\n")
    s = replace(s, "    if (!m->disk) PAUSE(110);", "    PAUSE(110);")
    # a sent bit: with the other instructions, CLK is low for at least 70 cycles and high for 31
    s = replace(s, "        PAUSE(70);                                  /* usual times of the bus */\n", "        pause(1);\n")
    s = replace(s, "        PAUSE(30);\n", '        asm("nop; nop; nop");\n')
    s = re.sub(r"UNTIL\((.*?) \|\| m->cycle - (?:m->)?k(?:\.|->)since > (\d+)\);",
               lambda x: f"WITHIN({x[1]}, uint{8 if int(x[2]) < 5000 else 16}_t, {int(x[2]) // 11 + 1});", s)
    s = re.sub(r"!m->vic\.ntsc", "is_pal()", s).replace("m->vic.ntsc", "!is_pal()")
    s = replace(s, "WITHIN(!clk_free(m), uint8_t, 23);", "wait_for_clk();", 2)
    s = replace(s, "WITHIN(!data_free(m), uint8_t, 110);", "wait_for_data();")
    s = replace(s, "case KC_COPYPTR: memcpy(&V(SAL), &V(STAL), 2); return NEXT;", "case KC_COPYPTR: begin_block(m); return NEXT;")
    s = replace(s, "case KC_INCPTR: set_word(m, SAL, word(m, SAL) + 1); return NEXT;", "case KC_INCPTR: next_address(m); return NEXT;")
    s = replace(s, "for (k->bit = 0; k->bit < 8; k->bit++)", "for (V(BITS) = 8; V(BITS); V(BITS)--)", 2)
    s = replace(s, "if (!(V(BSOUR) >> k->bit & 1)) pull(m, DATA);", "if (!(V(BSOUR) & 1)) pull(m, DATA);\n        V(BSOUR) >>= 1;")
    s = replace(s, "case KC_MEMTOP: case KC_MEMBOT: case KC_MEMTOPSET: {", "case KC_MEMTOPSET: V(MEMSIZ) = c->x; V(MEMSIZ + 1) = c->y; return NEXT;\n    case KC_MEMTOP: case KC_MEMBOT: {")
    s = replace(s, "k->in = (uint8_t)(k->in >> 1 | (data_free(m) ? 0x80 : 0));", 'asm("lda $DD00; asl a; ror $A4");')
    s = s.replace("locate(m, V(TBLX), ", "to_column(").replace("locate(m, 0, 0);", "home(m);").replace("vectors(m, 0xFD30, 0);", "own_vectors(m);")
    # a function that waits just does it
    s = re.sub(r"if \((\w+\([^;]*\)) == WAIT\) return WAIT;", r"\1;", s)
    for name in functions(s):
        if name not in VALUES:
            s = re.sub(r"static int " + name + r"\(", f"static void {name}(", s)
    s = re.sub(r"return (NEXT|JUMP);", "return;", s)
    # registers and state
    s = re.sub(r"\n *cpu6510 \*c = &m->cpu;", "", s)
    s = re.sub(r"\b(?:m->cpu\.|c->)([axyp])\b", lambda x: x[1].upper() + "_", s)
    s = re.sub(r"\b(?:m->k\.|k->)", "K.", s).replace("K.in", "V(SHIFTIN)")
    s = re.sub(r"m->ram\[", "V(", s)
    s = re.sub(r"(V\([^][\n]*)\]", r"\1)", s) if "V(" in s else s
    s = s.replace("const c64 *m", "c64 *m")
    s = re.sub(r"\b(?:V|rd)\((?:m, )?word\(m, (\w+)\) \+ (V\(\w+\)|[\w.]+)\)", r"AT(\1)[\2]", s)     # an index in Y
    s = re.sub(r"memcpy\(&V\((\w+)\), &V\((\w+)\), 2\);", r"set_word(m, \1, word(m, \2));", s)
    s = s.replace("find_file(m, V(LA)) >= 0", "!(find_file(m, V(LA)) & 0x80)").replace("if (i < 0)", "if (i & 0x80)")
    s = void_returns(s)
    # one byte is enough for almost all numbers
    s = re.sub(r"for \(int (\w+) = ([^;]*); \1 >= 0; \1--\)", r"for (uint8_t \1 = \2; \1 != 255; \1--)", s)
    s = re.sub(r"\bint\b", "uint8_t", s)
    if ">= 0" in s:
        raise SystemExit("a loop goes below 0")
    return s, port


def void_returns(s):
    """return f(); in a function without a result"""
    call = r"(\w+\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\))"
    s = re.sub(r"\bstart\(m, KC_(\w+), (0|A_|V\(\w+\))\)", lambda x: f"go_{x[1]}(m{', ' + x[2] if x[1] in WITH_A else ''})", s)
    s = re.sub(r"return ([^;?]+) \? " + call + " : " + call + ";", r"{ if (\1) \2; else \3; return; }", s)
    f = functions(s)
    for name, (a, b) in sorted(f.items(), key=lambda p: -p[1][0]):
        if name not in VALUES:
            s = s[:a] + re.sub(r"return " + call + ";", r"{ \1; return; }", s[a:b]) + s[b:]
    return s


WITH_A = {"LISTEN", "TALK", "SECOND", "TKSA", "CIOUT", "ATTENTION", "TAPEPUT", "RS232PUT"}


def cases(s, name):
    """KC name -> text of its case in the function"""
    a, b = functions(s)[name]
    t = s[a:b]
    t = re.sub(r"/\*.*?\*/", "", t[t.index("switch"):], flags=re.S)
    parts = re.split(r"(?m)^    ((?:case KC_\w+:\s*)+|default:)", t)
    out, order = {}, []
    for heads, body in zip(parts[1::2], parts[2::2]):
        for n in re.findall(r"KC_(\w+)", heads):
            out[n] = body
            order.append(n)
    return out, order


def leaf(body, value):
    """a function that only moves things between registers and memory, as assembler text"""
    out = []
    for x in re.findall(r"[^;{}]+;", body):
        x = x.strip()
        cell = r"V\(([^()]*)\)"
        if x == "return;":
            continue
        for pattern, make in ((cell + r" = ([AXY])_;", lambda g: f"st{g[2].lower()} {value(g[1])}"), (r"([XY])_ = " + cell + ";", lambda g: f"ld{g[1].lower()} {value(g[2])}"),
                              (r"([XY])_ = ([^()]+);", lambda g: f"ld{g[1].lower()} #{value(g[2])}"), (r"result\(m, " + cell + r"\);", lambda g: f"lda {value(g[1])}"),
                              (r"interrupts\(m, ([01])\);", lambda g: "cli" if g[1] == "1" else "sei"), (r"carry\(m, ([01])\);", lambda g: "sec" if g[1] == "1" else "clc"),
                              (r"jump\(m, word\(m, ([^()]*)\)\);", lambda g: f"jmp ({value(g[1])})")):
            g = re.fullmatch(pattern, x)
            if g:
                out.append(make(g))
                break
        else:
            return None
    return "; ".join(out)


def make():
    original = open(REPO + "/core/kernal.c").read()
    s, port = source()
    a = functions(s)["call"][0]
    original_calls, own = cases(s, "call")[0], functions(port)
    order = cases(s, "call")[1]
    t = original[slice(*functions(original)["go_on"])]
    t = re.sub(r"if \((\w+\([^;]*\)) == WAIT\) return WAIT;", r"\1;", t).replace("k->a", "a").replace("k->", "K.").replace("K.in", "V(SHIFTIN)")
    known = {}
    for n, v in re.findall(r"\b([A-Z]\w*) = (0x[0-9A-Fa-f]+|\d+)\b", original[:original.index("static int row_address")] + s):
        known.setdefault(n, int(v, 0))
    value = lambda e: str(eval(e, {}, known))
    out, first = [], []
    for n, body in cases(t, "go_on")[0].items():
        head = f"static void go_{n}(c64 *m{', uint8_t a' if n in WITH_A else ''})"
        body = body.replace("_tape(m)", "_tape()")
        first.append(head + ";")
        if n not in ("ERROR", "STOP", "TAPEPUT", "TAPEGET", "RS232PUT", "RS232GET", "CHKIN", "CHKOUT"):
            out.append(void_returns(head + " {" + body + "}"))
    out.append("static void go_TAPEPUT(c64 *m, uint8_t a) { put_byte(a); }\nstatic void go_STOP(c64 *m) { stop(m); }\nstatic void go_RS232PUT(c64 *m, uint8_t a) { put_on_rs232(a); }")
    calls = open(REPO + "/rom/kernal.asm").read()
    groups = re.findall(r"(?m)^\* = (\$\w+)(.*?)(?=^\* =|\Z)", re.sub(r";.*", "", calls), re.S)
    frame, entries = FRAME, {}
    for at, code in groups:
        address, names = int(at[1:], 16), re.findall(r"\.call (\w+)", code)
        if address in OWN or address == 0xEDD5 or set(names) & IN_FRAME or address in (0xE4F0, 0xEA31, 0xEA34, 0xE50A, 0xF6EF):
            continue
        if not names:
            frame += f"* = {at}\n{code}\n"
        else:
            entries[address] = "KC_" + names[0]
    entries.update(OWN)
    body_of, direct = [], {}
    for n in sorted({n[3:] for n in entries.values() if n.startswith("KC_")} | {"PLOTSET", "READY", "CHRIN", "SCREENOUT"}):
        if f"entry_KC_{n}(" in port:                    # port.c has its own one
            continue
        if f"do_{n}" in own:
            body_of.append(f"static void do_{n}(void);\nvoid entry_KC_{n}(void) {{ enter(); do_{n}(); }}")
            continue
        body = original_calls[n].replace("X_, function", "X_, function == KC_CHKOUT").replace("function", "KC_" + n)
        body = re.sub(r"\s*if \(m->disk && [^\n]*\{\n.*?\n        \}", "", body, count=1, flags=re.S)
        body = replace(body, "jump(m, 0xE632);", "screen_in(m);", body.count("0xE632")).replace("call(m, KC_SCREENOUT);", "do_SCREENOUT();")
        small = leaf(body, value)
        if small is not None:
            body_of.append(f'void entry_KC_{n}(void) {{ asm("{small}"); }}')
            continue
        if n == "GETIN":
            body += "    do_CHRIN();\n"
        alone = re.fullmatch(r"\s*(\w+)\(m\);\s*return;\s*|\s*\{+ *(\w+)\(m\); return; \}+\s*", void_returns(body))
        if n in LOOSE and alone:                        # the function itself is the entry
            direct[n] = alone[1] or alone[2]
            continue
        if n in DIRECT:
            par = "uint8_t a" if "A_" in body else "void"
            body_of.append(f"void entry_KC_{n}({par})\n{{{void_returns(body).replace('A_', 'a')}}}")
            continue
        enter = "" if "KC_" + n in SMALL or n in LOOSE else "enter(); "
        body_of.append(f"static void do_{n}(void)\n{{{body}}}\nvoid entry_KC_{n}(void) {{ {enter}do_{n}(); }}")
    s = s[:a] + "\n".join(out + ["static void do_CHRIN(void);\nstatic void do_SCREENOUT(void);"] + [void_returns(x) for x in body_of]) + "\n"
    # the texts of all messages in one table
    texts, table = {}, []

    def text(x):
        t = eval('"' + x[1] + '"').encode("latin-1")
        if t not in texts:
            texts[t] = len(table)
            table.extend(t[:-1] + bytes([t[-1] | 0x80]))
        return str(texts[t])
    say = lambda c: re.sub(r"message\(m, ([^;]*);", lambda x: "say(" + re.sub(r'"((?:[^"\\]|\\.)*)"', text, x[1]) + ";", c)
    both, port = say(s), say(port)
    head = HEAD + "static const uint8_t TEXTS[] = { " + ", ".join(map(str, table)) + " };\n"
    declare = "\n".join(x + ";" for x in re.findall(r"(?m)^(?:static |void )[\w *]+\([^;{}]*\)(?=\s*(?:/\*[^\n]*\*/)?\s*\{)", both + port) if "go_" not in x)
    enums, rest = both[:both.index("static uint8_t begins_line")], both[both.index("static uint8_t begins_line"):]
    numbers = "".join(re.findall(r"(?ms)^enum \{.*?\};\n", open(REPO + "/core/kernal.h").read()))
    whole = head + numbers + enums + "\n".join(first) + "\n" + declare + "\n" + port + rest
    for old, new in ((r"\(m, ", "("), (r"\(m\)", "()"), (r"\(c64 \*m, ", "("), (r"\(c64 \*m\)", "(void)")):     # there is only one computer
        whole = re.sub(old, new, whole)
    for n in STUBS.get(os.environ.get("WITHOUT"), "").split():      # to test the rest while it does not fit yet
        a, b = functions(whole)[n]
        i = whole.index("{", a)
        whole = whole[:i] + ("{ return 0; }" if "uint8_t " + n in whole[a:i] else "{ }") + whole[b:]
    os.makedirs(OUT, exist_ok=True)
    open(OUT + "/kernal6502.c", "w").write(whole)
    return whole, {a: direct.get(n[3:]) or "entry_" + n for a, n in entries.items()}, frame


ZERO = [0xA9, 0xB5, 0xBE, 0xBF, 0x97, 0x9B, 0x9C, 0x9E, 0x9F, 0xB0, 0xB1, 0x92, 0x96]
LENT = [0xA7, 0xA8, 0xAA, 0xAB, 0xB4, 0xB6, 0xBD]           # RS-232 has them, but it is off while the tape runs


# the hardware, and what an interrupt changes
VOLATILE = [(0xD000, 0xDFFF), (0, 1), (0xA1, 0xA1), (0x91, 0x91), (0xC6, 0xC6)]


HIGH = [0x29F, 0x2A2, 0x2A3, 0x2A4, 0x2A5]


def registers_matter(text):
    """entries where the registers at the end go to the program: those of assembler text"""
    return {n for n, (a, b) in functions(text).items() if n.startswith("entry_") and n not in ("entry_nmi", "entry_KC_SCNKEY") and "asm(" in text[a:b] and "enter();" not in text[a:b]}


STUBS = {"rs232": "send_bit receive_bit open_rs232 close_rs232 put_on_rs232 from_rs232",
         "tape": "load_from_tape save_to_tape open_on_tape put_byte close_on_tape next_from_tape"}


def keeps_x_and_y(code, names):
    """These functions, and all that they call, must not change X or Y"""
    where = {x[1]: (n, i) for n, c in code.items() for i, x in enumerate(c) if x[0] == "label"}
    todo, seen = [(where[n], n) for n in names], set()
    while todo:
        (n, i), root = todo.pop()
        while (n, i) not in seen and i < len(code[n]):
            seen.add((n, i))
            x = code[n][i]
            if x[0] in ("ldx", "ldy", "tax", "tay", "tsx", "inx", "iny", "dex", "dey"):
                raise SystemExit(f"{root} changes {x[0][-1].upper()} in {n}")
            if x[0] != "label" and x[1] == "lab" and x[2] in where:
                todo.append((where[x[2]], root))
            if x[0] in ("jmp", "rts", "bra"):
                break
            i += 1


def assemble(frame, where):
    names = set(re.findall(r"entry_\w+", frame))
    a = mkroms.RomAssembler("\n".join([f"{n} = ${where.get(n, 0xE600):04x}" for n in names]) + "\n" + frame, "frame")
    a.run()
    return a


if __name__ == "__main__":
    os.chdir(REPO)
    text, entries, frame = make()
    probe = assemble(frame, {})
    fixed = {a: 0 for a in probe.used if a >= 0xE4F0}
    build.reset()
    irq = ["entry_" + n for n in IRQ]
    named = entries
    roots = sorted((set(named.values()) | set(PORT) | {"entry_fake"}) - set(irq))
    basic = open(REPO + "/build/free/kernal.rom", "rb").read()[:0x4F0]           # its end is in this ROM, too
    regions = [(0xE000 + len(basic.rstrip(b"\xEA")), 0xE4EF), (0xE4F7, 0xFFF9)] + ([(0x4000, 0x5FFF)] if "BIG" in os.environ else [])       # BIG: only to look at the code
    t = build.Target(roots, LENT + ZERO, HIGH, regions, interrupt=irq, volatile=VOLATILE,
                     entries=named, fixed=fixed, raw=registers_matter(text) | {"enter", "leave", "go_on", "results"})
    t.carry = True
    t.lent, t.lender, t.no_memory = set(LENT), "tape_on", {"entry_nmi"}
    t.promised, t.ends = {"entry_cartridge", "no_stop"}, {0xFEBC, 0xFE66, 0x8000, 0x8002, 0xA000, 0xA002, 0xFCEF, 0x028F}
    try:
        linker = build.compile_c([(OUT + "/kernal6502.c", text), REPO + "/tools/c6502/lib.c"], t, include=[REPO + "/core"])
    except build.Error as e:
        if hasattr(e, "linker"):
            for n, b in sorted(e.linker.code_bytes.items(), key=lambda p: -p[1])[:int(os.environ.get("TOP", 60))]:
                print(f"  {b:5d} {n}")
        raise SystemExit(e)
    keeps_x_and_y(linker.code, ["entry_KC_" + n for n in DIRECT] + ["entry_acptr", "entry_KC_READST"])
    names = "\n".join(f"; {a:04X} {n}" for n, a in sorted(linker.symbols.items(), key=lambda p: p[1]))
    open(OUT + "/kernal6502.asm", "w").write(names + "\n" + linker.listing)
    if "BIG" in os.environ:
        raise SystemExit(f"{sum(linker.code_bytes.values())} bytes, more than there is room for")
    where = {n: linker.where[n] for n in set(re.findall(r"entry_\w+", frame))}
    frame = assemble(frame, where)
    rom = bytearray(b"\x60" * 8192)
    rom[:0x4F0] = basic
    for a, b in linker.memory.items():
        rom[a - 0xE000] = b
    for a in frame.used:
        if a >= 0xE4F0:
            rom[a - 0xE000] = frame.rom[a - 0xA000]
    open(OUT + "/kernal.rom", "wb").write(rom)
    json.dump(linker.cells, open(OUT + "/memory.json", "w"))
    print(f"kernal.rom: {sum(linker.code_bytes.values())} bytes of code and tables, {linker.left} free; {len(linker.cells)} bytes of RAM, "
          f"{len(LENT) + len(ZERO) + len(HIGH) - len(linker.cells)} free")
