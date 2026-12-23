# Our own ROMs

They are part of the program: `python3 tools/mkroms.py` (or `make`) builds
`core/builtin_rom.c`, and the same as files in `build/free`. `c64cli -r builtin`
runs with them; in the apps the menu has the choice between them and the user's
own files (“C64 ROMs …”, on the Mac “Machine”).

- `basic.mac`: Microsoft's BASIC for the 6502, version 1.1 of 1978, from
  <https://github.com/microsoft/BASIC-M6502> (MIT license, see
  `LICENSE-MICROSOFT.txt`; the notice has to go along with the ROM). Our
  changes for the C64 are inside `IFN C64,<...>`, what they replace is inside
  `IFE C64,<...>`. `tools/macro10.py` is an assembler for this old format.
  Routines start at the addresses that programs know them by.
- `kernal.asm`: entry points and tables of the KERNAL. The functions are C
  code in `core/kernal.c`, opcode $02 calls them. They run only with this ROM.
- `keys.py`, `chargen.py`: keyboard tables and our own character set.

The ROM of the 1541 is `core/dos.c`: C functions like those of the KERNAL, called
by the 6502 in the drive.

`tools/rom6502` compiles the KERNAL and the DOS to 6502 machine code as well. The
program does not use that.

## Tests

- `make test` types the lines of `tests/basic.txt` and `tests/basic-disk.txt`
  and checks the screen (`tests/basic.sum`). New lines: compare with an
  original ROM first, then `build/basicdiff -w tests/basic.sum tests/basic.txt
  tests/basic-disk.txt tests/basic-drive.txt`. The same with `build/dosdiff` and
  `tests/dos*.txt` for the 1541.
- With original ROMs in `roms/`: `build/basicdiff tests/basic.txt` and
  `build/basicdiff -r 10` (random lines) compare BASIC, `tests/romdiff.c` the
  KERNAL, `make tapetest` its tape routines, `make rs232test` RS-232, `build/dosdiff tests/dos.txt` and
  `build/dosdiff -r 10` the DOS of the 1541, `tools/romsim.py` lists bytes that are equal.
