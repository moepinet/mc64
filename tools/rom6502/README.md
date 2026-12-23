# Our KERNAL as machine code

The KERNAL in the program consists of C functions behind an opcode that only the
emulator knows (`core/kernal.c`). This directory translates the same functions
into code for the 6502, so that a normal KERNAL ROM comes out:

    python3 tools/rom6502/build.py      # build/rom6502/kernal.rom, kernal6502.asm
    python3 tools/rom6502/mktests.py    # test programs with this KERNAL
    tools/rom6502/test.sh               # comparison with the original in roms/
    python3 tools/rom6502/similar.py    # equal byte sequences, original in roms/

It needs Python with `pycparser`. The program itself does not use the result.

- `cc6502.py`: C to an expression tree, functions are specialized for constant arguments
- `backend.py`: 6502 code for it, and a few runtime routines
- `build.py`: small optimizations, places for variables and functions, assembly
- `port.h`, `port.c`: what is different on a real processor; a function that
  waits is a simple loop there

The compiler knows the entry points of the KERNAL (`rom/kernal.asm`) and nothing
else about the original. Variables are in the 30 bytes that the original needs
for the tape recorder and RS-232.
