/*
 * gcr.h – a disk as the 1541's read/write head sees it: GCR bit streams.
 *
 * Each track holds its sectors as on a disk formatted by the 1541: SYNC
 * (5 bytes $FF), header block ($08, checksum, sector, track, ID2, ID1,
 * $0F, $0F) in GCR (10 bytes), 9 gap bytes $55, SYNC, data block ($07,
 * 256 data bytes, checksum, $00, $00) in GCR (325 bytes), then a gap up to
 * the track's length. 4 bits become 5 (at most two zeros in a row, never
 * ten ones, so a SYNC can be told apart). Speed zones: tracks 1-17 with
 * 7692 bytes per revolution, 18-24 with 7142, 25-30 with 6666, from 31 on
 * 6250.
 *
 * Half tracks: index h = 2 * (track - 1) is the track itself, odd indexes
 * lie between two tracks and are empty (no flux changes).
 *
 * Error bytes of a .d64 (one per sector) are written as the errors they
 * stand for: 20 no header, 21 no SYNC on the whole track, 22 wrong data
 * block mark, 23 wrong data checksum, 27 wrong header checksum, 29 other ID.
 */
#ifndef GCR_H
#define GCR_H

#include <stddef.h>
#include <stdint.h>

#include "d64.h"

#define GCR_HALFTRACKS 84
#define GCR_TRACK_MAX  8000     /* bytes; the longest track has 7692 */

typedef struct gcr_disk {
    uint8_t data[GCR_HALFTRACKS][GCR_TRACK_MAX];
    uint16_t len[GCR_HALFTRACKS];   /* bytes on the half track, 0 = empty */
    uint8_t dirty[GCR_HALFTRACKS];  /* written by the drive since the last decode */
} gcr_disk;

int gcr_zone(int track);            /* 3 = fastest (tracks 1-17) ... 0 */
int gcr_track_bytes(int track);     /* length of a formatted track */

/* 5 GCR bytes from 4 plain bytes and back (-1: invalid GCR code) */
void gcr_encode4(const uint8_t in[4], uint8_t out[5]);
int gcr_decode5(const uint8_t in[5], uint8_t out[4]);

/* Write all tracks of the image (with its error bytes, if any). */
void gcr_from_d64(gcr_disk *g, const d64 *d);

/* Read the sectors of one track (1-42) back into the image. Returns the
 * number of sectors found intact; the others stay as they were. */
int gcr_to_d64(const gcr_disk *g, d64 *d, int track);

#endif
