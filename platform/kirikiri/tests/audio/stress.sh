#!/bin/sh
# Audio stress test for the KiriKiri engine (the deadlock when the music changes, fixed by
# patches/krkrz-audio.patch): runs build-kirikiri/dist/krkrsdl2 headless in podman with a G-Senjou
# install, and stress.tjs switching the music (play / fadeIn / exchange / fadeOut / stop) and
# playing sounds every few ms; a frozen engine (no "stress alive" line for 25 s) is reported with
# gdb backtraces if the image has gdb (localhost/krkr-playtest does). The game folder's parent is
# mounted read-only at its own path (prepared game folders link into it).
#
#   platform/kirikiri/tests/audio/stress.sh GAME_FOLDER [SECONDS] [INSTANCES]
#   SCRIPT=audiocheck.tjs platform/kirikiri/tests/audio/stress.sh GAME_FOLDER 40 1
#       (behaviour check instead: looping, natural end, replay, fades, seek; prints "check:" lines)
#
# Results in build-kirikiri/audio-stress/N/: console.log, result.txt (OK / FROZEN / DIED, ticks),
# frozen.txt. Before the fix: 8 of 8 instances froze within seconds; after: 0.
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../../.." && pwd)
GAME=$(cd "$1" && pwd) || exit 1
SECS=${2:-240}; N=${3:-8}
IMAGE=${IMAGE:-localhost/krkr-playtest}
OUT="$ROOT/build-kirikiri/audio-stress"; rm -rf "$OUT"; mkdir -p "$OUT"
i=1
while [ $i -le $N ]; do
	mkdir -p "$OUT/$i"
	podman run --rm --cap-add=SYS_PTRACE -v "$ROOT/build-kirikiri/dist:/e:ro,Z" -v "$HERE:/s:ro,Z" \
	  -v "$OUT/$i:/o:Z" -v "$(cd "$GAME/.." && pwd):$(cd "$GAME/.." && pwd):ro" -e GAME="$GAME" -e SECS="$SECS" -e SCRIPT="${SCRIPT:-stress.tjs}" \
	  "$IMAGE" sh -c '
	Xvfb :9 -screen 0 1280x720x24 >/dev/null 2>&1 & XP=$!
	sleep 2
	export DISPLAY=:9
	SDL_AUDIODRIVER=dummy KRKR_LOG=1 /e/krkrsdl2 "$GAME/" \
		"-3dvn-test-eval=Scripts.execStorage(\"file://./s/$SCRIPT\")" -3dvn-test-evaldelay=8000 \
		> /o/console.log 2>&1 & KP=$!
	START=$(date +%s); LAST=0; LASTT=$START; RES=""
	while :; do
		sleep 2
		NOW=$(date +%s)
		if ! kill -0 $KP 2>/dev/null; then RES="DIED"; break; fi
		if [ "$SCRIPT" = stress.tjs ]; then
			C=$(grep -c "stress alive" /o/console.log)
			if [ "$C" != "$LAST" ]; then LAST=$C; LASTT=$NOW; fi
			if [ $((NOW - LASTT)) -ge 25 ] && [ $((NOW - START)) -ge 40 ]; then
				RES="FROZEN"
				command -v gdb >/dev/null && gdb -p $KP -batch -ex "thread apply all bt 30" > /o/frozen.txt 2>&1
				break
			fi
		fi
		if [ $((NOW - START)) -ge $SECS ]; then RES="OK"; break; fi
	done
	echo "$RES $(( $(date +%s) - START ))s $(grep "stress alive" /o/console.log | tail -1)" > /o/result.txt
	kill -9 $KP 2>/dev/null; kill $XP 2>/dev/null
	' >/dev/null 2>&1 &
	i=$((i + 1))
done
wait
for r in "$OUT"/*/result.txt; do echo "$(basename "$(dirname "$r")"): $(cat "$r")"; done
[ "${SCRIPT:-stress.tjs}" = stress.tjs ] || grep -h "check:" "$OUT"/*/console.log
