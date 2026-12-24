# Our KERNAL and our DOS as machine code

The KERNAL in the program consists of C functions behind an opcode that only the
emulator knows (`core/kernal.c`), and so does the DOS of the 1541 (`core/dos.c`).
This directory compiles the same functions for the 6502 (`tools/c6502`), so that
normal ROMs come out:

    python3 tools/mkroms.py             # first of all: the ROMs of the program (make does it as well)
    python3 tools/rom6502/build.py      # build/rom6502/kernal.rom, kernal6502.asm
    python3 tools/rom6502/mktests.py    # test programs with this KERNAL
    tools/rom6502/test.sh               # comparison with the original in roms/, also tape and RS-232
                                        # (after dos/build.py also LOAD with both of our ROMs)
    python3 tools/rom6502/dos/build.py  # build/rom6502/dos1541.rom, dos1541.asm
    build/dosdiff -m build/rom6502/dos1541.rom tests/dos.txt
    python3 tools/rom6502/similar.py    # equal byte sequences, originals in roms/

It needs Python with `pycparser`. The program itself does not use the result.

- `build.py`: takes the functions out of `core/kernal.c`, compiles them with
  `port.c`, adds the fixed entry points and writes the ROM
- `port.c`: what is different on a real processor: registers and stack, waiting,
  the pulses of the tape and of RS-232, and shorter versions of many functions, as
  the ROM has room for 6492 bytes, including the unused end of BASIC below $E4F0
- `dos/`: the same for the DOS

The compiler knows the entry points (`rom/kernal.asm`) and nothing else about the
originals. The variables of the KERNAL are in cells that the original uses mainly
for the tape recorder. The functions for the tape also use the cells of RS-232,
which is switched off while the tape runs.
