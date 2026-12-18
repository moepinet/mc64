CC       = clang
CFLAGS  ?= -std=c11 -O2 -Wall -Wextra -pedantic
B        = build
CORE     = core/cpu6510.c core/c64.c
HDRS     = core/cpu6510.h core/c64.h

all: $(B)/c64cli $(B)/test_timing $(B)/test_dormann

$(B):
	mkdir -p $(B)

$(B)/c64cli: tools/c64cli.c $(CORE) $(HDRS) | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tools/c64cli.c $(CORE)

$(B)/test_timing: tests/test_timing.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_timing.c core/cpu6510.c

$(B)/test_dormann: tests/test_dormann.c core/cpu6510.c core/cpu6510.h | $(B)
	$(CC) $(CFLAGS) -Icore -o $@ tests/test_dormann.c core/cpu6510.c

test: $(B)/test_timing $(B)/test_dormann
	$(B)/test_timing
	$(B)/test_dormann tests/ext/6502_functional_test.bin

clean:
	rm -rf $(B)

.PHONY: all test clean
