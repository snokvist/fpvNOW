# Measured so far

**Live, 2026-12-22**, on screen: an 8812BU on a PAL VTX, a 100 Hz display with variable refresh (FreeSync), driftwm.
Times from the capture of the newest line shown; the compositor's presentation time (the flip, before scan-out
and the monitor's own delay).

| | → decoded | → handed to the compositor | → on the screen | top of the field → on the screen |
|---|---|---|---|---|
| one adapter, whole fields | 1.6 ms | 1.8 ms | 3.1 ms | 21.5 ms |
| one adapter, strips | 0.5 ms | 0.5 ms | 4.7 ms | ~7 ms |
| one adapter, vsync (as a player) | 1.8 ms | 2.1 ms | 14.8 ms | 33.1 ms |
| two adapters merged | 1.9 ms | 2.3 ms | 3.7 ms | 22.1 ms |
| two adapters merged in strips (full screen) | 0.6 ms | 0.7 ms | 4.9 ms | 7.0 ms |
| two merged, all 12 cores busy (12 busy loops) | 5.3 ms | 7.1 ms | 14.2 ms | 32.6 ms |
| the same, run as root (real-time priority) | 2.7 ms | 3.1 ms | 6.8 ms | 25.1 ms |
| with the figures and strip, full screen (replay, two merged) | 1.7 ms | 2.0 ms | 3.8 ms | 22.1 ms |

- Whole fields come every 20 ms, so variable refresh flips each one at once (1.3 ms, steady). Strips come about
  450 a second, faster than the display's 100 Hz, so each waits for the next refresh (about 4 ms).
- Without Vsync the adapters' strips are merged as they come (wsdr-studio's `kp::FieldMerge::strip`): each band of
  rows goes up once every adapter keeping up has it: the top of the field on the screen 7.0 ms after capture, against
  22.8 with whole fields (live, two 8812BUs, 2026-12-22; three adapters with the MT7922: 7.1 ms, its share about
  11 %). An adapter more than 6 ms behind the others is not waited for, and gives nothing to the picture until it
  has caught up.
