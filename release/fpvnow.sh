#!/bin/sh
# Starts fpvNOW; its messages go to fpvnow.log beside this file. Arguments are passed on.
D=$(cd "$(dirname "$(readlink -f "$0")")" && pwd)
LOG=$D/fpvnow.log
[ -f "$LOG" ] && [ "$(wc -c < "$LOG")" -gt 2000000 ] && mv "$LOG" "$LOG.old"
# The same program twice: fpvnow-v3 is for processors with AVX2 and FMA (since about 2015; x86-64-v3) and needs about a fifth less
# of them to decode analog video, an eighth less in all. (Not one older than fpvnow: that was then put here by itself)
P=fpvnow
if [ -x "$D/fpvnow-v3" ] && [ ! "$D/fpvnow" -nt "$D/fpvnow-v3" ]; then
  P=fpvnow-v3; has=" $(grep -m1 '^flags' /proc/cpuinfo) "
  for x in avx avx2 bmi1 bmi2 f16c fma movbe abm; do case $has in *" $x "*) ;; *) P=fpvnow ;; esac; done
fi
echo "=== $(date -Is) start, version $(cat "$D/VERSION" 2>/dev/null), $P" >> "$LOG"
unset LD_PRELOAD LD_LIBRARY_PATH                         # (Steam's are for games)
[ -d "$D/config" ] && export XDG_CONFIG_HOME="$D/config" # (settings beside the program, where there is such a folder)
exec "$D/$P" "$@" >> "$LOG" 2>&1
