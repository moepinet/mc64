/*
 * c64host.h – der C64 für eine Oberfläche (macOS-Fenster, später die
 * iOS-App).
 *
 * Ein Emulations-Thread, in der Regel der Audio-Rückruf, ruft
 * c64host_render() auf. Die Emulation läuft genau so lange, bis die
 * angeforderten Samples fertig sind: Der Ton gibt den Takt vor, Bild und
 * Ton bleiben synchron. Alle anderen Funktionen ruft die Oberfläche auf
 * (Haupt-Thread). Eine Sperre schützt den gemeinsamen Zustand; die
 * Oberfläche hält sie nur kurz.
 *
 * Tasten: Die Oberfläche meldet jede Taste mit einer eigenen Kennung
 * (z. B. dem Tastencode des Systems) und der C64-Taste. Eine Taste bleibt
 * mindestens 2 Bilder gedrückt, und vor dem nächsten Drücken derselben
 * Taste ist sie 1 Bild frei. So sieht das KERNAL (Abfrage alle 16,7 ms)
 * auch sehr schnelles Tippen. Die Ereignisse bleiben in ihrer Reihenfolge.
 */
#ifndef C64HOST_H_INCLUDED
#define C64HOST_H_INCLUDED

#include <stddef.h>
#include <stdint.h>

#include "vic6569.h"

/* Zusätze zur C64-Taste (C64K_...):
 * C64_SHIFTED (aus c64keys.h) = SHIFT erzwingen,
 * C64HOST_NOSHIFT = SHIFT des Rechners für diese Taste unterdrücken
 * (z. B. "/" kommt auf deutschen Tastaturen mit SHIFT, am C64 ohne).
 * Ohne Zusatz gilt die SHIFT-Taste des Rechners (Buchstaben, Cursor). */
#define C64HOST_NOSHIFT 0x400

/* Bild: VIC_VIEW_W × VIC_VIEW_H Pixel, je 4 Byte R, G, B, 255 */
#define C64HOST_W VIC_VIEW_W
#define C64HOST_H VIC_VIEW_H

typedef struct c64host c64host;

c64host *c64host_create(void);
void c64host_destroy(c64host *h);

/* ROMs laden und neu starten. 0 = gut, sonst steht in err, was fehlt. */
int c64host_load_roms(c64host *h, const char *dir, char *err, size_t errlen);

/* Emulations-Thread: läuft, bis n Samples (44,1 kHz, mono, -1..1) fertig
 * sind. out darf NULL sein (ohne Tonausgabe). Gibt n zurück. */
int c64host_render(c64host *h, float *out, int n);

/* Oberfläche: Tasten, SHIFT des Rechners, RESTORE */
void c64host_key(c64host *h, int id, int key, int down);
void c64host_shift(c64host *h, int down);
void c64host_restore(c64host *h, int down);
void c64host_release_all(c64host *h);   /* z. B. wenn das Fenster den Fokus verliert */

void c64host_reset(c64host *h);         /* Aus- und wieder Einschalten */

/* Text tippen (UTF-8; Zeilenende = RETURN, £ = Pfund). Gibt die Zahl der
 * übernommenen Tasten zurück. */
int c64host_paste(c64host *h, const char *utf8);

/* .prg laden, sobald READY. auf dem Schirm steht; mit run = 1 und
 * BASIC-Startadresse wird danach RUN getippt. 0 = angenommen, -1 = zu kurz. */
int c64host_load_prg(c64host *h, const uint8_t *data, size_t len, int run);

/* Neuestes fertiges Bild; bleibt gültig bis zum nächsten Aufruf. seq zählt
 * die Bilder (0 = noch keins). */
const uint8_t *c64host_frame(c64host *h, uint64_t *seq);

/* Diskette in Laufwerk 8 (.d64, wird kopiert). Mit autostart = 1 wird nach
 * READY. LOAD"*",8,1 und RUN getippt. 0 = gut, -1 = kein gültiges Abbild. */
int c64host_insert_disk(c64host *h, const uint8_t *data, size_t len, int autostart);
int c64host_new_disk(c64host *h, const char *name);   /* leere Diskette */
void c64host_eject_disk(c64host *h);
int c64host_disk_name(c64host *h, char *out, size_t len);   /* 0 = keine Diskette */

/* Nach SAVE geändertes Abbild (malloc, zum Zurückschreiben in die Datei)
 * oder NULL, wenn sich nichts geändert hat. */
uint8_t *c64host_take_dirty_disk(c64host *h, size_t *len);

/* Ergebnis des letzten SAVE (einmal abholen): 0 = keins, 1 = gespeichert,
 * -1 = Diskette voll, -2 = Name ungültig */
int c64host_disk_event(c64host *h);

/* Joystick in Port 1 oder 2: C64_JOY_UP | ... | C64_JOY_FIRE */
void c64host_joystick(c64host *h, int port, int bits);

/* SID-Chip: 6581 (SID_6581, Vorgabe) oder 8580 (SID_8580); bleibt über
 * Reset und Spielstände hinweg */
void c64host_sid_model(c64host *h, int model);

/* Spielstand (ohne ROMs und Diskette): malloc-Puffer bzw. laden.
 * Laden: 0 = gut, -1 = passt nicht zu dieser Programmversion. */
uint8_t *c64host_snapshot_save(c64host *h, size_t *len);
int c64host_snapshot_load(c64host *h, const uint8_t *data, size_t len);

/* SID-Musikdatei (.sid) abspielen, Lied 1..n (0 = Startlied). Beim ersten
 * Mal startet der C64 neu und spielt nach READY.; läuft schon eine
 * SID-Datei, wechselt das Lied sofort. 0 = gut, -1 = keine SID-Datei. */
int c64host_play_sid(c64host *h, const uint8_t *data, size_t len, int song);

int c64host_ready(c64host *h);          /* READY. steht auf dem Schirm */
uint8_t c64host_ram(c64host *h, uint16_t addr);   /* RAM ohne ROM/I/O (Tests, Fehlersuche) */
uint64_t c64host_frames(c64host *h);    /* emulierte Bilder seit dem Start */

/* Bildschirm als Text: 25 Zeilen à 40 Zeichen mit '\n', ASCII.
 * out braucht 25 * 41 + 1 Byte. */
void c64host_screen_text(c64host *h, char *out, size_t len);

#endif
