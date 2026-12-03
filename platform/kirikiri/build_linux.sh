#!/bin/sh
# Builds the KiriKiri engine for 3DVN on Linux (PC): Kirikiri SDL2 with 3DVN's patches and
# built-in plugin stand-ins, plus the KAGParser plugin KAG games need.
#
#   platform/kirikiri/build_linux.sh          (from the repository root; needs podman and git)
#   platform/kirikiri/build_linux.sh --sources    (only fetch and patch, for the Android app)
#
# Output, build-kirikiri/dist/:
#   krkrsdl2           the engine: krkrsdl2 GAME_FOLDER/
#   libkagparser.so    KAGParser (loaded by the engine at start, from next to it)
#   font.ttf           Liberation Serif (SIL OFL), the default font: games' text is drawn with it
#   font-ja.otf        Noto Sans JP (SIL OFL): Japanese text (a game's Japanese face names)
#
# Sources are fetched at fixed versions (MIT: Kirikiri SDL2 / Kirikiri Z; KAGParser: W.Dee's
# KiriKiri license). 3DVN's changes are platform/kirikiri/patches/*.patch and src/.
set -e
KRKRSDL2_COMMIT=16a55558a7ef7b00cf8ba64db13dffdc5af93271
KAGPARSER_COMMIT=b26f476
LIBATRAC9_COMMIT=efca2e3af35562a09a9bb6deed90e45b4b824dc4   # ATRAC9 decoder (MIT), 2025-03-14
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
OUT="$ROOT/build-kirikiri"
SRC="$OUT/krkrsdl2"
mkdir -p "$OUT"

if [ ! -d "$SRC/.git" ]; then
	git clone -q https://github.com/krkrsdl2/krkrsdl2.git "$SRC"
	git -C "$SRC" checkout -q "$KRKRSDL2_COMMIT"
	git -C "$SRC" submodule update -q --init --recursive --depth 1
fi
# 3DVN's changes (again from a clean tree each time)
git -C "$SRC" checkout -q -- .
git -C "$SRC/external/krkrz" checkout -q -- .
git -C "$SRC" apply "$HERE/patches/krkrsdl2.patch"
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz.patch"
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-audio.patch"   # sound: lock order (deadlock)
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-pilerect.patch"   # Layer.pileRect/blendRect
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-fontcache.patch"   # fonts: faces kept, metrics in pages
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-focus.patch"   # arrow keys: focus the nearest button that way
# C pixel routines (ARM): alpha as KiriKiri 2's MMX / the SSE2 ones, Photoshop blends as SSE2
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-psalpha.patch"
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-autopath.patch"   # auto path table extended, not rebuilt
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-autopathcache.patch"   # archives' names kept for full rebuilds; 16384 hash buckets
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-tjsspeed.patch"   # TJS speed-ups (src/TjsSpeed3dvn.cpp)
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-sjis.patch"   # text that is not UTF-8 read as Shift_JIS (CP932, user area to U+E000..)
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-fontja.patch"   # a Japanese face name the system lacks: font-ja.otf
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-moviealias.patch"   # a missing .mp4 movie: the .mpg of that name
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-objectlist.patch"   # tObjectList: delete[] what new[] made (was TJS_free)
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-blendskip.patch"   # C blends: a transparent source pixel skipped (where the C runs: Wii U; ARM/x86 have NEON/SSE2 for these)
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-tlg5thread.patch"   # TLG5: the next block decompressed on a second thread (big-endian: Wii U)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-android.patch"   # Android only (#ifdef)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-storage.patch"   # folder listings kept; exePath
git -C "$SRC" apply "$HERE/patches/krkrsdl2-lookups.patch"   # missing names answered from the listings
git -C "$SRC" apply "$HERE/patches/krkrsdl2-filepos.patch"   # no seek system call to where a file is
git -C "$SRC" apply "$HERE/patches/krkrsdl2-tlg.patch"   # TLG5 decoding (src/Tlg3dvn.cpp)
# log switch and frame profiler (src/Profile3dvn.cpp; KRKR_LOG / KRKR_PROF, -krkrlog / -krkrprof)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-profile.patch"
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-profile.patch"
git -C "$SRC/external/krkrz" apply "$HERE/patches/krkrz-realfontaa.patch"   # the real font always anti-aliased (-realfontaa=no: the game's setting)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-keys.patch"   # Android Back: Esc in a yes / no dialog
# continuous handlers once a display frame, the main loop waits in between (-krkrfps / KRKR_FPS)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-idle.patch"
git -C "$SRC" apply "$HERE/patches/krkrsdl2-upload.patch"   # only the changed part of the picture to the GPU
git -C "$SRC" apply "$HERE/patches/krkrsdl2-clear.patch"   # the screen cleared (glClear), not drawn over: 4K
git -C "$SRC" apply "$HERE/patches/krkrsdl2-exeoptions.patch"   # options embedded in a KiriKiri 2 .exe
git -C "$SRC" apply "$HERE/patches/krkrsdl2-unlink.patch"   # Plugins.unlink of a built-in plugin
git -C "$SRC" apply "$HERE/patches/krkrsdl2-gamefolder.patch"   # a Windows install: data.xp3, <exe>.cf (src/GameFolder3dvn.cpp)
git -C "$SRC" apply "$HERE/patches/krkrsdl2-dialogs.patch"   # dialogs: hi-res text for the main window only; layered windows (src/Layered3dvn.cpp)
echo src/3dvn/Profile3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/Tlg3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/TjsSpeed3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/CxDec3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/XorDec3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/GameFolder3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/Layered3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/Kr2Plugins3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
echo src/3dvn/Atrac9Dec3dvn.cpp >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
mkdir -p "$SRC/src/3dvn"
cp "$HERE/src/Builtin3dvn.cpp" "$HERE/src/HiresText3dvn.cpp" "$SRC/src/3dvn/"
cp "$HERE/src/Effects3dvn.cpp" "$HERE/src/Neon3dvn.cpp" "$HERE/src/GpuTrans3dvn.cpp" "$SRC/src/3dvn/"
cp "$HERE/src/Profile3dvn.cpp" "$HERE/src/Profile3dvn.h" "$SRC/src/3dvn/"
cp "$HERE/src/Tlg3dvn.cpp" "$HERE/src/TjsSpeed3dvn.cpp" "$SRC/src/3dvn/"
cp "$HERE/src/CxDec3dvn.cpp" "$HERE/src/Kr2Plugins3dvn.cpp" "$SRC/src/3dvn/"   # cxdec.tpm stand-in (CxEncryption)
cp "$HERE/src/XorDec3dvn.cpp" "$HERE/src/GameFolder3dvn.cpp" "$SRC/src/3dvn/"   # sys.tpm stand-in; a Windows install
cp "$HERE/src/Layered3dvn.cpp" "$SRC/src/3dvn/"   # layeredwindow.dll, built in
cp "$ROOT/source/stb_vorbis.h" "$SRC/src/3dvn/"
# ATRAC9 (.at9 voices, kratrac9.dll): LibAtrac9's C decoder (MIT, Alex Barney) into src/3dvn/atrac9/
if [ ! -d "$OUT/LibAtrac9/.git" ]; then
	git clone -q https://github.com/Thealexbarney/LibAtrac9.git "$OUT/LibAtrac9"
