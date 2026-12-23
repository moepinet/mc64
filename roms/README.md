# ROMs

Put your own C64 ROMs here. They are copyrighted and never go into the
repo (see `.gitignore`).

| ROM     | Size       | File names that are found                               |
|---------|------------|---------------------------------------------------------|
| BASIC   | 8192 bytes | `basic`, `basic.rom`, `basic.bin`, `basic.901226-01.bin` |
| KERNAL  | 8192 bytes | `kernal`, `kernal.rom`, `kernal.bin`, `kernal.901227-03.bin` |
| CHARGEN | 4096 bytes | `chargen`, `chargen.rom`, `chargen.bin`, `char.bin`, `characters.901225-01.bin` |
| 1541 DOS (optional) | 16384 bytes | `1541.rom`, `1541.bin`, `dos1541`, `dos1541.bin`, `d1541II`, `1541-II.bin`, `251968-03.bin`, or `325302-01.bin` + `901229-06.bin` (two 8 KB chips), or any 16 KB file holding "CBM DOS V2" (the C with bit 7 set) |

The 1541 ROM is only needed for the real drive ("Real 1541 floppy (original speed)" in the menu,
`c64cli -1`); without it the fast drive loads straight from the image. With it the fast drive hands
over to the real one by itself when a program needs that (GEOS, own fast loaders, writing files).

On startup `build/c64cli` reports whether it recognizes the original ROMs (CRC32).
