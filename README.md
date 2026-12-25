# fpvNOW

A low-latency FPV viewer for the desktop: one or two RTL8812BUs on an analog video transmitter, or one or two USB adapters (list below) on a waybeam-now
camera (digital, H.265), the picture full screen, drawn as soon as it is decoded, with fpvDROID's look and menu. The computer's own
Wi-Fi card can join an analog picture, or be its only receiver, if it is an MT7922, an MT7921 or the Steam Deck's RTL8822CE;
the second 8812BU or that card can instead show an ExpressLRS link's figures and sticks on it. The Deck's card can also carry
the digital link, with no USB adapter plugged in.

- **Decoder:** fpvDROID's, both antennas of each adapter joined by its combiner; two adapters merged line by line
  (wsdr-studio's `kp::FieldMerge`). Both are copies, unchanged: `third_party/fpvdroid` and `third_party/wsdr-studio` (its ELRS
  decoder too); their READMEs have the commits and how to update. The radio code, wifi-sdr, is a pinned submodule. fpvDROID's
  OSD painter comes with the decoder; its NO SIGNAL card and scan plan are vendored unchanged in `third_party/fpvdroid-extra`, the HDZero
  goggles' Betaflight font (MIT) in `third_party/fpvdroid-osd`.
- **Adapters:** analog needs an RTL8812BU at USB 3, or the computer's own card. Digital also takes an RTL8812AU, 8812CU, 8812EU,
  8733BU or MT7612U, and USB 2 is enough (`now_link`'s own list; tried here: 8812BU and 8812CU).
- **USB 3:** an 8812BU comes up at USB 2 when plugged in, where it gives a fraction of the samples (too few for
  a picture). At start fpvNOW switches each one at USB 2 to USB 3 (wifi-sdr's `request_usb3`, as
  wsdr-studio and the kernel driver do) and waits for it to come back, up to 8 s; it stays at USB 3 until unplugged.
  A USB 2 port or cable brings it back at USB 2 (said on stderr): no picture from it. Steam Deck, T3U on its USB-C port: 610 sample
  blocks a second at USB 2, 4900 after the switch.
- **An 8812BU that goes away** (unplugged, or its port off while the Deck slept) is opened again by itself once it is
  back, in a few seconds, on the channel and with the job it had; another adapter's picture goes on meanwhile.
  One that keeps failing is tried less and less often (every 30 s at most). One that comes back at USB 2 (a cable or
  port without USB 3) is not tried again, and gives no picture.
- **Screen:** a plain Wayland window, EGL and OpenGL ES 3. No vsync by default: each field (or strip) is drawn and
  handed to the compositor at once. The compositor's presentation times (wp_presentation) give the latency.
  With no `WAYLAND_DISPLAY` an X11 window instead: Steam Deck's Game Mode, whose gamescope takes X11 windows only
  (`WAYLAND_DISPLAY= build/fpvnow` tries it elsewhere). X11 has no presentation times (Xwayland's say when it handed
  the picture on, not when it was on the screen), so there the latency figure is left out and the summary stops at
  handed over. Vsync there: swap interval 1.

## Install

[INSTALL.md](release/INSTALL.md): one package for a PC and the Steam Deck. With an AI agent, on a Deck: [DEPLOY-AI.md](release/DEPLOY-AI.md).
The package is made by `release/build.sh VERSION`.

## Build

```
git submodule update --init
git -C external/wifi-sdr submodule update --init external/devourer
cmake -S . -B build && cmake --build build -j
```

Both `git` commands again after each pull: the first alone leaves devourer, the adapters' driver, at its old commit. (Not
`--recursive`: that also fetches the vendor drivers devourer was written from, some 470 MB that are not built.)

Needs libusb-1.0, FFTW 3 (float), wayland-client, wayland-egl, wayland-protocols, libX11, EGL, GLES 3, FreeType,
fontconfig and GStreamer (base, good and bad).

Digital video (H.265, `src/h265.h`) is decoded by the graphics chip through GStreamer's VA-API plugin. SteamOS has the
rest of GStreamer but not that plugin: there its package's `libgstva.so` (`gst-plugin-va`, of the same version as the
Deck's GStreamer) goes into `gst/` beside `fpvnow`. The build also makes `now_link`, waybeam-now's link program: it
goes beside `fpvnow` too.

