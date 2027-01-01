#!/bin/sh
# Starts fpvNOW on a board with no desktop, as root: the board's own libraries first, those in lib/ for what it has not.
# Settings stay in cfg/ here; recordings go to /media/fpvNOW (the card), not to a home folder that may be memory.
D=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$D/cfg"; [ -e "$D/cfg/user-dirs.dirs" ] || echo 'XDG_VIDEOS_DIR="/media"' > "$D/cfg/user-dirs.dirs"
cd "$D" && LD_LIBRARY_PATH=/usr/lib:/lib:$D/lib HOME=$D XDG_CONFIG_HOME=$D/cfg exec "$D/fpvnow" "$@"
