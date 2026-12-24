/*
 * dos.h - what core/dos.c finds instead of the emulator's header when it is
 * compiled for the 6502 in the drive.
 *
 * The drive has 2 KB of RAM, four of the five buffers are free. So what the
 * emulator's version keeps outside of the drive goes into them: blocks of the
 * directory and side sectors into any buffer that nobody uses, the record of a
 * relative file into a second one. Channels are only there when they are open.
 * Waiting is waiting here: the functions are loops.
 */
#ifndef DOS_H
#define DOS_H
#include <stdint.h>
#include <stddef.h>
#include <string.h>

typedef struct drive1541 { uint8_t nothing; } drive1541;

/* an open file, without its mode; fields that only relative files have are in the
 * places of those that they do not need */
typedef struct dos_channel {
    uint8_t type, buffer, track, sector, changed, last_track, last_sector, finished, fresh, replace;
    uint16_t pos;
    uint8_t end;
    uint8_t first_track, first_sector, dir_sector, dir_entry;
    uint16_t blocks;
    uint8_t length, last, grown, record_buffer;
    uint16_t record;
    int block;
} dos_channel;
#define side_track last_track
#define side_sector last_sector
#define loaded fresh
#define written replace
#define offset first_track
#pragma split dos_channel

typedef struct dos_state {
    /* serial bus; atn: bit 7 is how ATN should be */
    uint8_t atn, listening, talking, sa, opening, byte, aborted, last, kept, pending;
    /* controller */
    uint8_t sensor, settle, header[8], job, what, tries, want_track, want_sector, error, idle, stay;
    /* files */
    uint8_t result, attempts, mounted, bam_changed;
    uint8_t used[4];                    /* 1 = a channel has this buffer, 2 = it is the one for the directory, 3 = ahead */
    uint8_t ahead;                      /* number of that buffer + 1 */
    uint8_t auxb, aux_track, aux_sector, pinned;
    uint8_t dir_sector, dir_end, free_sector, free_entry;
    int8_t dir_entry;
    uint8_t t, s, t2, s2, m, c, r;
    uint16_t k, count;
    uint8_t part[6], part_len[6], parts, equals, len;
    uint8_t mode, type, record_len, replace, last_track, last_sector;
    uint8_t slot[18];                   /* 0 = closed, or 1 + place in ch */
    uint8_t n, f;                       /* the channel that everything is about now, and its slot */
    uint8_t modes[6];                   /* [0] is for all that are closed */
    dos_channel ch[5];
    uint8_t first_program, direct;      /* direct: channel 15 sends memory (M-R) */
    uint8_t *from;
    uint8_t message[36];
    uint8_t message_pos, message_end;   /* end 0: 256 */
    uint8_t line[32];
    uint8_t line_pos, line_end, listing, failed;
    uint8_t list_command[42], list_len, list_sector;
    int8_t list_entry;
} dos_state;
#endif
