#!/bin/sh
# en.sh NAME "STEPS": English game, fresh save folder saves/NAME, fullscreen 2x at the ticket counter first
T=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$T/saves"
SAVE=/t/saves/$1/ "$T/fha.sh" "wait:16 size:1600x1200 wait:3 $2" "${EXTRA:--realfontscale=1}"
