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
#
# 3DVN's changes are platform/onscripter/patches/*.patch.
set -e
ONSYURI_COMMIT=c8d053c1af   # 2026-11-21 (after v0.7.7beta)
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
for patch in "$HERE"/patches/*.patch; do
	[ -e "$patch" ] || continue
	git -C "$SRC" apply "$patch"   # in name order: onsyuri-english, onsyuri-renderscale
done

if [ "$1" = "--sources" ]; then
	echo "sources ready in $SRC"
	exit 0
fi

podman build -q -t localhost/3dvn-ons-build -f "$HERE/Containerfile" "$HERE" >/dev/null
podman run --rm -v "$OUT:/b:Z" -w /b/onsyuri/script localhost/3dvn-ons-build bash -ec '
	export CC=gcc CXX=g++ BUILD_TYPE=${BUILD_TYPE:-Release}
	# the libraries once (thirdparty/build/arch_linux64); then only the engine
	if [ -f ../thirdparty/build/arch_linux64/lib/libSDL2_mixer.a ]; then export SKIP_PORTS=yes; fi
	bash ./cross_linux64.sh onsyuri > /b/build.log 2>&1 || { tail -40 /b/build.log; exit 1; }
	rm -rf /b/dist && mkdir /b/dist
	cp ../build_linux64/onsyuri /b/dist/
	cp ../src/onsyuri/COPYING /b/dist/COPYING
'
ls -la "$OUT/dist"
