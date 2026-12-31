# fpvNOW on a Radxa Zero 3W

Work in progress: nothing of this is in the program yet. The goal is fpvNOW on a small board (RK3566, 4 x Cortex-A55, 1 GB) with **one
adapter, the board's own Wi-Fi chip** (AIC8800D80) as the receiver. That part is waybeam-sdr's
([#139](https://github.com/snokvist/waybeam-sdr/pull/139)): 20 or 40 MS/s, `Receiver` with pid 0x0082.

| Step | |
|---|---|
| 1. Reception | done, in waybeam-sdr #139 |
| 2. fpvDROID's analog decoder in real time | a strong PAL signal: yes. A weak one: not yet |
| 3. The picture on the screen, with the light drawing work on the graphics chip | next |
| 4. The `Card` for this adapter, menu, sound; then ExpressLRS and HDZero | open |

## The decoder on the board (2026-12-31)

In `third_party/fpvdroid` (all in its `fpvnow.patch`), the pictures the same to the bit, on the board, on x86 and in an emulator:

| Change | Helps |
|---|---|
| comparisons and conversions of 16-bit floats, and three byte operations, by NEON's own instructions where g++ makes scalar code | any arm64 processor with 16-bit floats, built with g++ |
| `-mcpu` builds take the 16-bit floats (`half.h`) | any arm64 build with such a flag |
| the mixer lets samples pass that need no turning | a receiver that gives the carrier in the middle, already in the decoder's size, as `bench/aic8800_halves.h` does |
| the mixer's table asked for ahead | processors with little cache |
| the drawing on a thread of its own (`DecoderOpts::draw_thread`, off by default) | any processor where one core is too slow: on a PC the time for a second of strong signal goes from 218 to 135 ms, for some 13 % more work |

On a PC without the thread nothing changes in speed (218 to 228 ms before and after, three runs each).

A second of PAL, in ms of one core at 1.8 GHz, every filter on as fpvNOW has it. "Weak": noise added to 5 dB.

| | demod() | tracking | drawing | time it takes |
|---|---|---|---|---|
| before, strong, one thread | 541 to 641 | 1388 to 1554 with the drawing | | |
| now, strong, three threads | 227 to 257 | 739 to 757 | 733 to 753 | **783 to 806** |
| now, weak, three threads | 954 to 972 | 812 to 815 | 891 | **1063 to 1079** |

- **60 s in real time**, strong signal, the receiver running beside it, clocks as they are: kept up, no sample lost, 58 °C. The recording was
  played, not the live signal, and nothing was shown. In one of two such runs 6 % of the packets were begun over 1 ms late (0.3 % in the
  other): not explained. With the memory clock at its lowest (324 MHz) it is not real time.
- Not measured: NTSC, a real weak signal, a transmitter on the next channel.

**What a filter costs and brings**, one switched off at a time, weak signal, against the clean picture (PSNR; all on: 24.8 dB):

| Off | frees, ms | loses at 5 dB |
|---|---|---|
| weak signal recovery | 730 | 1.6 dB (at 3 dB 3.0, at 1 dB 5.7) |
| smooth lines | 160 | 1.2 dB |
| hold torn lines | 80 | nothing in this recording, which has no interference |
| noise filter | 70 | 1.0 dB |
| colour given back after the channel filter | not measurable | 0.2 dB |
| comb filter (and the noise filter, which needs it) | nothing: some 600 dearer | 1.0 dB |

Decided by the owner: the filters stay on; switching any off is the last resort.

**Tried** (`trials/`, not applied): 08 weak signal recovery on a fourth thread (does not pay: the data goes from core to core), 09 shorter
filters for it (demod() -90 ms, 0.2 dB worse at 1 dB, 0.1 better at 5 and 3), 10 a shorter mixer table (about -40 to -100).

## The graphics chip

Mali-G52 with Mesa's Panfrost, OpenGL ES 3.1 with compute shaders, no screen needed. `tools/gpu_probe.py`: a simple job, three filters of 36
sample reads for each of 720 pixels a line: strips of 32 lines take 118 % of the chip's time, a whole field at once 80 %, and reading results back
doubles it. So not all of the decoder's filters, but smooth lines, noise filter and colour conversion should fit (some 200 to 400 ms, a guess),
and they are drawn by that chip anyway. Weak signal recovery needs the lines just before the one in hand: it stays on the processor.

## Next

1. A live picture: the receiver, the decoder on three threads, and a window straight on the display (KMS/GBM).
2. Smooth lines, noise filter and colour conversion as shaders, against the processor's pictures.
3. Weak signal: the sync path at a quarter of its samples (about -120 ms, a guess), trial 09, clang (demod() -10 to -17 %, decode() -7 to -10 %).
4. fpvNOW's sink asks the front end for its `stats()`: with `draw_thread` that reads the tracking's state from another thread. To be solved
   before it is switched on (`dsp/video.h`).

## Tools

Everything works in `$RADXA_WORK` (`~/.cache/radxa`): recordings in `rec/` (`v20.cs8`: 20 MS/s from the chip; not in the repo), programs in
`out/bin/`. `BOARD` is the board as `user@host`.

```sh
TC=toolchain.cmake tools/build.sh new                               # kp_bench for the board and the PC
BOARD=... tools/board.sh me tools/on_board.sh 1800000 lines.txt     # what it costs (a line: @new --pin 3 --in raw)
BOARD=... WSDR=.../waybeam-sdr tools/board.sh me tools/realtime_60.sh new 60
```

**`tools/board.sh` first**: it takes the board's lock and switches the hardware watchdog on, so that a board that hangs restarts by itself; its
storage is read-only meanwhile.
