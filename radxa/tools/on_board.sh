#!/bin/sh
# on_board.sh KHZ LINES [SECONDS]: (inside tools/board.sh dec ...) copies the programs that the file
# LINES names and the first SECONDS (1.58: all) of the recording (v20.cs8; REC=n: n.cs16) to the board's /tmp/dec, holds the clock at KHZ
# (performance governor, capped), runs the lines, and puts the governor and the cap back. A line is
#   %COMMAND      on the board as it is (dmc_max: the memory clock held at its highest; dmc_low: at its lowest; dmc_back: as it was found)
#   @NAME ARGS    out/bin/NAME RECORDING ARGS (kp_bench)      !NAME ARGS    out/bin/NAME ARGS      # a remark, echoed
# The recording and the programs are deleted at the end; the profiles (/tmp/dec/*.prof) are fetched to out/.
K=${RADXA_WORK:-$HOME/.cache/radxa}
B="ssh -o BatchMode=yes -o ConnectTimeout=5 $BOARD"
khz=$1; lines=$2; secs=${3:-1.58}
D=$K
case ${REC:-v20} in n) REC=$K/rec/n.cs16; rec=n.cs16; each=4;; *) REC=$K/rec/v20.cs8; rec=v20.cs8; each=2;; esac
$B 'mkdir -p /tmp/dec' || exit 1
names=$(sed -n 's/^[@!]\([^ ]*\).*/\1/p' "$lines" | sort -u)
(cd $D/out/bin && scp -q -o BatchMode=yes $names $BOARD:/tmp/dec/) || exit 1
bytes=$(python3 -c "print(int($secs * 20e6) * $each)")
head -c "$bytes" "$REC" | $B 'cat > /tmp/dec/rec' || exit 1
{
  echo 'P=/sys/devices/system/cpu/cpufreq/policy0; g=$(cat $P/scaling_governor); m=$(cat $P/scaling_max_freq)'
  echo 'M=/sys/class/devfreq/dmc; m0=$(cat $M/min_freq); dmc_max() { echo $x0 > $M/max_freq; echo $x0 > $M/min_freq; sleep 0.3; }; dmc_back() { echo $x0 > $M/max_freq; echo $m0 > $M/min_freq; sleep 0.3; }; x0=$(cat $M/max_freq); dmc_low() { echo $m0 > $M/min_freq; echo $m0 > $M/max_freq; sleep 0.3; }'
  echo "trap \"echo \$g > \$P/scaling_governor; echo \$m > \$P/scaling_max_freq; echo \$x0 > \$M/max_freq; echo \$m0 > \$M/min_freq; cd /tmp/dec; rm -f rec $rec $(echo $names); echo back: \\\$(cat \$P/scaling_governor) \\\$(cat \$P/scaling_max_freq), memory from \\\$(cat \$M/min_freq)\" EXIT"
  echo "echo $khz > \$P/scaling_max_freq; echo performance > \$P/scaling_governor; sleep 0.3"
  echo 'echo "clock $(cat $P/scaling_cur_freq) kHz, load $(cut -d" " -f1-3 /proc/loadavg), temp $(cat /sys/class/thermal/thermal_zone0/temp)"; cd /tmp/dec; ln -sf rec '$rec'; ulimit -S -v 600000'
  while IFS= read -r l; do
    case $l in
      "#"*) echo "echo '$(echo "$l" | tr -d "'")'";;
      "!"*) echo "timeout 40 ./${l#!}";;
      "@"*) l=${l#@}; n=${l%% *}; a=${l#$n}; echo "printf '%-8s' $n; o=\$(timeout 40 ./$n $rec $a 2>/dev/null); echo \"\$o; memory \$((\$(cat \$M/cur_freq) / 1000000))\"";;
      "%"*) echo "${l#%}";;
    esac
  done < "$lines"
  echo 'echo "clock $(cat $P/scaling_cur_freq) kHz, temp $(cat /sys/class/thermal/thermal_zone0/temp)"'
} | $B sh
mkdir -p $D/out
scp -q -o BatchMode=yes "$BOARD:/tmp/dec/*.prof" $D/out/ 2>/dev/null
$B 'rm -f /tmp/dec/*.prof'
exit 0
