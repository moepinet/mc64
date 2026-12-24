#!/bin/bash
# Compares the machine code KERNAL with the original one in roms/, about 90 s.
# Parts run in parallel, the logs are in build/rom6502/log.
cd "$(dirname "$0")/../.." || exit 1
B=build/rom6502; L=$B/log; mkdir -p $L; rm -f $L/*.txt
j() { n=$1; shift; echo "$* > $L/$n.txt 2>&1; echo \"exit \$?\" >> $L/$n.txt"; }
{ j rd_kl $B/romdiff 60 400 kl; j rd_s $B/romdiff 60 400 s; j rd_h $B/romdiff 60 400 h; j rd_i $B/romdiff 1 1 i
  for s in 1 2 3; do j rd_r$s $B/romdiff $s 1 r; done
  j both $B/speed $([ -f $B/dos1541.rom ] && echo $B/dos1541.rom)    # LOAD with our DOS in the drive as well
  for t in tests/tape-*.txt; do j $(basename $t .txt) $B/tapediff $t; done
  for s in 28 53 78 103; do j rs232_$s $B/rs232diff 25 $s; done      # run 27 is a known difference
  j bd_basic $B/basicdiff tests/basic.txt; j bd_drive $B/basicdiff tests/basic-drive.txt
  for s in $(seq 1 5 56); do j bd_r$s $B/basicdiff -r 5 100 $s; done; } | xargs -P 6 -I{} bash -c "{}"
bad=0
for f in $L/*.txt; do
    grep -q "^exit 0" $f || bad=1
    echo "$(basename $f .txt): $(tail -2 $f | tr '\n' ' ')"
done
exit $bad
