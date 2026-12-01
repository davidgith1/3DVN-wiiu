#!/bin/sh
# ja.sh NAME "STEPS": Japanese (disc only) game, fresh save folder saves/NAME, window 2x
T=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$T/saves"
GAME=/home/david/3dvn-gsenjou/3DVN-krkr-cxdec/build-kirikiri/fha/game-ja/data.xp3 SAVE=/t/saves/$1/ "$T/fha.sh" "wait:16 size:1600x1200 wait:3 $2" "${EXTRA:--realfontscale=1}"
