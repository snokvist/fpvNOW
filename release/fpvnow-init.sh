#!/bin/sh
# fpvNOW on a board's screen from the start, and again whenever it ends (also by EXIT in its menu), until "stop". install-board.sh puts it at /etc/init.d/S99fpvnow.
#   S99fpvnow start|stop|restart
D=/opt/fpvnow RUN=/tmp/fpvnow PID=/run/fpvnow.pid
TRIES=$D/starts # (how many starts in a row did not last)

WIFI=/etc/init.d/S45waybeam-wifi # waybeam's Wi-Fi manager: it works on the chip that fpvNOW receives with
# The board has that manager, and fpvNOW all it needs to take the chip (else the Wi-Fi is left alone: it may be the only way in)
chip() { [ -x $WIFI ] && [ -d $D/aic8800/firmware ] && [ "$(modinfo -F vermagic $D/aic8800/aic8800_fdrv.ko 2> /dev/null | cut -d' ' -f1)" = "$(uname -r)" ]; }

runs() { [ -f "$PID" ] && kill -0 "$(cat "$PID")" 2> /dev/null; }

case "${1:-}" in
run) # (the loop, in the background)
	trap 'end=1; [ -z "$p" ] || kill "$p" 2> /dev/null' TERM INT
	while [ -z "$end" ]; do
		if chip && w=$(pidof waybeam-wifi.sh); then # (the manager ends before fpvNOW takes the chip, also one that is still at its start)
			kill $w 2> /dev/null
			$WIFI stop > /dev/null 2>&1
		fi
		[ -z "$end" ] || break
		FPVNOW_LOG=$RUN/fpvnow.log "$D/fpvnow.sh" & p=$!
		(sleep 30; kill -0 "$p" 2> /dev/null && rm -f "$TRIES" && sync) & # (it lasts: a good start)
		while kill -0 "$p" 2> /dev/null; do wait "$p"; done
		p=
		[ -n "$end" ] || sleep 1
	done
	! chip || pidof waybeam-wifi.sh > /dev/null || $WIFI start > /dev/null 2>&1 # (fpvNOW starts it again only if it had the chip)
	;;
start)
	! runs || { echo "fpvNOW runs already"; exit 0; }
	# After three starts that did not last (a board that hangs each time), one without: so it can be reached over the network
	n=$(cat "$TRIES" 2> /dev/null); n=$((${n:-0} + 1))
	[ "$n" -le 3 ] || { rm -f "$TRIES"; sync; echo "fpvNOW: left out this once, its last three starts did not last"; exit 0; }
	echo "$n" > "$TRIES"; sync
	# What it logs is in memory: fewer writes to storage that has its power cut
	mkdir -p "$RUN/link" "$D/cfg/fpvnow"
	[ -L "$D/cfg/fpvnow/link" ] || { rm -rf "$D/cfg/fpvnow/link"; ln -s "$RUN/link" "$D/cfg/fpvnow/link"; }
	start-stop-daemon -S -q -b -m -p "$PID" -x /bin/sh -- "$0" run
	echo "fpvNOW: started"
	;;
stop)
	if runs; then
		l=$(cat "$PID")
		for _ in $(seq 40); do kill "$l" 2> /dev/null || break; sleep .5; done # (again and again: one that comes just as fpvNOW starts is lost. It gives the chip back first)
		if kill -0 "$l" 2> /dev/null; then
			echo "fpvNOW does not end by itself: killed"
			for p in $(pidof fpvnow); do [ "$(readlink "/proc/$p/exe")" != "$D/fpvnow" ] || kill -9 "$p"; done
			sleep 1; kill -9 "$l" 2> /dev/null
		fi
	fi
	rm -f "$PID" "$TRIES"; echo "fpvNOW: stopped"
	;;
restart) "$0" stop; "$0" start ;;
*) echo "Usage: $0 {start|stop|restart}"; exit 1 ;;
esac
