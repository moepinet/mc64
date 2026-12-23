# App Store Connect – texts and answers

Everything to copy into App Store Connect. `tools/checkstore.py` checks the lengths.

## App

- Name: moepC64
- Bundle ID: net.moepi.moepc64
- SKU: moepc64
- Primary language: English (U.S.); second language: German
- Category: Entertainment
- Price of the app: free
- Copyright: 2026 Stephan Günther
- Support URL: https://github.com/moepinet/mc64/blob/main/appstore/SUPPORT.md
- Marketing URL: https://github.com/moepinet/mc64
- Privacy Policy URL: https://github.com/moepinet/mc64/blob/main/appstore/PRIVACY.md

## English

### Subtitle (30)

```
8-bit home computer emulator
```

### Promotional Text (170)

```
Try the built-in demo right away: raster bars, sprites, three-voice music and a little game. With your own ROM files, everything is free for 7 days.
```

### Keywords (100)

```
retro,emulator,8-bit,basic,sid,chiptune,joystick,d64,t64,prg,1541,sprites,demo,home computer
```

### Description (4000)

```
moepC64 is an accurate emulator of the C64 for iPhone and iPad.

IMPORTANT: The app contains no ROM files and no games. To use the C64 you need your own BASIC, KERNAL and CHARGEN ROM files. Without them you can play the built-in demo: raster bars, eight sprites, a scroller, three-voice music and a small game, all written for this app.

THE MACHINE
• Processor, video chip and timers emulated cycle by cycle (PAL and NTSC)
• Sound chip in two versions: 6581 (old C64) and 8580 (C64C)
• Optional exact emulation of the 1541 floppy drive at original speed (needs your own 1541 ROM file)

YOUR FILES
• Opens .d64 disks, .t64 tapes, .prg programs and .sid music
• Use the Files app or a folder in iCloud Drive
• Programs can save to your disk images

PLAYING
• On-screen joystick with auto fire, also for left-handed players
• Swipe control for games with a bat or paddle
• Mouse for programs that support it: drag and tap on the picture
• Game controllers and Bluetooth keyboards
• Save games with a picture of the screen, plus quick save
• Screen filters, adjustable border, portrait and landscape
• Layouts for iPad and for foldable iPhones

FAIR PRICE
• 7 days free with everything
• Then a single payment for the full version, no subscription
• The trial does not turn into a purchase by itself. When it ends, the C64 with your own files is locked until you buy the full version. The built-in demo stays free.
• No ads, no account, no tracking

The source code is open (MIT license).

moepC64 is an independent project and not connected with Commodore or the owners of its trademarks.
```

### What's New

```
First version in the App Store.
```

## German

### Untertitel (30)

```
8-Bit-Heimcomputer-Emulator
```

### Werbetext (170)

```
Sofort ausprobieren: Die eingebaute Demo zeigt Farbbalken, Sprites, dreistimmige Musik und ein kleines Spiel. Mit eigenen ROM-Dateien ist 7 Tage lang alles frei.
```

### Schlüsselwörter (100)

```
retro,emulator,8-bit,basic,sid,chiptune,joystick,d64,t64,prg,1541,sprites,demo,heimcomputer
```

### Beschreibung (4000)

