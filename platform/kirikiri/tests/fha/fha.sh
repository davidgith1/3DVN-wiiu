#!/bin/sh
# fha.sh "STEPS" [EXTRA]  -> s_*.png here; GAME = game target (default: English folder's data.xp3)
# Test harness for Fate/hollow ataraxia: copy run3.sh fha.sh en.sh ja.sh into a folder with the
# engine (krkrsdl2, libkagparser.so, font.ttf, font-ja.otf); game folders of links in
# build-kirikiri/fha/game (English) and game-ja (disc only); paths are this machine's.
T=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$T/save"
podman run --rm -v "$T:/t:Z" -v /home/david/3dvn-gsenjou:/home/david/3dvn-gsenjou:ro \
  -v /run/media/david/FATEFD:/run/media/david/FATEFD:ro -v /home/david/3dvn-gsenjou/3DVN-krkr-cxdec/build-kirikiri/fha:/home/david/3dvn-gsenjou/3DVN-krkr-cxdec/build-kirikiri/fha \
  -e SAVE="${SAVE:-/t/save/}" -e STEPS="$1" -e EXTRA="$2" -e WRAP="${WRAP:-}" -e SCREEN="${SCREEN:-1600x1200}" \
  -e GAME=${GAME:-/home/david/3dvn-gsenjou/3DVN-krkr-cxdec/build-kirikiri/fha/game/data.xp3} ${IMAGE:-localhost/krkr-build} sh /t/run3.sh
