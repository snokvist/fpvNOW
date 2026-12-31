#!/bin/sh
# On the PC, around a risky test: `wd.sh on`, test, `wd.sh off`. While on, the board restarts by itself some 20 s after it hangs or goes off the network.
T=$(cd "$(dirname "$0")" && pwd); D=${RADXA_WORK:-$HOME/.cache/radxa}/wd; mkdir -p "$D"; : ${BOARD:?user@host of the board}; B="ssh -o BatchMode=yes -o ConnectTimeout=5 -o ServerAliveInterval=3 -o ServerAliveCountMax=3 $BOARD"
case $1 in
on) [ -e $D/pid ] && kill -0 $(cat $D/pid) 2>/dev/null && { echo "on already"; exit 1; }
  scp -q -o BatchMode=yes $T/wd.py $BOARD:/tmp/wd.py || exit 1
  $B 'sync; mount -o remount,ro /overlay; mount -o remount,ro /media; sysctl -q -w kernel.panic=5 kernel.panic_on_oops=1; mount | grep -E "/overlay|/media" | cut -c1-70'
  rm -f $D/stop $D/log; setsid sh -c "(while [ ! -e $D/stop ]; do echo .; sleep 2; done; echo V) | $B 'exec python3 -u /tmp/wd.py 20'" > $D/log 2>&1 & echo $! > $D/pid
  sleep 4; cat $D/log; grep -q "watchdog on" $D/log ;;
off) touch $D/stop; sleep 4; cat $D/log; rm -f $D/pid
  $B 'sysctl -q -w kernel.panic=0 kernel.panic_on_oops=0; mount -o remount,rw /overlay; mount -o remount,rw /media; mount | grep -E "/overlay|/media" | cut -c1-70' ;;
*) echo "on | off"; exit 1 ;;
esac
