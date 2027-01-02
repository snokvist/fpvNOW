# fpvNOW on a Radxa Zero 3W

It is in the program: `src/window_kms.cpp`, `aic_card.*`, `mpp.*`, built with `-DFPVNOW_KMS=ON`; docs/build.md has the package. This page is how it came
about, with the figures. The goal: fpvNOW on a small board (RK3566, 4 x Cortex-A55, 1 GB) with **one
adapter, the board's own Wi-Fi chip** (AIC8800D80) as the receiver. That part is waybeam-sdr's
([#139](https://github.com/snokvist/waybeam-sdr/pull/139)): 20 or 40 MS/s, `Receiver` with pid 0x0082.

| Step | |
|---|---|
| 1. Reception | done, in waybeam-sdr #139 |
| 2. fpvDROID's analog decoder in real time | a strong PAL signal: yes. A weak one: in a dry run, yes, with little to spare |
| 3. The picture on the screen | works live, in fpvNOW too |
| 4. The `Card` for this adapter, menu, sound, ExpressLRS in Digital and Sim | done |
| 5. The light drawing work on the graphics chip; HDZero | open |

## The decoder on the board (2026-12-31)

In `third_party/fpvdroid` (all in its `fpvnow.patch`), the pictures the same to the bit, on the board, on x86 and in an emulator:

| Change | Helps |
|---|---|
| comparisons and conversions of 16-bit floats, and three byte operations, by NEON's own instructions where g++ makes scalar code | any arm64 processor with 16-bit floats, built with g++ |
| `-mcpu` builds take the 16-bit floats (`half.h`) | any arm64 build with such a flag |
| the mixer lets samples pass that need no turning | a receiver that gives the carrier in the middle, already in the decoder's size, as `src/aic8800_halves.h` does |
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

## The picture on the screen (2027-01-01)

`live/`: `radxa_live 5843` receives with the board's own Wi-Fi chip, decodes and shows, with no desktop and no other program on the screen.

- **The screen** (`live/screen.h`): Linux's KMS, atomic. The display chip takes the decoder's picture (R G B X, 720x576) as a layer and scales it
  itself: no graphics chip, one copy, 6 % of a core. Four buffers; a strip is copied as it is drawn, so at a picture's end there is only the flip.
- **The mode** goes by the screen: of its sizes the largest up to 1920x1080, in the shape of the one it prefers, and of that the highest rate
  that the board can give, each tried from the top. `--hz 100` for one that fits PAL's 50 fields evenly.
- **Measured, live, PAL, all filters on**, clock held at 1.8 GHz, 56 to 63 C: 50 pictures a second, none lost, demod 0.25, tracking 0.79,
  drawing 0.88 of a core. A picture's last line at the refresh that shows it (without the screen's own delay and the camera's):

  | | in the middle | 99 % under | over 20 ms |
  |---|---|---|---|
  | 144 Hz, the threads ahead of ordinary ones, 32 s | 7.7 ms | 11.6 ms | 0 of 1601 |
  | 100 Hz, ordinary threads, 56 s | 8.2 ms | 56.8 ms | 294 of 2801 |

- **When the signal goes away** (seen once, some 4 s): the weak signal recovery takes more than a core on noise, the pictures come up to 0.18 s late
  and 0.6 s of samples were lost. It was right again 2 s after the signal was back. The same limit as a weak signal: next.
- **fpvNOW itself** (`src/window_kms.cpp`, `-DFPVNOW_KMS=ON`): the whole menu on this screen at 144 Hz, with the drawing of the desktop windows unchanged; at
  rest it takes next to nothing of the processor. `tools/shot.cpp` saves what the screen shows. Another mode takes 0.16 to 0.19 s; all 24 that the
  screen has and the board can give were on offer. The front panel's stick (`src/panel.cpp`) works as a gamepad: found on the board, not yet pressed.
- **fpvNOW with the built-in receiver, live** (2027-01-01, R6, PAL with sound, all filters on, 1080p at 100 Hz, the clock left to `ondemand`). It began with 350 ms:
  the queues before the decoder could hold 600 ms of this chip's samples, and a decoder that was too slow kept them full. What was done, and the
  delay that fpvNOW shows (from the capture of a picture to the screen):

  | | delay | samples skipped |
  |---|---|---|
  | as it began | 350 ms | 10 % and more |
  | never more than 40 ms waiting, then all of it goes | 70 to 87 ms | about a third |
  | larger blocks, the sound card not running dry (half a core) | 70 ms | 18 % |
  | the picture in a layer of the display's own, straight from the decoder (`src/picture_layer.h`): the window 61 % of a core, now 5 | 40 ms | 4 % |
  | the fields put together on a third thread, the sound filter in two halves at once | 12 ms, now and then 40 | under 1 % |
  | a 16th of the samples for the S/N figure | not noted | none in 35 s (33 blocks at the start) |

  Measured by `tools/prof.cpp` and `tools/prof.py` (where each thread spends its time). Not solved: noise alone, where it
  skips; the start, some 0.05 s.
- **fpvNOW on a weak signal, a dry run** (2027-01-01; `trials/11`, `tools/weak_files.py`): all of it live on the board, receiver, screen and sound, but the
  samples a recording's (1.44 s in a loop) with white noise added. About 7 s each; the delay is from the capture of a picture's last line to the screen.
  The load is the kernel's count, in % of a core:

  | C/N | pictures a second | delay, middle / 99 % / most | demod | decode | draw | weave |
  |---|---|---|---|---|---|---|
  | as recorded | 50.0 | 9.7 / 29.7 / 29.7 ms | 76 | 92 | 70 | 43 |
  | 8 dB | 50.1 | 15.8 / 25.8 / 26.0 ms | 78 | 90 | 79 | 47 |
  | 5 dB | 49.2 | 17.2 / 32.8 / 87.0 ms | 97 | 92 | 81 | 48 |
  | 3 dB | 49.9 | 10.2 / 30.2 / 30.3 ms | 94 | 92 | 81 | 50 |
  | noise alone | (24.8) | 40.8 / 60.8 / 65.3 ms | 82 | 78 | 35 | 21 |

  The middle depends on how the fields fall on the refreshes (10 ms apart). So a weak signal is in real time, with little to spare: demod and decode are
  one thread each and nearly full, and at a lower clock (heat) they would not do. At 5 dB 50 blocks were skipped once, as the stopped sound card was opened
  again. (The kernel stops the stream on purpose when a screen is plugged in or its mode is set, hdmi-codec.c: it is opened again after 0.2 s now.) Not in it: fading, a moving transmitter, interference.
  Since then the sound's decoder has a thread of its own (`Adapter::sound_thread`), and hears the buffer that the Sound filter leaves: at 5 dB demod 73,
  decode 89, draw 81, weave 45, sound 32; 50 pictures a second, 99 % within 31 ms. All of it together is no less work, and decode is the limit now.
  The clocks, tried at 5 dB (`devfreq`, `cpufreq`): the memory is at its highest by itself; held there, or the graphics chip or the processor at theirs,
  nothing changes that can be seen. Tried and dropped: the sound's mixer in two steps (as many multiplications, 206 ms in place of 212).
- **Digital's delay** (2027-01-01, a 1080p60 recording through MPP, newest packet to decoded, median and 90 %): 5.6 to 5.9 (8) ms with the clocks left alone;
  processor at 1800 MHz 4.0 (4.1); processor, memory and video decoder held 3.1 (3.1). After that it waits for the refresh, 5 ms on average at 100 Hz.
  Tried for that wait, and not possible with this kernel: a refresh that follows the pictures. vop2 has the properties ("variable refresh rate" and its
  range) and the screen takes 48 to 100 Hz, but the driver acts on them on an RK3588 only (`vop2_crtc_atomic_begin`): MEASURED 10.00 ms at every rate asked
  for. What helps is a screen with a higher rate.
- **Digital live** (2027-01-01, 8812EU, a camera at 720p50, receives only, so nothing lost is asked for again): 118 s, 5887 frames, 124 with a loss, 5865
  pictures; newest packet to decoded 1.8 ms, to the screen 7.8 (90 % 12.0, most 57.9). The kernel's "mpp_rkvdec2 ... resetting" comes with damaged
  pictures and the picture goes on: a recording with nothing lost 0 times in 13 s, with 0.5 % of its packets lost 9 times, live 55 times.
  With retransmission, at the lowest power (`--tx-qdb -127`), on the bench: 105 s, 5131 frames, none with a loss, the camera at 15 Mbit/s in place of 3.3;
  decoded 2.0 ms, to the screen 7.1 (90 % 12.0, most 28.6). Range and full power are not tried. A lost slice was not made up for then; it is now (`src/slice_repair.h`, after
  waybeam-link's `core/src/hevc_conceal.cpp`), and the resets go with that. MEASURED, before against after: the same camera, receives only, 47 resets in 60 s
  (2921 pictures of 2941 frames) against none in 120 s (5939 of 5940, 117 mended); recordings with 0.5 % of their packets lost, 10 s, the same ones each time:
  720p50 3 resets and 478 pictures of 500 against none and 492, 1080p60 no reset and 590 of 600 against 600; decoded as soon as before.
  The decoder's resets cannot be set away: 720p50 with 0.5 % lost, the same packets each time, 10 s: 7 resets, 512 pictures of 526 frames, the longest hole 60 ms;
  waybeam-hub's DISABLE_ERROR 0xffff with fast play 7 resets, 511 pictures; its split_parse 9, 507, and 22 ms to decoded in place of 2.
- **Recording Digital** (2027-01-01): works with the board's own GStreamer, nothing is encoded. The folder is the system's for videos: `XDG_VIDEOS_DIR="/media"` in
  `$XDG_CONFIG_HOME/user-dirs.dirs` gives `/media/fpvNOW`; without it HOME's is used, which may be memory. 20 s of 720p50 at 15 Mbit/s: 1020 pictures, 1019 packets of sound, no
  hole; to the screen 7.5 ms meanwhile, 7.3 before. 0.4 s from the key to "Saved", and then it is on the card. fpvNOW killed in the middle of one: all up to
  then is there, without an index. The power cut in the middle: not tried. 
  **4 GB, FAT's most for a file**, some 35 minutes at 15 Mbit/s: the recording ended there, without an index (MEASURED on the board's card). Now it goes on in a new file at
  4.0 GB, on a disk with FAT only: 11497 made-up pictures sent, 10007 and 1490 in the two files, sound in both.
  **The sound's clock**: camera 5743's runs -77 ppm against the board's, its picture -24 (177 s); waybeam-hub once measured a camera with -0.75 %. In a file the sound's times
  follow when it comes, by at most 2 % (`src/recorder.cpp`): 0.95 % off for a minute, no packet left out, no silence put in, 27 ms off at most; before, 0.58 s off. Live it is made
  longer or shorter by as little (`src/sound_pace.h`): at 0.75 %, 16 breaks in 30 s before, now at most one, of a single sample. Tried with made-up clocks on a PC, not with such a camera.
- **Recording Analog and Sim** (2027-01-02): by the board's encoder (`src/mpp.cpp`), H.265 at 8 Mbit/s, straight from the display's or the game's buffers: a copy more, and Analog
  lost 5 % of its pictures in the file. MEASURED: Analog, a saved strong signal with its sound, 52 s: 2609 pictures, no step over 21 ms, 49.9 a second on the screen, the board 92 % busy
  (80 to 85 without), 75 C; a weak one: 41.6 a second in the file, 41.5 on the screen, as without. Sim at night with the racing line, 34 s: 49.6 a second on the screen, 49.7 without, the board
  46 % busy (39), its sound without a gap. Not tried: a transmitter live, NTSC, a card that is full or taken out, 20 minutes at once.
- **Digital, for later**: the board has Rockchip's `librockchip_mpp` and no GStreamer element for it. waybeam-hub shows the way: the decoder writes
  NV12 pictures straight into the display's buffers, no copy at all. `Screen` needs a second kind of buffer for that.

## The graphics chip

Mali-G52 with Mesa's Panfrost, OpenGL ES 3.1 with compute shaders, no screen needed. `tools/gpu_probe.py`: a simple job, three filters of 36
sample reads for each of 720 pixels a line: strips of 32 lines take 118 % of the chip's time, a whole field at once 80 %, and reading results back
doubles it. So not all of the decoder's filters, but smooth lines, noise filter and colour conversion should fit (some 200 to 400 ms, a guess),
and they are drawn by that chip anyway. Weak signal recovery needs the lines just before the one in hand: it stays on the processor.

## Next

1. The two full threads: smooth lines, noise filter and
   colour conversion as shaders relieve the other two threads only: less urgent than it seemed.
2. Weak signal: the sync path at a quarter of its samples (about -120 ms, a guess), trial 09, clang (demod() -10 to -17 %, decode() -7 to -10 %).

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
