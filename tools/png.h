/* png.h – PNG schreiben (RGB, 8 Bit, unkomprimiert) */
#ifndef PNG_H
#define PNG_H

#include <stdint.h>

/* rgb: h Zeilen × w Pixel × 3 Byte. Gibt 0 bei Erfolg zurück. */
int png_write_rgb(const char *path, int w, int h, const uint8_t *rgb);

#endif
