/*
 * builtin_rom.h - our own ROMs of the C64: BASIC, the KERNAL's entry points
 * (its functions are in kernal.c) and the characters. The C64 works with them
 * without any ROM files. Source: rom/, built by tools/mkroms.py.
 */
#ifndef BUILTIN_ROM_H
#define BUILTIN_ROM_H

#include <stdint.h>

extern const uint8_t builtin_basic[8192];
extern const uint8_t builtin_kernal[8192];
extern const uint8_t builtin_chargen[4096];

#endif
