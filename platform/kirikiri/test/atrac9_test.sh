#!/bin/sh
# Builds atrac9_test (src/Atrac9Dec3dvn.cpp's ATRAC9 decoder with LibAtrac9, as build_linux.sh
# fetched it into build-kirikiri/LibAtrac9) in podman (localhost/3dvn-krkr-build) and runs it on
# the given .at9 files. With ffmpeg on this machine, each file is also decoded by ffmpeg's own
# ATRAC9 decoder and compared.
#
#   platform/kirikiri/test/atrac9_test.sh FILES.at9...
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
OUT="$ROOT/build-kirikiri/atrac9_test"
LIB="$ROOT/build-kirikiri/LibAtrac9"
[ -d "$LIB/C/src" ] || { echo "run platform/kirikiri/build_linux.sh --sources first (fetches LibAtrac9)"; exit 1; }
mkdir -p "$OUT/inc/atrac9" "$OUT/files"
cp "$LIB/C/src/"*.c "$LIB/C/src/"*.h "$OUT/inc/atrac9/"
cp "$HERE/../src/Atrac9Dec3dvn.cpp" "$OUT/inc/"
cp "$HERE/atrac9_test.cpp" "$OUT/inc/"
sed -i 's|"../src/Atrac9Dec3dvn.cpp"|"Atrac9Dec3dvn.cpp"|' "$OUT/inc/atrac9_test.cpp"
ARGS=""
for f in "$@"; do
	b=$(basename "$f")
	cp "$f" "$OUT/files/$b"
	if command -v ffmpeg >/dev/null; then
		ffmpeg -v error -y -i "$f" -f f32le "$OUT/files/$b.f32" && ARGS="$ARGS /o/files/$b=/o/files/$b.f32" && continue
	fi
	ARGS="$ARGS /o/files/$b"
done
podman run --rm -v "$OUT:/o:Z" -w /o/inc localhost/3dvn-krkr-build sh -ec "
	for c in atrac9/*.c; do gcc -O2 -c \$c -o /o/\$(basename \$c .c).o; done
	g++ -O2 -I. atrac9_test.cpp /o/*.o -o /o/atrac9_test
	/o/atrac9_test $ARGS"
