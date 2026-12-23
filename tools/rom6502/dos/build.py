#!/usr/bin/env python3
"""build.py - our DOS (core/dos.c) as a ROM of 6502 code for the 1541

Takes the functions of core/dos.c between the controller and the serial bus as they
are, with some names replaced, and port.c for the rest. Writes build/rom6502/dos1541.rom
and dos1541.asm."""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(HERE + "/../../..")
sys.path[:0] = [REPO + "/tools/c6502"]
import build

OUT = REPO + "/build/rom6502"

MACROS = '''
#define X dos_x
#define V(a) (*(volatile uint8_t *)(a))
#define IO(a) (*(volatile uint8_t *)(a))
#define TEXT ((const uint8_t *)COMMAND)
#define CH(c) X.ch[X.f - 1]              /* c is always the one that choose() has set */
#define MODE(c) X.modes[X.f]
#define BEGIN {
#define END } return NEXT
#define LEAVE return NEXT
#define UNTIL(cond) while (!(cond))
#define DO(function) function
enum { NEXT };
#define JUMP NEXT
static dos_state dos_x;
static drive1541 *d;
static uint8_t *entries, *the_entry;    /* the block of the directory, the entry in it */
'''


def replace(s, old, new, count=1):
    n = s.count(old)
    if n != count:
        raise SystemExit(f"core/dos.c has changed: {old!r} is there {n} times")
    return s.replace(old, new)


