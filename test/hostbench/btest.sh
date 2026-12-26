#!/bin/bash
# btest.sh <bench A> <bench B>: do two builds of bench draw the same pixels?
#
# Runs both over the lightmap and depth states that select different loops in
# the dualtex paths and compares the checksums they print.  RUN is put in
# front of each program, e.g.  RUN=qemu-m68k-static ./btest.sh a/bench_m060 b/bench_m060
A=$1; B=$2; bad=0; n=0
W=${W:-320}; H=${H:-240}; F=${F:-4}
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
sums() { grep -o '\[[0-9a-f]*\]$'; }
for grey in "" 1 2; do for scale in 1 3 12 40; do for less in "" 1; do
  export LMSCALE=$scale
  [ -n "$grey" ] && export GREY=$grey || unset GREY
  [ -n "$less" ] && export LESS=$less || unset LESS
  $RUN "$A" $W $H $F | sums > "$T/a" & $RUN "$B" $W $H $F | sums > "$T/b" & wait
  c=$(wc -l < "$T/a"); n=$((n + c))
  d=$(diff "$T/a" "$T/b" | grep -c '^<')
  [ "$c" -gt 0 ] || { echo "GREY=$grey LMSCALE=$scale LESS=$less: no output"; bad=$((bad + 1)); }
  [ "$d" = 0 ] || { echo "GREY=$grey LMSCALE=$scale LESS=$less: $d of $c configurations differ"; bad=$((bad + d)); }
done; done; done
echo "$n configurations compared, $bad differ"
[ "$bad" = 0 ]
