#!/bin/bash
# Which static libraries are software float?  Counts the compiler's software
# float routines each one calls.
#   bash libcheck.sh [folder]        (default /opt/amiga/lib)
# 0 calls: built with -mhard-float, or no float maths in it; fits either build.
# 1 or 2 can still be an FPU build: conversions to and from 64-bit integers are
# always calls (Vorbis built for the FPU shows 1, 2 and 0; software float 150,
# 17 and 18).  "0 of 0 symbols" means the library could not be read.
NM=/opt/amiga/bin/m68k-amigaos-nm
"$NM" --version | head -1
for l in $(find "${1:-/opt/amiga/lib}" -name "*.a" -not -path "*/gcc/*"); do
  "$NM" "$l" 2>/dev/null | awk -v l="$l" '
    /___(add|sub|mul|div|eq|ne|lt|le|gt|ge|cmp|float|fix|extend|trunc)[a-z]*(sf|df)[a-z0-9]*$/ { n++ }
    END { printf "%5d of %6d symbols  %s\n", n, NR, l }'
done
