#!/bin/sh
# Builds tlg_test (KiriKiri's C TLG5 routines against src/Tlg3dvn.cpp) for x86-64 (in podman,
# localhost/krkr-build), and with the Android NDK as static arm64 and armv7 programs run under
# qemu-user (as neon_test.sh), and runs each on random data and the given .tlg files. Under qemu
# the times are not the device's, but their ratio follows the instructions executed.
#
#   platform/kirikiri/test/tlg_test.sh [FILES.tlg...]     (e.g. $(find GAME_UNPACKED/image -name '*.tlg'))
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
NDK=${ANDROID_NDK:-$(ls -d "$HOME"/Android/Sdk/ndk/* | sort -V | tail -1)}
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
OUT="$ROOT/build-kirikiri/tlg_test"
mkdir -p "$OUT"
LIST="$OUT/files.txt"
for f in "$@"; do echo "$f"; done > "$LIST"
for abi in ${TLG_TEST_ABIS:-x86_64 aarch64 armv7a}; do
	echo "== $abi"
	case $abi in
		x86_64)
			podman run --rm -v "$HERE/..:/k:Z,ro" -v "$OUT:/o:Z" localhost/krkr-build g++ -O2 -o /o/tlg_test-x86_64 /k/test/tlg_test.cpp
			"$OUT/tlg_test-x86_64" $(cat "$LIST") ;;
		aarch64)
			"$BIN/aarch64-linux-android24-clang++" -O2 -static -static-libstdc++ "$HERE/tlg_test.cpp" -o "$OUT/tlg_test-$abi"
			qemu-aarch64-static "$OUT/tlg_test-$abi" $(cat "$LIST") ;;
		armv7a)
			"$BIN/armv7a-linux-androideabi24-clang++" -O2 -static -static-libstdc++ "$HERE/tlg_test.cpp" -o "$OUT/tlg_test-$abi"
			if [ "$(cat /proc/sys/kernel/pid_max)" -gt 65535 ]; then
				# 32-bit bionic aborts on a pid over 65535: in a container (see neon_test.sh)
				podman run --rm --security-opt seccomp=unconfined -v "$OUT:/o:Z" -v /home:/home:ro docker.io/library/debian:12 /o/tlg_test-$abi $(cat "$LIST")
			else
				qemu-arm-static "$OUT/tlg_test-$abi" $(cat "$LIST")
			fi ;;
	esac
done
