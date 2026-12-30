#!/bin/bash
# Scores FitzQuake builds against a renderer that works out every texel exactly.
#
#   ./exact.sh reference          builds it: FitzQuake's test/hostbench/out/fq_exact
#   ./exact.sh shots <tag>...     every 11th frame of demo1 to 3, with out/fq_<tag>
#   ./exact.sh score <tag>...     compares them with the reference's
#
# e.g.  ./exact.sh reference; ./exact.sh shots exact hard; ./exact.sh score hard
#
# The reference is commit 759f9c7 with reference.patch: vertices rounded to
# 1/2048 pixel instead of 1/16, and in dualtex_span() s and t of each pixel from
# the plane through the vertices, in doubles.  Lightmap filter, mip levels and
# models are as they were in that commit.  Lower is better; what is left at best
# comes from those.
#
# Needs FitzQuake next to NovaMesa with run/id1/pak0.pak (its CLAUDE.md), the
# m68k-linux cross compiler, qemu-user-static, python3 with numpy and Pillow.
set -e
HERE=$(cd "$(dirname "$0")" && pwd); NM=$HERE/../../..
FQ=${FQ:-$NM/../FitzQuake/test/hostbench}; FQ=$(cd "$FQ" && pwd)
SHOTS=$HERE/out/shots; DEMOS="demo1 demo2 demo3"
what=$1; shift || true
case $what in
reference)
	T=$HERE/out/tree; rm -rf "$HERE/out/tree"; mkdir -p "$T"
	git -C "$NM" archive 759f9c7 | tar x -C "$T"
	patch -d "$T" -p1 < "$HERE/reference.patch"
	cd "$FQ"; NOVAMESA=$T TAG=exact LDFLAGS=-static \
		CC="m68k-linux-gnu-gcc -m68060 -fno-optimize-sibling-calls" ./build.sh ;;
shots)
	for t in "$@"; do for d in $DEMOS; do
		D=$SHOTS/$t/$d; mkdir -p "$D/id1"; ln -sf "$FQ/run/id1/pak0.pak" "$D/id1/pak0.pak"
		echo "timedemo $d" > "$D/id1/autoexec.cfg"
		(cd "$D"; FAKECLOCK=50 DUMPEVERY=11 DUMPPREFIX=s qemu-m68k-static "$FQ/out/fq_$t" \
			-nosound -nocdaudio -width 320 -height 240 > log.txt 2>&1) &
		while [ "$(jobs -r | wc -l)" -ge "$(nproc)" ]; do sleep 0.2; done
	done; done; wait ;;
score)
	python3 "$HERE/score.py" "$SHOTS" exact "$@" ;;
*)
	sed -n 2,10p "$0" ;;
esac
