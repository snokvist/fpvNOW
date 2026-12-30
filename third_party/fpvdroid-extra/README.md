# Parts of fpvDROID outside its decoder

From fpvDROID (github.com/Auburn/fpvDROID, commit 51e68b0; the same at e727326, the decoder's), unchanged but for the letter C. GPL-2.0 (fpvDROID's README: "License:
GPL-2.0"), as is this project (LICENSE at the top). The decoder itself (`native/dsp/`) is in
`third_party/fpvdroid`.

- `no_signal.cpp`, `no_signal.h` (`native/render/`): the NO SIGNAL card. **Changed here** (2026-12-26): `glyph()` has a C, for
  digital video's "CH 36"; keep it when updating.
- `scan.cpp`, `scan.h` (`native/radio/`): the scan's plan of retunes, and the extra steps for a signal no step sees
  whole. Built against the decoder's `spectrum.h`.
