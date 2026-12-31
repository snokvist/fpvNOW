#!/bin/sh
# board.sh NAME COMMAND...: runs COMMAND (on the PC) with the board's lock held and the watchdog on, and only then; both are
# given back at the end, whatever COMMAND did. Exit 75: the lock is somebody else's, nothing was run.
[ $# -ge 2 ] || { echo "board.sh NAME COMMAND..."; exit 2; }
: ${BOARD:?user@host of the board}; W=$(dirname "$0")/wd.sh; B="ssh -o BatchMode=yes -o ConnectTimeout=5 $BOARD"; me=$1; shift
$B "mkdir /tmp/board.lock 2>/dev/null && echo '$me' > /tmp/board.lock/owner" || { echo "board: lock not taken ($($B 'cat /tmp/board.lock/owner' 2>&1)); nothing was run"; exit 75; }
end() { trap - EXIT INT TERM HUP; $W off | tail -1; $B "[ \"\$(cat /tmp/board.lock/owner 2>/dev/null)\" = '$me' ] && rm -r /tmp/board.lock"; }
trap end EXIT; trap 'exit 130' INT TERM HUP
$W on || { echo "board: no watchdog; nothing was run"; exit 76; }
"$@"