fi
git -C "$OUT/LibAtrac9" checkout -q "$LIBATRAC9_COMMIT"
rm -rf "$SRC/src/3dvn/atrac9" && mkdir -p "$SRC/src/3dvn/atrac9"
cp "$OUT/LibAtrac9/C/src/"*.c "$OUT/LibAtrac9/C/src/"*.h "$OUT/LibAtrac9/LICENSE" "$SRC/src/3dvn/atrac9/"
for f in "$OUT/LibAtrac9/C/src/"*.c; do
	echo "src/3dvn/atrac9/$(basename "$f")" >> "$SRC/src/config/src_list/kirikirisdl2/sources.txt"
done
cp "$HERE/src/Atrac9Dec3dvn.cpp" "$SRC/src/3dvn/"
# movies (VideoOverlay, in place of Kirikiri SDL2's VideoOvlImpl.cpp): MPEG-1 through pl_mpeg
cp "$HERE/src/Movie3dvn.cpp" "$HERE/src/Yuv3dvn.h" "$ROOT/third_party/pl_mpeg/pl_mpeg.h" "$SRC/src/3dvn/"

if [ ! -d "$OUT/KAGParser/.git" ]; then
	git clone -q https://github.com/krkrsdl2/KAGParser.git "$OUT/KAGParser"
	git -C "$OUT/KAGParser" checkout -q "$KAGPARSER_COMMIT"
fi
git -C "$OUT/KAGParser" checkout -q -- .
git -C "$OUT/KAGParser" apply "$HERE/patches/kagparser.patch"   # curLineStr not copied each read
grep -q "<cstring>" "$OUT/KAGParser/KAGParser.h" || sed -i 's/#include <vector>/#include <vector>\n#include <cstring>/' "$OUT/KAGParser/KAGParser.h"

# --sources: stop here, with the plugin stub made on this machine (needs python3): what the
# Android app's Gradle build uses (platform/android, see README.md "Android")
if [ "$1" = "--sources" ]; then
	rm -rf "$OUT/stub" && mkdir "$OUT/stub"
	(cd "$SRC" && python3 ./src/core/base/sdl2/makestub.py "$OUT/stub" >/dev/null)
	echo "sources ready in $OUT"
	exit 0
fi

podman build -q -t localhost/3dvn-krkr-build -f "$HERE/Containerfile" "$HERE" >/dev/null
podman run --rm -v "$OUT:/b:Z" -w /b localhost/3dvn-krkr-build sh -ec '
	# the plugin stub (also regenerates the engine side of it, as Kirikiri SDL2 CI does)
	rm -rf stub && mkdir stub
	(cd krkrsdl2 && python3 ./src/core/base/sdl2/makestub.py /b/stub >/dev/null)
	cmake -S krkrsdl2 -B krkrsdl2/build -G Ninja -DCMAKE_BUILD_TYPE=Release -DSDL_PIPEWIRE=OFF >/dev/null
	cmake --build krkrsdl2/build > /tmp/build.log 2>&1 || { grep -B2 -A8 "error" /tmp/build.log | head -60; echo "build failed"; exit 1; }
	tail -1 /tmp/build.log
	rm -rf kagbuild && mkdir kagbuild && cp stub/tp_stub.* kagbuild/ && cp -r KAGParser kagbuild/KAGParser
	cmake -S kagbuild/KAGParser -B kagbuild/build -G Ninja -DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_POLICY_VERSION_MINIMUM=3.5 >/dev/null
	cmake --build kagbuild/build > /tmp/kag.log 2>&1 || { tail -40 /tmp/kag.log; echo "KAGParser build failed"; exit 1; }
	tail -1 /tmp/kag.log
	rm -rf dist && mkdir dist
	cp krkrsdl2/build/krkrsdl2 kagbuild/build/libkagparser.so dist/
	cp /usr/share/fonts/liberation-serif-fonts/LiberationSerif-Regular.ttf dist/font.ttf
	cp /usr/share/fonts/google-noto-sans-jp-fonts/NotoSansJP-Regular.otf dist/font-ja.otf   # Noto Sans JP (SIL OFL)
'
ls -la "$OUT/dist"
