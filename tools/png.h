/* png.h – write PNG (RGB, 8 bit, uncompressed) */
#ifndef PNG_H
#define PNG_H

#include <stdint.h>

/* rgb: h lines × w pixels × 3 bytes. Returns 0 on success. */
int png_write_rgb(const char *path, int w, int h, const uint8_t *rgb);

#endif