- Under load: each adapter's work runs on two threads (demodulator, picture decoder), and the trial ran in a scope
  with CPUWeight=10000 (`systemd-run --user --scope -p CPUWeight=10000`; no root needed). With one thread per
  adapter it fell behind (fields 34 ms late, a thousand banks dropped): with the other cores' threads busy, a
  thread needs 80-90 % of a core instead of 36 %. What is left under load is waking up late and the compositor's
  own share (handed over -> on the screen 7 ms instead of 1.4); with real-time priority (root, CAP_SYS_NICE or an rtprio limit: the decoders and the window take SCHED_FIFO 5,
  below waybeam-sdr's USB thread at 10) the decoders keep up as on a quiet machine, and what is left is the
  compositor's share. As root: `sudo env WAYLAND_DISPLAY=$WAYLAND_DISPLAY XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR build/fpvnow`;
  or once, `sudo setcap cap_sys_nice+ep build/fpvnow`, and it runs as the user (each build clears it).

**The transmitter's sound, 2026-12-27** (`src/fm_sound.cpp`), on made-up signals: a 1 kHz tone over all else that comes out, in
dB. The last column is fpvDROID's #205 as of that day, which has 6.0 MHz too:

| | Before | Now | #205 |
|---|---|---|---|
| Clean, 6.5 MHz | 62 | 62 | 62 |
| Clean, 6.0 MHz | silent | 62 | 62 |
| Noise, 14 dB carrier over noise in 20 MHz | 37 | 37 | 33 |
| Noise, 9 dB | 21 | 29 | silent |
| Noise, 7 dB | 13 | 19 | silent |
| Bursts as strong as the signal, 0.05 ms each 5 ms | 24 | 44 | silent |
| The same, 0.3 ms each 20 ms | 18 | 23 | silent |
| 80 us of samples lost each 20 ms | -3 | 43 to 54 | not run |

And on two recordings of an analog VTX by an 8812BU (2026-12-20, 2 s each), how much what is added to them changes the sound,
in dBFS (the sound itself: -25 and -26); less is better:

| Added | Before | Now |
|---|---|---|
| Bursts as strong as the signal, 0.05 ms each 5 ms | -37, -42 | -46, -48 |
| The same, 0.3 ms each 20 ms | -35, -39 | -42, -40 |
| Bursts 10 dB stronger, 0.05 ms | -33, -33 | -43, -46 |
| The same, 0.3 ms | -31, -32 | -43, -40 |
| 80 us of samples lost each 20 ms | -23, -22 | -51, -47 |

A VTX a few metres away on 5843 MHz, 3 s recorded by an 8812BU on 2026-12-27 (its sound: -37 dBFS), with the same added, in the
same order: -42, -39, -33, -32, -37 before and -54, -51, -49, -50, -58 now; with nothing added the sound is the same to the bit.
fpvNOW itself on it, 12 to 14 s each: one adapter without a gap in the sound; two adapters twice, once with one gap of 5 ms.

With nothing added, steps of a tenth of full scale and more from one sample to the next, which are clicks for the most part: 647
before and 30 now in the first, 1483 and 1368 in the second. The recordings are why a line runs between means: from single
samples it did as well on the made-up signals, and on these it made clicks of its own.

**Sound filter, 2026-12-24** (`src/sound_trap.h`): the VTX's sound carrier is in the video signal at 6.5 MHz, and the decoder
keeps a clean signal's detail up to 6.7, so plain areas had fine vertical stripes that sway with the sound. Their amplitude
off and on, of 255 levels, a VTX on R6: 8812BU 8.8 and 0.4, MT7922 8.9 and 0.3. Synthetic video without sound stays
the same within 0.03 dB of PSNR. While weak signal recovery is at work it pauses, to save its time: with noise
added to the two recordings, the picture was the same with the filter and without well before that.

**The adapter's clock line, 2026-12-26** (fpvDROID 1.3.0's `adapter_lines.h`): an RTL8812BU's 40 MHz clock leaves a faint
still line in its stream, on R8 3 MHz over the carrier. When the signal goes, the decoder followed that, and found the
picture again late. The decoder takes it off now, told by `src/decode.cpp` where it is (an 8812BU only). A recording of R6
moved to R8's place in the stream, weakened to 3 dB of carrier to noise in 40 MHz, gone for a while and back, with many
patterns of noise. The line at 11 dB under the noise in 10 MHz is the most fpvDROID measured:

| gone for | | the line | before | now |
|---|---|---|---|---|
| 0.3 s | with fpvNOW's restart, picture back within 0.1 s | 11 dB | 27 of 48 | 46 of 48 |
| | | 15 dB | 30 of 48 | 45 of 48 |
| | | none | 47 of 48 | 44 of 48 |
| 0.8 s | with fpvNOW's restart, back at once | 11 dB | 36 of 36 | 36 of 36 |
| | the decoder alone, back within a second | 11 dB | 4 of 12 | 11 of 12 |
| | | none | 12 of 12 | 12 of 12 |

(With weak signal recovery on, fpvNOW starts the decoder anew once under half of the lines have been locked, averaged over 0.7 s: so a longer dropout
cost no more before either, and after 0.3 s the picture was always back within 0.75 s.) Fading signals with the line at
11 dB: 0.1 to 0.4 dB of PSNR better on R6 and R8; without a line the same. A still, even picture just on the line's
frequency, a few counts strong, comes out worse; with a little movement in it, the same. Not tried on the air.

**Late strips on the Steam Deck, 2026-12-24** (`src/pci_feed.h`): on a weak signal (sync S/N 31 to 35) its own card's decoder
threads fell behind now and then: 8.2 and 8.4 % of strips over 5 ms from capture to decoded. With pci_rx on a core of its
own and the two threads together on another: 0.0 %, and 2.6 % in a run with one stall of 0.5 s at about the time of a
screenshot. No system setting is changed for it.

