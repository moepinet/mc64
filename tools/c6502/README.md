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
small versions of `stdint.h`, `stddef.h`, `stdbool.h` and `string.h`. `_Bool` (`bool`)
is a byte that holds 0 or 1: a value that goes into it is compared with 0.

    asm("lda {c}; jsr $FFD2");      a variable {c}, a field {s.field}; labels are local

- `#pragma split name`: an array of structures becomes one array per byte, with an index in X or Y;
  the members have to be numbers or pointers
- `#pragma specialize f`: one copy of the function per constant argument
- `#pragma scratch v`: a global variable that nobody needs after a function called from outside
  has ended; it shares its place with other variables like a local one
- `#pragma noinline f`, `#pragma fast f`: never copy it into its callers; no shared code in it

What the compiler cannot translate correctly it refuses with a message:

- A function that calls itself (also through other functions or through a pointer) and
  has a variable whose address is used, or an array that is passed on. Every call would
  need its own copy, and a pointer always means the same cell. Arrays that are only read
  and written by index are saved on the stack like other variables, up to 60 bytes per
  call. A pointer to a variable of the caller is fine.
- An interrupt function and the main program that both call through pointers, if the
  interrupt calls an address that it has not taken itself (a function, or one read from a
  constant table, also by way of local variables and parameters), or if it stores,
  returns or passes on such an address. The two sides have different copies of the
  functions, so an address must not get from one to the other. If only one side calls
  through pointers, there is no such limit.
- `++`, `--` of a `_Bool`, and `+=` and the like of a `_Bool` at an address that has effects.
- A copy of a whole `#pragma split` structure with an index that has effects or reads memory.
- Values of an array or a structure in a structure without braces of their own, except `{0}`.
- An array or a structure as a member of a `#pragma split` structure.

Not checked: what C leaves undefined, such as a call through a function pointer of
another type or a pointer to a local variable that is used after its function has ended.

## How it works

There is no stack for variables. The whole program is known, so every variable has a
fixed place, and variables of functions that are never active at the same time share
one. Only functions that call themselves save theirs on the processor's stack.
Functions that an interrupt calls, too, exist twice, each with its own variables. That
holds for calls through pointers as well: the interrupt has its own copies of the
functions whose address is taken, of the constant tables with these addresses and of the
cells for the parameters of such a call. The address of a local variable is never
written into another function as a constant, because the variable gets a new name when
its function is copied or put in place of a call.

A local structure whose address is not taken is one variable per member, and a copy
from or to it goes member by member; arrays in it are copied with all their bytes. The
address of the other structure is worked out once before, if it has effects or reads
something that the copy changes (`t = list[i++]`, `s = table[s.next]`).

- `front.py`: C to a tree with types (`pycparser` reads the text)
- `passes.py`: constants, copies of small functions, narrower numbers, unused parts
- `gen.py`: 6502 code for it
- `opt.py`: what the registers and flags hold, dead code, shared ends
- `link.py`: places for variables (the zero page for the busiest), equal pieces of
  code become subroutines, places for functions, assembly
- `runtime.py`: multiplication and division

## Tests

    python3 tools/c6502/test/program.py             # programs: clang against the 6502 code
    python3 tools/c6502/test/fuzz.py 1 25           # random programs 1 to 25 (both included), the same way
    python3 tools/c6502/test/interrupt.py           # an interrupt has its own memory
    echo "uint8_t int16_t uint16_t a * b" | python3 tools/c6502/test/micro.py     # one expression, many values

They need `clang` for this computer and `core/cpu6510.c`. The program that runs the 6502
code, `build/c6502/run`, is built by the tests when it is missing or older than its source
(`fuzz.runner()`); by hand:

    clang -O2 -o build/c6502/run tools/c6502/test/run.c core/cpu6510.c

- `program.py`: `program.c` (the usual patterns: results through pointers, a swap through a
  local structure, structures with arrays, recursion with pointers, tables of functions,
  `bool`) without and with interrupts, and `tables.c`. With interrupts, `handler()` of
  `program.c` runs every 7919 cycles and calls the same functions as `main()`, also through
  the same table; `main()` has to print the same.
- `fuzz.py`: random programs with arithmetic, loops, calls, and with pointers to local
  variables, local arrays, structures that are copied, results through pointers and calls
  through tables of functions. It ends with 1 if a program differs or is not compiled, and
  says how many programs were not compared because clang refused them or they ran too long.
  `fuzz.py trace seed` shows the first difference, `fuzz.py small seed` makes the program smaller.
- `interrupt.py`: the cells of an interrupt and of the rest are different ones, and the
  output is the same wherever one interrupt comes; with direct calls and with calls through
  pointers on one or both sides. It also checks that the cases named above are refused.

The random programs have no recursion and no interrupts; these are only in `program.c` and
`interrupt.py`.

The largest programs so far are the DOS of the 1541 (`tools/rom6502/dos`) and the
KERNAL with BASIC's screen editor and the tape (`tools/rom6502`).
