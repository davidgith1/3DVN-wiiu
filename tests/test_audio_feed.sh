#!/bin/sh
# Runs tests/test_audio_feed.c for Ogg, MS-ADPCM and PCM music, with and without the PSP's
# audio thread. Needs a C compiler, ffmpeg (with libvorbis) and one music file to cut test
# clips from:  tests/test_audio_feed.sh SOME_MUSIC_FILE
set -e
[ $# -eq 1 ] || { echo "usage: $0 MUSIC_FILE"; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ff() { ffmpeg -nostdin -v error -y "$@"; }
# 2.3 s clips: a few 32 KB buffers per loop, and the loop point lands mid-buffer
ff -t 2.3 -i "$1" -ar 44100 -ac 2 -c:a libvorbis -q:a 4 "$work/stereo.ogg"
ff -t 2.3 -i "$1" -ar 22050 -ac 1 -c:a libvorbis -q:a 2 "$work/mono.ogg"
ff -t 2.3 -i "$1" -ar 44100 -ac 2 -c:a adpcm_ms "$work/adpcm.wav"
ff -t 2.3 -i "$1" -ar 22050 -ac 2 -c:a pcm_s16le "$work/pcm.wav"
ff -t 2.3 -i "$1" -ar 22050 -ac 1 -c:a pcm_s16le "$work/pcm_mono.wav"
for f in stereo.ogg mono.ogg adpcm.wav pcm.wav pcm_mono.wav; do ff -i "$work/$f" -f s16le "$work/$f.s16"; done
cd "$(dirname "$0")/.."
status=0
export ASAN_OPTIONS=detect_leaks=0
for mode in "" "-DVN_AUDIO_THREAD"; do
	echo "== ${mode:-audio_update() fills the buffers}"
	cc -O1 -g -Wall -fsanitize=address,undefined -DVN_SDL $mode -Iplatform/sdl/include -Iplatform/sdl -Isource \
		tests/test_audio_feed.c source/audio.c source/wav.c source/pack.c -lm -lpthread -o "$work/t"
	for f in stereo.ogg mono.ogg; do "$work/t" "$work/$f" "$work/$f.s16" 2 || status=1; done
	for f in adpcm.wav pcm.wav pcm_mono.wav; do "$work/t" "$work/$f" "$work/$f.s16" 0 || status=1; done
done
exit $status
