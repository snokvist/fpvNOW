# Licences

fpvNOW is GPL-2.0-only (`fpvNOW-GPL-2.0.txt`). Its source, with that of everything built into it, is the `-source` file of the same release.
Built in: waybeam-sdr (its `mediatek/` folder: BSD-3-Clause-Clear and MIT, see `mediatek/LICENSE` in the source), waybeam-now and parts of wsdr-studio (GPL-2.0), devourer (`devourer.txt`; its MediaTek parts come from Linux's mt76, `mt76.txt`, those for the MT7612U (C) 2018 Lorenzo Bianconi and Stanislaw Gruszka, `BSD-3-Clause-Clear.txt`, and BirriaSDR, `BirriaSDR.txt`), fpvDROID's decoder
(`fpvDROID.txt`), the HDZero goggles' OSD font (MIT, `HDZero-font.md`), the HUD's font Chakra Petch (SIL OFL 1.1, `ChakraPetch-OFL.txt`).

`gst/libgstva.so` is GStreamer's VA plugin 1.28.5, unchanged, as Arch Linux builds it (package `gst-plugin-va` 1.28.5-2),
LGPL-2.1-or-later: https://www.gnu.org/licenses/old-licenses/lgpl-2.1.html. Its source:
https://gstreamer.freedesktop.org/src/gst-plugins-bad/gst-plugins-bad-1.28.5.tar.xz. You can put another build of it in its place.

`game/`, where the package has it, is fpvnow-sim: GPL-2.0-only with an exception for its engine (`game/LICENSE.txt`, `game/LICENSE-EXCEPTION.md`), its source: https://github.com/snokvist/fpvnow-sim. It has the Godot engine
in it (MIT; that and its parts': `game/GODOT.txt`).
