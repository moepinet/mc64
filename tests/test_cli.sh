#!/bin/bash
# test_cli.sh – BASIC über die Tastaturmatrix bedienen, .prg laden.
# Braucht die ROMs in roms/; ohne sie wird übersprungen.
cd "$(dirname "$0")/.." || exit 1
CLI=build/c64cli
if [ ! -f roms/kernal.rom ] && [ ! -f roms/kernal ] && [ ! -f roms/kernal.bin ]; then
    echo "CLI-Tests übersprungen: keine ROMs in roms/"
    exit 0
fi
fails=0
check() {  # Name, erwartetes Muster, Befehl...
    local name=$1 pat=$2; shift 2
    local out
    out=$("$@" 2>/dev/null)
    if grep -q -- "$pat" <<<"$out"; then
        printf '%-50s ok\n' "$name"
    else
        printf '%-50s FEHLER\n' "$name"
        echo "$out"
        fails=$((fails + 1))
    fi
}

check "Start bis READY." "READY\." $CLI
check "PRINT 2+3 getippt" "^| 5 " $CLI -t 'PRINT 2+3\n'
check "Programm eingeben und RUN" "^| 49 " \
    $CLI -t '10 FOR I=1 TO 7:PRINT I*I:NEXT\nRUN\n'
check "Sonderzeichen und Shift (\"<>\")" "^|A<B>C" $CLI -t 'PRINT "A<B>C"\n'
check "Uhr TI läuft (IRQ von CIA1)" "^| [1-9][0-9]" $CLI -t 'PRINT TI\n'
check "RUN/STOP bricht ab" "^|BREAK IN 10" $CLI -t '10 GOTO 10\nRUN\n\e'
# TI (60-Hz-IRQ von Timer A) gegen TOD (50 Hz) über eine Schleife von ~3 s;
# Lesen der Stunden friert die Uhr ein, bis die Zehntel gelesen sind.
check "TI und TOD-Uhr laufen gleich schnell" "^| [0-9]* *[0-9]* *[0-9]* -1" \
    $CLI -t 'POKE 56334,129:POKE 56331,0:POKE 56330,0:POKE 56329,0\nPOKE 56328,0:A=TI:FORI=1TO3000:NEXT:B=TI:H=PEEK(56331):S=PEEK(56329)\n\w\w\w\w\wT=PEEK(56328):PRINT B-A;S;T;ABS(B-A-(S*10+T)*6)<12\n'

# eigenes kleines .prg: 10 PRINT "HALLO VOM PRG"
PRG=build/hallo.prg
printf '\x01\x08\x17\x08\x0a\x00\x99\x20\x22HALLO VOM PRG\x22\x00\x00\x00' > $PRG
check ".prg laden und RUN" "^|HALLO VOM PRG" $CLI -p $PRG -t 'RUN\n'
check ".prg laden und LIST" '^|10 PRINT "HALLO VOM PRG"' $CLI -p $PRG -t 'LIST\n'

# SID: Ton aus BASIC als WAV, Frequenz nachmessen ($1D45 = 440 Hz)
$CLI -s 2 -w build/ton.wav \
    -t 'POKE 54296,15:POKE 54277,0:POKE 54278,240\nPOKE 54273,29:POKE 54272,69:POKE 54276,33\n' \
    >/dev/null 2>&1
check "SID: Sägezahn aus BASIC hat 440 Hz" "^OK" python3 -I tests/wavfreq.py build/ton.wav 440

echo "CLI: $fails Fehler"
[ $fails -eq 0 ]
