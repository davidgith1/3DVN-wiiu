#!/bin/sh
# Inside the container (go3dvn.sh): 3DVN's PC build under Xvfb, driven by xdotool; the
# ONScripter engine it starts shows in the same screen.
cd /play
rm -f /t/shots/s_*.png
Xvfb :9 -screen 0 ${SCREEN}x24 >/dev/null 2>&1 & XP=$!
sleep 2
export DISPLAY=:9
SDL_AUDIODRIVER=dummy ./3dvn-pc > /t/shots/console.log 2>&1 & KP=$!
for step in $STEPS; do
	case $step in
		wait:*) sleep ${step#wait:} ;;
		click:*) xy=${step#click:}; xdotool mousemove ${xy%,*} ${xy#*,} click 1 ;;
		rclick:*) xy=${step#rclick:}; xdotool mousemove ${xy%,*} ${xy#*,} click 3 ;;
		move:*) xy=${step#move:}; xdotool mousemove ${xy%,*} ${xy#*,} ;;
		key:*) xdotool key ${step#key:} ;;
		keydown:*) xdotool keydown ${step#keydown:} ;;
		keyup:*) xdotool keyup ${step#keyup:} ;;
		ps) ps -ef | grep -v grep | grep -E "onsyuri|3dvn-pc" >> /t/shots/console.log ;;
		quitons) pkill -TERM onsyuri ;;
		shot:*) import -window root /t/shots/s_${step#shot:}.png 2>/dev/null ;;
	esac
done
pkill -TERM onsyuri; kill -TERM $KP 2>/dev/null; sleep 2; kill -9 $KP 2>/dev/null; kill $XP 2>/dev/null; sleep 1
