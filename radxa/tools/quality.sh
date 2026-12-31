#!/bin/sh
# quality.sh LABEL [ARGS]: build/x86/kp_bench as it is built now on v20.cs8 with noise to 5, 3 and 1 dB: the pictures'
# PSNR against the clean ones (out/q_clean.rgbx, the unchanged decoder's without noise), mean and worst, and demod()'s time here.
K=${RADXA_WORK:-$HOME/.cache/radxa}; T=$(cd "$(dirname "$0")" && pwd)
D=$K; V=$K/rec/v20.cs8; l=$1; shift
for c in 5 3 1; do
  ( ulimit -v 4000000; nice $D/build/x86/kp_bench $V --no-strips --cnr $c "$@" --out $D/out/q.$$.rgbx 2>/dev/null |
      sed "s/.*demod \([0-9]*\) decode \([0-9]*\).*lock \([0-9]*\).*/$l, $c dB: demod \1 decode \2 ms\/s (x86), lock \3 %;/" | tr '\n' ' ' )
  python3 $T/frame.py --psnr $D/out/q_clean.rgbx $D/out/q.$$.rgbx | sed 's/.*PSNR/PSNR/; s/; largest.*//'
done
rm -f $D/out/q.$$.rgbx
