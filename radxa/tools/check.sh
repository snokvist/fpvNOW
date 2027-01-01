#!/bin/sh
# check.sh NAME...: the pictures' hashes of out/bin/NAME as the board's core draws them (under qemu, 16-bit floats), of the
# strong recording and of it with noise (cnr 5), and of out/bin/NAME.x86 (32-bit floats): the same hash, the same pictures.
K=${RADXA_WORK:-$HOME/.cache/radxa}; T=$(cd "$(dirname "$0")" && pwd)
D=$K; N=$K/rec/n.cs16; Q="qemu-aarch64 -cpu max"
for b in "$@"; do
  ( ulimit -v 4000000
    nice timeout 900 $Q $D/out/bin/$b $N --hash 2>/dev/null | sed "s/.*hash/$b arm strong/" &
    nice timeout 900 $Q $D/out/bin/$b $N --hash --cnr 5 2>/dev/null | sed "s/.*hash/$b arm weak/" &
    nice timeout 900 $D/out/bin/$b.x86 $N --hash 2>/dev/null | sed "s/.*hash/$b x86 strong/"
    nice timeout 900 $D/out/bin/$b.x86 $N --hash --cnr 5 2>/dev/null | sed "s/.*hash/$b x86 weak/"
    wait )
done
