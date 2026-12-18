CC       = clang
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -pedantic
B        = build
CORE     = core/cpu6510.c core/cia6526.c core/vic6569.c core/c64.c core/c64keys.c
HDRS     = core/cpu6510.h core/cia6526.h core/vic6569.h core/c64.h core/c64keys.h

all: $(B)/c64cli $(B)/test_timing $(B)/test_dormann $(B)/test_cia $(B)/test_vic

$(B):
	mkdir -p $(B)

$(B)/c64cli: tools/c64cli.c tools/png.c tools/png.h $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -Itools -o $@ tools/c64cli.c tools/png.c $(CORE)

$(B)/test_timing: tests/test_timing.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_timing.c core/cpu6510.c

$(B)/test_dormann: tests/test_dormann.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_dormann.c core/cpu6510.c

$(B)/test_cia: tests/test_cia.c core/cia6526.c core/cia6526.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_cia.c core/cia6526.c

$(B)/test_vic: tests/test_vic.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_vic.c $(CORE)

test: all
	$(B)/test_timing
	$(B)/test_dormann tests/ext/6502_functional_test.bin
	$(B)/test_cia
	$(B)/test_vic
	tests/test_cli.sh

clean:
	rm -rf $(B)

.PHONY: all test clean
