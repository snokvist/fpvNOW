#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# now_link on the computer's MediaTek card (mt_mode.h), as root:
#   mt_link.sh BDF PID FD OUT PROGRAM ARGS...
# Until PROGRAM ends by itself, or fpvNOW (PID) lets go of the lock on its file FD: also where that crashed or was killed. PROGRAM is asked
# to end then, not killed (a card whose program is killed can hang until the power is off: now_link gives itself 3 s, devourer's
# mt7921_run.sh kills it after 10), and the card goes back to its Wi-Fi driver. The computer does not sleep meanwhile.
# (The card can still be on its way back from an fpvNOW that crashed: waited for.)
# PROGRAM's output: OUT/out.ndjson, OUT/err.txt. Ends with 75 where another fpvNOW has the card
set -u
[ $# -ge 5 ] || { echo "usage: $0 BDF PID FD OUT PROGRAM ARGS..." >&2; exit 2; }
bdf=$1 pid=$2 fd=$3 out=$4; shift 4
here=$(cd "$(dirname "$0")" && pwd)
fw=${MT_LINK_FW:-/run/fpvnow-mt-fw} # (the card's firmware, unpacked: most distributions have it compressed)
exec 8> "$fw.lock"; flock -w "${MT_LINK_WAIT:-10}" 8 || { echo "Another fpvNOW has the card"; exit 75; }
rm -rf "$fw"; mkdir -m 755 "$fw" || exit 1
for f in "${MT_LINK_FROM:-/lib/firmware/mediatek}"/WIFI_*79[26][12]*.bin*; do
  n=${f##*/}
  case $f in
    *.zst) zstd -dqc "$f" > "$fw/${n%.zst}" ;;
    *.xz) xz -dc "$f" > "$fw/${n%.xz}" ;;
    *) cp "$f" "$fw/" ;;
  esac || { echo "the card's firmware $f cannot be unpacked"; exit 1; }
done
{ flock "/proc/$pid/fd/$fd" true; kill -TERM $$; } < /dev/null > /dev/null 2>&1 8>&- &
systemd-inhibit --what=sleep:idle:handle-lid-switch --who=fpvNOW --why="Digital video on the Wi-Fi card" flock "/proc/$pid/fd/$fd" true < /dev/null > /dev/null 2>&1 8>&- &
# shellcheck disable=SC2016
exec bash "$here/mt7921_run.sh" "$bdf" bash -c 'exec "${@:2}" > "$1/out.ndjson" 2> "$1/err.txt"' mt_link "$out" "$@" --fw-dir "$fw" < /dev/null
