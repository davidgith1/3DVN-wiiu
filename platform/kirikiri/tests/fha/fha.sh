#!/bin/sh
# fha.sh "STEPS" [EXTRA]  -> s_*.png here; GAME = game target (default: English folder's data.xp3)
# Test harness for Fate/hollow ataraxia: copy run3.sh fha.sh en.sh ja.sh into a folder with the
# engine (krkrsdl2, libkagparser.so, font.ttf, font-ja.otf), e.g. build-kirikiri/t; game folders
# of links in FHA (default: build-kirikiri/fha, next to t/): game (English) and game-ja (disc
# only); the links may point anywhere under /home/david/3dvn-gsenjou (mounted read-only) or the disc.
T=$(cd "$(dirname "$0")" && pwd)
FHA=${FHA:-$(cd "$T/../fha" && pwd)}
mkdir -p "$T/save"
podman run --rm -v "$T:/t:Z" -v /home/david/3dvn-gsenjou:/home/david/3dvn-gsenjou:ro \
  $([ -d /run/media/david/FATEFD ] && echo -v /run/media/david/FATEFD:/run/media/david/FATEFD:ro) -v "$FHA:$FHA" \
  -e SAVE="${SAVE:-/t/save/}" -e STEPS="$1" -e EXTRA="$2" -e WRAP="${WRAP:-}" -e AUDIO="${AUDIO:-dummy}" -e SCREEN="${SCREEN:-1600x1200}" \
  -e GAME=${GAME:-$FHA/game/data.xp3} ${IMAGE:-localhost/krkr-build} sh /t/run3.sh
