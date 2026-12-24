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
  `build/basicdiff -r 10` (random lines) compare BASIC, `build/romdiff` the
  KERNAL (the parts are listed in `tests/romdiff.c`; without arguments only the
  keyboard and the screen), `make tapetest` its tape routines, `make rs232test`
  RS-232, `build/dosdiff tests/dos.txt` and `build/dosdiff -r 10` the DOS of the
  1541, `tools/romsim.py` lists bytes that are equal.

## Known differences from the original

Everything else that the tests compare is the same. If a program needs one of
these cases, please report it.

KERNAL:

- The original shifts the first byte that it receives over RS-232 by one bit. At
  2400 baud, it misreads a bit now and then. If the line is interrupted during a
  byte with fewer than 8 bits, it mostly reports a wrong stop bit.
- Ours reads tapes with a larger deviation from the right speed.
- If the drive has already ended a signal, the original can wait for it forever.
  Ours stops after 0.1 s.
- The clock TI loses fewer ticks while a file is loaded.
- After CLOSE of a file that is not open, X is 0 instead of $FF; after an OPEN of
  the screen (device 3), A is 0.
- Programs switch the STOP key off with an address in the middle of a routine in
  its vector ($0328). Ours has such entries at $F6E1, $F6EA, and $F6EF. Ten others
  between $F6DF and $F6FC work only with the original.

DOS of the 1541:

- More files can be open at the same time, also two relative ones.
- After some errors (a copy of a missing file, an OPEN with a secondary address
  that is still in use), the original does not release a buffer until it is
  switched off. Later it can mix up open files or report 70, 71, or 74.
- C (copy) closes other open files in the original, and their data is lost.
- An OPEN directly after a directory listing uses the name of the listing in the
  original. A listing can show an old block of the directory, and it ends early if
  other commands come in between.
- A missing file without a drive number: the original sometimes looks for it on a
  second drive, which the 1541 does not have, and reports 74 instead of 62.
- `OPEN 2,8,2,"$"` as the first access after switching on gives 29 in the original.
- The original sometimes writes a wrong number of free blocks for one track to the
  disk, for example after a new relative file that needs another block for the
  directory. The next write corrects it.
- Relative files: behind the last byte that is not zero, the original sends zeros
  and goes on into the next records. It can lose records if a program sends the
  position only once before it writes, and blocks if the disk is nearly full.
- After a change of the disk, `LOAD"*"` loads the first program of the new disk.
  The original looks for the last program of the old one.
- After NEW with another ID failed on a protected disk, S (scratch) gives 26
  instead of 29.
