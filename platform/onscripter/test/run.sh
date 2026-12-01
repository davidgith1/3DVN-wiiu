#!/bin/sh
# Inside the container (go.sh): the engine under Xvfb, driven by xdotool.
cd /t/shots
rm -f s_*.png console.log
Xvfb :9 -screen 0 ${SCREEN}x24 >/dev/null 2>&1 & XP=$!
sleep 2
export DISPLAY=:9
SDL_AUDIODRIVER=${AUDIO:-dummy} SDL_DISKAUDIOFILE=/t/shots/audio.raw $ENGINE --root /game ${SAVEOPT:---save-dir} /saves $EXTRA > console.log 2>&1 & KP=$!
win() { xdotool search --pid $KP 2>/dev/null | tail -1; }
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
		shot:*) import -window root s_${step#shot:}.png 2>/dev/null ;;
	esac
done
kill -TERM $KP 2>/dev/null; sleep 3; kill -9 $KP 2>/dev/null; kill $XP 2>/dev/null; sleep 1