```
moepC64 ist ein genauer Emulator des C64 für iPhone und iPad.

WICHTIG: Die App enthält keine ROM-Dateien und keine Spiele. Für den C64 brauchst du deine eigenen ROM-Dateien BASIC, KERNAL und CHARGEN. Ohne sie kannst du die eingebaute Demo spielen: Farbbalken, acht Sprites, Laufschrift, dreistimmige Musik und ein kleines Spiel, alles eigens für diese App geschrieben.

DIE MASCHINE
• Prozessor, Videochip und Timer taktgenau emuliert (PAL und NTSC)
• Soundchip in zwei Versionen: 6581 (alter C64) und 8580 (C64C)
• Auf Wunsch ein genau emuliertes 1541-Laufwerk in Originalgeschwindigkeit (braucht deine eigene 1541-ROM-Datei)

DEINE DATEIEN
• Öffnet .d64-Disketten, .t64-Kassetten, .prg-Programme und .sid-Musik
• Über die Dateien-App oder einen Ordner in iCloud Drive
• Programme können auf deine Diskettenabbilder speichern

SPIELEN
• Joystick auf dem Bildschirm mit Dauerfeuer, auch für Linkshänder
• Wischsteuerung für Spiele mit Schläger
• Maus für Programme, die sie unterstützen: auf dem Bild wischen und tippen
• Gamecontroller und Bluetooth-Tastaturen
• Spielstände mit Bild, dazu ein Schnellspeicher
• Bildfilter, einstellbarer Rahmen, Hoch- und Querformat
• Eigene Layouts für iPad und faltbare iPhones

FAIRER PREIS
• 7 Tage kostenlos mit vollem Umfang
• Danach eine einmalige Zahlung für die Vollversion, kein Abo
• Die Testphase geht nicht von selbst in einen Kauf über. Nach ihrem Ende ist der C64 mit deinen eigenen Dateien gesperrt, bis du die Vollversion kaufst. Die eingebaute Demo bleibt kostenlos.
• Keine Werbung, kein Konto, kein Tracking

Die Bedienoberfläche ist auf Englisch. Der Quellcode ist offen (MIT-Lizenz).

moepC64 ist ein unabhängiges Projekt und steht in keiner Verbindung zu Commodore oder den Inhabern der Markenrechte.
```

### Neue Funktionen

```
Erste Version im App Store.
```

## In-app purchases

Both: type **Non-Consumable**, Family Sharing off, available in all countries of
the app. The ids are fixed in `ios/mC64/Shop.swift`. The first ones must be
submitted together with the app version (section “In-App Purchases” on its page).

| | Trial | Full version |
|---|---|---|
| Reference name | 7-day Trial | Full Version |
| Product ID | `net.moepi.moepc64.trial7` | `net.moepi.moepc64.full` |
| Price | free (0.00) | 1.99 € (base country Germany) |
| Name (en) | 7-day Trial | Full Version |
| Description (en) | Use everything free for 7 days | Unlocks the app for good, pay once |
| Name (de) | 7-Tage-Testphase | Vollversion |
| Description (de) | 7 Tage lang alles kostenlos nutzen | Schaltet die App dauerhaft frei |
| Review picture | `screenshots/iap-shop.png` | `screenshots/iap-shop.png` |

## App Review Information

Sign-in required: no. Notes:

```
No account is needed.

moepC64 is an emulator of the C64 home computer (guideline 4.7, retro console and PC emulator apps). The system ROMs of the C64 are protected by copyright, so the app does not contain them, does not offer them and does not link to them. Users choose their own files. The app contains no games and offers no downloads.

HOW TO TEST WITHOUT ROM FILES
1. Start the app and tap "Play the Built-in Demo". This is our own program (source code in the folder "demo" of our public repository) and runs on the same emulated processor, video chip and sound chip.
2. Tap FIRE to start the game and move with the on-screen joystick. A tap on the picture shows the keyboard.
3. The menu (blue key with three dots) has quick save, save games, screen filters, the sound chip and "Leave Demo".

IN-APP PURCHASES
On the start screen tap "Free Trial and Full Version ...".
- "7-day Trial" (non-consumable, free) starts the trial as described in guideline 3.1.1.
- "Full Version" (non-consumable) unlocks the app for good.
- "Restore Purchase" is on the same page and under "About ...".
Both unlock the C64 with the user's own ROM files. The demo is always free. The trial never turns into a purchase by itself; the page states its length, what is locked afterwards and the price.

If you would like to see the app with ROM files, we can provide a video.

Source code: https://github.com/moepinet/mc64
```

## App Privacy

Data collection: **No, we do not collect data from this app** (label “Data Not
Collected”).

## Age rating

Answer every question with “No” or “None”: no violence, no gambling, no web access,
no user content, no chat, no ads. The app itself contains only the demo.

## Export compliance

Already answered in the app (`ITSAppUsesNonExemptEncryption` = NO): the app uses no
encryption of its own.

## Pictures

In `screenshots/`, all taken with the built-in demo: no ROMs, no other people's games.
