#!/bin/sh
# Headless test of the ONScripter engine (Xvfb + xdotool in podman), the game mounted read-only.
#   GAME=/path/to/game SAVES=/tmp/saves platform/onscripter/test/go.sh "STEPS" [ENGINE OPTIONS]
# STEPS: wait:SECONDS click:X,Y rclick:X,Y move:X,Y wheel:4|5 key:NAME keydown:NAME keyup:NAME shot:NAME
#        pad:BUTTON padhold:BUTTON:SECONDS paddown:BUTTON padup:BUTTON (with TESTPAD=1: the engine's virtual controller,
#        ONSYURI_TEST_PAD; BUTTON: a b x y back start lb rb lt rt l3 r3 up down left right)
# Screenshots: shots/s_NAME.png here; the engine's output: shots/console.log.
# The image needs Xvfb, xdotool and ImageMagick (localhost/krkr-build from the KiriKiri tests).
T=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$T/../../.." && pwd)
mkdir -p "$T/shots" "${SAVES:?set SAVES to a scratch save folder}"
podman run --rm -v "$T:/t:Z" -v "$ROOT/build-onscripter/dist:/e:ro" \
	-v "${GAME:?set GAME to the game folder}:/game:ro" -v "$SAVES:/saves" \
	-e STEPS="$1" -e EXTRA="$2" -e SCREEN="${SCREEN:-1280x960}" -e AUDIO="$AUDIO" -e SAVEOPT="$SAVEOPT" -e ONSYURI_TEST_PAD="$TESTPAD" -e ENGINE="${ENGINE:-/e/onsyuri}" \
	${IMAGE:-localhost/krkr-build} sh /t/run.sh