def source():
    s = open(REPO + "/core/dos.c").read()
    part = lambda a, b: s[s.index(a):s.index(b)]
    head = '#include "dos.h"\n' + MACROS + part("/* ---------- Variables of the 1541", "#define X (d->dos)")
    head = head.replace('enum { NEXT, WAIT, JUMP };', "")
    head += part("enum { OK = 1", "static void head_port")
    body = part("/* ---------- Messages", "/* ---------- Serial bus")
    bus = part("static int listen(", "/* ---------- Main loop")
    calls = re.findall(r"\{ (0x[0-9A-F]{4}), F_(\w+) \}", part("static const struct { uint16_t address", "static const char SIGN"))

    t = body + bus
    t = replace(t, "if (V(CHANGED)) X.mounted = X.last_track = X.ahead_job = 0;", "if (V(CHANGED)) { X.mounted = X.last_track = 0; X.aux_track = 0; drop_ahead(); }")
    t = replace(t, "if (b >= 0 && (b > 3 || X.used[b]))", "if (b >= 0 && (b > 3 || !is_there(b)))")
    t = replace(t, "        X.ch[X.c].mode = LISTING;\n        X.ch[X.c].finished = 0;", "        take_slot(X.c, LISTING);")
    t = replace(t, "    if (V(COMMAND) == '#') {", "    if (V(COMMAND) == '#') {\n        X.pinned = 0;")
    t = replace(t, "X.byte = X.message[X.message_pos];", "X.byte = X.direct ? X.message_pos == X.message_end - 1 ? CR : X.from[X.message_pos] : X.message[X.message_pos];")
    t = replace(t, "    X.message_pos = X.message_end = 0;\n", "    X.message_pos = X.message_end = 0;\n    X.direct = 0;\n")
    t = replace(t, "    dos_channel *f = &X.ch[c];\n", "    uint8_t mode = X.ch[c].mode;\n")
    i = t.index("static int has_byte(")
    j = t.index("\n}\n", i)
    t = t[:i] + t[i:j].replace("f->mode", "mode").replace("f->", "X.ch[c].") + t[j:]
    t = replace(t, "X.records[X.ch[c].buffer]", "contents(d, X.ch[c].record_buffer)", t.count("X.records[X.ch[c].buffer]"))
    t = replace(t, "memset(contents(d, X.ch[c].record_buffer) + X.ch[c].offset, 0, 256u - X.ch[c].offset);",
                "for (int i = X.ch[c].offset; i < 256; i++) contents(d, X.ch[c].record_buffer)[i] = 0;")
    t = replace(t, "static uint8_t *entry(drive1541 *d) { return X.aux + 32 * X.dir_entry; }", "#define entry(d) the_entry")
    t = replace(t, "    X.dir_entry = X.free_entry;\n", "    X.dir_entry = X.free_entry;\n    set_entry();\n")
    t = replace(t, "    take(d, DIRTRACK, 1);\n    memset(X.aux, 0, 256);", "    take(d, DIRTRACK, 1);\n    need_aux();\n    memset(X.aux, 0, 256);")
    t = replace(t, "X.under_atn = 1;", "X.atn = 0x80;")
    t = replace(t, "X.under_atn = 0;", "X.atn = 0;")
    t = replace(t, "static int run_pending(drive1541 *d, int *at)\n{\n    BEGIN;", "static int run_pending(drive1541 *d, int *at)\n{\n    BEGIN;\n    X.pinned = 0;")
    t = re.sub(r"(?ms)^static void read_ahead\(.*?^}\n", "", t)
    t = re.sub(r"(?m)^#define RUN_AT.*\n|^static void run_program.*;\n", "", t)
    t = t.replace("X.attention = V(ATNFLAG)", "V(ATNFLAG)").replace("X.attention", "V(ATNFLAG)")
    t = replace(t, "rd(d, VIA1 + 1);", "(void)IO(VIA1 + PRA);")
    t = t.replace("RUN_AT(", "run(").replace("memset(X.aux, 0, sizeof X.aux)", "memset(X.aux, 0, 256)")
    # every X.ch[...].mode and X.ch[...]
    out, i = "", 0
    while True:
        k = t.find("X.ch[", i)
        if k < 0:
            break
        e, depth = k + 5, 1
        while depth:
            depth += {"[": 1, "]": -1}.get(t[e], 0)
            e += 1
        inner = t[k + 5:e - 1]
        if t.startswith(".mode", e):
            out += t[i:k] + f"MODE({inner})"
            e += 5
        else:
            out += t[i:k] + f"CH({inner})"
        i = e
    t = out + t[i:]
    t = t.replace("d->dos.", "X.")
    t = replace(t, "return &d->ram[COMMAND + X.part[i]];", "return (const uint8_t *)(COMMAND + X.part[i]);")
    # ATN may come again before the order from the last time has started, or while we still think about a byte
    t = replace(t, "        if (!X.talking || X.byte < 0x60) interrupts(d, 1);", """        if (X.aborted) break;
        uint8_t again = V(ATNFLAG) || IO(VIA1 + IFR) & 2;
        if (again) {
            (void)IO(VIA1 + PRA);
            V(ATNFLAG) = 0;
        }
        if (!X.talking || X.byte < 0x60) interrupts(d, 1);""")
    t = re.sub(r"(X\.byte < 0x60\) interrupts\(d, 1\);.*\n) *if \(X\.aborted\) break;\n", r"\1", t, count=1)
    t = re.sub(r"if \(V\(ATNFLAG\)\) \{( .*\n) *V\(ATNFLAG\) = 0;\n", r"if (again || (X.pending && X.byte != 0x3F)) {\1", t)
    # between two bytes our code is slow enough without a pause
    for p in ("        PAUSE(50);\n        DO(send(d, at + 1));", "        PAUSE(200);\n        has_byte(d, X.sa);", "advance(d, at + 1, X.sa));\n        PAUSE(80);"):
        t = replace(t, p, re.sub(r" *PAUSE\(\d+\);\n?", "", p))
    # one byte is enough for most of the numbers
    def inside(name, *pairs):
        nonlocal t
        i = re.search(r"(?m)^static [\w ]+ \*?" + name + r"\([^;]*$", t).start()
        j = t.index("\n}\n", i)
        f = t[i:j]
        for a, b in pairs:
            f = replace(f, a, b, max(f.count(a), 1))
        t = t[:i] + f + t[j:]
    inside("split", ("    const uint8_t *c = &V(COMMAND);\n", ""), ("c[", "TEXT["), ("int i = from", "uint8_t i = from"), ("int n = 0", "uint8_t n = 0"),
           ("int end", "uint8_t end"), ("for (int k", "for (uint8_t k"), ("int from", "uint8_t from"))
    inside("numbers", ("int from, int *to, int max", "uint8_t from, uint8_t *to, uint8_t max"), ("int n = 0", "uint8_t n = 0"), ("for (int i", "for (uint8_t i"),
           ("int c = V(COMMAND + i)", "uint8_t c = TEXT[i]"), ("int v = 0", "uint8_t v = 0"), ("V(COMMAND + i)", "TEXT[i]"))
    inside("find_colon", ("static int", "static uint8_t"), ("return -1", "return 255"), ("int i", "uint8_t i"), ("V(COMMAND + i)", "TEXT[i]"))
    t = t.replace("find_colon(d) < 0", "find_colon(d) == 255")
    inside("block_command", ("int n[4] = { 0 }, count, colon", "uint8_t n[4] = { 0 }, count, colon"), ("int what", "uint8_t what"), ("colon >= 0", "colon != 255"),
           ("for (int i", "for (uint8_t i"), ("V(COMMAND + i)", "TEXT[i]"), ("V(COMMAND + i + 1)", "TEXT[i + 1]"),
           ("int s = X.t == DIRTRACK ? -1", "uint8_t s = X.t == DIRTRACK ? 255"), ("s >= 0", "s != 255"), ("!strchr(\"12RWPAF\", what) || !what", "!known(what)"))
    inside("free_from", ("static int", "static uint8_t"), ("int s", "uint8_t s"), ("return -1", "return 255"))
    inside("next_block", ("int apart", "uint8_t apart"), ("int n = ", "uint8_t n = "), ("X.s < 0", "X.s == 255"))
    inside("has_byte", ("X.message_end - 1", "(uint8_t)(X.message_end - 1)"), ("X.line_end - 1", "(uint8_t)(X.line_end - 1)"))
    inside("open_file", ("int b = X.len > 1 ? V(COMMAND + 1) - '0' : -1", "uint8_t b = X.len > 1 ? V(COMMAND + 1) - '0' : 255"), ("b >= 0", "b < 256 - '0'"))
    # names and areas
    for p in ("p", "0"):
        t = replace(t, f"    memset(entry(d) + 5, SHSPACE, 16);\n    memcpy(entry(d) + 5, part(d, {p}), X.part_len[{p}] < 16 ? X.part_len[{p}] : 16);\n", f"    put_name({p});\n")
    t = re.sub(r"memset\((entr[^,]*), 0, ([^;]*)\);", r"clear(\1, (uint8_t)(\2));", t)
    # the channel in use
    t = re.sub(r"record_exists\(&CH\([\w.]+\)\)", "record_exists()", t)
    t = replace(t, "static int close_file(drive1541 *d, int *at, int c)\n{\n    BEGIN;\n", "static int close_file(drive1541 *d, int *at, int c)\n{\n    BEGIN;\n    choose(c);\n")
    for name in ("listen", "talk"):
        t = replace(t, f"static int {name}(drive1541 *d, int *at)\n{{\n    BEGIN;\n", f"static int {name}(drive1541 *d, int *at)\n{{\n    BEGIN;\n    choose(X.sa);\n")
    t = replace(t, "    X.result = 0;\n    if (!new_channel(d, 17, READING, 0)) { X.result = 70; LEAVE; }",
                "    uint8_t n = X.n, f = X.f;\n    X.result = 0;\n    if (!new_channel(d, 17, READING, 0)) { X.result = 70; LEAVE; }")
    t = replace(t, "    }\n    free_channel(d, 17);\n    END;", "    }\n    free_channel(d, 17);\n    X.n = n;\n    X.f = f;\n    END;")
    t = replace(t, "            DO(write_byte(d, at + 1, 16, X.byte));\n            if (X.result) LEAVE;\n",
                "            choose(16);\n            DO(write_byte(d, at + 1, 16, X.byte));\n            if (X.result) LEAVE;\n            choose(17);\n")
    t = replace(t, "    if (c < 15 && MODE(c) == BUFFER) return 1;", "    choose(c);\n    if (MODE(c) == BUFFER) return 1;")
    t = replace(t, "    if (X.c == 15 || MODE(X.c) != RECORDS)", "    choose(X.c);\n    if (MODE(X.c) != RECORDS)")
    # places in side sectors
    t = t.replace("SIDE_BLOCKS + 2 * (X.k % PER_SIDE)", "place_of(X.k)").replace("SIDE_BLOCKS + 2 * (n % PER_SIDE)", "place_of(n)")
    t = t.replace("X.k / PER_SIDE", "side_of(X.k)").replace("n / PER_SIDE", "side_of(n)").replace("X.k % PER_SIDE == 0", "place_of(X.k) == SIDE_BLOCKS")
    t = re.sub(r"if \(X\.result\) fail_at\(d, X\.result\);\n\s*else ", "if (!failed()) ", t)
    t = re.sub(r"if \(X\.result\) fail_at\(d, X\.result\);", "failed();", t)
    t = re.sub(r"if \(X\.result\) \{ fail_at\(d, X\.result\); LEAVE; \}", "if (failed()) LEAVE;", t)
    t = t.replace("disk(d, at + 1, WRITE, AUX, DIRTRACK, X.dir_sector)", "write_dir()").replace("disk(d, at + 1, WRITE, AUX, X.aux_track, X.aux_sector)", "write_side()")
    # pauses: about 5 us each, less what the instructions around need
    t = re.sub(r"PAUSE\((\d+)\)", lambda m: f"pause({max(int(m[1]) // 5 - 3, 2)})", t)
    port = open(HERE + "/port.c").read()
    first, rest = port.split("/* ---------- Functions for programs in the drive's RAM", 1)
    declare = "\n".join(m + ";" for m in re.findall(r"(?m)^(?:static |void )[\w *]+\([^;{}]*\)$", t + port)) + "\nstatic int clk_low(drive1541 *d);\nstatic int called(drive1541 *d);\nstatic int interrupted(drive1541 *d);\nstatic void pull(drive1541 *d, int lines);\nstatic void let_go(drive1541 *d, int lines);\nstatic void interrupts(drive1541 *d, int on);\nstatic void restart(drive1541 *d);\n"
    text = head + "\n#define PAUSE pause\n" + declare + "\n" + first.replace("X.aux[", "entries[") + t.replace("X.aux", "entries").replace("entries_", "X.aux_")
    text += "\n/* ---------- Functions for programs in the drive's RAM" + rest.replace("X.aux[", "entries[")
    return text.replace("(const drive1541 *d", "(drive1541 *d"), calls


