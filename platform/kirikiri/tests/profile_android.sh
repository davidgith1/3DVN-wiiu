#!/bin/sh
# profile_android.sh SERIAL [options]  -- measure the KiriKiri engine on an Android device
#
# Starts a KiriKiri game in the installed 3DVN app (KiriKiriActivity, with the frame profiler
# on: -krkrprof), drives it with taps and keys (logos, title, Start, text, the menu, the
# backlog, fast clicking), collects the profiler's lines from logcat (tag krkrprof) and writes
# a report: per phase averages, CPU, fps, the slowest passes.
#
# Safe on a device where the app is already installed and in use: it installs, uninstalls,
# pushes and deletes nothing. It does: read-only shell commands (pm path, ls, cat, wm size,
# date), am force-stop of the app (before and after: 3DVN and the game are closed!), am start,
# input tap / keyevent, logcat (read). The game saves into the app's internal files/ (no
# -datapath, so 3DVN's synced saves are not touched).
#
#   SERIAL            adb serial (emulator-5560, 192.168.0.52:5555, ...)
#   -g GAMEDIR        the game folder on the device (default: the app's kirikiri/ folders on
#                     every drive, g-senjou-kirikiri or gsenjou)
#   -a "ARGS"         engine options (default: the args line of GAMEDIR.kirikiri.txt, if any)
#   -p SECONDS        profiler period (default 5)
#   -t SECONDS        how long to wait for the title screen (default 240)
#   -o DIR            where to put logcat.txt, prof.txt, report.txt (default ./profile-SERIAL-TIME)
#   -l                the engine's own log too (KAG's lines; costs CPU, changes the numbers)
#   -k                keep the game running at the end (default: am force-stop)
#
# Requires: adb, awk. Example:
#   platform/kirikiri/tests/profile_android.sh 192.168.0.52:5555 -o /tmp/shield-prof
set -e
PKG=io.github.davidgith1.threedvn
[ -n "$1" ] && [ "${1#-}" = "$1" ] || { sed -n '2,30p' "$0"; exit 2; }
SERIAL=$1; shift
GAME= ARGS= ARGS_SET= PERIOD=5 TITLEWAIT=240 OUT= LOG= KEEP=
while getopts "g:a:p:t:o:lk" o; do
	case $o in
		g) GAME=$OPTARG ;; a) ARGS=$OPTARG; ARGS_SET=1 ;; p) PERIOD=$OPTARG ;; t) TITLEWAIT=$OPTARG ;;
		o) OUT=$OPTARG ;; l) LOG=1 ;; k) KEEP=1 ;; *) exit 2 ;;
	esac
done
A() { adb -s "$SERIAL" "$@"; }
SH() { adb -s "$SERIAL" shell "$@" </dev/null | tr -d '\r'; }
say() { echo "[$(date +%H:%M:%S)] $*"; }

[ "$(A get-state 2>/dev/null)" = device ] || { echo "no device $SERIAL"; exit 1; }
SH pm path $PKG | grep -q package: || { echo "$PKG is not installed on $SERIAL"; exit 1; }
OUT=${OUT:-./profile-$(echo "$SERIAL" | tr ':.' '__')-$(date +%Y%m%d-%H%M%S)}
mkdir -p "$OUT"

# the game
if [ -z "$GAME" ]; then
	for d in /storage/emulated/0 $(SH ls -d '/storage/*' 2>/dev/null | grep -v -e emulated -e self); do
		for n in g-senjou-kirikiri gsenjou; do
			g=$d/Android/data/$PKG/files/kirikiri/$n
			if SH ls "$g/startup.tjs" 2>/dev/null | grep -q startup.tjs; then GAME=$g; break 2; fi
		done
	done
fi
[ -n "$GAME" ] || { echo "no game found (give -g GAMEDIR)"; exit 1; }
if [ -z "$ARGS_SET" ]; then
	ARGS=$(SH cat "$GAME.kirikiri.txt" 2>/dev/null | sed -n 's/^args[ =:]*//p' | head -1)
fi
ENGINEARGS="$ARGS -krkrprof=$PERIOD"
[ -n "$LOG" ] && ENGINEARGS="$ENGINEARGS -krkrlog=yes"
say "device $SERIAL ($(SH getprop ro.product.model), Android $(SH getprop ro.build.version.release))"
say "game $GAME, engine args: $ENGINEARGS"

