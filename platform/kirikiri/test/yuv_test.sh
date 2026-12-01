#!/bin/sh
# Builds yuv_test (src/Yuv3dvn.h against pl_mpeg's plm_frame_to_bgra) for the PC (the C path) and
# with the Android NDK as static arm64 and armv7 programs (NEON) run under qemu-user, as neon_test.sh.
#
#   platform/kirikiri/test/yuv_test.sh [bench [FRAMES]]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
NDK=${ANDROID_NDK:-$(ls -d "$HOME"/Android/Sdk/ndk/* | sort -V | tail -1)}
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
OUT="$ROOT/build-kirikiri/yuv_test"
mkdir -p "$OUT"
FLAGS="-O2 -I$HERE/../src -I$ROOT/third_party/pl_mpeg"
for abi in ${YUV_TEST_ABIS:-pc aarch64 armv7a}; do
	case $abi in
		pc) CXX="${CXX:-g++}"; QEMU= ;;
		aarch64) CXX="$BIN/aarch64-linux-android24-clang++"; QEMU=qemu-aarch64-static ;;
		armv7a) CXX="$BIN/armv7a-linux-androideabi24-clang++"; QEMU=qemu-arm-static ;;
	esac
	if [ $abi = pc ]; then "$CXX" $FLAGS "$HERE/yuv_test.cpp" -o "$OUT/yuv_test-$abi"
	else "$CXX" $FLAGS -static -static-libstdc++ "$HERE/yuv_test.cpp" -o "$OUT/yuv_test-$abi"; fi
	echo "== $abi"
	if [ $abi = armv7a ] && [ "$(cat /proc/sys/kernel/pid_max)" -gt 65535 ]; then
		# 32-bit bionic aborts on a pid over 65535: in a container (see neon_test.sh)
		podman run --rm --security-opt seccomp=unconfined -v "$OUT:/o:Z" docker.io/library/debian:12 /o/yuv_test-$abi "$@"
	else
		$QEMU "$OUT/yuv_test-$abi" "$@"
	fi
done