NAMES = {"LED": "led_on", "END": "end_command", "COMMANDERROR": "command_error", "INITIALIZE": "call_initialize", "READ": "call_read", "WRITE": "call_write",
         "WAIT": "call_wait", "JOBERROR": "job_error", "ERROR": "place_error", "DATA1": "data_high", "DATA0": "data_low_out", "CLK1": "clk_high", "CLK0": "clk_low_out",
         "BUS": "bus_in", "MAIN": "main_loop", "SECTORS": "call_sectors", "DATA": "call_data", "HEADER": "call_header", "SYNC": "call_sync", "SUM": "call_sum",
         "ENCODE": "call_encode", "ENCODEBLOCK": "call_encode_block", "DECODE": "call_decode", "DECODEBLOCK": "call_decode_block", "MOTORON": "motor_on",
         "MOTOROFF": "motor_off", "READMODE": "call_read_mode", "SEEK": "call_seek", "REST": "call_rest"}
DOS = ["LED", "END", "COMMANDERROR", "INITIALIZE", "READ", "WRITE", "WAIT", "JOBERROR", "ERROR", "DATA1", "DATA0", "CLK1", "CLK0", "BUS", "MAIN", "SECTORS"]


def spread(*parts):
    return [a for p in parts for a in (range(p[0], p[1] + 1) if isinstance(p, tuple) else [p])]


