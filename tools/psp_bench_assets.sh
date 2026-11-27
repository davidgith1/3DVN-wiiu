#!/bin/sh
# Makes the files tests/psp/audio_bench.c plays, from a game's own audio (needs ffmpeg):
#   tools/psp_bench_assets.sh OUT_DIR MUSIC.ogg VOICE0 VOICE1 VOICE2 VOICE3 VOICE4 VOICE5
# MUSIC: a 44.1 kHz stereo track (kept as it is; also made into music_adpcm.wav).
# VOICEn: voice clips (any format); v48_n.ogg is the clip as it is if it is a 48 kHz Ogg,
# otherwise re-encoded at 48 kHz; v22_n.ogg / v22_n.wav are 22.05 kHz mono Ogg (q2, as
# make_pack.py --ogg does for voices) and MS-ADPCM.
set -e
[ $# -eq 8 ] || { sed -n 2,7p "$0"; exit 2; }
out=$1; music=$2; shift 2
mkdir -p "$out"
ff() { ffmpeg -nostdin -v error -y "$@"; }
cp "$music" "$out/music.ogg"
ff -i "$music" -ar 44100 -ac 2 -c:a adpcm_ms "$out/music_adpcm.wav"
n=0
for voice in "$@"; do
	rate=$(ffprobe -v error -select_streams a:0 -show_entries stream=sample_rate,codec_name -of csv=p=0 "$voice")
	if [ "$rate" = "vorbis,48000" ]; then cp "$voice" "$out/v48_$n.ogg"
	else ff -i "$voice" -ar 48000 -ac 1 -c:a libvorbis -q:a 2 "$out/v48_$n.ogg"; fi
	ff -i "$voice" -ar 22050 -ac 1 -c:a libvorbis -q:a 2 "$out/v22_$n.ogg"
	ff -i "$voice" -ar 22050 -ac 1 -c:a adpcm_ms "$out/v22_$n.wav"
	n=$((n + 1))
done
ls -l "$out"
