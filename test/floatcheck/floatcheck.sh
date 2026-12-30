#!/bin/bash
# Checks that a build's maths functions return their results where the code
# looks for them.  Builds two programs; run both on the Amiga (or FS-UAE).
#   bash floatcheck.sh          -> fc_soft and fc_hard in the current folder
GCC=/opt/amiga/bin/m68k-amigaos-gcc
NM=/opt/amiga/bin/m68k-amigaos-nm
LIB=${LIB:-/opt/amiga/lib}
cat > floatcheck.c <<'C'
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
static volatile double x = 2.0, y = 0.5, z = -3.75;
static volatile float f = 2.25f;
static const char *volatile num = "12.75";
static int bad;
static void ck(const char *name, double got, double want)
{
	double d = got - want;
	int ok = d > -1e-4 && d < 1e-4;
	if (!ok) bad++;
	printf("  %-10s %s\n", name, ok ? "ok" : "WRONG");
}
#ifdef VORBIS
extern float _float32_unpack(long val);
#endif
int main(void)
{
	int e; double ip;
	setvbuf(stdout, NULL, _IONBF, 0);
	printf("%s\n", TITLE);
#ifdef VORBIS
	ck("Vorbis", _float32_unpack(0x62000009L), 0.5625);
#endif
	ck("sqrt", sqrt(x), 1.4142135624); ck("sin", sin(y), 0.4794255386); ck("cos", cos(y), 0.8775825619);
	ck("floor", floor(z), -4.0); ck("ceil", ceil(z), -3.0); ck("fabs", fabs(z), 3.75); ck("fmod", fmod(z, x), -1.75);
	ck("ldexp", ldexp(z, 2), -15.0); ck("frexp", frexp(z, &e), -0.9375); ck("modf", modf(z, &ip), -0.75);
	ck("atof", atof(num), 12.75); ck("strtod", strtod(num, NULL), 12.75);
	ck("sqrtf", sqrtf(f), 1.5); ck("sinf", sinf(f), 0.7780731969); ck("floorf", floorf(f), 2.0);
	ck("pow", pow(x, y), 1.4142135624); ck("atan2", atan2(y, x), 0.2449786631);
	ck("tan", tan(y), 0.5463024898); ck("atan", atan(y), 0.4636476090); ck("asin", asin(y), 0.5235987756); ck("acos", acos(y), 1.0471975512);
	ck("exp", exp(y), 1.6487212707); ck("log", log(x), 0.6931471806); ck("log10", log10(x), 0.3010299957);
	printf(bad ? "%d WRONG\n" : "all fine\n", bad);
	return 0;
}
C
build() { # name, title, compile flags, link flags
	local v="" vl=""
	if [ -f $LIB/libvorbis.a ]; then v="-DVORBIS"; vl="$LIB/libvorbis.a $LIB/libogg.a"; fi
	$GCC -O2 $3 -noixemul -fno-builtin -w $v "-DTITLE=\"$2\"" -c floatcheck.c -o $1.o &&
	$GCC -noixemul $4 -o $1 $1.o $vl -lm -Wl,-Map,$1.map || { echo "$1: did not build"; return; }
	local m=$(grep -oE '^/[^ ]*libm\.a' $1.map | sort | uniq -c | sort -rn | awk 'NR == 1 { print $2 }')
	if [ -z "$m" ]; then echo "$1: built, but no maths library found in $1.map"; return; fi
	local n=$("$NM" "$m" 2>/dev/null | grep -cE '___(add|sub|mul|div)(sf|df)3$')
	local kind="FPU"; [ "$n" -gt 20 ] && kind="software float"
	echo "$1: maths library $m"
	echo "    is $kind ($n software float calls), this build needs $5"
	[ "$kind" = "$5" ] && echo "    matches" || echo "    DOES NOT MATCH"
}
build fc_soft "software float" "-m68060" "" "software float"
build fc_hard "-mhard-float" "-m68060 -mhard-float" "-m68060 -mhard-float" "FPU"
