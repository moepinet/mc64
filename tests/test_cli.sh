#!/bin/bash
# test_cli.sh – drive BASIC through the keyboard matrix, load a .prg.
# With the built-in ROMs and, if there are any in roms/, with those, too.
cd "$(dirname "$0")/.." || exit 1
fails=0
check() {  # name, expected pattern, command...
    local name=$1 pat=$2; shift 2
    local out
    out=$("$@" 2>/dev/null)
    if grep -q -- "$pat" <<<"$out"; then
        printf '%-50s ok\n' "$name"
    else
        printf '%-50s FAILED\n' "$name"
        echo "$out"
        fails=$((fails + 1))
    fi
}

for ROMS in builtin roms; do
if [ $ROMS = roms ] && [ ! -f roms/kernal.rom ] && [ ! -f roms/kernal ] && [ ! -f roms/kernal.bin ]; then
    echo "no ROMs in roms/: only the built-in ones tested"
    continue
fi
echo "ROMs: $ROMS"
CLI="build/c64cli -r $ROMS"
check "boot to READY." "READY\." $CLI
check "PRINT 2+3 typed in" "^| 5 " $CLI -t 'PRINT 2+3\n'
check "enter program and RUN" "^| 49 " \
    $CLI -t '10 FOR I=1 TO 7:PRINT I*I:NEXT\nRUN\n'
check "special characters and shift (\"<>\")" "^|A<B>C" $CLI -t 'PRINT "A<B>C"\n'
check "TI clock runs (IRQ from CIA1)" "^| [1-9][0-9]" $CLI -t 'PRINT TI\n'
check "RUN/STOP aborts" "^|BREAK IN 10" $CLI -t '10 GOTO 10\nRUN\n\e'
# TI (60 Hz IRQ from timer A) against TOD (50 Hz) over a loop of ~3 s;
# reading the hours freezes the clock until the tenths are read.
check "TI and TOD clock run at the same speed" "^| [0-9]* *[0-9]* *[0-9]* -1" \
    $CLI -t 'POKE 56334,129:POKE 56331,0:POKE 56330,0:POKE 56329,0\nPOKE 56328,0:A=TI:FORI=1TO3000:NEXT:B=TI:H=PEEK(56331):S=PEEK(56329)\n\w\w\w\w\wT=PEEK(56328):PRINT B-A;S;T;ABS(B-A-(S*10+T)*6)<12\n'

# own small .prg: 10 PRINT "HALLO VOM PRG"
PRG=build/hallo.prg
printf '\x01\x08\x17\x08\x0a\x00\x99\x20\x22HALLO VOM PRG\x22\x00\x00\x00' > $PRG
check "load .prg and RUN" "^|HALLO VOM PRG" $CLI -p $PRG -t 'RUN\n'
check "load .prg and LIST" '^|10 PRINT "HALLO VOM PRG"' $CLI -p $PRG -t 'LIST\n'

# SID: tone from BASIC as WAV, re-measure the frequency ($1D45 = 440 Hz)
$CLI -s 2 -w build/ton.wav \
    -t 'POKE 54296,15:POKE 54277,0:POKE 54278,240\nPOKE 54273,29:POKE 54272,69:POKE 54276,33\n' \
    >/dev/null 2>&1
check "SID: sawtooth from BASIC is 440 Hz" "^OK" python3 -I tests/wavfreq.py build/ton.wav 440

# the real 1541, with our own DOS (or the original ROM, if there is one in roms/)
DISK=build/cli.d64
build/test_d64 $DISK > /dev/null
check "real 1541: directory and RUN" "^|HALLO VON DISKETTE" \
    $CLI -1 -d $DISK -t 'LOAD"$",8\n\w\w\w\w\w\w\w\wLIST\nLOAD"HALLO",8\n\w\w\w\w\w\w\w\wRUN\n'

done

echo "CLI: $fails failed"
[ $fails -eq 0 ]
