# C64-Emulator fürs iPhone – Plan

Ziel: ein eigener C64-Emulator (PAL) fürs iPhone, ohne Kosten und ohne Werbung.
Der Kern ist portables C (C11) ohne Abhängigkeiten; die App kommt später in Swift/SwiftUI.

## Grundregeln

- ROMs (BASIC, KERNAL, CHARGEN) sind urheberrechtlich geschützt. Jeder legt seine
  eigenen Dateien nach `roms/`. Sie kommen nie ins Repo und werden nie weitergegeben.
- Fremde Testprogramme (z. B. Klaus Dormanns Funktionstest, GPL-3.0) liegen nur lokal
  in `tests/ext/` und kommen nicht ins Repo.
- Takt: PAL, 985 248 Hz. Alle Bausteine werden pro CPU-Takt weitergeschaltet.

## Etappen (jede für sich nutzbar)

1. **CPU und Speicher.** 6510 mit allen offiziellen Befehlen, taktgenau: ein Aufruf =
   ein Takt = ein Buszugriff, auch die Blindzugriffe; RDY und IRQ/NMI wie beim
   Original. Illegale Opcodes später. Speicher mit Banking über `$00`/`$01`, ROMs laden.
   Kommandozeilenprogramm auf dem Mac startet bis `READY.` und gibt den
   Bildschirmspeicher (`$0400`) als Text aus.
   Fertig, wenn Dormanns „6502 functional test“ durchläuft und `READY.` erscheint.
2. **CIA 1/2 und Tastatur.** Timer, Interrupts, Tastaturmatrix; BASIC bedienbar
   (Eingabe auf der Kommandozeile), `.prg` laden.
3. **VIC-II** nach Christian Bauers Beschreibung „The MOS 6567/6569 video controller
   (VIC-II)“: Textmodus, Bitmap, Sprites, Raster-Interrupts, Badlines,
   PAL 63 Takte × 312 Zeilen. Ausgabe zuerst als Bilddatei.
4. **SID.** Zuerst eine einfache eigene Fassung: drei Stimmen, Wellenformen, ADSR.
   reSID nur mit Zustimmung (GPL).
5. **Disketten und Spiele.** `.d64` laden (zuerst Schnelllader ohne 1541-Emulation),
   Joystick, Spielstände (Snapshots).
6. **iOS-App** in Swift/SwiftUI: Metal-Anzeige, Bildschirmtastatur,
   Bluetooth-Tastatur und Gamepad, Dateien über die Dateien-App.
   Xcode gibt es erst auf dem moeppro (Umzug am 20.12.2026); bis dahin nur der Kern
   in C mit clang auf dem moepair.

## Stand (18.12.2026)

- Etappe 1 fertig (Commit 0ad63d6): CPU mit Takttabelle, Interrupt-/RDY-Tests und
  Dormann-Test; mit den Original-ROMs erscheint `READY.`.
- Etappe 2 fertig (Commit 1f5820c): CIA 1/2 (Timer, Interrupts, TOD-Uhr, Ports),
  Tastaturmatrix, Joystick-Leitungen, RESTORE (NMI). BASIC ist über die
  Kommandozeile bedienbar, `.prg` wird direkt in den Speicher geladen. Offen: feine
  CIA-Grenzfälle gegen Wolfgang Lorenz' Testsuite prüfen (braucht Download und
  Zustimmung, sinnvoll ab Etappe 5); das Schieberegister kann nur senden.
- Etappe 3 fertig (Commit 6285a35): VIC-II (6569) nach Bauer, taktgenau: Badlines und Sprite-DMA
  halten die CPU über BA an, Rand-Flipflops, alle Grafikmodi, Sprites mit
  Vergrößerung, Priorität und Kollisionen, Raster-IRQ. Ausgabe als PNG.
  Abweichung von Bauers Regel 7: die Sprite-Anzeige endet erst in Takt 58.
  Offen: Lightpen, NTSC (6567), Feinheiten wie die ersten drei c-Zugriffe einer
  mitten in der Zeile erzwungenen Badline ($FF), Pixelverzögerung bei
  Farbregisterwechseln; Rahmentricks (Rand öffnen, FLI) noch ungetestet.
- Etappe 4 fertig: eigener einfacher SID (kein reSID): drei Stimmen mit Dreieck,
  Sägezahn, Rechteck, Rauschen, Sync, Ringmodulation, ADSR mit den Zeiten des
  Datenblatts (inkl. ADSR-Fehler), Filter (Tief-/Band-/Hochpass, Resonanz),
  Digis über die Lautstärke; Ausgabe 44,1 kHz, WAV über `c64cli -w`.
  Vereinfacht: kombinierte Wellenformen als UND, Filterkurve linear (eher 8580),
  keine Unterscheidung 6581/8580, Ton in `-i` noch nicht hörbar (dafür im Fenster).
