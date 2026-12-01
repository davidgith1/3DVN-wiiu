#!/bin/sh
# Headless test of 3DVN with an ONScripter game in its list (podman: 3DVN's PC build image
# with Xvfb + xdotool). PLAY: a folder with 3dvn-pc, onsyuri and 3dvn/games/ (games/<name>
# may link to /game, the game mounted read-only, and to /pcgames, another read-only folder).
#   PLAY=/tmp/play GAME=/path/to/game [PCGAMES=folder] platform/onscripter/test/go3dvn.sh "STEPS"
T=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$T/shots"
podman run --rm -v "$T:/t:Z" -v "${PLAY:?}:/play" -v "${GAME:?}:/game:ro" \
	-v "${PCGAMES:-$T}:/pcgames:ro" -e STEPS="$1" -e SCREEN="${SCREEN:-1280x960}" \
	${IMAGE:-localhost/3dvn-krkr-integ} sh /t/run3dvn.sh
