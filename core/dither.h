/*
 * dither.h – mixed colors for dithered areas.
 *
 * The C64 has 16 colors; games get more by alternating two of them pixel by
 * pixel like a checkerboard. An old TV blurred that into one color, a sharp
 * screen shows the dots. This finds the checkerboards in a finished picture
 * and mixes only there; everything else stays exactly as it is.
 */
#ifndef DITHER_H
#define DITHER_H

#include <stdint.h>

/* Picture of at most DITHER_MAX_W x DITHER_MAX_H pixels, 4 bytes each (R, G,
 * B, anything). The copy in out has byte 4 = 255 for unchanged pixels and 0
 * for mixed ones. Returns the number of mixed pixels. */
#define DITHER_MAX_W 384
#define DITHER_MAX_H 272
int dither_mix(const uint8_t *in, uint8_t *out, int w, int h);

#endif
