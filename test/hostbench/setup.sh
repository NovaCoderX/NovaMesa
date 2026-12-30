#!/bin/bash
# Everything the tests here and FitzQuake's test/hostbench need, for a fresh
# Ubuntu container.  Run as root; what is there already is left alone.
#
# The Amiga toolchain is an asset of a release of NovaCoderX/DOSBox, a private
# repository: gh has to be able to read it.  Only amiga.sh needs it.
HERE=$(cd "$(dirname "$0")" && pwd)
FQ=${FQ:-$HERE/../../../FitzQuake/test/hostbench}
OPT=${OPT:-/opt}
T=$(mktemp -d)

need() { command -v "$1" > /dev/null; }
need m68k-linux-gnu-gcc && need qemu-m68k-static ||
	{ apt-get update -qq; apt-get install -y -qq gcc-m68k-linux-gnu qemu-user-static > /dev/null; }
python3 -c 'import numpy, PIL' 2> /dev/null || pip install -q numpy pillow
need vamos || pip install -q amitools greenlet machine68k
[ -x "$HERE/../emu68model/work/harness" ] || (cd "$HERE/../emu68model" && ./setup.sh > "$T/model.txt" 2>&1)

if [ -d "$FQ" ] && [ ! -e "$FQ/run/id1/pak0.pak" ]; then      # Quake shareware
	mkdir -p "$FQ/run/id1"
	curl -fsSL -o "$T/q.tgz" https://www.libsdl.org/projects/quake/data/quakesw-1.0.6.tar.gz &&
		tar xzf "$T/q.tgz" -C "$T" && cp "$(find "$T" -iname pak0.pak | head -1)" "$FQ/run/id1/pak0.pak"
	echo "5906e5998fc3d896ddaf5e6a62e03abb  $FQ/run/id1/pak0.pak" | md5sum -c --quiet
fi

if [ ! -x "$OPT/amiga/bin/m68k-amigaos-gcc" ]; then
	R=repos/NovaCoderX/DOSBox/releases
	id=$(gh api "$R/tags/toolchain-gcc13.3-20261220" --jq '.assets[] | select(.name == "amiga-toolchain-gcc13.3.tar.xz") | .id')
	gh api -H "Accept: application/octet-stream" "$R/assets/$id" > "$T/tc.tar.xz" &&
		echo "c3fc3ed2631504662ed217b54c23d5721f7b5e7737b8bd1f058fd7567a04b0d9  $T/tc.tar.xz" | sha256sum -c --quiet &&
		mkdir -p "$T/tc" && tar xJf "$T/tc.tar.xz" -C "$T/tc" &&
		mkdir -p "$OPT" && mv "$(dirname "$(dirname "$(find "$T/tc" -name m68k-amigaos-gcc | head -1)")")" "$OPT/amiga"
fi
rm -r "$T"
for f in "$(command -v m68k-linux-gnu-gcc)" "$(command -v qemu-m68k-static)" "$(command -v vamos)" \
	"$HERE/../emu68model/work/harness" "$FQ/run/id1/pak0.pak" "$OPT/amiga/bin/m68k-amigaos-gcc"; do
	[ -e "$f" ] && echo "ok       $f" || echo "MISSING  $f"
done
