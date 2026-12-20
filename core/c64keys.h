/*
 * c64keys.h – translate text into key presses and "type" them at the pace
 * of the frames. For the command line, pasting text and later the iOS app.
 */
#ifndef C64KEYS_H
#define C64KEYS_H

#include "c64.h"

/* Key with SHIFT */
#define C64_SHIFTED 0x100
/* no key, just wait 1 s (e.g. until a program has finished; the C64's
 * keyboard buffer holds only 10 characters) */
#define C64_TYPER_PAUSE 0x200

/* ASCII -> key (C64K_... | C64_SHIFTED) or -1. Letters of both cases
 * yield the unshifted key (uppercase letters on the C64). */
int c64_ascii_key(int ch);

typedef struct c64_typer {
    uint16_t q[2048];
    int head, tail;
    int frames;          /* remaining duration of the current phase, in frames */
    int pressed;         /* currently pressed key or -1 */
} c64_typer;

void typer_init(c64_typer *t);
int typer_push_key(c64_typer *t, int key);          /* 0 = buffer full */
int typer_push_text(c64_typer *t, const char *s);   /* number of keys accepted */
int typer_busy(const c64_typer *t);

/* Call once per frame (20 ms): hold the key for 2 frames, release for 1 frame. */
void typer_frame(c64_typer *t, c64 *m);

#endif
