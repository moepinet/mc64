/*
 * psid.h – play SID music files (.sid, PSID/RSID, e.g. from the HVSC).
 *
 * Header (big endian): "PSID"/"RSID", version, data offset, load, init and
 * play address, number of songs, start song, speed bits (0 = 50 Hz via the
 * raster IRQ, 1 = CIA timer), name, author, release year.
 *
 * Flow: the data goes into RAM, a small driver calls init with the song
 * number and then play from an interrupt. The C64 must have booted to
 * READY. beforehand (KERNAL set up).
 */
#ifndef PSID_H
#define PSID_H

#include <stddef.h>
#include <stdint.h>

#include "c64.h"

typedef struct psid_info {
    char name[33], author[33], released[33];   /* ASCII */
    int version, rsid;
    int songs, start_song;                      /* songs counted from 1 */
    uint32_t speed;                             /* bit n: song n+1 uses the CIA timer */
    uint16_t load, end, init, play;             /* end exclusive */
    int basic;                                  /* RSID with BASIC program (not supported) */
    int ntsc;                                   /* made for the American C64 only */
} psid_info;

/* Read the header. 0 = ok, -1 = not a SID file. */
int psid_parse(const uint8_t *data, size_t len, psid_info *info);

/* Start a song (song 1..songs, 0 = start song). Can be called repeatedly to
 * switch songs. 0 = ok, -1 = file does not fit. */
int c64_play_psid(c64 *m, const uint8_t *data, size_t len, int song);

#endif
