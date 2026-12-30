#!/bin/bash
# Build NovaMesa plus the benchmark for the host, or for m68k-linux to run
# under qemu-m68k. Nothing here is used by the Amiga build.
#
#   ./build.sh                                   native build -> out/bench
#   CC="m68k-linux-gnu-gcc -m68040" LDFLAGS=-static TAG=m68k ./build.sh
#   CC="m68k-linux-gnu-gcc -m68060 -fno-optimize-sibling-calls" LDFLAGS=-static TAG=m060 ./build.sh
#                                                then ../emu68model/work/harness out/bench_m060 ...
#                                                (ms/frame are then modelled PiStorm times)
#   CFLAGS=-DDEBUG TAG=debug ./build.sh          also prints the triangle function chosen
#   MATHS=amigamath.c ...                        its maths functions instead of the C library's
#
# Four programs are built:
#   bench  fill-rate bound: a corridor of large lightmapped polygons
#   geom   geometry bound: gears, many small triangles, lines, 2D quads
#   lines  a test: the driver's direct lines against swrast's, pixel by pixel
#   depth  a test: do all triangle functions give the same pixels and depths?
#
# Run:  out/bench [width height frames [ppm-prefix]]
#       ONLY=hint,filter,mode out/bench ...      run a single configuration
#       out/geom [width height frames [ppm-prefix]]
#       ONLY=n out/geom ...                      run a single workload
#       out/depth [count]
#       sftest.c                                 softfloat.c, for other programs; see its first lines
#       out/lines [count]                        (CFLAGS=-fsanitize=address TAG=asan to build it with)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC=$HERE/../../src
CC=${CC:-gcc}
TAG=${TAG:-host}
OBJ=$HERE/out/obj_$TAG
FLAGS="-O2 -fno-strict-aliasing -w -std=gnu99 $CFLAGS -include $HERE/stub/libraries/Picasso96.h -I$HERE/stub -I$SRC -I$SRC/amiga -I$HERE/../emu68model"
mkdir -p "$OBJ"
for f in $SRC/*.c $SRC/swrast/*.c $SRC/swrast_setup/*.c $SRC/tnl/*.c $SRC/math/*.c $SRC/array_cache/*.c $SRC/amiga/*.c; do
  b=$(basename "$f" .c)
  case $b in m_debug_*) continue;; esac
  rm -f "$OBJ/$b.o"   # so a file that fails to compile fails the link, instead of an old object being used
  $CC -c $FLAGS "$f" -o "$OBJ/$b.o" &
  while [ "$(jobs -r | wc -l)" -ge "$(nproc)" ]; do sleep 0.05; done
done
wait
for B in bench geom lines depth; do
  OUT=$HERE/out/$B; [ "$TAG" = host ] || OUT=$HERE/out/${B}_$TAG
  $CC $FLAGS "$HERE/$B.c" ${MATHS:+-fno-builtin "$HERE/$MATHS"} "$OBJ"/*.o -lm $LDFLAGS -o "$OUT"
  echo "built $OUT"
done
