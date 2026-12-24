# mC64 (moepC64) – C64 emulator for the iPhone – plan

Goal: a C64 emulator (PAL and NTSC) of our own for the iPhone, without ads. The source code is
free (MIT); in the App Store: 7 days free, then a one-time purchase (decided 2026-12-22).
The core is portable C (C11) without dependencies; the app comes later in Swift/SwiftUI.

## Ground rules

- License: MIT (`LICENSE`), chosen 2026-12-21; App Store compatible. No GPL code
  (no reSID). ROMs, games and third-party test programs are not part of the project.
- The original ROMs (BASIC, KERNAL, CHARGEN, 1541) are copyrighted: they never go
  into the repo and are never passed on. The emulator has ROMs of its own (`rom/`);
  whoever has the original files can use them instead (`roms/`).
- Third-party test programs (e.g. Klaus Dormann's functional test, GPL-3.0) live only locally
  in `tests/ext/` and do not go into the repo.
- Clock: PAL, 985 248 Hz (NTSC 1 022 727 Hz). All components are advanced once per CPU cycle.

## Stages (each usable on its own)

1. **CPU and memory.** 6510 with all official instructions, cycle-exact: one call =
   one cycle = one bus access, including the dummy accesses; RDY and IRQ/NMI as on the
   original, including the undocumented opcodes. Memory with banking via `$00`/`$01`, loading ROMs.
   A command-line program on the Mac boots up to `READY.` and prints the
   screen memory (`$0400`) as text.
   Done when Dormann's "6502 functional test" passes and `READY.` appears.
2. **CIA 1/2 and keyboard.** Timers, interrupts, keyboard matrix; BASIC usable
   (input on the command line), loading `.prg`.
3. **VIC-II** after Christian Bauer's description "The MOS 6567/6569 video controller
   (VIC-II)": text mode, bitmap, sprites, raster interrupts, badlines,
   PAL 63 cycles × 312 lines. Output as an image file first.
4. **SID.** First a simple version of our own: three voices, waveforms, ADSR.
   reSID only with approval (GPL).
5. **Disks and games.** Load `.d64` (fast loaders first, without 1541 emulation),
   joystick, saved states (snapshots).
6. **iOS app** in Swift/SwiftUI: display, on-screen keyboard,
   Bluetooth keyboard and gamepad, files via the Files app.
   Xcode 27.3 with the iOS SDK is also installed on the development Mac (`xcode-select` points
   there to the Command Line Tools; the Makefile calls Xcode directly).

## Status (2026-12-18)

- Stage 1 done (commit 0ad63d6): CPU with cycle table, interrupt/RDY tests and
  Dormann test; with the original ROMs `READY.` appears.
  Undocumented opcodes (2026-12-21): SLO, RLA, SRE, RRA, DCP, ISC (also abs,Y and
  (zp),Y), SAX, LAX, LAS, ANC, ALR, ARR (with decimal mode), SBX, SBC #$EB, NOPs with
  operands; unstable ANE/LXA with constant $EE, SHA/SHX/SHY/TAS with "AND (high byte
  + 1)" and the page-crossing address. The twelve JAM opcodes halt the CPU. The cycle
  table checks all 256 opcodes (508 cases), plus 25 functional checks. If RDY was
  low in the cycle before the write (VIC DMA), SHA/SHX/SHY/TAS store without the AND.
- English UI (2026-12-21): all texts of the Mac and iPhone apps are English, the
  development language is en. The iPhone folders Disketten, Spielstände, Spiele, Bänder
  and Schnellspeicher.c64snap become Disks, Saves, Games, Tapes and Quicksave.c64snap,
  on the Mac Spielstände and Schnellspeicher.c64snap in Application Support; old
  folders are moved on start (`LegacyNames` in `shared/SaveGames.swift`), nothing is lost.
- Mac keyboard as joystick (2026-12-21, `mac/JoystickKeys.swift`): menu "Joystick" ›
  "Keyboard as Joystick" (⌘J) with a keymap: presets arrow keys + ⌥, W A S D + space,
  keypad 8 2 4 6 + 0, or own keys recorded one after the other in a small dialog
  ("Set Custom Keys …"); fire may be a modifier key (it loses its SHIFT/CTRL
  meaning meanwhile). Saved. The Mac self-test checks WASD + space and arrows + ⌥.
- Reset: power off and on, the RAM starts with its power-on pattern. The reset
  button that kept the memory (2026-12-21) is gone again since 2026-12-22, it was of
  no use for playing. Every start of a program, disk or tape switches off and on
  first unless the C64 is untouched (`start_fresh_locked` in `core/c64host.c`):
  READY. alone is not enough, after RUN/STOP + RESTORE in a game LOAD could end with
  ?OUT OF MEMORY ERROR.
