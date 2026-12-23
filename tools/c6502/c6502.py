#!/usr/bin/env python3
"""c6502.py - C programs for the C64

    python3 tools/c6502/c6502.py prog.c ... [-o prog.prg] [-l prog.asm] [-D NAME[=VALUE]]

The result starts with LOAD and RUN. main() returns to BASIC; its result is in PEEK(780).
See README.md for the C that it understands.
"""
import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import build
from ir import Error

START = 0x0801
CODE = 0x080D
SAVED = 0x0334                                           # the tape buffer: 114 bytes of the zero page while we run
FIRST, LAST = 0x02, 0x73

STUB = """
uint8_t start_(void)
{
    asm("ldx #%d; a: lda $%02X,x; sta $%04X,x; dex; bpl a; lda $01; sta $%04X; and #$FE; sta $01");
    *(uint8_t *)0x%04X = (uint8_t)main();
    asm("ldx #%d; a: lda $%04X,x; sta $%02X,x; dex; bpl a; lda $%04X; sta $01");
    return *(uint8_t *)0x%04X;                          /* SYS puts A into 780 */
}
"""


def main():
    p = argparse.ArgumentParser(description="C programs for the C64")
    p.add_argument("files", nargs="+")
    p.add_argument("-o", default=None)
    p.add_argument("-l", default=None)
    p.add_argument("-D", action="append", default=[])
    a = p.parse_args()
    out = a.o or os.path.splitext(os.path.basename(a.files[0]))[0] + ".prg"
    n = LAST - FIRST
    stub = out + ".start.c"
    with open(stub, "w") as f:
        f.write("#include <stdint.h>\nint main(void);\n" +
                STUB % (n, FIRST, SAVED, SAVED + n + 1, SAVED + n + 2, n, SAVED, FIRST, SAVED + n + 1, SAVED + n + 2))
    build.reset()
    # BASIC is off meanwhile: code from $080D, variables below $C000 and $CFFF
    t = build.Target(["start_"], range(FIRST, LAST + 1), range(0xC000, 0xD000), [(CODE, 0xBFFF)], volatile=[(0xD000, 0xDFFF)],
                     entries={CODE: "start_"})
    try:
        linker = build.compile_c(a.files + [stub, HERE + "/lib.c"], t, defines=a.D, startup="start_")
    except Error as e:
        sys.exit(f"error: {e}")
    finally:
        os.remove(stub)
    m = linker.memory
    m.update(enumerate(b"\x0b\x08\x0a\x00\x9e" + str(CODE).encode() + b"\0\0\0", START))
    end = max(m)
    with open(out, "wb") as f:
        f.write(bytes([START & 255, START >> 8]) + bytes(m.get(i, 0) for i in range(START, end + 1)))
    if a.l:
        open(a.l, "w").write(linker.listing)
    print(f"{out}: {end + 1 - START} bytes, {len(linker.cells) if hasattr(linker.cells, '__len__') else linker.cells} bytes of variables")


if __name__ == "__main__":
    main()
