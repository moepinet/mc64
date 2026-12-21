/*
 * t64.h – T64 tape images: a header, a directory and the program data of
 * one or more files. There is no tape signal in them; the emulator hands
 * the programs straight to the KERNAL's tape LOAD (device 1).
 *
 * Layout (little endian): 0 signature ("C64 tape image file",
 * "C64S tape file", ...), $20 version, $22 directory entries, $24 used
 * entries, $28 tape name (24 bytes). From $40 one 32-byte entry per file:
 * +0 type (0 = free), +1 C64 file type, +2 start, +4 end address,
 * +8 offset of the data in the image, +16 name (16 bytes).
 */
#ifndef T64_H
#define T64_H

#include <stddef.h>
#include <stdint.h>

#define T64_MAX_ENTRIES 256

typedef struct {
    uint8_t name[16];       /* PETSCII, padding (spaces, $A0, $00) removed */
    int name_len;
    uint16_t start;         /* load address */
    uint32_t offset;        /* program data in the image */
    uint32_t size;          /* bytes of program data (without load address) */
} t64_entry;

/* Directory: number of programs (>= 1), or -1 if this is not a T64 image or
 * it holds no program. Wrong end addresses (common in T64 files) are
 * corrected: the data ends at the next entry's data or the end of the image. */
int t64_dir(const uint8_t *img, size_t len, t64_entry *out, int max);

/* Tape name in ASCII, padding removed; 0 if this is not a T64 image */
int t64_tape_name(const uint8_t *img, size_t len, char *out, size_t outlen);

/* Program as the tape LOAD looks for it: empty name = first program,
 * otherwise the first one whose name starts with the given characters
 * (* and ? as on disk). Index or -1. */
int t64_find(const t64_entry *dir, int n, const uint8_t *name, int len);

#endif
