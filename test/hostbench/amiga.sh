#!/bin/bash
# bench built with the owner's compiler and flags, NovaMesa as a library, run
# under vamos and compared with a PC build and with m68k-linux gcc's under qemu:
# byte order, the compiler and the calls between the two libraries all have to
# be right.
#
#   ./amiga.sh
#
# vamos' emulator has no fsin, fetox, flogn and the like, so those come from
# amigamath.c.  The maths library as such is for test/floatcheck, on an Amiga.
#
# Needs /opt/amiga and vamos (setup.sh).
set -e
export PATH=/opt/amiga/bin:$PATH
HERE=$(cd "$(dirname "$0")" && pwd); cd "$HERE"
O=$HERE/out/amiga; SRC=$HERE/../../src
mkdir -p "$O/obj" "$O/inc/libraries" "$O/inc/proto"; ln -sfn "$HERE/stub/GL" "$O/inc/GL"
echo '#include <libraries/Picasso96.h>' > "$O/inc/proto/Picasso96.h"
cat > "$O/inc/libraries/Picasso96.h" <<'H'
#ifndef P96MINI
#define P96MINI
#include <exec/types.h>
#include <intuition/intuition.h>
#include <graphics/displayinfo.h>
struct RenderInfo { APTR Memory; WORD BytesPerRow; WORD pad; ULONG RGBFormat; };
enum { RGBFB_A8R8G8B8 = 6, RGBFB_A8B8G8R8, RGBFB_R8G8B8A8, RGBFB_B8G8R8A8 };
#define P96IDA_ISP96 1
#define P96BMA_RGBFORMAT 2
ULONG p96GetModeIDAttr(ULONG, ULONG); ULONG p96GetBitMapAttr(struct BitMap *, ULONG);
ULONG p96WritePixelArray(struct RenderInfo *, UWORD, UWORD, struct RastPort *, UWORD, UWORD, UWORD, UWORD);
#endif
H
# bench.c for AmigaOS: real headers, Picasso96 stood in for, GREY as argument 5
python3 - "$O/bench_ami.c" <<'P'
import sys
s = open('bench.c').read()
def sub(a, b):
    global s
    assert s.count(a) == 1, a
    s = s.replace(a, b)
sub('#include "libraries/Picasso96.h"\n', '#include <proto/exec.h>\n#include <proto/dos.h>\n#include <libraries/Picasso96.h>\n')
s = s.replace('#ifdef __m68k__\n', '#if 0\n')
i = s.index('static double now(void)'); j = s.index('\n', i)
s = s[:i] + '''static double now(void) { return 0; }
ULONG p96GetModeIDAttr(ULONG a, ULONG b) { return 1; }
ULONG p96GetBitMapAttr(struct BitMap *a, ULONG b) { return RGBFB_A8R8G8B8; }
ULONG p96WritePixelArray(struct RenderInfo *a, UWORD b, UWORD c, struct RastPort *d, UWORD e, UWORD f, UWORD g, UWORD h) { return 0; }
#undef GetVPModeID
LONG GetVPModeID(CONST struct ViewPort *v) { return 0x50001000; }
''' + s[j:]
sub('static int W = 640, H = 480;', 'static int W = 640, H = 480;\nstatic const char *greyarg;')
s = s.replace('getenv("GREY")', 'greyarg')
sub('int main(int argc, char **argv)', 'unsigned long __stack = 400000;\nint main(int argc, char **argv)')
sub('\tif (argc > 4) dumpprefix', "\tgreyarg = (argc > 5) ? argv[5] : NULL;\n\tif (argc > 4 && argv[4][0] != '-') dumpprefix")
open(sys.argv[1], 'w').write(s)
P
F="-O2 -DNDEBUG -m68060 -mhard-float -noixemul -fno-strict-aliasing -fno-optimize-sibling-calls -w -I. -Iamiga -I$O/inc"
cd "$SRC"; rm -f "$O"/obj/*.o
ls *.c swrast/*.c swrast_setup/*.c tnl/*.c math/*.c array_cache/*.c amiga/*.c | grep -vE '(^|/)m_debug' |
	xargs -P"$(nproc)" -I{} sh -c "m68k-amigaos-gcc $F -c {} -o $O/obj/\$(basename {} .c).o"
rm -f "$O/libNovaMesa.a"; m68k-amigaos-ar rc "$O/libNovaMesa.a" "$O"/obj/*.o
m68k-amigaos-gcc $F -std=gnu99 -c "$O/bench_ami.c" -o "$O/bench.o"
m68k-amigaos-gcc $F -fno-builtin -c "$HERE/amigamath.c" -o "$O/amigamath.o"
m68k-amigaos-gcc -noixemul -m68060 -mhard-float -o "$O/bench" "$O/bench.o" "$O/amigamath.o" "$O/libNovaMesa.a" -lm
echo "built $O/bench"
cd "$HERE"
TAG=amipc MATHS=amigamath.c ./build.sh > /dev/null
TAG=amiqemu MATHS=amigamath.c CC="m68k-linux-gnu-gcc -m68060 -fno-optimize-sibling-calls" LDFLAGS=-static ./build.sh > /dev/null
sums() { grep -o '\[[0-9a-f]*\]$'; }
bad=0
for grey in 1 2; do
	(GREY=$grey out/bench_amipc 160 120 1 | sums > "$O/pc$grey.txt"
	 GREY=$grey qemu-m68k-static out/bench_amiqemu 160 120 1 | sums > "$O/qemu$grey.txt") &
	(cd "$O"; timeout 500 vamos -C 68040 -m 8192 -s 400 -V sys:. ./bench 160 120 1 - $grey 2>&1 | sums > amiga$grey.txt) &
done; wait
for grey in 1 2; do
	n=$(wc -l < "$O/amiga$grey.txt"); all=$(wc -l < "$O/qemu$grey.txt")
	d=$(diff "$O/qemu$grey.txt" "$O/amiga$grey.txt" | grep -c '^<' || true)
	p=$(diff "$O/pc$grey.txt" "$O/amiga$grey.txt" | grep -c '^<' || true)
	echo "GREY=$grey: $n of $all configurations ran, $d differ from qemu's, $p from the PC's"
	[ "$n" = "$all" ] && [ "$n" -gt 0 ] && [ "$d" = 0 ] && [ "$p" = 0 ] || bad=1
done
exit $bad
