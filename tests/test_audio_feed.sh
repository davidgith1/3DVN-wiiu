#!/bin/sh
# Runs tests/test_audio_feed.c for Ogg, MS-ADPCM, PCM and FLAC music (FLAC: the PC / Wii U
# build), each also with loop points, with and without the PSP's
# audio thread. Needs a C compiler, ffmpeg (with libvorbis) and one music file to cut test
# clips from:  tests/test_audio_feed.sh SOME_MUSIC_FILE
set -e
[ $# -eq 1 ] || { echo "usage: $0 MUSIC_FILE"; exit 2; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
ff() { ffmpeg -nostdin -v error -y "$@"; }
clip() { src=$1; shift; ff -t 2.3 -i "$src" -vn "$@"; }   # -vn: no cover art
# 2.3 s clips: a few 32 KB buffers per loop, and the loop point lands mid-buffer
clip "$1" -ar 44100 -ac 2 -c:a libvorbis -q:a 4 "$work/stereo.ogg"
clip "$1" -ar 22050 -ac 1 -c:a libvorbis -q:a 2 "$work/mono.ogg"
clip "$1" -ar 44100 -ac 2 -c:a adpcm_ms "$work/adpcm.wav"
clip "$1" -ar 22050 -ac 2 -c:a pcm_s16le "$work/pcm.wav"
clip "$1" -ar 22050 -ac 1 -c:a pcm_s16le "$work/pcm_mono.wav"
clip "$1" -ar 48000 -ac 2 -c:a flac "$work/stereo.flac"
clip "$1" -ar 22050 -ac 1 -c:a flac "$work/mono.flac"
for f in stereo.ogg mono.ogg adpcm.wav pcm.wav pcm_mono.wav stereo.flac mono.flac; do ff -i "$work/$f" -f s16le "$work/$f.s16"; done
# loop points (frames): from 0.61 s to 1.83 s, at each file's rate; both land mid-buffer and
# (ADPCM) mid-block
loop() { awk -v r="$1" 'BEGIN { printf "%d %d %d", 0.61 * r, 1.83 * r, r }'; }
cd "$(dirname "$0")/.."
status=0
export ASAN_OPTIONS=detect_leaks=0
for mode in "" "-DVN_AUDIO_THREAD"; do
	echo "== ${mode:-audio_update() fills the buffers}"
	cc -O1 -g -Wall -fsanitize=address,undefined -DVN_SDL $mode -Iplatform/sdl/include -Iplatform/sdl -Isource \
		tests/test_audio_feed.c source/audio.c source/wav.c source/pack.c -lm -lpthread -o "$work/t"
	for f in stereo.ogg mono.ogg; do "$work/t" "$work/$f" "$work/$f.s16" 2 || status=1; done
	for f in adpcm.wav pcm.wav pcm_mono.wav stereo.flac mono.flac; do "$work/t" "$work/$f" "$work/$f.s16" 0 || status=1; done
	echo "-- with loop points"
	"$work/t" "$work/stereo.ogg" "$work/stereo.ogg.s16" 2 $(loop 44100) || status=1
	"$work/t" "$work/mono.ogg" "$work/mono.ogg.s16" 2 $(loop 22050) || status=1
	"$work/t" "$work/adpcm.wav" "$work/adpcm.wav.s16" 0 $(loop 44100) || status=1
	"$work/t" "$work/pcm.wav" "$work/pcm.wav.s16" 0 $(loop 22050) || status=1
	"$work/t" "$work/stereo.flac" "$work/stereo.flac.s16" 0 $(loop 48000) || status=1
	"$work/t" "$work/mono.flac" "$work/mono.flac.s16" 0 $(loop 22050) || status=1
done
exit $status
