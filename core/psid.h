/*
 * psid.h – SID-Musikdateien (.sid, PSID/RSID, z. B. aus der HVSC) abspielen.
 *
 * Kopf (Big Endian): "PSID"/"RSID", Version, Datenbeginn, Lade-, Init- und
 * Play-Adresse, Zahl der Lieder, Startlied, Tempo-Bits (0 = 50 Hz über den
 * Raster-IRQ, 1 = CIA-Timer), Name, Autor, Erscheinungsjahr.
 *
 * Ablauf: Die Daten kommen ins RAM, ein kleiner Treiber ruft Init mit der
 * Liednummer auf und danach Play aus einem Interrupt. Der C64 muss vorher
 * bis READY. gestartet sein (KERNAL eingerichtet).
 */
#ifndef PSID_H
#define PSID_H

#include <stddef.h>
#include <stdint.h>

#include "c64.h"

typedef struct psid_info {
    char name[33], author[33], released[33];   /* ASCII */
    int version, rsid;
    int songs, start_song;                      /* Lieder ab 1 */
    uint32_t speed;                             /* Bit n: Lied n+1 über CIA-Timer */
    uint16_t load, end, init, play;             /* end exklusiv */
    int basic;                                  /* RSID mit BASIC-Programm (nicht unterstützt) */
} psid_info;

/* Kopf lesen. 0 = gut, -1 = keine SID-Datei. */
int psid_parse(const uint8_t *data, size_t len, psid_info *info);

/* Lied starten (song 1..songs, 0 = Startlied). Mehrfach aufrufbar zum
 * Wechseln des Liedes. 0 = gut, -1 = Datei passt nicht. */
int c64_play_psid(c64 *m, const uint8_t *data, size_t len, int song);

#endif
