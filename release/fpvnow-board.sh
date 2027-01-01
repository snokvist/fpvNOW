#!/bin/sh
# Starts fpvNOW on a board with no desktop, as root: the board's own libraries first, those in lib/ for what it has not.
# Its messages go to fpvnow.log here (installed: to memory, fpvnow-init.sh). Settings stay in cfg/ here; recordings go to /media/fpvNOW (the card), not to a home folder that may be memory.
D=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
LOG=${FPVNOW_LOG:-$D/fpvnow.log}
[ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 2000000 ] && mv "$LOG" "$LOG.old"
touch "$LOG" 2>/dev/null || LOG=/dev/null # (a folder that cannot be written: it starts all the same)
echo "=== $(date) start, version $(cat "$D/VERSION" 2>/dev/null)" >> "$LOG"
mkdir -p "$D/cfg"; [ -e "$D/cfg/user-dirs.dirs" ] || echo 'XDG_VIDEOS_DIR="/media"' > "$D/cfg/user-dirs.dirs"
cd "$D" && LD_LIBRARY_PATH=/usr/lib:/lib:$D/lib HOME=$D XDG_CONFIG_HOME=$D/cfg exec "$D/fpvnow" "$@" >> "$LOG" 2>&1
