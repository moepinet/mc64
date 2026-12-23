CC       = clang
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -pedantic
B        = build
CORE     = core/cpu6510.c core/cia6526.c core/vic6569.c core/sid6581.c core/c64.c core/kernal.c core/c64keys.c \
           core/c64host.c core/d64.c core/datasette.c core/psid.c core/t64.c core/via6522.c core/gcr.c core/drive1541.c core/dos.c core/geos.c core/demo_rom.c core/builtin_rom.c core/dither.c
HDRS     = core/cpu6510.h core/cia6526.h core/vic6569.h core/sid6581.h core/c64.h core/kernal.h core/c64keys.h \
           core/c64host.h core/d64.h core/datasette.h core/psid.h core/t64.h core/via6522.h core/gcr.h core/drive1541.h core/dos.h core/geos.h core/demo_rom.h core/builtin_rom.h core/dither.h
LDLIBS   = -lm -lpthread

all: $(B)/c64cli $(B)/test_timing $(B)/test_dormann $(B)/test_cia $(B)/test_vic $(B)/test_sid \
     $(B)/test_host $(B)/test_d64 $(B)/test_t64 $(B)/test_via $(B)/test_gcr $(B)/test_drive $(B)/test_demo $(B)/test_dither \
     $(B)/basicdiff $(B)/dosdiff $(B)/tapediff $(B)/rs232diff

$(B):
	mkdir -p $(B)

$(B)/c64cli: tools/c64cli.c tools/png.c tools/png.h $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -Itools -o $@ tools/c64cli.c tools/png.c $(CORE) $(LDLIBS)

$(B)/test_dither: tests/test_dither.c core/dither.c core/dither.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_dither.c core/dither.c $(LDLIBS)

$(B)/test_timing: tests/test_timing.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_timing.c core/cpu6510.c

$(B)/test_dormann: tests/test_dormann.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_dormann.c core/cpu6510.c

$(B)/test_cia: tests/test_cia.c core/cia6526.c core/cia6526.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_cia.c core/cia6526.c

$(B)/test_vic: tests/test_vic.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_vic.c $(CORE) $(LDLIBS)

$(B)/test_sid: tests/test_sid.c core/sid6581.c core/sid6581.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_sid.c core/sid6581.c $(LDLIBS)

$(B)/test_host: tests/test_host.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_host.c $(CORE) $(LDLIBS)

$(B)/test_d64: tests/test_d64.c core/d64.c core/datasette.c core/d64.h core/datasette.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_d64.c core/d64.c core/datasette.c

$(B)/test_t64: tests/test_t64.c core/t64.c core/t64.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_t64.c core/t64.c

$(B)/test_via: tests/test_via.c core/via6522.c core/via6522.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_via.c core/via6522.c

$(B)/test_demo: tests/test_demo.c tools/png.c tools/png.h $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -Itools -o $@ tests/test_demo.c tools/png.c $(CORE) $(LDLIBS)

$(B)/test_gcr: tests/test_gcr.c core/gcr.c core/gcr.h core/d64.c core/datasette.c core/d64.h core/datasette.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_gcr.c core/gcr.c core/d64.c core/datasette.c

$(B)/test_drive: tests/test_drive.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_drive.c $(CORE) $(LDLIBS)

# orders for the drive, compared with the original by build/dosdiff $(DOSTESTS)
DOSTESTS = $(sort $(wildcard tests/dos*.txt))

$(B)/tapediff: tests/tapediff.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/tapediff.c $(CORE) $(LDLIBS)

$(B)/rs232diff: tests/rs232diff.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/rs232diff.c $(CORE) $(LDLIBS)

$(B)/dosdiff: tests/dosdiff.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/dosdiff.c $(CORE) $(LDLIBS)

$(B)/romdiff: tests/romdiff.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/romdiff.c $(CORE) $(LDLIBS)

$(B)/bench: tests/bench.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/bench.c $(CORE) $(LDLIBS)

$(B)/basicdiff: tests/basicdiff.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/basicdiff.c $(CORE) $(LDLIBS)

# our own ROMs, see rom/README.md; the result is in the repo
core/builtin_rom.c: rom/basic.mac rom/kernal.asm rom/keys.py rom/chargen.py demo/font.txt core/kernal.h \
                    tools/mkroms.py tools/macro10.py tools/mkdemo.py
	python3 tools/mkroms.py

# macOS window: Command Line Tools only (clang, swiftc), no Xcode
MACMIN   = 14.0
ARCH    := $(shell uname -m)
MACOBJ   = $(B)/mac-obj
MACAPP   = $(B)/moepC64.app
SWIFTSRC = mac/main.swift mac/C64View.swift shared/Audio.swift shared/Joystick.swift \
           shared/Frame.swift shared/KeyMap.swift shared/SidTune.swift shared/ScreenRenderer.swift \
           shared/SaveGames.swift shared/VideoStandard.swift shared/Mouse.swift shared/RomSet.swift mac/JoystickKeys.swift
# one icon for the Mac and the iPhone (Icon Composer format, keeps its colors in dark mode)
ICON     = ios/mC64/AppIcon.icon
XCENV    = DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
MACOBJS  = $(patsubst core/%.c,$(MACOBJ)/%.o,$(CORE))

