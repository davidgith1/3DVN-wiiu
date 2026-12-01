#!/bin/sh
# Builds the ONScripter engine for 3DVN on Linux (PC): ONScripter-Yuri (SDL2; GPL-2.0) with
# 3DVN's patches, its libraries (SDL2, SDL2_image / _ttf / _mixer, Lua, libjpeg, bzip2) built
# from the fixed versions its own scripts fetch, and linked statically: one program that runs
# on any x86-64 Linux with glibc 2.36 or newer (X11 / XWayland; ALSA, PulseAudio).
#
#   platform/onscripter/build_linux.sh            (from the repository root; needs podman and git)
#   platform/onscripter/build_linux.sh --sources  (only fetch and patch, e.g. for the Android app)
#
# Output, build-onscripter/dist/:
#   onsyuri        the engine: onsyuri --root GAME_FOLDER --save-dir SAVES --enc:sjis
#   COPYING        its licence (GPL-2.0): it is a separate program, 3DVN starts it
#   fonts/MPLUS1CodeNS-Regular.ttf  the smooth font for English games (`font smooth` in
#                  games/<name>.onscripter.txt): M PLUS 1 Code made to replace Tsukihime's
#                  default.ttf (make_font.py); fonts/OFL-MPLUS1Code.txt its licence (SIL OFL 1.1)
#
# 3DVN's changes are platform/onscripter/patches/*.patch.
set -e
ONSYURI_COMMIT=c8d053c1af   # 2026-11-21 (after v0.7.7beta)
# M PLUS 1 Code (variable, SIL OFL 1.1) from Google Fonts' repository, 2026-11-30
FONTS_COMMIT=3be84ecb1cb6f259e6766badc72d86fcb28f5232
MPLUS_SHA256=ff68678c5bd7e9d9d6ab6d57e4355aabe30f6b8f8bff9bd59baf6a7807dcfd36
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT="$ROOT/build-onscripter"
SRC="$OUT/onsyuri"
mkdir -p "$OUT"

if [ ! -d "$SRC/.git" ]; then
	git clone -q https://github.com/YuriSizuku/OnscripterYuri.git "$SRC"
fi
git -C "$SRC" checkout -q "$ONSYURI_COMMIT"
# 3DVN's changes (again from a clean tree each time; thirdparty/, the fetched libraries, stays)
git -C "$SRC" checkout -q -- .
LC_ALL=C   # the patches in byte order of their names (a locale may sort onsyuri-framelog* otherwise)
export LC_ALL
for patch in "$HERE"/patches/*.patch; do
	[ -e "$patch" ] || continue
	git -C "$SRC" apply "$patch"   # in name order: onsyuri-android, -english, -framelog, -renderscale, -timing, -tvcontrols, -windowscale
done

if [ "$1" = "--sources" ]; then
	echo "sources ready in $SRC"
	exit 0
fi

# the font's source
FONTSRC="$OUT/font-src"
mkdir -p "$FONTSRC"
if [ ! -f "$FONTSRC/OFL.txt" ] || ! echo "$MPLUS_SHA256  $FONTSRC/MPLUS1Code.ttf" | sha256sum -c --status 2>/dev/null; then
	base=https://raw.githubusercontent.com/google/fonts/$FONTS_COMMIT/ofl/mplus1code
	curl -sfL -o "$FONTSRC/MPLUS1Code.ttf" "$base/MPLUS1Code%5Bwght%5D.ttf"
	curl -sfL -o "$FONTSRC/OFL.txt" "$base/OFL.txt"
	echo "$MPLUS_SHA256  $FONTSRC/MPLUS1Code.ttf" | sha256sum -c --status || { echo "M PLUS 1 Code: checksum differs"; exit 1; }
fi

podman build -q -t localhost/3dvn-ons-build -f "$HERE/Containerfile" "$HERE" >/dev/null
podman run --rm -v "$OUT:/b:Z" -v "$HERE:/p:ro,Z" -w /b/onsyuri/script localhost/3dvn-ons-build bash -ec '
	export CC=gcc CXX=g++ BUILD_TYPE=${BUILD_TYPE:-Release}
	# the libraries once (thirdparty/build/arch_linux64); then only the engine
	if [ -f ../thirdparty/build/arch_linux64/lib/libSDL2_mixer.a ]; then export SKIP_PORTS=yes; fi
	bash ./cross_linux64.sh onsyuri > /b/build.log 2>&1 || { tail -40 /b/build.log; exit 1; }
	rm -rf /b/dist && mkdir /b/dist
	cp ../build_linux64/onsyuri /b/dist/
	cp ../src/onsyuri/COPYING /b/dist/COPYING
	mkdir /b/dist/fonts
	python3 /p/make_font.py /b/font-src/MPLUS1Code.ttf /b/dist/fonts/MPLUS1CodeNS-Regular.ttf 400
	cp /b/font-src/OFL.txt /b/dist/fonts/OFL-MPLUS1Code.txt
'
ls -la "$OUT/dist"
