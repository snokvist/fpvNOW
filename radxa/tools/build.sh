#!/bin/sh
# build.sh NAME: kp_bench for the board ($RADXA_WORK/out/bin/NAME) and for this PC (NAME.x86). TC: the arm64 toolchain file
K=${RADXA_WORK:-$HOME/.cache/radxa}; T=$(cd "$(dirname "$0")" && pwd); mkdir -p $K/out/bin
cmake -S $T/../bench -B $K/build/arm -DCMAKE_TOOLCHAIN_FILE=${TC:?} -DCMAKE_CXX_FLAGS=-mcpu=cortex-a55 > /dev/null && nice cmake --build $K/build/arm -j4 | grep -E "error|warning:" -A6
cmake -S $T/../bench -B $K/build/x86 > /dev/null && nice cmake --build $K/build/x86 -j4 | grep -E "error|warning:" -A6
cp $K/build/arm/kp_bench $K/out/bin/$1 && cp $K/build/x86/kp_bench $K/out/bin/$1.x86 && ls -la $K/out/bin/$1