- Zwischenschritt macOS-Fenster (vor Etappe 6, ohne Xcode): `core/c64host.[ch]` ist
  die Schicht für jede Oberfläche, auch die spätere iOS-App. Der Audio-Rückruf
  (AVAudioEngine) treibt die Emulation, so bleiben Bild und Ton synchron (50 Bilder/s).
  Tasten bleiben mindestens 2 Bilder gedrückt, damit das KERNAL auch schnelles Tippen
  sieht. Die App `build/C64.app` (Swift, AppKit, gebaut mit swiftc aus den Command
  Line Tools) zeigt das Bild ohne Glättung, nimmt die Tastatur nach Zeichen an,
  spielt den Ton und lädt `.prg` (Menü, Ziehen aufs Fenster). Ohne Tonausgabe
  übernimmt ein Zeitgeber den Takt.
- Nächste Etappe: 5 (.d64, Joystick, Spielstände).

## Aufbau

- `core/cpu6510.[ch]` – CPU, ein Takt pro `cpu_tick()`.
- `core/cia6526.[ch]` – CIA 6526, ein Takt pro `cia_tick()`.
- `core/vic6569.[ch]` – VIC-II, ein Takt pro `vic_tick()`, Bildspeicher 504 × 312.
- `core/sid6581.[ch]` – SID, ein Takt pro `sid_tick()`, Samples im Ringpuffer.
- `core/c64.[ch]` – Speicher, Banking, ROMs, Tastatur, `.prg`.
- `core/c64keys.[ch]` – Text in Tastendrücke übersetzen und im Bildtakt tippen.
- `core/c64host.[ch]` – Schicht für Oberflächen: Takt über den Ton, Tasten, Bild (RGBA).
- `mac/` – macOS-Fenster in Swift (`main.swift`, `C64View.swift`, `Audio.swift`).
- `tools/c64cli.c` – Kommandozeilenprogramm; `tools/png.c` – PNG ohne Bibliotheken.
- `tests/` – eigene Tests; `tests/ext/` – fremde Testdateien (nicht im Repo).

## Benutzung

    make                                # baut build/c64cli und die Tests
    make test                           # CPU, Dormann (tests/ext/), CIA, VIC, SID, Oberflächen-Schicht, BASIC
    make mac                            # baut build/C64.app (macOS-Fenster)
    open build/C64.app                  # startet den C64 im Fenster
    make mactest                        # Fenster-Selbsttest: tippt, prüft die Ausgabe, speichert build/fenster.png
    build/c64cli                        # startet bis READY., gibt den Bildschirm aus
    build/c64cli -t 'PRINT 2+3\n'       # tippt Text (\n = RETURN, \e = RUN/STOP, \w = 1 s warten)
    build/c64cli -p spiel.prg -t 'RUN\n' # lädt ein .prg und startet es
    build/c64cli -o bild.png            # speichert am Ende das Bild (384 × 272)
    build/c64cli -w ton.wav             # speichert den Ton (anhören: afplay ton.wav)
    build/c64cli -i                     # interaktiv in Echtzeit im Terminal
                                        # (Esc = RUN/STOP, Strg-R = RESTORE, Strg-C = Ende)

### Tasten im Fenster

Die Tasten gelten nach Zeichen: Was die eigene Tastatur erzeugt, erscheint am C64
(`"` liegt auf der deutschen Tastatur auf SHIFT+2, `@` auf Option+L).

| Mac                     | C64                                   |
|-------------------------|---------------------------------------|
| Esc                     | RUN/STOP                              |
| Tab                     | CTRL                                  |
| ctrl                    | Commodore-Taste (mit SHIFT: Zeichensatz umschalten) |
| ⌫ / SHIFT+⌫             | DEL / INST                            |
| fn+← (Pos1)             | CLR/HOME (mit SHIFT: Bildschirm löschen) |
| Pfeiltasten             | Cursor                                |
| F1–F8                   | F1–F8                                 |
| fn+↑ (Bild auf) oder ⌘R | RESTORE                               |
| ⌘.                      | RUN/STOP + RESTORE                    |
| ⇧⌘R                     | Reset (Aus und Ein)                   |
| ⌘V                      | Text aus der Zwischenablage tippen    |
| ⌘O oder Datei ziehen    | `.prg` laden und starten              |
| ⌃⌘F                     | Vollbild                              |
