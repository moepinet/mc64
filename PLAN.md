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
6. **iOS-App** in Swift/SwiftUI: Anzeige, Bildschirmtastatur,
   Bluetooth-Tastatur und Gamepad, Dateien über die Dateien-App.
   Xcode 27.3 mit iOS-SDK ist auch auf dem moepair installiert (`xcode-select` zeigt
   dort auf die Command Line Tools; das Makefile ruft Xcode direkt auf).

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
  übernimmt ein Zeitgeber den Takt. (Commit 9c3683f, zusammen mit Etappe 4.)
- Etappe 5 fertig: `core/d64.[ch]` liest und schreibt `.d64` (35 und 40 Spuren),
  Verzeichnis, Muster (`*`, `?`), Verzeichnis als BASIC-Programm für `LOAD"$",8`.
  Laufwerk 8 ohne 1541-Emulation: Fallen in der KERNAL-Routine LOAD ($F4C4) und
  SAVE ($F605) laden bzw. speichern sofort über das Abbild; „SEARCHING FOR“,
  „LOADING“, „SAVING“, `?FILE NOT FOUND` und VERIFY verhalten sich wie gewohnt.
  Nur beim Original-KERNAL (Bytes werden geprüft). Autostart: `LOAD"*",8,1` und
  `RUN`. Joystick über Pfeiltasten + ⌥ oder Gamepad (GameController), Port 1/2.
  Spielstände: ganzer Zustand ohne ROMs und Diskette, mit Kopf (Größe, Version).
  Offen: echte 1541-Emulation für Spiele mit eigenem Schnelllader und für
  OPEN/GET/PRINT# auf Gerät 8 (bisher `?DEVICE NOT PRESENT`); SAVE ersetzt eine
  vorhandene Datei gleichen Namens (die echte 1541 nur mit `@0:`); Spielstände sind
  nur mit derselben Programmversion lesbar; Gamepad ungetestet (keins vorhanden).
  (Commit 2012b07.)
- Etappe 6 begonnen: Xcode-Projekt `ios/C64.xcodeproj` (Ordner werden automatisch
  übernommen: `ios/C64`, `core`, `shared`). Gemeinsamer Swift-Code für Mac und iPhone
  in `shared/` (Ton und Takt, Joystick/Gamepad, Bild, Tastenzuordnung). App: Bild ohne
  Glättung, Bildschirmtastatur (iPhone-Tastatur plus Leiste mit RUN/STOP, RESTORE,
  CLR/HOME, F-Tasten, Cursor, einrastendem SHIFT, C= und CTRL), Bluetooth-Tastatur mit
  echtem Drücken/Loslassen, Gamepad, Menü (Öffnen mit Autostart, Diskette einlegen,
  anlegen, auswerfen, Spielstand, Einsetzen, Joystick-Port, Reset). ROMs: eigene
  Dateien über „ROM-Dateien wählen“ oder die Dateien-App, erkannt am Inhalt
  (`c64_rom_kind`). Disketten von außen werden nach „Disketten/“ kopiert, SAVE schreibt
  dorthin zurück. Im Hintergrund hält die Emulation an.
  Im Simulator geprüft (iPhone 18 Pro, iOS 27.3): ROMs mit beliebigen Namen (auch die
  16-KB-Datei BASIC+KERNAL) erkannt, BASIC startet, Tippen über Bluetooth-/Mac-Tastatur
  und Bildschirmtastatur, Tastenleiste (SHIFT + CLR/HOME), Hoch- und Querformat.
  iPhone Duo (aufklappbar): Der Knick kommt als „reserved region“ (`.division`) aus
  UIKit (`ios/C64/Fold.swift`). Halb aufgeklappt wie ein Buch: links Bild, rechts große
  Tasten; wie ein Laptop (gedreht): oben das ganze Bild, unten direkt unter dem Knick
  die Tastenleiste und darunter die iPhone-Tastatur, die sich von selbst öffnet (die
  Tastenhöhe richtet sich nach dem Platz bis zur Tastatur). Zugeklappt und ganz offen:
  die Anordnung mit dem größeren Bild. Tastenleiste einzeilig mit 12 Tasten (RUN/STOP,
  F1–F8 als Menü, SHIFT, C=, CTRL, CLR/HOME, Cursor, Joystick-Umschalter, App-Menü);
  RESTORE und „Tastatur zeigen“ im App-Menü, Antippen des Bildes öffnet die Tastatur.
  Joystick am Bildschirm (`ios/C64/JoystickPad.swift`): Knüppel mit 8 Richtungen, zwei
  graue Feuerknöpfe übereinander (unten FEUER, oben kleiner DAUER für Dauerfeuer, etwa
  8-mal pro Sekunde), dazwischen SPACE, RETURN, F1–F8, RUN/STOP; Knüppel und Knöpfe
  jeweils mittig in ihrer Seite; Tastenleiste und Joystick unten über die ganze Breite
  (auch unter dem Streifen mit Uhrzeit und Kamera). Vorgabe Rechtshänder: Feuer links, Knüppel rechts;
  „Linkshänder (Feuer rechts)“ im Menü, gespeichert. Im Querformat links und rechts
  neben dem Bild, beim Duo als Laptop unter dem Knick. Geprüft mit PEEK(56320): Feuer
  15, links 27, links oben 26; Dauerfeuer 20 Wechsel in 2 s. Alle Haltungen angesehen.
  Noch nicht auf einem echten iPhone (braucht die Signatur mit der eigenen Apple-ID).
  SID-Musikdateien (`.sid`, PSID/RSID, `core/psid.[ch]`): Daten ins RAM (auch unter
  die ROMs), ein kleiner Treiber ruft Init mit der Liednummer und Play 50-mal pro
  Sekunde (Raster-IRQ) oder über den CIA-Timer; `$01` passend zur Adresse.
  Kommandozeile `-S datei.sid -n Lied`, in beiden Apps öffnen und Lied wechseln.
  Geprüft mit Krakout (Ben Daglish, 22 Lieder, liegt unter dem KERNAL) und der
  Diskette „Krakout Sound's“ (Packer, Menü, Jingle); beide Dateien nur lokal.
  SID-Ausgang 30 % leiser (vorher übersteuerten laute Stellen). SID-Chip wählbar:
  6581 (alter C64, Vorgabe) mit krummer Filterkurve (eigene S-Kurve, ~220 Hz bis
  14 kHz), schwächerer Resonanz und lauten Digis über $D418; 8580 (C64C) mit gerader
  Filterkurve (30 Hz bis 12 kHz), starker Resonanz und fast stummen Digis. Menü
  „SID-Chip“ (iPhone), „Maschine“ (Mac), Kommandozeile `-m 6581|8580`; gespeichert,
  bleibt über Reset und Spielstände. Krakout klingt auf beiden fast gleich (kein Filter).
  Offen: Joystick zum Antippen auf dem Bildschirm, App-Symbol, Mac-Code auf die
  gemeinsame Steuerung umstellen, RSID mit BASIC-Teil.