mac: $(MACAPP)

$(MACOBJ)/%.o: core/%.c $(HDRS)
	mkdir -p $(MACOBJ)
	$(CC) $(CFLAGS) -mmacosx-version-min=$(MACMIN) -c $< -o $@

$(MACAPP): $(SWIFTSRC) mac/bridge.h mac/Info.plist $(ICON)/icon.json $(ICON)/Assets/screen.svg $(MACOBJS)
	mkdir -p $@/Contents/MacOS $@/Contents/Resources
	swiftc -O -swift-version 5 -target $(ARCH)-apple-macos$(MACMIN) -Icore \
	  -import-objc-header mac/bridge.h $(SWIFTSRC) $(MACOBJS) -o $@/Contents/MacOS/moepC64
	cp mac/Info.plist $@/Contents/Info.plist
	$(XCENV) xcrun actool $(CURDIR)/$(ICON) --compile $(CURDIR)/$@/Contents/Resources \
	  --platform macosx --minimum-deployment-target $(MACMIN) --app-icon AppIcon \
	  --output-partial-info-plist $(CURDIR)/$(B)/icon.plist > $(B)/icon.log 2>&1 \
	  || echo "App built without its icon (needs Xcode), see $(B)/icon.log"
	codesign --force --sign - $@

# the built-in demo: assembles demo/demo.asm; the result is in the repo
demo:
	python3 tools/mkdemo.py

# briefly opens a window, types via key events and checks the output;
# then loads from a test disk, runs, saves and checks the write-back
mactest: mac $(B)/test_d64 $(B)/c64cli
	$(MACAPP)/Contents/MacOS/moepC64 -r builtin --selftest $(B)/fenster.png
	[ ! -f roms/kernal.rom ] || $(MACAPP)/Contents/MacOS/moepC64 -r roms --selftest $(B)/fenster-roms.png
	$(B)/test_d64 $(B)/test.d64
	$(MACAPP)/Contents/MacOS/moepC64 -r builtin -d $(B)/test.d64 --selftest $(B)/fenster-disk.png \
	  -t 'load"hallo",8\nrun\nsave"neu",8\n' --expect 'LOADING|HALLO VON DISKETTE|SAVING NEU'
	$(B)/c64cli -d $(B)/test.d64 -t 'LOAD"$$",8\nLIST\n' 2>/dev/null | grep -q '"NEU"'
	@echo "mactest: all good"

# iOS app (Xcode on this Mac, even if xcode-select points to the Command Line Tools)
XCODE    = $(XCENV) xcodebuild
IOSFLAGS = -project ios/mC64.xcodeproj -scheme mC64 -derivedDataPath $(B)/ios

ios:
	$(XCODE) $(IOSFLAGS) -sdk iphonesimulator -configuration Debug CODE_SIGNING_ALLOWED=NO build

ios-device:
	$(XCODE) $(IOSFLAGS) -sdk iphoneos -configuration Release CODE_SIGNING_ALLOWED=NO build

# trial and purchase with Apple's local test store, in the simulator SIM
# (the first run after a fresh installation finds no products: run it again)
SIM ?= iPhone 17
iostest:
	$(XCODE) -project ios/mC64.xcodeproj -scheme mC64 -derivedDataPath $(B)/ios-test \
	  -destination 'platform=iOS Simulator,name=$(SIM)' CODE_SIGN_IDENTITY=- test

# App Store version (free trial, purchase). Without TEAM an unsigned archive to
# check the build; with TEAM=<team id> signed, then open it in Xcode to upload
ARCHIVE  = $(B)/appstore/moepC64.xcarchive
appstore:
	$(XCODE) -project ios/mC64.xcodeproj -scheme mC64 -derivedDataPath $(B)/ios-store \
	  -destination 'generic/platform=iOS' -configuration AppStore -archivePath $(ARCHIVE) \
	  $(if $(TEAM),DEVELOPMENT_TEAM=$(TEAM) -allowProvisioningUpdates,CODE_SIGNING_ALLOWED=NO) archive

# RS-232, compared with the original KERNAL in roms/ (run 27 differs: the original misreads a bit at 2400 baud)
rs232test: $(B)/rs232diff
	$(B)/rs232diff 20

# the tape, compared with the original KERNAL in roms/
tapetest: $(B)/tapediff
	for t in tests/tape-*.txt; do echo $$t; $(B)/tapediff $$t || exit 1; done

test: all
	$(B)/test_timing
	$(B)/test_dormann tests/ext/6502_functional_test.bin
	$(B)/test_cia
	$(B)/test_via
	$(B)/test_vic
	$(B)/test_sid
	$(B)/test_d64
	$(B)/test_gcr
	mkdir -p $(B)/test1541 && $(B)/test_drive
	$(B)/test_t64
	$(B)/test_demo
	$(B)/test_dither
	$(B)/test_host
	$(B)/test_host builtin
	$(B)/basicdiff -c tests/basic.sum tests/basic.txt tests/basic-disk.txt tests/basic-drive.txt
	$(B)/dosdiff -c tests/dos.sum $(DOSTESTS)
	tests/test_cli.sh

clean:
	rm -rf $(B)

.PHONY: all test tapetest rs232test clean mac mactest ios ios-device iostest appstore demo
