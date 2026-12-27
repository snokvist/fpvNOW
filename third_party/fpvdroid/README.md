# fpvDROID's video decoders

`dsp/` is the folder `native/dsp/` of [fpvDROID](https://github.com/Auburn/fpvDROID) by Auburn, whole, with the changes in
`fpvnow.patch` (2026-12-27, not yet offered there), and `LICENSE` its licence (GPL-2.0, as this project's), at commit `51e68b03ce6af863c9b56ee32a86a5845f298de0` (v1.3.0,
2026-12-25). fpvNOW uses the analog decoder, and the HDZero one for its OSD painter alone. The parts from other folders are in
`third_party/fpvdroid-extra` and `third_party/fpvdroid-osd`.

The changes, all faster on a PC and the same picture to the bit: pixels are rounded to bytes by the conversion SSE2 has
(`pixels.h`); the weak signal's filter takes one vector of outputs at a time, not three, where there are 16 registers
(`even_fir.*`); the middle block's power is found by counting (`carrier_strength.cpp`).

To update, in a clone of fpvDROID, REV being the new commit, and then the commit above:

```sh
rm -r $FPVNOW/third_party/fpvdroid/dsp && git archive --prefix=dsp/ REV:native/dsp | tar x -C $FPVNOW/third_party/fpvdroid
git -C $FPVNOW apply third_party/fpvdroid/fpvnow.patch   # (what it has taken over: out of the patch)
git show REV:LICENSE > $FPVNOW/third_party/fpvdroid/LICENSE
```

wsdr-studio's merge modules (`third_party/wsdr-studio/kp`) build against `<fpvdroid/analog.h>`: a decoder with another
interface can need newer ones.
