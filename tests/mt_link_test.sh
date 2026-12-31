#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# src/mt_link.sh with a stand-in for devourer's script and for now_link: what it is given, and that it ends when its owner lets go, is
# killed, or by itself. mt_link_test.sh SRC
set -u
d=$(mktemp -d); trap 'rm -rf "$d"' EXIT
bad=0; check() { "${@:2}" || { echo "FAIL $1"; bad=1; }; }
mkdir "$d/from" "$d/out"
printf ram > "$d/from/WIFI_RAM_CODE_MT7922_1.bin"; printf patch > "$d/p"; other=WIFI_MT7922_patch_mcu_1_1_hdr.bin
if command -v zstd > /dev/null; then zstd -q "$d/p" -o "$d/from/$other.zst"; else cp "$d/p" "$d/from/$other"; fi
cp "$1/mt_link.sh" "$d/"
cat > "$d/mt7921_run.sh" <<'R'
shift; trap 'kill $p; wait $p; echo back; exit 0' TERM
"$@" & p=$!; wait $p; echo back
R
printf '#!/bin/bash\necho "$@"; echo last >&2; trap "exit 0" TERM; for i in $(seq ${1:-0}); do sleep 0.1; done\n' > "$d/link"; chmod +x "$d/link"
printf '#!/bin/bash\necho "$1" > "%s/awake"; while [[ $1 == --* ]]; do shift; done; "$@"; rm "%s/awake"\n' "$d" "$d" > "$d/systemd-inhibit"; chmod +x "$d/systemd-inhibit"; PATH=$d:$PATH
export MT_LINK_FW=$d/fw MT_LINK_FROM=$d/from
run() { timeout 9 bash "$d/mt_link.sh" 0 "$owner" 9 "$d/out" "$d/link" "$@" > "$d/said"; }
exec 9> "$d/lock"; flock 9; owner=$$
run 1 'two words'; check "by itself" [ "$(cat "$d/said")" = back ]
check "its arguments" [ "$(cat "$d/out/out.ndjson")" = "1 two words --fw-dir $d/fw" ]
check "its last words" [ "$(cat "$d/out/err.txt")" = last ]
check "the firmware" [ "$(cat "$d/fw/WIFI_RAM_CODE_MT7922_1.bin" "$d/fw/$other")" = rampatch ]
(sleep 0.4; MT_LINK_WAIT=0 timeout 9 bash "$d/mt_link.sh" 0 "$owner" 9 "$d/out" "$d/link" 1 > "$d/second"; echo $? >> "$d/second"; cp "$d/awake" "$d/was_awake"; sleep 0.3; flock -u 9) &
SECONDS=0; run 70; check "let go" [ $SECONDS -lt 4 -a "$(cat "$d/said")" = back ]; wait $!
check "a second one meanwhile" [ "$(cat "$d/second")" = "Another fpvNOW has the card
75" ]
check "no sleep meanwhile" grep -q sleep "$d/was_awake"; sleep 0.2; check "sleep again" [ ! -e "$d/awake" ]
exec 9>&-
bash -c 'exec 9> "$1"; flock 9; echo $$ > "$2"; exec sleep 60' x "$d/lock2" "$d/pid" & o=$!
sleep 0.3; owner=$(cat "$d/pid"); exec 9> "$d/lock"; flock 9
(sleep 0.7; kill -9 "$owner"; timeout 9 bash "$d/mt_link.sh" 0 $$ 9 "$d/out" "$d/link" 1 > "$d/next"; echo $? >> "$d/next") & n=$!
SECONDS=0; run 70; check "its owner killed" [ $SECONDS -lt 4 -a "$(cat "$d/said")" = back ]
wait $n; check "started again at once" [ "$(cat "$d/next")" = "back
0" ]
wait $o 2> /dev/null
flock -u 9 # (what waits for it ends)
exit $bad
