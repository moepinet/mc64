# A C compiler for the 6502

It has been written to turn our own C functions of the KERNAL and of the DOS of the
1541 into ROMs, but it compiles other programs as well:

    python3 tools/c6502/c6502.py tools/c6502/demo/demo.c -o demo.prg -l demo.asm
    build/c64cli -p demo.prg -t 'RUN\n' -s 5

It needs Python with `pycparser` and `clang` (only as preprocessor).

## The language

C11 without `float`, `double`, bit fields, `union`, variable argument lists and
structures as parameters or results. `char` is
unsigned with 8 bits, `int` has 16 bits, `long` 32 bits. Structures, pointers, arrays,
function pointers, recursion, `switch`, `goto` and first values are there; `include/` has
small versions of `stdint.h`, `stddef.h`, `stdbool.h` and `string.h`.

    asm("lda {c}; jsr $FFD2");      a variable {c}, a field {s.field}; labels are local

- `#pragma split name`: an array of structures becomes one array per byte, with an index in X or Y
- `#pragma specialize f`: one copy of the function per constant argument
- `#pragma scratch v`: a global variable that nobody needs after a function called from outside
  has ended; it shares its place with other variables like a local one
- `#pragma noinline f`, `#pragma fast f`: never copy it into its callers; no shared code in it

## How it works

There is no stack for variables. The whole program is known, so every variable has a
fixed place, and variables of functions that are never active at the same time share
one. Only functions that call themselves save theirs on the processor's stack.
Functions that an interrupt calls, too, exist twice.

- `front.py`: C to a tree with types (`pycparser` reads the text)
- `passes.py`: constants, copies of small functions, narrower numbers, unused parts
- `gen.py`: 6502 code for it
- `opt.py`: what the registers and flags hold, dead code, shared ends
- `link.py`: places for variables (the zero page for the busiest), equal pieces of
  code become subroutines, places for functions, assembly
- `runtime.py`: multiplication and division

## Tests

    python3 tools/c6502/test/program.py             # programs: clang against the 6502 code
    python3 tools/c6502/test/fuzz.py 1 25           # random programs 1 to 25, the same way
    python3 tools/c6502/test/interrupt.py           # an interrupt has its own memory

The largest programs so far are the DOS of the 1541 (`tools/rom6502/dos`) and the
KERNAL with BASIC's screen editor and the tape (`tools/rom6502`).