A MediaTek card (MT7922 or MT7921), on a workstation built for it: its SDR driver is mt-wifi-sdr's (the submodule
`external/mt-wifi-sdr`), built there for the running kernel. It needs the kernel headers, the mt76 source of that
kernel and an NDS32 assembler (mt-wifi-sdr's README); on Ubuntu's 7.0 kernels:

```
cd external/mt-wifi-sdr
NDS32_CROSS=/path/to/nds32le-elf- MT76_PATCH=$PWD/driver/mt76-sdr-ubuntu-7.0.patch tools/build.sh /path/to/mt76
```

The RTL8822CE needs nothing built for the kernel: `pci_rx`, `pcie_direct_run.py` and `now_link` from the build go beside `fpvnow`.

The MediaTek driver: again after each kernel update. It only runs on the card its radio tables were read from (mt-wifi-sdr's
identity gate).

## Run

```
build/fpvnow [--mhz 5806] [--adapters 1|2] [--gain 20] [--vsync] [--window] [--menu TAB] [--scan] [--seconds S] [--log FILE.csv]
build/fpvnow --mhz 5806.2 --replay REC/bus2 --replay REC/bus8   # wsdr-studio two-antenna recordings, in real time (centre: PREFIX.json's)
build/fpvnow --camera 5742@36 [--view-only] [--tx-qdb -127..0]   # digital video from a waybeam-now camera: its link id and channel
build/fpvnow --video-in @NAME                                    # digital video from a socket (RTP H.265), no radio
```

The screen is laid out as fpvDROID's with its menu closed: full screen, the picture filling the height, and the
status line along the top while it has something to say. The figures are OSD characters, drawn as the HDZero goggles
draw a flight controller's (fpvDROID's OSD painter, the goggles' Betaflight font, their 50 x 18 grid over the
screen's 16:9 middle): the channel's up the bottom left (its name, frequency, PAL or NTSC, how old the picture is on
the screen), the link's up the bottom right (each adapter's lines' S/N and, merged, its share of the picture; the
lock; the gain), the Ground OSD down the top right. A figure that is badly off blinks.
Beside the picture's right edge, each line's quality (green good, yellow fair, red poor). With no picture for half a
second, fpvDROID's NO SIGNAL card, with the channel's name.

**The menu** (a click on the picture, or M, Enter, Space; Esc or a click on the small picture closes it) is
fpvDROID's: the tabs on a rail with the live picture at its foot, the tab's settings in a card, the status line
along the top with **REC** and **EXIT** at its right end; EXIT quits fpvNOW.

**Recording:** REC (or the R key) starts and ends one; a red dot with its time is on the picture meanwhile. It goes to
`Videos/fpvNOW`, one MKV file with H.265 video and without fpvNOW's own figures. Digital video and its sound are saved as
they came (the camera's own OSD is in its picture); analog video is encoded on the graphics chip (`vah265enc`, about
8 Mbit/s). It has sound if sound was coming when it began. A file that was cut off still plays.

The switch over the tabs: **Analog** or **Digital**, kept for the next start. Analog's tabs:

- **Channel:** the band (R F A B E L), its eight channels (a click watches one), and **Scan**: the first adapter
  retunes through fpvDROID's plan (5645-5945 MHz, then the low band, about 30 steps, 15 s), finds the signals and
  checks each for a picture; then the channel watched before if it was seen, else the strongest. What it found is
  listed with signal bars (a click watches it); a strong VTX's copy beside it is left out.
- **View:** aspect ratio (4:3, 16:9), the full-screen picture's figures (None, Minimal, Full), full screen.
  **Sound** (on by default): the video transmitter's, from its carrier at 6.5 MHz (no other); silent where it has none or the signal is
  too weak for it. With two adapters, from the one that gives most of the picture.
- **Picture:** comb filter, smooth lines, fine lines (off by default: cleaner edges in motion, by the graphics chip,
  below), hide static rows, weak signal recovery (each line's carrier followed by the lines before: twice the
  demodulator's work while the signal is weak), noise filter, sound filter (on by default: the transmitter's 6.5 MHz sound
  carrier taken out of the picture, below), auto levels (off by default), Vsync (off: drawn as decoded, in strips of about 32 lines, merged across adapters as they come).
