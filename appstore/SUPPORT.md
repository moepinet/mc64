# moepC64 – Help

moepC64 emulates a PAL or NTSC C64 on the iPhone and iPad.

## Getting started

The C64 starts with `READY.` and needs no files. A tap on the picture shows the
keyboard. The menu is the blue key with three dots.

**Demo:** “Built-in Demo” in the menu. Fire or RETURN starts the little game, the
joystick (or W A S D) moves the ship. “Leave Demo” is in the menu.

**ROMs:** the app has its own BASIC, operating system and characters. Nearly all
programs run with them. If one doesn't, and you have the original ROM files of the
C64 (BASIC and KERNAL, 8 KB each, and CHARGEN, 4 KB), choose them under “C64 ROMs …”
in the menu; the names don't matter. They are protected by copyright, so they are
not part of the app, and I can't send them or say where to download them. A saved
game always brings the ROMs it was saved with. Saving to tape does not work with
the built-in ROMs.

## Programs, disks, tapes and music

- “Games …” in the menu lists your files: `.d64`, `.t64`, `.prg` and `.sid`. Put
  them in the Files app under “On My iPhone › moepC64 › Games” or choose a folder.
- If a game asks for the next disk, insert it from the menu and press fire or the
  key the game asks for.
- Disks load fast. If a program needs the real floppy (its own fast loader, writing
  files), the app switches to it by itself until the next restart. “Real 1541 floppy
  (original speed)” in the menu shows this; if a disk does not start, switch it on
  there. It loads as slowly as the original, unless the game has a fast loader of its
  own. If that one doesn't run and you have the original ROM files of the C64 and the
  1541 (16 KB), try those under “C64 ROMs …”.
- Games on `.tap`, `.g64` and `.crt` files are not supported.

## Joystick and keyboard

- Most games use port 2; the menu switches to port 1.
- If a game reacts too strongly to the on-screen joystick, try another “Joystick
  Control” in the menu. “Gentle Stick”: a small push moves only a little. “Swipe”: swipe
  on that half of the picture, bats and paddles follow your finger. “Swipe Speed” sets
  how far. The app remembers the choice for each game.
- On an iPhone in landscape, pull down the small arrow above the keys to hide them. Swipe up from
  there to get them back while you need them. “Hide Key Bar” in the menu turns this off. On the
  iPhone Duo and the iPad there is always space for the keys.
- Game controllers and Bluetooth keyboards work as soon as they are connected.
- A tap on the picture shows or hides the keyboard, unless a mouse is plugged in.

## Mouse

- GEOS works with taps right away: tap to click, tap twice to open, drag to move the
  pointer, hold to press the button (then drag to move things). A tap on or next to the
  pointer clicks exactly where the pointer is.
- Other programs that support the 1351 mouse: choose “Mouse in Port 1” or “Port 2” in the menu.
  Dragging on the picture moves the mouse, a tap is the left button, two fingers are the
  right one.
- “Automatic (GEOS)” plugs the mouse in only while GEOS is running. The keyboard is then
  on the key with the keyboard symbol.
- On a Mac, the pointer of GEOS follows yours. In other programs, click into the picture
  to use the mouse and press ⌘ to get it back.

## Free trial and full version

- The trial has no limits and lasts 7 days from the moment you start it. It never
  turns into a purchase by itself.
- The full version is a single payment, no subscription.
- New device or new installation: “About moepC64 …”, then “Restore Purchase”.
- After the trial your files and save games stay where they are. The built-in demo
  always stays free.
- Refunds are handled by Apple: <https://reportaproblem.apple.com>

## Something doesn't work?

Please open an issue: <https://github.com/moepinet/mc64/issues>. Helpful: the name
of the program, the device, and what you see on the screen. Please don't attach ROM
files or games. The page is public.

moepC64 is an independent project and not connected with Commodore or the owners of
its trademarks.
