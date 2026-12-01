#!/bin/sh
# STEPS: "wait:N" "click:X,Y" "shot:NAME" "key:NAME"
cd /t
rm -f s_*.png console.log
Xvfb :9 -screen 0 ${SCREEN:-1280x720}x24 >/dev/null 2>&1 & XP=$!
sleep 2
export DISPLAY=:9
SDL_AUDIODRIVER=${AUDIO:-dummy} SDL_DISKAUDIOFILE=/t/audio.raw KRKR_LOG=1 $WRAP ./krkrsdl2 ${GAME:-/t/game/} -datapath=${SAVE:-/t/save/} $EXTRA > /t/console.log 2>&1 & KP=$!
for step in $STEPS; do
	case $step in
		wait:*) sleep ${step#wait:} ;;
		click:*) xy=${step#click:}; xdotool mousemove ${xy%,*} ${xy#*,} click 1 ;;
		rclick:*) xy=${step#rclick:}; xdotool mousemove ${xy%,*} ${xy#*,} click 3 ;;
		move:*) xy=${step#move:}; xdotool mousemove ${xy%,*} ${xy#*,} ;;
		wheel:*) xdotool click ${step#wheel:} ;;
		keydown:*) W=$(xdotool search --onlyvisible --pid $KP | head -1); xdotool windowfocus --sync $W 2>/dev/null; xdotool keydown ${step#keydown:} ;;
		keyup:*) xdotool keyup ${step#keyup:} ;;
		key:*) W=$(xdotool search --onlyvisible --pid $KP | head -1); xdotool windowfocus --sync $W 2>/dev/null; xdotool key --window $W ${step#key:} ;;
		size:*) s=${step#size:}; for W in $(xdotool search --pid $KP); do xdotool windowsize $W ${s%x*} ${s#*x}; xdotool windowmove $W 0 0; done; xdotool search --pid $KP getwindowgeometry %@ >> /t/console.log 2>&1 ;;
		shot:*) import -window root /t/s_${step#shot:}.png 2>/dev/null ;;
	esac
done
kill -9 $KP 2>/dev/null; kill $XP 2>/dev/null; sleep 1
