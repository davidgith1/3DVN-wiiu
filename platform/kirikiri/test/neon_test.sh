#!/bin/sh
# Builds neon_test (KiriKiri's C pixel routines against src/Neon3dvn.cpp) with the Android NDK as
# static arm64 and armv7 programs and runs them under qemu-user (qemu-aarch64-static,
# qemu-arm-static). Needs the patched sources: platform/kirikiri/build_linux.sh --sources.
#
#   platform/kirikiri/test/neon_test.sh [bench [FRAMES]]
#   platform/kirikiri/test/neon_test.sh count NAME...   (arm64 binary built before: instructions
#       executed per call on one 1280-pixel row, C and NEON; qemu -one-insn-per-tb, a call's
#       share = (3 calls - 1 call) / 2)
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
K="$ROOT/build-kirikiri/krkrsdl2/external/krkrz"
NDK=${ANDROID_NDK:-$(ls -d "$HOME"/Android/Sdk/ndk/* | sort -V | tail -1)}
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
OUT="$ROOT/build-kirikiri/neon_test"
mkdir -p "$OUT"
if [ "$1" = count ]; then
	shift
	n() { qemu-aarch64-static -one-insn-per-tb -d nochain,exec -D /dev/stderr "$OUT/neon_test-aarch64" calls "$1" "$2" "$3" 2>&1 >/dev/null | grep -c Trace; }
	for f in "$@"; do
		c=$(( ($(n "$f" c 3) - $(n "$f" c 1)) / 2 )); v=$(( ($(n "$f" neon 3) - $(n "$f" neon 1)) / 2 ))
		printf '%-28s C %7d  NEON %7d\n' "$f" "$c" "$v"
	done
	exit 0
fi
SRC="$K/visual/tvpgl.c $K/visual/gl/blend_function.cpp $HERE/../src/Neon3dvn.cpp $HERE/neon_test.cpp"
INC="-I$HERE/stub -I$K/tjs2 -I$K/visual -I$K/visual/gl"
# as the engine's Android build (RelWithDebInfo: -O2)
for abi in ${NEON_TEST_ABIS:-aarch64 armv7a}; do
	case $abi in
		aarch64) CC="$BIN/aarch64-linux-android24-clang"; QEMU=qemu-aarch64-static ;;
		armv7a) CC="$BIN/armv7a-linux-androideabi24-clang"; QEMU=qemu-arm-static ;;
	esac
	objs=""
	for s in $SRC; do
		o="$OUT/$abi-$(basename "$s").o"
		case $s in
			*.c) "$CC" -O2 -DTVP_COMPILING_KRKRSDL2 $INC -c "$s" -o "$o" ;;
			*) "$CC"++ -O2 -std=gnu++14 -DTVP_COMPILING_KRKRSDL2 $INC -c "$s" -o "$o" ;;
		esac
		objs="$objs $o"
	done
	"$CC"++ -static -static-libstdc++ $objs -o "$OUT/neon_test-$abi"
	echo "== $abi"
	if [ $abi = armv7a ] && [ "$(cat /proc/sys/kernel/pid_max)" -gt 65535 ]; then
		# 32-bit bionic aborts on a pid over 65535: run it in a container (own pid numbers;
		# the host's binfmt qemu-arm runs it there; bionic calls personality(), which podman's seccomp
		# filter refuses)
		podman run --rm --security-opt seccomp=unconfined -v "$OUT:/o:Z" docker.io/library/debian:12 /o/neon_test-$abi "$@"
	else
		$QEMU "$OUT/neon_test-$abi" "$@"
	fi
done