## Aufbau

- `core/cpu6510.[ch]` – CPU, ein Takt pro `cpu_tick()`.
- `core/cia6526.[ch]` – CIA 6526, ein Takt pro `cia_tick()`.
- `core/vic6569.[ch]` – VIC-II, ein Takt pro `vic_tick()`, Bildspeicher 504 × 312.
- `core/sid6581.[ch]` – SID, ein Takt pro `sid_tick()`, Samples im Ringpuffer.
- `core/c64.[ch]` – Speicher, Banking, ROMs, Tastatur, `.prg`.
- `core/c64keys.[ch]` – Text in Tastendrücke übersetzen und im Bildtakt tippen.
- `core/d64.[ch]` – Diskettenabbild der 1541: Verzeichnis, Lesen, Speichern, Formatieren.
- `core/psid.[ch]` – SID-Musikdateien (PSID/RSID) laden und abspielen.
- `core/c64host.[ch]` – Schicht für Oberflächen: Takt über den Ton, Tasten, Bild (RGBA),
  Diskette, Joystick, Spielstände.
- `shared/` – Swift für Mac und iPhone: `Audio.swift` (Ton, Takt), `Joystick.swift`,
  `Frame.swift` (Bild), `KeyMap.swift` (Zeichen -> C64-Taste), `SidTune.swift`.
- `mac/` – macOS-Fenster (`main.swift`, `C64View.swift`).
- `ios/` – iOS-App: `C64.xcodeproj`, `C64/` (`C64App.swift`, `Emulator.swift`,
  `ScreenView.swift`, `KeyBar.swift`, `Fold.swift` für das iPhone Duo).
- `tools/c64cli.c` – Kommandozeilenprogramm; `tools/png.c` – PNG ohne Bibliotheken.
- `tests/` – eigene Tests; `tests/ext/` – fremde Testdateien (nicht im Repo).

## Benutzung

    make                                # baut build/c64cli und die Tests
    make test                           # CPU, Dormann (tests/ext/), CIA, VIC, SID, d64, Oberflächen-Schicht, BASIC
    make mac                            # baut build/C64.app (macOS-Fenster)
    open build/C64.app                  # startet den C64 im Fenster
    make mactest                        # Fenster-Selbsttest: tippen, Diskette laden/speichern, build/fenster*.png
    make ios                            # iOS-App für den Simulator bauen (build/ios)
    make ios-device                     # iOS-App fürs iPhone bauen (ohne Signatur)
    build/c64cli                        # startet bis READY., gibt den Bildschirm aus
    build/c64cli -t 'PRINT 2+3\n'       # tippt Text (\n = RETURN, \e = RUN/STOP, \w = 1 s warten)
    build/c64cli -p spiel.prg -t 'RUN\n' # lädt ein .prg und startet es
    build/c64cli -d spiel.d64 -t 'LOAD"$",8\nLIST\n'   # Diskette: Verzeichnis zeigen
    build/c64cli -S musik.sid -n 2 -s 60 -w lied2.wav     # SID-Musik: Lied 2 als WAV
    build/c64cli -m 8580 -S musik.sid -w lied.wav         # mit dem SID 8580 statt 6581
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
| ⌘O oder Datei ziehen    | `.prg`/`.d64` starten, Spielstand laden |
| ⌘D                      | Diskette einlegen, ohne zu starten    |
| ⌘N                      | leere Diskette anlegen (für SAVE)     |
| ⌘E                      | Diskette auswerfen                    |
| ⌘S / ⌘L                 | Spielstand speichern / laden (Schnellspeicher) |
| ⇧⌘S                     | Spielstand sichern unter …            |
| ⌘] / ⌘[                 | nächstes / voriges Lied einer `.sid`  |
| ⌘J                      | Pfeiltasten + ⌥ (Feuer) als Joystick  |
| ⌘1 / ⌘2                 | Joystick an Port 1 / Port 2           |
| ⌃⌘F                     | Vollbild                              |

Nach SAVE schreibt die App das geänderte Abbild sofort in seine `.d64`-Datei zurück.
Der Schnellspeicher liegt in `~/Library/Application Support/C64/`.