# screen and the game's picture in it (16:9, centred, landscape)
S=$(SH wm size | sed -n 's/.*: *//p' | tail -1)
W=${S%x*} H=${S#*x}
[ "$W" -lt "$H" ] && { t=$W; W=$H; H=$t; }
GW=$W; GH=$((W * 9 / 16)); [ "$GH" -gt "$H" ] && { GH=$H; GW=$((H * 16 / 9)); }
OX=$(((W - GW) / 2)); OY=$(((H - GH) / 2))
tap() { SH input tap $((OX + GW * $1 / 1000)) $((OY + GH * $2 / 1000)); }   # per mille of the picture
key() { SH input keyevent "$1"; }
say "screen ${W}x${H}, picture ${GW}x${GH} at $OX,$OY"

# start fresh, then the log from now on
SH am force-stop $PKG
SINCE=$(SH "date +'%m-%d %H:%M:%S.000'")
A logcat -v time -T "$SINCE" krkrprof:V SDL/APP:I AndroidRuntime:E DEBUG:V libc:F '*:S' > "$OUT/logcat.txt" 2>&1 &
LOGPID=$!
trap 'kill $LOGPID 2>/dev/null' EXIT INT TERM HUP
T0=$(date +%s)
SH am start -n $PKG/.KiriKiriActivity --es game "$GAME" --es args "'$ENGINEARGS'" | grep -v '^Starting' || true
el() { echo $(($(date +%s) - T0)); }
at() { grep '(3DVN) prof: t=' "$OUT/logcat.txt" | tail -1 | sed -n 's/.*| at //p'; }
waitfor() {   # PATTERN SECONDS [tap]: until the newest profiler line's place matches
	end=$(($(date +%s) + $2))
	while [ "$(date +%s)" -lt "$end" ]; do
		at | grep -q "$1" && return 0
		# Android's "Viewing full screen" note (first full-screen app) takes the taps: Got it
		SH dumpsys window | grep -q 'mCurrentFocus=.*ImmersiveModeConfirmation' && { key KEYCODE_TAB; key KEYCODE_ENTER; }
		[ -n "$3" ] && tap 500 500
		sleep 3
	done
	return 1
}
mark() { say "$*"; echo "$(SH "date +'%m-%d %H:%M:%S.000'") MARK $*" >> "$OUT/marks.txt"; }

mark "started"
if waitfor 'title\.ks' "$TITLEWAIT" tap; then mark "title screen after $(el) s (taps skip the logos)"; else mark "no title screen after $TITLEWAIT s (at: $(at))"; fi
sleep 4
mark "Start"
tap 497 611            # G-Senjou's Start (1272,880 of 2560x1440)
waitfor '^g[0-9]' 60 || true
sleep 8
mark "text: 12 lines, one every 2.5 s"
for i in 1 2 3 4 5 6 7 8 9 10 11 12; do tap 500 690; sleep 2.5; done
mark "menu (Back = right click), 4 s, close"
key KEYCODE_BACK; sleep 4; key KEYCODE_BACK; sleep 4
mark "backlog (X), 4 s, close"
key KEYCODE_BUTTON_X; sleep 4; key KEYCODE_BACK; sleep 4
mark "fast clicking: 20 taps, 0.4 s apart"
for i in $(seq 1 20); do tap 500 690; sleep 0.4; done
mark "idle 12 s"
sleep 12
mark "text: 6 lines, one every 2 s"
for i in 1 2 3 4 5 6; do tap 500 690; sleep 2; done
sleep $((PERIOD + 2))
mark "end after $(el) s"
[ -n "$KEEP" ] || SH am force-stop $PKG
sleep 1; kill $LOGPID 2>/dev/null || true

# the report
grep -a '(3DVN) prof' "$OUT/logcat.txt" | sed 's/^.*(3DVN) prof/(3DVN) prof/' > "$OUT/prof.txt" || true
sh "$(dirname "$0")/profile_report.sh" "$OUT/prof.txt" > "$OUT/report.txt"
{ echo; echo "device: $SERIAL $(SH getprop ro.product.model) Android $(SH getprop ro.build.version.release), screen ${W}x${H}"
  echo "game: $GAME, args: $ENGINEARGS"; echo "steps:"; sed 's/^/  /' "$OUT/marks.txt"
  echo "errors / crashes in logcat:"; grep -a -E ' [EF]/|FATAL|Fatal signal' "$OUT/logcat.txt" | head -20 | sed 's/^/  /'
} >> "$OUT/report.txt"
cat "$OUT/report.txt"
say "files in $OUT"
