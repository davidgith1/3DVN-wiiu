#!/bin/sh
# Build the PSP release zip (with pspdev on PATH, PSPDEV set):
#   platform/psp/make_release.sh VERSION       e.g. 1.2.0
# Writes release/3dvn-psp-VERSION.zip: unzip to the memory stick's root. It holds
#   PSP/GAME/3DVN/EBOOT.PBP
#   PSP/GAME/3DVN/font.ttf            DejaVu Sans, for characters the PSP fonts lack
#   PSP/GAME/3DVN/font-LICENSE.txt
#   PSP/GAME/3DVN/games/              empty, for your games
#   PSP/GAME/3DVN/licenses/           the linked libraries' license texts
#   PSP/GAME/3DVN/THIRD_PARTY_NOTICES.md
# The font comes from your system's DejaVu package; set DEJAVU_DIR if it lives elsewhere.
set -e
VERSION=${1:?usage: make_release.sh VERSION}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
cd "$ROOT"
: "${PSPDEV:?set PSPDEV to the pspdev toolchain}"
for dir in "$DEJAVU_DIR" /usr/share/fonts/dejavu-sans-fonts /usr/share/fonts/truetype/dejavu /usr/share/fonts/TTF; do
	[ -n "$dir" ] && [ -f "$dir/DejaVuSans.ttf" ] && FONT="$dir/DejaVuSans.ttf" && break
done
[ -n "$FONT" ] || { echo "DejaVuSans.ttf not found: install DejaVu Sans or set DEJAVU_DIR" >&2; exit 1; }
for licence in /usr/share/licenses/dejavu-sans-fonts/LICENSE /usr/share/doc/fonts-dejavu-core/copyright \
		/usr/share/licenses/ttf-dejavu/LICENSE "$(dirname "$FONT")/LICENSE"; do
	[ -f "$licence" ] && FONT_LICENSE="$licence" && break
done
[ -n "$FONT_LICENSE" ] || { echo "DejaVu's LICENSE not found next to the font or in /usr/share/licenses" >&2; exit 1; }

[ -d build-psp ] || psp-cmake -S platform/psp -B build-psp
cmake --build build-psp
OUT=release
STAGE="$OUT/stage-psp"
APP="$STAGE/PSP/GAME/3DVN"
rm -rf "$STAGE" && mkdir -p "$APP/games" "$APP/licenses"
cp build-psp/EBOOT.PBP "$APP/"
cp "$FONT" "$APP/font.ttf"
cp "$FONT_LICENSE" "$APP/font-LICENSE.txt"
cp THIRD_PARTY_NOTICES.md "$APP/"
cp third_party/tremor/COPYING "$APP/licenses/tremor-COPYING.txt"
LICENSES="$PSPDEV/psp/share/licenses"
for pair in libogg/COPYING:libogg sdl2/LICENSE.txt:SDL2 sdl2-ttf/LICENSE.txt:SDL2_ttf \
		freetype2/FTL.TXT:FreeType harfbuzz/COPYING:HarfBuzz libpng/LICENSE:libpng zlib/README:zlib \
		bzip2/COPYING:bzip2 libintrafont/LICENSE:intraFont pspsdk/LICENSE:PSPSDK newlib/COPYING.NEWLIB:newlib; do
	src="$LICENSES/${pair%%:*}"
	[ -f "$src" ] || { echo "missing $src" >&2; exit 1; }
	cp "$src" "$APP/licenses/${pair##*:}.txt"
done
rm -f "$OUT/3dvn-psp-$VERSION.zip"
(cd "$STAGE" && python3 -I -c "
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[1], 'w', zipfile.ZIP_DEFLATED) as z:
    for folder, dirs, files in os.walk('PSP'):
        z.write(folder)
        for name in sorted(files): z.write(os.path.join(folder, name))
" "../3dvn-psp-$VERSION.zip")
rm -rf "$STAGE"
ls -la "$OUT/3dvn-psp-$VERSION.zip"