**A bank wakes its reader, 2026-12-26** (`src/pci_feed.h`): the built-in card's banks were looked for every 100 us, which with the kernel's
slack is every 150; now pci_rx wakes the reader (a futex). A stand-in for pci_rx writing a synthetic picture at 20 MS/s, from capture to decoded, median:
Steam Deck 0.62 to 0.55 ms (clear signal) and 0.65 to 0.58 (weak), the 99th percentile 0.85 to 0.72 and 0.87 to 0.75; a PC 0.50 to 0.43. The real card on
the Deck, two runs with 22 s of samples each: the reader's thread sleeps 2441 times a second, once for each bank, where it was 6357, none of 53,900 banks
stale. It saves delay, not work: the reader takes 0.5 % of a core less, and pci_rx, which wakes it, 0.5 % more. There was no picture on the air in those runs. A pci_rx from before this, which wakes nobody:
the picture comes about 0.6 ms later than it did, so the two programs go together, as in the package.

**The OSD's shader, 2026-12-26** (`osd::boxes`): it ran over the whole screen for each draw; now over the boxes that have characters, 18 % of it
with the usual figures. The graphics chip's time for a draw at 1280 x 800, median: Steam Deck 0.34 to 0.14 ms, Radeon 760M 0.43 to 0.18. The pictures are the
same to the byte (36 on each: six window sizes, three moments, two sets of figures).

