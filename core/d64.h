/*
 * d64.h – Diskettenabbild der 1541 (.d64).
 *
 * Aufbau: 35 (oder 40) Spuren, Spur 1–17 mit 21 Sektoren, 18–24 mit 19,
 * 25–30 mit 18, ab 31 mit 17; ein Sektor = 256 Byte. Spur 18 Sektor 0 ist
 * die BAM (Belegung, Diskname, ID), ab Sektor 1 folgt das Verzeichnis mit
 * 8 Einträgen à 32 Byte pro Sektor. Dateien sind Sektorketten: Byte 0/1 =
 * nächste Spur/Sektor; Spur 0 heißt letzter Sektor, Byte 1 ist dann der
 * Index des letzten belegten Bytes.
 *
 * Namen sind PETSCII, aufgefüllt mit $A0.
 */
#ifndef D64_H
#define D64_H

#include <stddef.h>
#include <stdint.h>

#define D64_SIZE_35      174848   /* 683 Sektoren */
#define D64_SIZE_35_ERR  175531   /* mit Fehlerbytes */
#define D64_SIZE_40      196608   /* 768 Sektoren */
#define D64_SIZE_40_ERR  197376

enum { D64_DEL = 0, D64_SEQ = 1, D64_PRG = 2, D64_USR = 3, D64_REL = 4 };

typedef struct d64 {
    uint8_t *data;      /* ganzes Abbild (eigene Kopie) */
    size_t size;
    int tracks;         /* 35 oder 40 */
    int dirty;          /* seit dem Laden verändert (SAVE) */
} d64;

typedef struct d64_entry {
    uint8_t type;       /* Rohwert: Bit 7 = geschlossen, Bit 6 = geschützt, Bits 0-2 = Art */
    uint8_t name[16];   /* ohne $A0-Füllung */
    int namelen;
    uint16_t blocks;
    uint8_t track, sector;          /* erster Sektor der Datei */
    uint8_t dir_track, dir_sector;  /* wo der Eintrag steht */
    uint8_t dir_index;
} d64_entry;

/* Abbild übernehmen (wird kopiert). 0 = gut, -1 = unbekannte Größe. */
int d64_open(d64 *d, const uint8_t *img, size_t len);

/* leere, formatierte Diskette (35 Spuren); name und id in ASCII */
int d64_format(d64 *d, const char *name, const char *id);

void d64_free(d64 *d);

/* Verzeichnis lesen: Anzahl der Einträge (höchstens max) */
int d64_dir(const d64 *d, d64_entry *out, int max);

/* Datei nach Muster suchen (PETSCII; '*' = Rest beliebig, '?' = ein
 * beliebiges Zeichen; "0:" und ",P" werden entfernt). 0 = gefunden. */
int d64_find(const d64 *d, const uint8_t *pattern, int len, d64_entry *e);

/* Dateiinhalt (bei PRG mit 2 Byte Ladeadresse); malloc, NULL bei Fehler */
uint8_t *d64_read_file(const d64 *d, const d64_entry *e, size_t *len);

/* Verzeichnis als BASIC-Programm (wie LOAD"$",8), Ladeadresse $0401 */
uint8_t *d64_dir_program(const d64 *d, size_t *len);

/* PRG speichern; eine Datei gleichen Namens wird ersetzt ("@0:" ist
 * erlaubt). 0 = gut, -1 = Diskette voll, -2 = ungültiger Name. */
int d64_save(d64 *d, const uint8_t *name, int namelen, const uint8_t *data, size_t len);

int d64_blocks_free(const d64 *d);

/* Diskname als ASCII (für die Oberfläche), out mindestens 17 Byte */
void d64_disk_name(const d64 *d, char *out);

#endif
