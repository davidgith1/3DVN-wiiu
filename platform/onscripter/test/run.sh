#!/bin/sh
# Inside the container (go.sh): the engine under Xvfb, driven by xdotool.
cd /t/shots
rm -f s_*.png console.log
Xvfb :9 -screen 0 ${SCREEN}x24 >/dev/null 2>&1 & XP=$!
sleep 2
export DISPLAY=:9
SDL_AUDIODRIVER=${AUDIO:-dummy} SDL_DISKAUDIOFILE=/t/shots/audio.raw $ENGINE --root /game ${SAVEOPT:---save-dir} /saves $EXTRA > console.log 2>&1 & KP=$!
win() { # the engine's window (by its process; else the one visible window)
	w=$(xdotool search --pid $KP 2>/dev/null | tail -1)
	[ -n "$w" ] || w=$(xdotool search --onlyvisible --class . 2>/dev/null | tail -1)
	echo $w
}
# the test controller's buttons: keypad keys (pad3dvnTestKey in the engine)
padkey() {
	case $1 in
		a) echo KP_5 ;; b) echo KP_0 ;; x) echo KP_Decimal ;; y) echo KP_Enter ;;
		back) echo KP_1 ;; start) echo KP_3 ;; lb) echo KP_7 ;; rb) echo KP_9 ;;
		lt) echo KP_Divide ;; rt) echo KP_Multiply ;; l3) echo KP_Subtract ;; r3) echo KP_Add ;;
		up) echo KP_8 ;; down) echo KP_2 ;; left) echo KP_4 ;; right) echo KP_6 ;; guide) echo Home ;;
	esac
}
pad() { # BUTTON SECONDS: held that long (a button press must last past one SDL event pump)
	W=$(win); xdotool windowfocus --sync $W 2>/dev/null
	k=$(padkey $1); xdotool keydown --window $W $k; sleep $2; xdotool keyup --window $W $k
}
for step in $STEPS; do
	case $step in
		wait:*) sleep ${step#wait:} ;;
		click:*) xy=${step#click:}; xdotool mousemove ${xy%,*} ${xy#*,} click 1 ;;
		rclick:*) xy=${step#rclick:}; xdotool mousemove ${xy%,*} ${xy#*,} click 3 ;;
		move:*) xy=${step#move:}; xdotool mousemove ${xy%,*} ${xy#*,} ;;
		wheel:*) xdotool click ${step#wheel:} ;;
		key:*) W=$(win); xdotool windowfocus --sync $W 2>/dev/null; xdotool key --window $W ${step#key:} ;;
		keydown:*) W=$(win); xdotool windowfocus --sync $W 2>/dev/null; xdotool keydown --window $W ${step#keydown:} ;;
		keyup:*) W=$(win); xdotool keyup --window $W ${step#keyup:} ;;
		pad:*) pad ${step#pad:} 0.15 ;;
		padhold:*) b=${step#padhold:}; pad ${b%:*} ${b#*:} ;;
		paddown:*) W=$(win); xdotool windowfocus --sync $W 2>/dev/null; xdotool keydown --window $W $(padkey ${step#paddown:}) ;;
		padup:*) W=$(win); xdotool keyup --window $W $(padkey ${step#padup:}) ;;
		shot:*) import -window root s_${step#shot:}.png 2>/dev/null ;;
	esac
done
kill -TERM $KP 2>/dev/null; sleep 3; kill -9 $KP 2>/dev/null; kill $XP 2>/dev/null; sleep 1
