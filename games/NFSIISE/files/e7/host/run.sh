#!/bin/sh
# Runs the host reference build headless (private Xvfb, no sound) inside nfs2-host32 and plays
# a small script against it. Never touches the caller's display.
#   run.sh <datadir> <outdir> <steps...>
# steps: "w:SECONDS" wait, "k:KEYS" xdotool key names (space separated with +), "d:KEY" hold
# key down, "u:KEY" release, "s:NAME" screenshot to <outdir>/NAME.png,
# "t:X,Y" tap through bench.so's scripted mouse (needs PRELOAD), "m:X,Y" mouse click at X,Y (screen pixels), "f:" switch the bench.so clock to BENCH_SPEED, "p:SECONDS" perf-record the game for SECONDS into <outdir>/perf.data,
# "R:" go from the intro to a single race and wait for it (needs bench.so; retries the menu
# keys, which get lost now and then while a screen is loading; fails if it never gets there)
set -e
rm -f /tmp/bench_go /tmp/in_race /tmp/mouse
DATA=$1; OUT=$2; shift 2
mkdir -p "$OUT"
export DISPLAY=:99 SDL_AUDIODRIVER=dummy LIBGL_ALWAYS_SOFTWARE=1
Xvfb :99 -screen 0 ${XVFB_SIZE:-640x480}x24 -nolisten tcp >/dev/null 2>&1 &
XPID=$!
sleep 1
GAME=${GAME:-/work/build/nfs2se-host/nfs2se}
(cd "$DATA" && exec env ${PRELOAD:+LD_PRELOAD=$PRELOAD} "$GAME") >"$OUT/game.log" 2>&1 &
GPID=$!
for st in "$@"; do
	a=${st%%:*}; v=${st#*:}
	case $a in
	w) sleep "$v" ;;
	k) for key in $v; do xdotool keydown "$key"; sleep 0.25; xdotool keyup "$key"; sleep 0.3; done ;;
	d) xdotool keydown "$v" ;;
	u) xdotool keyup "$v" ;;
	t) x=${v%,*}; y=${v#*,}; echo "$x $y 0" > /tmp/mouse; sleep 0.3; echo "$x $y 1" > /tmp/mouse; sleep 0.2; echo "$x $y 0" > /tmp/mouse; sleep 0.3 ;;
	m) xdotool mousemove ${v%,*} ${v#*,}; sleep 0.3; xdotool mousedown 1; sleep 0.15; xdotool mouseup 1; sleep 0.3 ;;
	f) touch /tmp/bench_go ;;
	R) key() { for k in "$@"; do xdotool keydown "$k"; sleep 0.25; xdotool keyup "$k"; sleep 0.3; done; }
	   sleep 10; key Return; sleep 4; key Return; sleep 5
	   n=0
	   while [ ! -e /tmp/in_race ]; do
	       n=$((n + 1))
	       [ $n -le 4 ] || { echo "run.sh: never got into a race"; kill $GPID; exit 3; }
	       key Down Down Down Down Return
	       t=0; while [ ! -e /tmp/in_race ] && [ $t -lt 25 ]; do sleep 1; t=$((t + 1)); done
	   done
	   echo "run.sh: racing after $n tries" ;;
	s) import -window root "$OUT/$v.png" ;;
	p) perf record -q -F 2000 -g -p $GPID -o "$OUT/perf.data" -- sleep "$v" >/dev/null 2>&1 || echo "perf failed" ;;
	esac
	kill -0 $GPID 2>/dev/null || { echo "game exited"; break; }
done
kill $GPID 2>/dev/null || true
sleep 1
kill $XPID 2>/dev/null || true