- **Signal:** gain (Auto by default, on the OSD with each picture adapter's gain: set from each adapter's level once a second,
  to about -12 dBFS when above -7 dBFS (where the 8812BU starts to saturate: S/N 104 at 0 dB gain, 64 at 18 dB with
  a VTX on the desk) or below -22 dBFS; scans and ExpressLRS at the slider's gain; not the chip's own control, which
  pulls the gain down at every line's sync and streaks the picture; Manual: a slider; the 8812BUs'), and each adapter with its figures and its
  job: RX1 the video; RX2 **Video** or **ELRS**; the built-in Wi-Fi, a MediaTek card (MT7922 or MT7921), **Off**, **Video** or
  **ELRS** (its own gain control). One adapter at most on ELRS: given to one, the other goes back to the picture. The
  card's jobs need SDR mode: given one, the card is switched to it, and back to Wi-Fi when its job is Off again or
  fpvNOW ends (if fpvNOW switched it). The switch is mt-wifi-sdr's own `tools/sdr-up.sh` and `sdr-down.sh` from the
  submodule, run directly as root or by `sudo -n` (passwordless sudo; it never prompts). In SDR mode the PC has no
  Wi-Fi or Bluetooth. (Passwordless sudo for just these two scripts protects nothing: whoever can change them, in your
  checkout, has root.)
  An **RTL8822CE** (Steam Deck) has the same jobs, but cannot scan, and on ELRS it hears a quarter of the band. While it has the job there is no Wi-Fi and
  the computer does not sleep; it goes back to Wi-Fi at Off or when fpvNOW ends, also after a crash. Needs root or passwordless
  sudo. **Nothing limits which memory the card writes to.** If its row says that it could not be given back, restart the computer.
- **With no 8812BU** the card alone gives the picture: give it the job, and pick the channel. An 8812BU plugged in later is
  used once the card is Off, or at the next start.
- **ELRS** (with a second adapter or the computer's own card): the ExpressLRS 2.4 GHz links the ELRS adapter hears (wsdr-studio's ELRS decoder):
  a MediaTek card at 80 MS/s hears the whole band, an RTL8822CE a quarter, RX2 at 40 MS/s the middle half (about half of each link's packets). A
  click puts a link on the picture, with the **Ground OSD** on (its default; an analog quad's own OSD is in the video) (none chosen: the one heard best): its rate, its receiver's LQ and dBm, battery,
  flight mode, arm switch down the top right, and its sticks as two gimbals at the picture's foot (mode 2). About
  14 % of a core at 40 MS/s. Your binding phrase (a click on its field, then type: ASCII, no spaces; Enter ends it) marks your link
  "yours" and picks it for the Ground OSD once it is found; it is kept until fpvNOW ends, never saved.

Digital's tabs (the link is waybeam-now's `now_link`, which fpvNOW starts and ends: `src/link_process.h`):

- **Find camera:** the camera, and **Scan** (every channel, 4 s): a click on one it found watches it. One that is linked to
  another viewer, or has another key than yours, is opened with Retransmission off, and it stays off until you turn it on.
- **View:** the figures, the camera's **sound** (on by default; played about 40 ms after it comes, a lost or late piece made
  up for by the decoder), full screen.