- Stage 2 done (commit 1f5820c): CIA 1/2 (timers, interrupts, TOD clock, ports),
  keyboard matrix, joystick lines, RESTORE (NMI). BASIC is usable from the
  command line, `.prg` is loaded directly into memory. Open: check fine
  CIA corner cases against Wolfgang Lorenz' test suite (needs a download and
  approval, makes sense from stage 5); the shift register can only send.
- Stage 3 done (commit 6285a35): VIC-II (6569) after Bauer, cycle-exact: badlines and sprite DMA
  halt the CPU via BA, border flip-flops, all graphics modes, sprites with
  expansion, priority and collisions, raster IRQ. Output as PNG.
  Deviation from Bauer's rule 7: sprite display ends only in cycle 58.
  2026-12-21: the VIC gets the bus only after 3 cycles of BA low, so the first three
  c accesses of a badline forced in mid-line read $FF (character $FF, colour $F, the
  "FLI bug"); light pen ($D013/$D014, IRQ bit 3) on a falling edge of CIA1 PB4
  (joystick 1 fire or PB4 as output), once per frame.
  Sprite crunch: switching Y expansion off in cycle 15 while the flip-flop is clear
  sets MCBASE to ((MC | MCBASE) & $15) | ((MC & MCBASE) & $2A) (after Linus Åkesson).
  NTSC (2026-12-22): the American C64 (6567R8: 65 cycles × 263 lines, 1 022 727 Hz,
  59.8 frames per second, 60 Hz mains) by a switch `vic6569.ntsc`, which sits in a
  former gap of the struct: the snapshot layout stays, older save games load as PAL.
  Sprites 0-2 are fetched two cycles later, the display window is the same. The
  KERNAL recognizes it at power on, so a change switches off and on. The apps
  remember PAL or NTSC for each game (`shared/VideoStandard.swift`, Mac menu
  "Machine", iPhone menu "PAL / NTSC"), default PAL; SID tunes and save games bring
  their own. Checked: Bruce Lee (American) hangs in every game on PAL, in 2 of 16 on
  NTSC (it writes the raster line's bit 8 back, possible there in 7 of 263 lines);
  the Wizball disk crashes on NTSC, its American tape version runs. Not done: the
  narrower pixels of an American TV; the 6567R56A.
  Open: pixel delay on color register and mode changes within a
  cycle; border tricks (opening the border, FLI) still untested.
- Stage 4 done: simple SID of our own (no reSID): three voices with triangle,
  sawtooth, pulse, noise, sync, ring modulation, ADSR with the datasheet
  timings (incl. the ADSR bug), filter (low/band/high pass, resonance),
  digis via the volume register; output 44.1 kHz, WAV via `c64cli -w`.
  Simplified: combined waveforms as AND, filter curve linear (more like the 8580),
  no distinction between 6581/8580, sound in `-i` not yet audible (but in the window).
  2026-12-21, everything per cycle: besides oscillators and envelopes now also filter,
  mixer, volume with DC offset and an output low-pass (~16 kHz, 2 poles) run every
  cycle; a sample is the average of its cycles. So $D418 digis and filter sweeps
  count in the cycle they happen (volume toggled every 8 cycles gives a steady level,
  no aliasing). Noise combined with another waveform clears shift register bits
  (lock-up until TEST); without a waveform the DAC holds its last value; write-only
  registers read back the last value written, fading after ~8 ms (6581) / ~0.7 s
  (8580), own estimates. These struct changes changed the snapshot layout: older
  save games are refused as incompatible.
  Own analog model (no reSID: GPL, decided 2026-12-21), after the public circuit
  descriptions (two-integrator loop, NMOS inverters instead of op-amps, MOSFETs as
  voltage-controlled resistors): 6581 cutoff from a non-ideal R-2R DAC (2R/R 2.2) as
  gate voltage, VCR conductance over the overdrive EKV-like (exponential below the
  threshold, linear above: ~220 Hz to ~14 kHz), the overdrive shrinks with the signal
  at the integrator input (cutoff moves with the signal: distortion), stages saturate
  softly near the rails (linear below 60 %), waveform DAC slightly uneven (2R/R 2.05).
  8580: linear DACs and cutoff, saturation only at large levels. All parameters are
  own estimates; combined waveforms still AND. Costs about 12 % speed.
- Interim step macOS window (before stage 6, without Xcode): `core/c64host.[ch]` is
  the layer for every host interface, including the later iOS app. The audio callback
  (AVAudioEngine) drives the emulation, so picture and sound stay in sync (50 frames/s).
  Keys stay pressed for at least 2 frames so the KERNAL also sees fast typing.
  The app `build/moepC64.app` (Swift, AppKit, built with swiftc from the Command
  Line Tools) shows the picture without smoothing, takes keyboard input by character,
  plays the sound and loads `.prg` (menu, drag onto the window). Without audio output
  a timer drives the clock. (Commit 9c3683f, together with stage 4.)
- Stage 5 done: `core/d64.[ch]` reads and writes `.d64` (35 and 40 tracks),
  directory, patterns (`*`, `?`), directory as a BASIC program for `LOAD"$",8`.
  Drive 8 without 1541 emulation: traps in the KERNAL routines LOAD ($F4C4) and
  SAVE ($F605) load or save immediately via the image; "SEARCHING FOR",
  "LOADING", "SAVING", `?FILE NOT FOUND` and VERIFY behave as usual.
  Only with the original KERNAL (bytes are checked). Autostart: `LOAD"*",8,1` and
  `RUN`. Joystick via arrow keys + ⌥ or gamepad (GameController), port 1/2.
  Snapshots: whole state without ROMs and disk, with a header (size, version).
  Open: real 1541 emulation for games with their own fast loader; SAVE replaces an
  existing file of the same name (the real 1541 only with `@0:`); snapshots are
  readable only with the same program version; gamepad untested (none available).
  (Commit 2012b07.)
- Stage 6 begun: Xcode project `ios/mC64.xcodeproj` (folders are picked up
  automatically: `ios/mC64`, `core`, `shared`). Shared Swift code for Mac and iPhone
  in `shared/` (sound and clock, joystick/gamepad, picture, key mapping). App: picture without
  smoothing, on-screen keyboard (iPhone keyboard plus a bar with RUN/STOP, RESTORE,
  CLR/HOME, F keys, cursor, latching SHIFT, C= and CTRL), Bluetooth keyboard with
  real press/release, gamepad, menu (open with autostart, insert disk, create,
  eject, snapshot, paste, joystick port, reset). ROMs: the built-in ones or own
  files via "C64 ROMs …" or the Files app, recognized by content
  (`c64_rom_kind`). Disks from outside are copied to "Disks/", SAVE writes back
  there. In the background the emulation pauses.
  Files app and iCloud Drive: "Choose Folder …" keeps a folder (e.g. in iCloud Drive) as a
  security-scoped bookmark; ROMs in it (and one level of subfolders) are taken over at start,
  files are read coordinated, so iCloud items are downloaded first. "Games …"
  lists .d64/.prg/.sid on the iPhone (Documents, "Games/"), in the chosen folder and in
  "Disks/"; tapping one loads and starts it. Our document types are registered as owner,
  so tapping such a file in the Files app opens the app. An own iCloud container would need
  a paid developer account; cartridges (.crt) are not supported yet.
  Checked in the simulator (Duo): missing KERNAL shown, KERNAL with another name in
  Documents taken over, game list shows Krakout, tap starts it. The folder picker could not
  be driven in the simulator, the folder choice itself is not tested.
  Checked in the simulator (iPhone 18 Pro, iOS 27.3): ROMs with arbitrary names (also the
  16 KB file BASIC+KERNAL) recognized, BASIC starts, typing via Bluetooth/Mac keyboard
  and on-screen keyboard, key bar (SHIFT + CLR/HOME), portrait and landscape.
  iPhone Duo (foldable): the fold comes as a "reserved region" (`.division`) from
  UIKit (`ios/mC64/Fold.swift`). Half open like a book: picture on the left, large
  keys on the right; like a laptop (rotated): the whole picture on top, below it directly under the fold
  the key bar and below that the iPhone keyboard, which opens by itself (the
  key height depends on the space down to the keyboard). Closed and fully open:
  the layout with the larger picture. With the joystick as a laptop: fire and stick below the
  fold, the whole key bar always at the bottom in two rows (14 keys). Key bar in one row with 12 keys (RUN/STOP,
  F1–F8 as a menu, SHIFT, C=, CTRL, CLR/HOME, cursor, joystick toggle, app menu);
  RESTORE and "Show Keyboard" in the app menu, tapping the picture opens the keyboard.
  On-screen joystick (`ios/mC64/JoystickPad.swift`): stick with 8 directions, two
  gray fire buttons on top of each other (bottom FIRE, top smaller AUTO for autofire, about
  8 times per second), in between SPACE, RETURN, F1–F8, RUN/STOP; stick and buttons
  each centered in their side; key bar and joystick at the bottom across the full width
  (also below the strip with the clock and camera). Default right-handed: fire on the left, stick on the right;
  "Left-Handed (Fire on the Right)" in the menu, saved. In landscape left and right
  of the picture in narrow columns (at least 120 pt, 100 pt on small screens such as the closed Duo
  turned sideways) with the key bar below, which then starts with
  SPACE and RETURN (14 keys). A handle above the bar hides it (pull down or tap, saved, also
  "Hide Key Bar" in the menu); hidden, the picture takes the full height down to the screen edge.
  Swiping up from the handle shows the bar over the picture until the stick or fire
  is touched. Screens with a short side from 446 pt (iPad, the iPhone Duo open and closed) have the space:
  there the bar always stays, without handle and menu entry. In portrait the joystick has the whole
  key bar below it as well, in two rows, on every iPhone. From 560 pt (iPad, the Duo's inner
  screen) the stick is at most 120 pt wide (about 2 cm on the Duo). The Duo's setting "Shift Left
  Edge" for cases (Display & Brightness, not in the simulator) makes the outer screen
  461 instead of 466 pt wide for the app (seen on the real one, `devicectl` still reports 466), and
  with a case half of the first character was hidden all the same. So on the outer screen the app itself keeps 10 pt (1.6 mm) free at the hinge
  (`caseEdge` in `C64App.swift`). Turned to the right, the outer camera is at the bottom right: there
  the key bar ends beside it (region of kind `.occlusion`). A narrow left safe area is never covered by the controls either. The stick's center follows a finger that goes farther than 60 % of the
  radius, so changing direction only takes a short way. "Maximize Picture": stick and fire lie on top of the picture. Also checked on the closed
  Duo turned sideways. Checked with PEEK(56320): fire
  15, left 27, up-left 26; autofire 20 toggles in 2 s. All postures inspected.
  Joystick control (2026-12-22), chosen in the menu, remembered per game (disk or
  program name): the C64 joystick is digital, so finer control means fewer
  frames with the direction held. "Stick": held as long as the finger is there. "Gentle Stick": the
  farther the stick, the larger the share of the frames. "Swipe" (suggested for Krakout and
  Wizball): the half of the picture beside fire is a trackpad, every bit of the way is an exact
  number of frames (`c64host_joystick_slide`), "Swipe Speed" scales it. Measured: Krakout's bat moves
  3 pixels per frame, at normal speed it follows the finger 1:1 on the screen;
  Wizball reaches full spin after only 8 frames ($B21C, 6 per frame up to 48), which
  is why a normal stick feels like all or nothing.
  Not yet on a real iPhone (needs signing with one's own Apple ID).
  Tapes (`.t64`, `core/t64.[ch]`): the image sits in the datasette (host layer, not part of
  the machine state, so snapshots stay compatible). `c64_run_tape` checks before each
  cycle for the KERNAL's tape LOAD ($F533, device 1) and loads the program straight from
  the image ("SEARCHING [FOR name]", "LOADING", no PRESS PLAY ON TAPE); names match like
  tape (start of the name, * and ? as on disk), secondary address 0 relocates only BASIC
  programs ($0801). Wrong end addresses in T64 files are corrected from the offsets.
  Autostart types LOAD and RUN. CLI `-T tape.t64`, Mac and iPhone open .t64, the game list
  shows tapes. Checked with Wizard of Wor (CLI, iPhone Duo simulator).
  Save games with a tape: the host layer notes it in the snapshot header (byte 64 on:
  inserted, CRC32 of the image, tape name, first program; older files have zeros there).
  The check before loading warns with C64SNAP_TAPE_MISSING if it is not in the datasette;
  the apps look for it by CRC32 (iPhone: "Tapes/", where tapes from outside are copied,
  "Games/", Documents, the chosen folder; Mac: recent files, folder of the snapshot and of
  the last tape) and insert it. The save game list shows "Tape “NAME”". Checked in the
  simulator: Wizard of Wor saved, app restarted, save game loaded, tape back in.
  SID music files (`.sid`, PSID/RSID, `core/psid.[ch]`): data into RAM (also under
  the ROMs), a small driver calls init with the song number and play 50 times per
  second (raster IRQ) or via the CIA timer; `$01` matching the address.
  Command line `-S file.sid -n song`, open and change song in both apps.
  Checked with Krakout (Ben Daglish, 22 songs, lies under the KERNAL) and the
  disk "Krakout Sound's" (packer, menu, jingle); both files only local, in
  `examples/krakout/` (ignored by .gitignore, never committed).
  SID output 30 % quieter (loud passages used to clip). SID chip selectable:
  6581 (old C64, default) with a crooked filter curve (own S-curve, ~220 Hz to
  14 kHz), weaker resonance and loud digis via $D418; 8580 (C64C) with a straight
  filter curve (30 Hz to 12 kHz), strong resonance and almost silent digis. Menu
  "SID Chip" (iPhone), "Machine" (Mac), command line `-m 6581|8580`; saved,
  persists across reset and snapshots. Krakout sounds almost the same on both (no filter).
  Typing fix: SHIFT changes get a frame of their own (a key released and a shifted
  one pressed in the same instant could arrive without SHIFT, "2" instead of '"').
  Screen filters (`shared/ScreenRenderer.swift`, Metal, shader compiled at runtime):
  none (sharp pixels, default), bilinear, bicubic (Catmull-Rom), Lanczos-3, and an own
  pixel-art upscaler, 2 × (finer pixels) and 4 × (smooth edges), described at the top
  of the file: whole colors only, knows double-width multicolor pixels, follows every
  outline and draws steps as straight lines, keeps right angles and dithering. Per
  frame faster than Lanczos (measured on the Mac at 2736 × 1938). Limits: dithered
  dots, small holes and serifs get rounder, slopes close to 45° are slightly wavy.
  Menu "Screen Filter" (iPhone) and "Window" (Mac), saved. Mac self-test
  `--filters prefix` writes one picture per filter at 3x size.
  "Tube TV (Scanlines)" looks like a tube television: PAL signal (soft brightness,
  softer color, mean of two lines), round beam that widens with brightness (scanlines
  that close in white), a little glow; mean brightness as in the original. In small
  pictures (less than 3 screen pixels per line) the scanlines fade out, so there are
  no patterns. Speed about like the 4 × upscaler. No shadow mask, no curved glass.
  "Mix Dithered Colors" (`core/dither.c`, off by default, works with every filter):
  finds areas where a game alternates two colors pixel by pixel and shows the real
  mixed color there, mixed as light; the 4 × upscaler turns them into smooth
  gradients. Letters, stripes, nets and fences stay as they are. About 1 ms per
  frame on the Mac. Limit: sparse dots away from such an area stay dots.
  Save games (`shared/SaveGames.swift`): "Save Game …" stores the snapshot with a
  name (the game with date and time) and a picture of the screen (iPhone: Documents/Saves, list with pictures,
  swipe to delete; Mac: ~/Library/Application Support/moepC64/Saves), "Load Saved
  Game …" loads it; quick save and quick load use one fixed slot without questions. Snapshot format 2: 128-byte header with layout fingerprint,
  ROM CRCs, SID chip, disk name and ID, time; format 1 files still load. Before
  loading: another program version is refused, unknown ROMs or a missing disk ask
  for confirmation, a missing disk is inserted automatically if found by name and
  ID, another SID chip is mentioned. Developer warning: `make test` fails when a
  struct change alters the snapshot layout (enter the new value in
  `tests/test_host.c`, older snapshots then no longer load).
  App icon (2026-12-22): the start screen with the name and the cursor, one file for
  the Mac and the iPhone: `ios/mC64/AppIcon.icon` (Icon Composer format). A plain
  PNG or icns gets a black frame from the system when dark icons are switched on.
  Open: tap-to-use on-screen joystick, switch the Mac code to the shared controls, RSID with a BASIC part.
- Mouse 1351 (2026-12-23, menu "Automatic (GEOS)", "Mouse in Port 1", "Mouse in Port 2"):
  position modulo 64 on the two paddle inputs of the SID ($D419/$D41A, bits 1-6,
  read every 512 cycles, the port chosen by CIA 1 PA6/PA7), left button = fire,
  right = up. Drivers look once per frame and can tell at most 31 steps, so the host
  layer feeds one step per 700 cycles at most; a click waits for the movement and lasts
  at least 3 frames. GEOS (`core/geos.[ch]`): recognized by its name in memory,
  its pointer is written directly, so it needs no mouse driver and the pointer is
  exactly where the Mac's one or the finger is; the button is joystick 1's fire. Two sets of
  addresses: the first version (1985, tested with a real disk) and the later ones
  (1.2 and up, tested only with a program that looks like them). "Automatic" plugs the mouse in
  only while GEOS runs. Mac: other programs get the movement after a click into the picture,
  ⌘ lets the mouse go. iPhone/iPad (`ios/mC64/TouchMouse.swift`): the picture is a
  trackpad, tap = click (GEOS: where the finger is), hold = button down, two fingers =
  right button. Open: a real mouse on the iPad in other programs stops at the edge of the picture.
- Drive 8 over the serial bus (multi-disk games such as The Last Ninja): besides
  the LOAD/SAVE traps, the KERNAL's bus routines are answered from the image:
  ISOUR ($ED40, bytes under ATN: LISTEN, TALK, $6x/$Ex/$Fx, UNLISTEN, UNTALK),
  ACPTR ($EE13, last byte with EOI) and the turnaround wait in TKSA ($EDD6).
  Works: OPEN/CLOSE, GET#/INPUT# on files and "$", error channel 15 ("73,CBM DOS
  V2.6 1541" after power on, "62,FILE NOT FOUND", "00, OK"; read once), commands
  I, UI/UJ. Everything else goes to the real drive (next item). Its state lives in `struct d64` (`d64_drive`), so the
  snapshot layout stays the same. The Last Ninja (4 disks): the loader reads the
  error channel after a failed LOAD, then the game asks "INSERT NINJA SIDE 2";
  with disk B inserted and fire pressed, level 2 loads and runs.
- The fast drive hands over to the real 1541 by itself when a program needs it: own code
  in the drive (M-E, U3-U8, B-E), blocks ("#", U1/U2, B-x), writing or relative files,
  N, S, R, C, V. `c64_attach_spare`: the real one is switched on beside the image with
  the same disk, reads ID and BAM (about 2 s of its time) and stops; M-W and M-R go to its memory
  over a bus of its own (`drive1541_listen`, `drive1541_talk`), so games that only write
  a few bytes there stay fast. With the first order that needs it, it opens the files
  that are open, reads as far as the C64 has read, gets the order and is on the C64's bus
  from then on until the next restart (`take_over` in `core/c64.c`). A snapshot between
  M-W and M-E has the drive, too. Programs that talk to the drive only with bus routines
  of their own are not noticed: switch it on in the menu for them.
- Real 1541 (switch "Real 1541 floppy (original speed)" in the menu, CLI `-1`): its own 6502 at
  1 MHz, 2 KB RAM, our own DOS or the original ROM (16 KB, from the user like the C64
  ROMs, never in the repo), VIA 6522 ×2 (`core/via6522.[ch]`: timers N+2, interrupts, latching, CA2/CB2
  outputs). The disk as GCR bit streams (`core/gcr.[ch]`): sectors with SYNC, header
  and data block as the 1541 formats them, four speed zones (7692/7142/6666/6250
  bytes), error bytes of a .d64 as real errors (20, 21, 22, 23, 27, 29). Head
  (`core/drive1541.[ch]`): stepper motor in half tracks, one bit per bit cell of the
  chosen density (3.25-4 µs), SYNC after ten one-bits, byte ready on CA1 (port A
  latched) and on the CPU's SO pin (`cpu_set_overflow`, loaders wait with BVC),
  writing via CB2 low, written tracks decoded back into the image. Serial bus:
  wired-AND of CIA 2 PA3-5 and VIA 1 PB1/PB3, the XOR of ATN and ATNA pulls DATA;
  clock 1,000,000 against 985,248 Hz; reset with the C64. Drive state in snapshots
  as a block behind the machine ("1541", size, layout); the C64 layout stays
  (393243f7, struct c64 saves up to its `drive` pointer). Tests: `test_via`,
  `test_gcr`, `test_drive` (small 6502 programs in a test ROM read the header of
  track 18, write bytes onto the track; bus lines; host switch and snapshots).
  Stepper: each coil phase holds the head at half tracks h % 4 == phase (full
  tracks at phases 0 and 2; the DOS sets phase 3, then 0 when it starts, so the
  head lands on a full track); the opposite phase does not move it, track 1 is the
  end stop. With the DOS ROM (325302-01 + 901229-05 from zimmers.net, only local in
  roms/): it starts, LOAD"$", SAVE (written GCR decoded back into the image), LOAD,
  VERIFY, error channel, ?FILE NOT FOUND (`test_drive`, skipped without ROMs). Speed
  as the original: ~400 bytes/s (The Last Ninja, 175 blocks, 111 s), the Last Ninja
  disk change (INSERT NINJA SIDE 2, disk B, level 2) works with the real drive too.
  Emulation about 14x real time with the drive. Autostart types RUN only after the
  LOAD is done (READY. above the cursor). Open: a game with its own fast loader
  (none here), warp while the drive motor runs.

- App Store prepared (2026-12-22), nothing submitted yet; texts, answers and what is
  left to do by hand are in `appstore/`.
  - **Built-in demo** without any ROM files: `demo/demo.asm` (title with raster bars,
    sprites, scroller, music for three voices, a small game) and `demo/font.txt` (own
    characters). `make demo` assembles both with `tools/mkdemo.py` into
    `core/demo_rom.c`, in place of KERNAL and CHARGEN; BASIC stays empty. Its save
    games are in `Saves/Demo`. For Apple's review and before the trial.
  - **Trial and purchase** (`ios/mC64/Shop.swift`, StoreKit 2): Apple has no trial for
    paid apps, so the app is free with two non-consumable purchases, “7-day Trial”
    (0.00) and “Full Version” (1.99 €). The trial counts from its purchase date in the
    Apple account. Checked at the start and when the app comes to the front, never
    during a game. Without trial or purchase only the demo runs.
  - Only the configuration `AppStore` has the shop (flag `APPSTORE`, bundle id
    `net.moepi.moepc64`). Debug and Release, i.e. builds from the source code, have no
    limits and keep `local.mc64.ios`.
  - `make iostest` plays through trial, purchase, refund and the lock with Apple's local
    test store; `make appstore` builds the archive.
  - Layouts checked on the iPad Pro 13-inch (simulator, demo): joystick and keyboard,
    portrait and landscape. Not tested yet: purchases with Apple's real sandbox.

- ROMs of our own (2026-12-22), so that nobody needs the original ones; details in
  `rom/README.md`.
  - **BASIC** (`rom/basic.mac`): Microsoft's source code of 1978, published under the MIT
    license, with our changes for the C64; all known entry addresses are kept. The notice
    is in `rom/LICENSE-MICROSOFT.txt` and on the apps' About pages.
  - **KERNAL**: C functions (`core/kernal.c`) behind an opcode no program uses; the ROM
    has only entry points, tables and the way into the interrupts. The tape recorder
    (`core/datasette.c`) and RS-232 came on 2026-12-23; the apps have no controls for them.
  - **As machine code** (`tools/c6502`, `tools/rom6502`, 2026-12-23/24): our C compiler
    translates the KERNAL, with tape and RS-232, and the DOS into normal 6502 ROMs. The
    apps do not use them, and they have not been tried on a real C64.
  - Compared with the original ROMs: `tests/basicdiff.c` (350 fixed and 6000 random lines,
    files, STOP) and `tests/romdiff.c` (screen editor, keyboard, files, real 1541).
    16 game files start and look the same. `make test` runs without original ROMs.
  - **Choice** (`shared/RomSet.swift`): built-in ROMs or own files, kept as a setting; on
    the first start files that are already there stay in use. A snapshot brings the ROMs
    it was saved with until the next start; the state of a waiting KERNAL function is
    stored in the empty place of the ROM, so the format is the same.
  - **DOS of the 1541** (`core/dos.c`): C functions behind the same opcode in the drive's
    6502, so "Real 1541 floppy" needs no file. All commands, all kinds of files (REL, too),
    M-W/M-E and jobs in the queue; real bits on the disk and on the bus, so loading takes as
    long as on the original (1 % less; with our KERNAL, too, 5 % less). Programs in the drive's RAM find the usual ROM
    functions (`calls[]`), anything else they call there just returns.
  - Compared with the original by `tests/dosdiff.c`: 1302 orders in `tests/dos*.txt` and
    random ones give the same answers and the same disks. All 18 game disks and GEOS 1.2
    (needs the real drive, writes files, too) run with it.
    Different on purpose: more files can be open at once, `LOAD"*"` after a change of the
    disk takes the first program of the new one, unfinished files can be scratched.
  - Built-in ROMs use our DOS; own ROM files use the user's 1541 ROM if there is one. A
    snapshot has the state of the DOS and brings the one it was saved with.

## Layout

- `core/cpu6510.[ch]` – CPU, one cycle per `cpu_tick()`.
- `core/cia6526.[ch]` – CIA 6526, one cycle per `cia_tick()`.
- `core/vic6569.[ch]` – VIC-II, one cycle per `vic_tick()`, frame buffer 504 × 312.
- `core/sid6581.[ch]` – SID, one cycle per `sid_tick()`, samples in a ring buffer.
- `core/c64.[ch]` – memory, banking, ROMs, keyboard, `.prg`.
- `core/kernal.[ch]` – functions of our own KERNAL; `core/builtin_rom.[ch]` – our own ROMs,
  built from `rom/` by `tools/mkroms.py`.
- `core/c64keys.[ch]` – translate text into key presses and type them at the frame rate.
- `core/d64.[ch]` – 1541 disk image: directory, reading, saving, formatting.
- `core/gcr.[ch]` – the disk as GCR bit streams per half track, and back into the image.
- `core/via6522.[ch]` – VIA 6522, one cycle per `via_tick()`.
- `core/drive1541.[ch]` – real 1541: CPU, RAM, ROM, two VIAs, head, serial bus side.
- `core/dos.[ch]` – our own DOS for it.
- `core/geos.[ch]` – recognize GEOS, read and set its pointer.
- `core/psid.[ch]` – load and play SID music files (PSID/RSID).
- `core/t64.[ch]` – T64 tape images: directory, name search (LOAD on device 1 in `c64.c`).
- `core/c64host.[ch]` – layer for host interfaces: clock via audio, keys, picture (RGBA),
  disk, joystick, mouse, snapshots.
- `shared/` – Swift for Mac and iPhone: `Audio.swift` (sound, clock), `Joystick.swift`,
  `Mouse.swift`, `Frame.swift` (picture), `KeyMap.swift` (character -> C64 key), `SidTune.swift`, `RomSet.swift`
  (choice of the ROMs, licenses).
- `mac/` – macOS window (`main.swift`, `C64View.swift`).
- `ios/` – iOS app: `mC64.xcodeproj`, `mC64/` (`C64App.swift`, `Emulator.swift`,
  `ScreenView.swift`, `KeyBar.swift`, `Fold.swift` for the iPhone Duo, `RomView.swift`, `Shop.swift`),
  `Tests/` (trial and purchase).
- `demo/` – source of the built-in demo; `tools/mkdemo.py` turns it into `core/demo_rom.c`.
- `appstore/` – texts, pictures, privacy policy, help and checklist for the App Store.
- `tools/c64cli.c` – command-line program; `tools/png.c` – PNG without libraries.
- `tests/` – our own tests; `tests/ext/` – third-party test files (not in the repo).

## Usage

    make                                # builds build/c64cli and the tests
    make test                           # CPU, Dormann (tests/ext/), CIA, VIA, VIC, SID, d64, GCR, 1541, host layer, BASIC, DOS
    make mac                            # builds build/moepC64.app (macOS window)
    open build/moepC64.app              # starts the C64 in a window
    make mactest                        # window self-test: type, load/save disk, build/fenster*.png
    make ios                            # build the iOS app for the simulator (build/ios)
    make ios-device                     # build the iOS app for the iPhone (unsigned)
    build/c64cli                        # boots up to READY., prints the screen (files in roms/, else built-in ROMs)
    build/c64cli -r builtin             # with the built-in ROMs
    build/c64cli -t 'PRINT 2+3\n'       # types text (\n = RETURN, \e = RUN/STOP, \w = wait 1 s)
    build/c64cli -p spiel.prg -t 'RUN\n' # loads a .prg and starts it
    build/c64cli -d spiel.d64 -t 'LOAD"$",8\nLIST\n'   # disk: show the directory
    build/c64cli -1 -d spiel.d64 -t 'LOAD"$",8\nLIST\n' # the same with the real 1541
    build/c64cli -S musik.sid -n 2 -s 60 -w lied2.wav     # SID music: song 2 as WAV
    build/c64cli -m 8580 -S musik.sid -w lied.wav         # with the SID 8580 instead of 6581
    build/c64cli -o bild.png            # saves the picture at the end (384 × 272)
    build/c64cli -w ton.wav             # saves the sound (listen with: afplay ton.wav)
    build/c64cli -i                     # interactive in real time in the terminal
                                        # (Esc = RUN/STOP, Ctrl-R = RESTORE, Ctrl-C = quit)

### Keys in the window

Keys apply by character: whatever your own keyboard produces appears on the C64
(`"` is on SHIFT+2 on the German keyboard, `@` on Option+L).

| Mac                     | C64                                   |
|-------------------------|---------------------------------------|
| Esc                     | RUN/STOP                              |
| Tab                     | CTRL                                  |
| ctrl                    | Commodore key (with SHIFT: switch character set) |
| ⌫ / SHIFT+⌫             | DEL / INST                            |
| fn+← (Home)             | CLR/HOME (with SHIFT: clear screen)   |
| Arrow keys              | Cursor                                |
| F1–F8                   | F1–F8                                 |
| fn+↑ (Page Up) or ⌘R    | RESTORE                               |
| ⌘.                      | RUN/STOP + RESTORE                    |
| ⇧⌘R                     | Reset (power off and on)              |
| ⌘V                      | Type text from the clipboard          |
| ⌘O or drag a file       | Start `.prg`/`.d64`, load snapshot    |
| ⌘D                      | Insert disk without starting          |
| ⌘N                      | Create an empty disk (for SAVE)       |
| ⌘E                      | Eject disk                            |
| ⌘S / ⌘L                 | Quick save / quick load               |
| ⇧⌘S / ⇧⌘L               | Save game … / load saved game … (with name, warnings) |
| ⌘] / ⌘[                 | Next / previous song of a `.sid`      |
| ⌘J                      | Arrow keys + ⌥ (fire) as joystick     |
| ⌘1 / ⌘2                 | Joystick on port 1 / port 2           |
| Mouse                   | GEOS: its pointer; other programs: menu “Mouse in Port …”, click into the picture, ⌘ releases it |
| ⌃⌘F                     | Full screen                           |
| Window › Screen Filter | screen filter (none, bilinear, bicubic, Lanczos, upscale 2 × and 4 ×, tube TV), mix dithered colors |

After SAVE the app immediately writes the changed image back to its `.d64` file.
The quick save lives in `~/Library/Application Support/moepC64/Quicksave.c64snap`,
save games in its `Saves/` folder.
