# Parts of fpvDROID outside its decoder

From fpvDROID (github.com/Auburn/fpvDROID, commit 5d61760, the decoder's), unchanged. GPL-2.0 (fpvDROID's README: "License:
GPL-2.0"), as is this project (LICENSE at the top). The decoder itself (`native/dsp/`) comes from wsdr-studio's
vendored copy, through the submodule.

- `no_signal.cpp`, `no_signal.h` (`native/render/`): the NO SIGNAL card.
- `scan.cpp`, `scan.h` (`native/radio/`): the scan's plan of retunes, and the extra steps for a signal no step sees
  whole. Built against the decoder's `spectrum.h`.
