/*
 * datasette.h - the tape recorder with TAP images.
 *
 * A tape is a row of pulses. A TAP file has 20 bytes in front ("C64-TAPE-RAW",
 * version, three bytes 0, length of the rest) and then one byte per pulse: the
 * time between two falling edges on the read line in units of 8 cycles. 0 is a
 * longer time: in version 1 three bytes with the number of cycles follow, in
 * version 0 nothing does.
 *
 * The C64 sees two lines: SENSE (a key is down) and READ. It drives two: MOTOR
 * and WRITE.
 */
#ifndef DATASETTE_H
#define DATASETTE_H

#include <stddef.h>
#include <stdint.h>

enum { TAPE_STOP, TAPE_PLAY, TAPE_RECORD };

typedef struct datasette {
    uint8_t *tap;           /* the file: [0, pos) behind the head, [old, len) in front of it */
    size_t pos, old, len, size;
    uint8_t button;
    uint8_t write;          /* level of the WRITE line in the last cycle */
    uint8_t changed;        /* something has been recorded */
    uint32_t left;          /* play: cycles until the next pulse ends, 0 = none has begun */
    uint32_t since;         /* record: cycles since the last falling edge, */
    uint32_t over;          /* and how much of them has not been taken from the old tape */
    uint64_t moved;         /* cycles from the begin of the tape, as a counter */
} datasette;

/* tap = NULL: an empty tape. 0 = fine, -1 = not a TAP file, -2 = no memory. The
 * structure has to be zero before the first call. */
int datasette_insert(datasette *t, const uint8_t *tap, size_t len);
void datasette_eject(datasette *t);

/* A key goes down; it stays there until the next one */
void datasette_button(datasette *t, int button);

/* To the begin of the tape; it stops */
void datasette_rewind(datasette *t);

/* The tape as a TAP file, valid until the next call of a function here */
const uint8_t *datasette_file(datasette *t, size_t *len);

/* One cycle with the levels the C64 puts on the lines; 1 = falling edge on READ */
int datasette_tick(datasette *t, int motor_on, int write);

#endif