- **Signal:** **Retransmission** (on by default): the camera sends lost video again and adapts its bitrate. For that
  **the adapter transmits**, and a camera serves one such viewer. Off, nothing is sent and any number can watch.
  **Adapter power**, in dB under its full power. **TX adapter** (two or more, a built-in RTL8822CE too): which one transmits
  (two of a kind: by USB port), not one on ELRS. If it cannot be used, or the link on the RTL8822CE ends, another one does. The **Second adapter**, on USB: **Off**, **Video** (helps to
  receive) or **ELRS** (an 8812BU, on a USB bus of its own as in analog: not two behind one hub). A change of either starts the link
  again: no picture for some seconds, so on the ground. With no USB adapter left over the row is the computer's own card's:
  **Off** or **ELRS** (as analog's Signal tab, with the same setting). An RTL8822CE can
  also be on **Video** (the same setting as analog's; **Spare** while one is on USB): as the TX adapter, or with no USB adapter plugged in, it carries the
  link and, with Retransmission on, transmits. The computer has no Wi-Fi meanwhile. One plugged in later is used after the next change of camera, key or Retransmission, or when fpvNOW starts
  again. Changing the camera or the key takes a few seconds longer on this card. A link that ends there
  within 30 s of its start is not tried again before a setting is changed or an adapter on USB goes.
- **Camera settings** (linked both ways, with the camera's key; else it says what is missing). The **Camera key**: its
  passphrase or the key itself (32 hex digits), kept in `~/.config/fpvnow/camera_key`; neither video nor retransmission
  needs it. The camera's **video quality**; a new one can stop the picture for some 10 s,
  so on the ground, not in flight. And where the camera has waybeam-now's `wbn_set`: its **power**, **error
  correction**, **recording** on its memory card and recording from power-on. A new power is on trial: kept after 10 s of good link and picture (a higher one: any picture), else
  the camera goes back to the old one by itself. One set too low cannot be raised from here once the link is lost.
  **Auto**, where the camera has it, turns the power down while the signal is strong and up when it gets weak, with no trial.
- **Camera channel** (the same conditions): a move takes both ends along and goes back by itself where the link does not
  hold. On the ground, not in flight.
- **ELRS** (with a second 8812BU or the computer's own card): as analog's.

**One-way** in the figures: video comes, but the camera hears nothing back, so it sends each packet once. It stays 3 s longer,
so also after a start. If it stays on with a strong signal, look first at whether this adapter transmits. **Camera not
reached:** not linked, and no one-way video either.

A picture that stops stays for 30 s, with PICTURE FROZEN and for how long over it (analog too); then the no-signal card.

A source that cannot run (no adapter, no decoder) says why and is tried again every 2 s; the menu can switch to the other.
Digital's adapters are switched to USB 3 where the port gives it; one that stays at USB 2 is used so. `now_link`'s output is in
`~/.config/fpvnow/link`, on the computer's own card in `~/.config/fpvnow/card`.

Settings are kept in `~/.config/fpvnow/settings.json`. The options above override them for the run.

- Keys: R starts and ends a recording, F or F11 (or a double click) full screen on and off, Esc leaves it, Q quits; in the menu Tab / Shift+Tab or
  Up / Down change the tab.
- `--window`: start in a window (1280 x 720). `--menu channel|view|picture|signal|elrs|camera`: start with the menu open.
  `--scan`: start with a scan.
- At the end it prints, from the capture of the newest line: decoded, handed to the compositor (swapped), and on
  the screen; with `--log`, one row per present (X11: per swap, t_presented -1).
- Real-time priority for the decoders and the window where allowed (root, CAP_SYS_NICE or an rtprio limit), else
  nice -10, else normal: printed at start. Not on the Steam Deck in Game Mode: a file capability (setcap) closes the
  process's /proc entries, and Game Mode's performance overlay, reading them, crashes and restarts every few
  seconds, each time stalling the screen 60-110 ms. The Deck keeps up without (a 15 minute
  walk, weak signal recovery on, 2026-12-23: 1.3 ms from capture to handed over, 98 % of lines locked, nothing dropped).

## Measured so far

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
  below wifi-sdr's USB thread at 10) the decoders keep up as on a quiet machine, and what is left is the
  compositor's share. As root: `sudo env WAYLAND_DISPLAY=$WAYLAND_DISPLAY XDG_RUNTIME_DIR=$XDG_RUNTIME_DIR build/fpvnow`;
  or once, `sudo setcap cap_sys_nice+ep build/fpvnow`, and it runs as the user (each build clears it).

**Sound filter, 2026-12-24** (`src/sound_trap.h`): the VTX's sound carrier is in the video signal at 6.5 MHz, and the decoder
keeps a clean signal's detail up to 6.7, so plain areas had fine vertical stripes that sway with the sound. Their amplitude
off and on, of 255 levels, a VTX on R6: 8812BU 8.8 and 0.4, MT7922 8.9 and 0.3. Synthetic video without sound stays
the same within 0.03 dB of PSNR. While weak signal recovery is at work it pauses, to save its time: with noise
added to the two recordings, the picture was the same with the filter and without well before that.

**Late strips on the Steam Deck, 2026-12-24** (`src/pci_feed.h`): on a weak signal (sync S/N 31 to 35) its own card's decoder
threads fell behind now and then: 8.2 and 8.4 % of strips over 5 ms from capture to decoded. With pci_rx on a core of its
own and the two threads together on another: 0.0 %, and 2.6 % in a run with one stall of 0.5 s at about the time of a
screenshot. No system setting is changed for it.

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

Licence: GPL-2.0-only (as wifi-sdr, wsdr-studio and fpvDROID).