def sizes(linker):
    for n, b in sorted(linker.code_bytes.items(), key=lambda p: -p[1])[:80]:
        print(f"  {b:5d} {n}")


def make():
    text, calls = source()
    os.makedirs(OUT, exist_ok=True)
    open(OUT + "/dos1541.c", "w").write(text)
    entries = {int(a, 16): NAMES[n] for a, n in calls}
    entries[0xEAA0] = "reset"
    entries[0xEBE7] = "main_loop"
    entries[0xF969] = "job_end"
    fixed = {}

    def put(a, *data):
        fixed.update({a + i: b for i, b in enumerate(data)})
    put(0xC000, *b"MOEPC64 1541 DOS IN 6502 CODE, MIT LICENSE")
    put(0xE5C4, *b"154", ord("1") | 0x80)       # programs look here which drive it is
    put(0xFFFA, 0xE7, 0xEB, 0xA0, 0xEA, 0x67, 0xFE)
    put(0xFE67, 0x48, 0x8A, 0x48, 0x98, 0x48, 0x20, None, None, 0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40)
    used = {f for f in entries.values()}
    irq = sorted({NAMES[n] for _, n in calls if n not in DOS} | {"job_end", "interrupt"})
    roots = sorted(used - set(irq))
    # known variables of the 1541 stay where programs expect them
    known = set(spread((0, 0x13), (0x16, 0x1A), 0x1C, 0x20, 0x22, 0x23, (0x2F, 0x35), 0x38, 0x3A, 0x3F, 0x43, 0x45, (0x47, 0x4A), 0x4E, 0x4F, (0x52, 0x5A),
                       0x69, 0x6A, 0x6F, 0x70, 0x77, 0x78, 0x7C, 0x80, 0x81, 0xF9, 0x274, (0x25B, 0x25F)))
    zero = [a for a in range(256) if a not in known]
    memory = [a for a in spread((0x146, 0x1B9), (0x22A, 0x2FF)) if a not in known]
    build.reset()
    t = build.Target(roots, zero, memory, [(0xC000, 0xFFF9)], interrupt=irq, volatile=[(0x1800, 0x1C0F), (0, 0x12)], entries=entries,
                     fixed={a: b or 0 for a, b in fixed.items()}, raw=used | {"bus_in", "call_sectors"})
    try:
        linker = build.compile_c([(HERE + "/dos1541.c", text), REPO + "/tools/c6502/lib.c"], t)
    except build.Error as e:
        if hasattr(e, "linker"):
            sizes(e.linker)
        raise SystemExit(e)
    rom = bytearray(16384)
    for a, b in linker.memory.items():
        rom[a - 0xC000] = b
    at = linker.where["interrupt"]
    rom[0xFE6D - 0xC000], rom[0xFE6E - 0xC000] = at & 255, at >> 8
    open(OUT + "/dos1541.rom", "wb").write(rom)
    names = "\n".join(f"; {a:04X} {n}" for n, a in sorted(linker.symbols.items(), key=lambda p: p[1]))
    open(OUT + "/dos1541.asm", "w").write(names + "\n" + linker.listing)
    ram = [a for a in linker.cells if a in set(zero) | set(memory)]
    print(f"dos1541.rom: {sum(linker.code_bytes.values())} bytes of code and tables, {linker.left} free; {len(ram)} bytes of RAM, {len(zero) + len(memory) - len(ram)} free")
    if "-v" in sys.argv:
        sizes(linker)


if __name__ == "__main__":
    make()
