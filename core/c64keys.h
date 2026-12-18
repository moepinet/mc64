/*
 * c64keys.h – Text in Tastendrücke übersetzen und im Takt der Bilder
 * "tippen". Für Kommandozeile, Einfügen von Text und später die iOS-App.
 */
#ifndef C64KEYS_H
#define C64KEYS_H

#include "c64.h"

/* Taste mit SHIFT */
#define C64_SHIFTED 0x100
/* keine Taste, nur 1 s warten (z. B. bis ein Programm fertig ist; der
 * Tastaturpuffer des C64 fasst nur 10 Zeichen) */
#define C64_TYPER_PAUSE 0x200

/* ASCII -> Taste (C64K_... | C64_SHIFTED) oder -1. Buchstaben beider
 * Schreibweisen ergeben die ungeshiftete Taste (Großbuchstaben am C64). */
int c64_ascii_key(int ch);

typedef struct c64_typer {
    uint16_t q[2048];
    int head, tail;
    int frames;          /* Restdauer der aktuellen Phase in Bildern */
    int pressed;         /* aktuell gedrückte Taste oder -1 */
} c64_typer;

void typer_init(c64_typer *t);
int typer_push_key(c64_typer *t, int key);          /* 0 = Puffer voll */
int typer_push_text(c64_typer *t, const char *s);   /* Anzahl übernommener Tasten */
int typer_busy(const c64_typer *t);

/* Einmal pro Bild (20 ms) aufrufen: Taste 2 Bilder halten, 1 Bild loslassen. */
void typer_frame(c64_typer *t, c64 *m);

#endif
