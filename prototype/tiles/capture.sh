#!/bin/bash
# usage: shot.sh RC OUTPREFIX [W H]
RC=$1; OUT=$2; W=${3:-320}; H=${4:-170}
pkill -x Xvfb ; pkill -x crawl-tiles; sleep 1
Xvfb :5 -screen 0 ${W}x${H}x24 >/dev/null 2>&1 &
sleep 1.5
export DISPLAY=:5 HOME=${WORK:-/tmp/tt}
rm -rf ${WORK:-/tmp/tt}/.crawl/saves/Tester*
/usr/games/crawl-tiles -rc $RC -name Tester -species Mi -background Fi > ${WORK:-/tmp/tt}/log.txt 2>&1 &
sleep 6
xdotool key a; sleep 2
for i in $(seq 1 ${N:-15}); do xdotool key o; sleep 0.4; xdotool key Tab; sleep 0.3; done
sleep 1
import -window root ${OUT}.png
xdotool key i; sleep 1; import -window root ${OUT}_inv.png; xdotool key Escape
pkill -x crawl-tiles; pkill -x Xvfb
grep -i error ${WORK:-/tmp/tt}/log.txt | head -3
