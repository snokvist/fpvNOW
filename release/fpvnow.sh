#!/bin/sh
# Starts fpvNOW; its messages go to fpvnow.log beside this file. Arguments are passed on.
D=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
LOG=$D/fpvnow.log
[ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 2000000 ] && mv "$LOG" "$LOG.old"
echo "=== $(date -Is) start, version $(cat "$D/VERSION" 2>/dev/null)" >> "$LOG"
unset LD_PRELOAD LD_LIBRARY_PATH                         # (Steam's are for games)
[ -d "$D/config" ] && export XDG_CONFIG_HOME="$D/config" # (settings beside the program, where there is such a folder)
exec "$D/fpvnow" "$@" >> "$LOG" 2>&1
