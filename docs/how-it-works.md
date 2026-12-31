# How it works

- **Decoder:** fpvDROID's, both antennas of each adapter joined by its combiner; two adapters merged line by line
  (wsdr-studio's `kp::FieldMerge`). Both are copies, in `third_party/fpvdroid` and `third_party/wsdr-studio`; what is changed here
  (wsdr-studio's ELRS decoder: "wide" switches, ExpressLRS 4; both: speed) is in their READMEs, with the commits and how to update. The radio code, [waybeam-sdr](https://github.com/snokvist/waybeam-sdr), is a pinned submodule. fpvDROID's
  OSD painter comes with the decoder; its NO SIGNAL card (with a letter C added) and scan plan are in `third_party/fpvdroid-extra`, the HDZero
  goggles' Betaflight font (MIT) in `third_party/fpvdroid-osd`. The HUD (`src/hud.h`) is fpvNOW's own code after the look of
  [fpvOS](https://github.com/gehee/fpvOS)'s, with the font Chakra Petch (OFL) in `third_party/chakra-petch`.
- **Adapters:** analog needs an RTL8812BU or an MT7921AU at USB 3, or the computer's own card. Digital also takes an RTL8812AU, 8812CU, 8812EU
  or MT7612U, and USB 2 is enough (`now_link`'s own list; tried here: 8812BU and 8812CU). An RTL8733BU is for the camera only: it cannot
  receive LDPC, which the camera's video uses.
- **USB 3:** an 8812BU comes up at USB 2 when plugged in, where it gives a fraction of the samples (too few for
  a picture). At start fpvNOW switches each one at USB 2 to USB 3 (waybeam-sdr's `request_usb3`, as
  wsdr-studio and the kernel driver do) and waits for it to come back, up to 8 s; it stays at USB 3 until unplugged.
  A USB 2 port or cable brings it back at USB 2 (said on stderr): no picture from it. Steam Deck, T3U on its USB-C port: 610 sample
  blocks a second at USB 2, 4900 after the switch.
- **An 8812BU that goes away** (unplugged, or its port off while the Deck slept) is opened again by itself once it is
  back, in a few seconds, on the channel and with the job it had; another adapter's picture goes on meanwhile.
  One that keeps failing is tried less and less often (every 30 s at most). One that comes back at USB 2 (a cable or
  port without USB 3) is not tried again, and gives no picture.
- **An MT7921AU** (USB, `0e8d:7961`; waybeam-sdr runs it without a kernel module) is used for analog as an 8812BU is: both antennas, fpvNOW's
  own automatic gain, tuned beside the channel. Beside an 8812BU it is RX2. It comes up at USB 3 by itself. The scan's last step is at
  5945 MHz, where its range ends. While fpvNOW has it, it is no Wi-Fi adapter. One at a time, not for digital, and a lost adapter is only
  replaced by one of its own kind. While a built-in MediaTek card is in SDR mode, an MT7921AU has no Wi-Fi: both use a part of the same driver. For ExpressLRS it goes by the chip's own gain control. Not tried with fpvNOW yet: there was none here
  (waybeam-sdr's part was, by its author, on an EDUP AX3000). The same chip as a PCIe card was: tuned beside the channel its picture is 12 dB better than at the nearest step.
- **Screen:** a plain Wayland window, EGL and OpenGL ES 3. No vsync by default: each field (or strip) is drawn and
  handed to the compositor at once. The compositor's presentation times (wp_presentation) give the latency.
  With no `WAYLAND_DISPLAY` an X11 window instead: Steam Deck's Game Mode, whose gamescope takes X11 windows only
  (`WAYLAND_DISPLAY= build/fpvnow` tries it elsewhere). X11 has no presentation times (Xwayland's say when it handed
  the picture on, not when it was on the screen), so there the latency figure is left out and the summary stops at
  handed over. Vsync there: swap interval 1.
