#!/bin/sh
# realtime_60.sh NAME [SECONDS] [EXTRA ARGS]: (inside tools/board.sh dec ...) out/bin/NAME decodes the
# recording in real time for SECONDS (60) on cores 1 to 3, three threads, in packets of Aic8800Rx::kPacket samples, while
# the receiver itself streams beside it (/tmp/aic/wsdr_aic8800 rec 5843 ... /dev/null: reception's own load). Governors as
# they are found (nothing is set; PERF=1: the performance governor and the memory clock at its highest, put back after). Says the SoC's temperatures before and after, the clocks' time at each frequency, and
# the memory clock second by second.
K=${RADXA_WORK:-$HOME/.cache/radxa}; T=$(cd "$(dirname "$0")" && pwd)
B="ssh -o BatchMode=yes -o ConnectTimeout=5 $BOARD"
n=$1; secs=${2:-60}; shift; shift 2>/dev/null; extra="$*"
D=$K; REC=$K/rec/v20.cs8
packet=$(sed -n 's/.*kPacket = \([0-9]*\).*/\1/p' $WSDR/src/aic8800.h)
$B 'mkdir -p /tmp/dec' && scp -q -o BatchMode=yes $D/out/bin/$n $BOARD:/tmp/dec/ && $B 'cat > /tmp/dec/v20.cs8' < $REC || exit 1
$B "cd /tmp/dec; trap 'rm -f /tmp/dec/v20.cs8 /tmp/dec/$n /tmp/dec/*.log' EXIT
P=/sys/devices/system/cpu/cpufreq/policy0; M=/sys/class/devfreq/dmc
if [ -n \"$PERF\" ]; then g=\$(cat \$P/scaling_governor); m0=\$(cat \$M/min_freq); trap \"echo \$g > \$P/scaling_governor; echo \$m0 > \$M/min_freq; rm -f /tmp/dec/v20.cs8 /tmp/dec/$n /tmp/dec/*.log; echo back: \\\$(cat \$P/scaling_governor), memory from \\\$(cat \$M/min_freq)\" EXIT; echo performance > \$P/scaling_governor; cat \$M/max_freq > \$M/min_freq; sleep 0.5; fi
temps() { for z in /sys/class/thermal/thermal_zone*/temp; do printf '%s ' \$(cat \$z); done; }
echo \"governors: cpu \$(cat \$P/scaling_governor), memory \$(cat \$M/governor); temperatures before: \$(temps); load \$(cut -d' ' -f1-3 /proc/loadavg)\"
cat \$P/stats/time_in_state > t0.log
ps | grep -v grep | grep -q 'wsdr_aic8800 ' && echo 'a stream runs already: not started again' || { /tmp/aic/wsdr_aic8800 rec 5843 $((secs + 12)) /dev/null > rec.log 2>&1 & }
sleep 4
(while :; do echo \"\$(cat \$P/scaling_cur_freq) \$(cat \$M/cur_freq)\"; sleep 1; done > freq.log) & s=\$!
ulimit -S -v 700000
timeout $((secs + 30)) ./$n v20.cs8 --realtime $secs --block $packet --pin 1,2,3 --in raw --draw-thread $extra 2>/dev/null
kill \$s
echo \"temperatures after: \$(temps)\"
cat \$P/stats/time_in_state | paste t0.log - | awk '{printf \"cpu %d MHz %.1f s; \", \$1 / 1000, (\$4 - \$2) / 100} END {print \"\"}'
awk '{c[\$1/1000]++; m[\$2/1000000]++} END {printf \"each second: cpu MHz\"; for (k in c) printf \" %d: %d\", k, c[k]; printf \"; memory MHz\"; for (k in m) printf \" %d: %d\", k, m[k]; print \"\"}' freq.log
top -b -n1 | head -12 | tail -8
wait; echo \"the receiver beside it: \$(tail -3 rec.log | tr '\n' ' ')\"
"
