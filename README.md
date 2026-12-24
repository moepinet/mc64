# mC64

An emulator of the Commodore 64 with its floppy drive 1541 and its tape recorder.
The core is portable C11; the apps for macOS and iOS (moepC64) are written in Swift.

It needs no ROM files: a BASIC, a KERNAL, a character set, and a DOS for the 1541
are part of the program (see [rom/README.md](rom/README.md)). BASIC comes from the
source code that Microsoft published under the MIT license, everything else is our
own. If you have the original ROMs, you can use them as well
(see [roms/README.md](roms/README.md)). They are not part of this repository.

## Build

    make                # the core, the command line version build/c64cli, the tests
    make test           # all tests that need no original ROMs
    make mac            # build/moepC64.app
    make ios            # the iOS app for the simulator, needs Xcode

    build/c64cli -r builtin -t 'PRINT "HELLO"\n'

## Directories

- `core/`: the emulator: processor, video, sound, floppy drive, tape recorder, and
  the functions of our KERNAL (`kernal.c`) and our DOS (`dos.c`)
- `rom/`, `roms/`: our own ROMs, and the place for original ones
- `mac/`, `ios/`, `shared/`: the apps, `demo/`: the program that they start with
- `tests/`: tests, and programs that compare our ROMs with original ones
- `tools/`: the command line version (`c64cli.c`), generators, `c6502` (a small C compiler for the 6502), and `rom6502`
  (our KERNAL and our DOS as normal ROMs)

## License

MIT, see [LICENSE](LICENSE). The notice for Microsoft's BASIC is in
[rom/LICENSE-MICROSOFT.txt](rom/LICENSE-MICROSOFT.txt).