**ExpressLRS decoding, 2026-12-26** (`third_party/wsdr-studio/elrs.cpp`): each burst's head was filtered twice, and the samples were gone through
against the cache. Synthetic 250 Hz links, share of a core: at 80 MS/s one link 36 to 26 %, three 78 to 53 % on a Ryzen 5 7640HS, 69 to 51 % and
157 to 110 % on the Steam Deck (so three are still too much for it at that rate, a MediaTek card's); at 40 MS/s on the Deck 21 to 17 % and 41 to 32 %. The same packets to the last digit.

**ExpressLRS, weak packets, 2026-12-27** (`Scanner::Impl::follow`): a known link's next packet is looked for in its slot, with each channel's power summed over
all of it. Made-up links at 40 MS/s, sticks only, carrier over noise in the channel's 812.5 kHz, share of the packets read, one antenna (none of them wrong). Before: none at 6 dB or less, at any rate.

| Rate | 6 dB | 0 dB | -3 dB | -6 dB | -9 dB |
|---|---|---|---|---|---|
| 50 Hz | 100 % | 100 % | 100 % | 97 % | 66 % |
| 150 Hz | 100 % | 100 % | 99 % | 86 % | 0 |
| 250 Hz | 100 % | 98 % | 86 % | 5 % | 0 |
| 333 Hz | 100 % | 67 % | 2 % | 0 | 0 |
| 500 Hz | 66 % | 12 % | 0 | 0 | 0 |

A real 250 Hz link, 5 s by an 8812BU at 2.4 GHz with Wi-Fi around it, its samples made weaker and noise added: of the packets read in the clean one, before 34 %
of the sticks at 33 dB less and none at 40; now 82 % at 40, 70 % at 43 and 22 % at 46 with one antenna, 85, 76 and 39 % with both. The receiver's answers begin 0.22 ms before their slot.
The Steam Deck, a made-up 250 Hz link at 40 MS/s, share of a core, a strong link and one at -3 dB: before 14 to 18 % and 8 % (reading nothing of the weak one), one antenna; now
13 and 13 % with one antenna, 20 and 24 % with both. The ring written past the caches (`keep`) saves 9 to 13 % of that, a weak packet read from six symbols before its sync word
another 7 % of a weak link's. Bin powers and symbol peaks worked out side by side saved 4 % on a PC and cost 16 to 35 % on the Deck: left out.

**A second build for processors with AVX2 and FMA, 2026-12-26** (`fpvnow-v3`, `release/fpvnow.sh`): the same source, `-march=x86-64-v3`. The Steam Deck, a stand-in for its
own card at 20 MS/s, a weak signal, four runs each: the first decoder thread 34 to 27 % of a core, the second 23 to 18, from capture to decoded 0.58 to 0.49 ms (median);
a clear signal 28.6 to 22.8, 22.9 to 18.2 and 0.55 to 0.47. The whole program with a recording at 40 MS/s: a median of 0.41 to 0.34 ms and about an eighth less of the processor; the 99th percentile
was a little worse, 0.82 to 0.91, in three runs of each. The pictures are not the same to the bit, but as near to the ones sent: within 0.003 dB of PSNR at 30, 12, 8 and 5 dB carrier to noise. ExpressLRS: the same packets but for one to three
at the edge of what is received, of 174 to 631.
Eight values at a time on top of it (fpvDROID's lanes are four wide on a PC): 27 to 23 % and 18 to 17 on a weak signal, but only 0.02 ms, and nothing on a clear one. Not taken then, throughout: it changes more than ten files of the decoder's copy. (For the busiest loops alone: below)

**Less work in Sim and in the decoder, 2026-12-28**: Sim with the game's demo on a Steam Deck LCD, three runs of 14 s each in turn, share of one core (median):

| | before | all but the last | eight floats to a vector too |
|---|---|---|---|
| fpvNOW | 122 % | 100 % | 90 % |
| the game | 94 % | 54 % | 54 % |
| from capture to decoded, median and 90 % | 0.7, 0.9 ms | 0.6, 0.8 ms | 0.6, 0.7 ms |
| ... to swapped | 1.2, 2.4 ms | 1.1, 1.4 ms | 1.1, 1.4 ms |

The chip took 7.5 W before and 6.3 W with all of it (2.3 W with neither running). Only the rows that are new are drawn again (`EGL_EXT_buffer_age`): on a PC 8.9 to 5.5 % of the
graphics chip, on the Deck 19 to 17 %. Its graphics clock goes up and down between 200 and 1040 MHz, so there the power says more than the percentage. Partly drawn windows against whole ones,
some 16,600 draws in all states: none more than 6 of 255 apart. With eight floats, reception at 8, 3, 0 and -3 dB is the same to 0.0001 dB of PSNR; in a fading signal a few pixels differ.

**Fine lines, 2026-12-24** (`src/fine_lines.h`): a field has every second line of the picture. Smooth lines makes the others up
along one of five directions; Fine lines has a small neural network do it (NNEDI3's smallest, GPL-2.0-or-later,
`third_party/nnedi3`), held against the picture before as Smooth lines is, so that a still OSD does not flicker, and at
half strength on noisy lines. Three moving synthetic scenes with an OSD, the made-up lines nearer to the pictures sent
than Smooth lines': carrier to noise 40 dB 0.7 to 1.6 dB of PSNR, 10 dB 0.2 to 0.9, 3 dB 0.2 to 0.4. Nothing to be seen where the
picture stands still. Recordings have Smooth lines'.

Both cost little: replaying one 8812BU's recording on a PC (Ryzen 5 7640HS, Radeon 760M), 58 % of a core with both on, 55 %
with neither, the graphics chip busy 27 % and 20 %, and no delay to be measured. Measured with `tools/enhance_fields.cpp`,
`enhance_lines.cpp` (`cmake --build build --target enhance_fields enhance_lines`) and `enhance_compare.py`.

**Replay, 2026-12-21**, screen off (up to the compositor only):

| | captured → decoded | → handed to the compositor |
|---|---|---|
| one adapter, whole fields | 1.3 ms | 1.6 ms |
| one adapter, strips | 0.3 ms | 0.3 ms |
| two adapters merged | 1.5 ms | 1.9 ms |

For comparison, wsdr-studio's page had the field on its canvas 12.4 ms (median) after capture, live, before
Chromium's compositor.

**The Steam Deck's own card goes along with an ExpressLRS link, 2026-12-29** (`src/elrs_window.h`, since removed: the band is folded now, see below; the code is in commit bc6a8cc): one Deck (LCD), an M5Stack
Cardputer Zero with elrs-pocket as the transmitter in the same room (about 45 dB over the noise, disarmed), 10 s each, the packets counted by their time slots from
2 s on, telemetry's slots among those missing. 500 Hz: 95.6 % (staying where it was: 34.3 %), 333 Hz 97.9 %, 250 Hz 98.0 %, 50 Hz 88.8 %. No bank lost, no restart. fpvNOW's
side took 33 to 45 % of a core. Heard on 78 channels: the lowest two are out of reach. How a retune goes was measured with a carrier (`pci_rx/steps.cpp`, removed with it): steady
within 30 us in 25 of 25 moves of each kind but where a Wi-Fi packet covered it. Not tried: a weak link, a quad's answers, the battery.

**The whole ELRS band folded into 5 MS/s, 2026-12-29** (`tests/elrs_fold.cpp`): under its channel filter an 8812BU's sample tap only selects, so with an 80 MHz
channel at 2442 MHz all of the band lies in 5 MHz of samples, each 5 channels on top of the next. No hopping, no sync packet needed, an eighth of the USB data of 40 MS/s. The same
transmitter as above, 6 to 10 s each: 500 Hz 90.0 % of the packets, 333 Hz 85.0 %, 250 Hz 90.4 %, 50 Hz 80.0 %; 13 % of a core with the start of the adapter. With a 40 MHz channel 54.5 %, 20 MHz
29.3 % (500 Hz). The price: the noise and the Wi-Fi of the whole band. 5.4 dB less over the noise at 80 than at 20 MHz (6 expected), so about 12 dB less than a window that is not
folded: some quarter of its range. Which channel a packet was on is known but for a multiple of 5 MHz. Not tried: a weak link.
Later the same day an 8812CU on USB 2 read 56 to 77 %, an RTL8822CE (Steam Deck) 91.7 % once, the same 8812BU 56 to 80 %: it changes from minute to minute. An 8812BU and an 8812CU at once miss the
same packets: both read 66.7 %, one alone 1.6 and 1.9 %, neither 29.9 %. So what is on the air covers them, not the receiver. At 5 MS/s an 8822C hears nothing at a gain of 10 dB and
less (IGI 64 and 72; well at 56).

**... read slot by slot, 2026-12-29** (`src/elrs_slots.cpp`, what fpvNOW does): where a link is known, each packet is read where it has to be, from both antennas, without a detector. Live through
fpvNOW's own code, both at once, the sender in the same room, of all packets with the telemetry's silent slots counted as missing: 8812BU 98.6 % at 500 Hz, 98.9 at 333, 98.2 at 250, 95.8 at 150, 94.7 at 100,
92.6 at 50; 8812CU at USB 2 95.3, 95.8, 94.7, 94.4, 96.4, 88.7; 14 to 19 % of a core. 9 to 16 s each: the first seconds, before the link is known, weigh most at the slow rates. On four older recordings with more
under the link 89.5 to 95.7 % of the slots. Made links: all packets at 0 and at -4 dB over the 5 MHz (500 Hz) and at -9 dB (50 Hz). Not tried: the RTL8822CE with it, a quad's answers, a far link.
**A real radio does not send evenly, 2026-12-30** (one with "Wide" switches, next to the PC): after a slot in which it heard no answer its packet comes 55 us later than otherwise, at all six rates; all of them
now and then 9 us later, and its sync packets 9 us earlier. The slot reader took 2 us at most and read 2 to 18 % of the slots at 500 Hz with no receiver (the detector the rest: 98 to 100 % in all). It now looks at both
times: at 100 Hz with no receiver 676 of 676 on both adapters; with a receiver and at 500 Hz not measured since. Of a sender's answers to that radio (a Wi-Fi chip's, not a receiver's) the version before read 82 to
86 % at 500 Hz, 91 at 250, 95 to 97 at 100.

**... and on an MT7922, 2026-12-29** (80 MS/s, one antenna, not folded; the same reader): live, the same sender, 500 Hz 97.7 % (12 s; the detector alone, just after it: 90.8), 333 98.4, 250 97.6, 150 96.8, 100 96.0,
50 91.2. All 80 channels: the lowest two lie just outside the span and fold back into it. 66 % of a core (48 with the detector alone; 31 since: below). To the picture 55 to 59 ms, back 54 to 55 (8 times), the link followed 18 to 25 ms later.

**... for less CPU, 2026-12-29:** all threads on a 500 Hz link, MT7922: 51 % of a core with the detector alone, 70 with the reader added, 33 now. The detector has every fourth sample (10 % of a core for 30; on one recording it
finds 993 of 1159 packets; every eighth: 852 for 6 %), only what is around a due packet is unpacked, and the samples come in batches of 1 ms (the receiving thread 16 -> 8 %; for ExpressLRS only). All three at once on one sender:
MT7922 98.3 % at 500 Hz, 98.5 at 333, 92.1 at 50; 8812BU 97.5, 97.7, 92.7; 8812CU 94.4, 95.9, 86.2. The receiver's answers are read in their slots too: made ones 7 dB under the noise of 5 MHz (500 Hz) 26 of 27, the detector
none of them. Not tried with a real receiver.

**... with both antennas and half the data, 2026-12-29:** an MT7922 whose SDR driver can (`MT7921_SDR_LOWEST`; an older one, or an MT7921: as above) sends both antennas at 20 MS/s, the band folded four times. The process on a 500 Hz link:
18 to 23 % of a core for 33; the kernel's part of the whole PC 7 to 9 % for 22. The detector has every second sample. The share of the slots read (the sender is silent in 0.8 % at 500 Hz):

| Packets a second | 500 | 333 | 250 | 150 | 100 | 50 |
|---|---|---|---|---|---|---|
| both at 20 | 99.2 % | 99.2 | 98.4 | 96.2 | 95.7 | 91.1 |
| one at 80 | 97.8 % | 98.5 | 97.6 | 96.2 | 96.0 | 92.5 |

(100 and 50: 20 s each, by turns; at both the difference is within the scatter.) To the picture's channel 54 to 59 ms and back 55 to 56, 8 of 8, followed 18 to 45 ms later. **A weak link is where it loses:** made links with the receiver's own
noise alone fail about 4 to 5 dB sooner than with one antenna at 80 MS/s (the fold costs 6 dB, the second antenna, 3 dB weaker there, gives some back). The Realtek adapters fold 16 times: by the same reckoning 6 dB more. No distant link was tried.
On the air the MT7922 is nevertheless the least sensitive of the three: the same transmitter in the same room at 14 dB there, 20 at the 8812CU and 24 at the 8812BU (2026-12-29, 9 to 12 o'clock, always within 1 dB). With 6 dB less
power the 8812BU read 96.5 and 94.6 % at 500 Hz, the 8812CU 94.0 and 93.1 %, the MT7922 nothing in 14 of 14 runs, whatever its gain and with one antenna at 80 MS/s too. To be found a link has to be about 9 dB over the noise of its channel; known once, it is
followed further down (made links: found at noise 0.5 but not at 0.7, folded 16 times; followed at 2.0 with nothing lost).
Another transmitter in place of the first, with a phrase of its own: its packets are read from the start, slot by slot after 4 to 6 s (made links of the same rate; a slower one after a faster one takes longer). Before 2026-12-29 the slots stayed with the first one for up to two minutes.

**... on adapters it was not made on, 2026-12-29:** an 8812BU at USB 2 heard nothing and said nothing: its link ships a bank in 1553 to 1584 us of the 1638 it lasts, waybeam-sdr's margin of 8 % then gave 2.5 MS/s, and nothing folds there. Folded it
has 5 MS/s now on every link of an 8812BU: 98.9 and 98.4 % at 500 Hz. An 8812CU on a link that slow says so (not tried). An RTL8822C keeps two fields of its receive filters (0x810, 0x88C) as at 80 MHz when it goes back to 20 (read on an 8812CU);
the Steam Deck's program puts them back (not run). An MT7921, and an MT7922 with the older driver: one antenna at 80 MS/s, 97.6 % on the MT7922. An RTL8812EU's module has no reception at 2.4 GHz: not offered.

**Sim's sticks over the air, 2026-12-30** (Steam Deck's own card, a real radio in the same room at 100 Hz, 1 slot in 4 left free, disarmed): `tests/elrs_live.cpp --card 1`, 14 s: each of the 75 stick packets a second handed on
(73 to 75), in the middle 3.0 ms after its last chirp, 99 % within 3.7 to 9.2 ms from second to second (by the samples' own time stamps); 25 % of a core. At 150 Hz 100 to 113 of 112, after 2.7 ms. Through `fpvnow --sim` to a program at the game's end that counts them: 73 to 75 a second from the third second on, the longest gap
31 ms (a free slot is 20), never "not heard". Not tried: the adapters on USB with it.

**... and flown, 2026-12-30** (the Deck, the game itself, the same radio, now at 150 Hz, no quad on; main fb65cc0): the pilot saw no lag, and armed and went back to the start by the radio. In 298 s the picture never stood still for more than 28 ms; in a run of
46 s in which **Radio** was switched off and on twice, 35 ms. Disarmed, just before: 139 to 142 stick packets a second at the game's end (15 of 16 slots are 141), the longest gap 16 ms; with `elrs_live` (7ad95ed) in the middle 2.6 to 2.8 ms after the last chirp, 99 % within 4 ms.
While a quad answers the radio, the sticks are back only 6 to 9 s after Radio is switched on, else after some 3 s (likely the radio then sends fewer sync packets). With a phrase typed that is not the radio's nothing reached the game until its link was clicked. Not tried: a flight at another rate.

**A switch of an 8812BU between ELRS and the picture, 2026-12-29:** 146 to 154 ms (54 times, a link on the air). Before, 380 to 530 ms after 5 MS/s: the chip's CPU was switched off at the end of a run, and with it off the
calibration's mailbox does not answer: the TX calibration failed in 52 of 102 (after 40 MS/s in 7 of 82). It now rests and stays on: none failed of 189.

**Between ELRS and the picture on one adapter, 2026-12-29** (`tests/elrs_live.cpp --switch`; an analog transmitter on 5843 MHz, a 500 Hz link beside it). RTL8812BU, 12 times: 135 to 165 ms to the
picture's channel, locked 60 to 65 ms later; back 182 to 436 ms, the first packet 7 to 48 ms later. RTL8822CE on a Steam Deck, 9 times: 37 to 62 ms, locked 62 to 65 ms later; back 46 to 51 ms, 6 to 57 ms.
The 8812BU had 2 restarts and lost 1993 banks (0.4 s) meanwhile, on a computer busy with other work; the Deck none. Before a fix in devourer (`Halrf8822b.cpp`, ltec_wait) an 8812BU hung in the calibration of
such a switch after 3 to 18 of them, with fpvNOW 0.3.1's way of listening too; since then 70 of 70 (in 8 of them the transmit half of the calibration failed; receiving does not need it).

**Sim and Digital on a Radxa Zero 3W, 2027-01-01** (RK3566, Mali-G52, 1 GB, its own screen at 100 Hz, no desktop). Sim, the game's demo, PAL: 50.0 pictures a second, from one to the next 20 ms in the middle, 30 at
the most (a refresh more); none of 1550 left out; the game takes 83 % of a core at the clock the board picks. As the PC draws the same scene it was 2.7 a second. What made the difference, for each picture: the lens, motors and
arms worked out once in place of for each pixel, and no 2D drawing with Godot's lamps; the field with 5,600 triangles in place of 51,200 (400 ms to 13 ms on the graphics chip); the picture handed on as it is, not fetched
(28 ms). Digital, recordings played in (`tools/play_h265.cpp`, no radio), decoded by the board's own decoder: 720p50 and 1080p60, none left out; from the newest packet to decoded 4.8 and 5.6 ms in the middle, to the screen 11.4 and
13.8 ms; with 0.5 % of the packets missing the decoder goes on. With processor, memory and decoder held at their highest clocks: decoded after 3.1 ms. The board is 89 % idle at 1080p60. Not tried: a camera over the air.
