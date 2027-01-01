# fpvDROID's video decoders

`dsp/` is the folder `native/dsp/` of [fpvDROID](https://github.com/Auburn/fpvDROID) by Auburn, whole, with the changes in
`fpvnow.patch` (2026-12-31, not yet offered there), and `LICENSE` its licence (GPL-2.0, as this project's), at commit `e727326c30ddb0429436d3f34a1110eb22bd325a` (after v1.4.0,
2026-12-29). fpvNOW uses the analog decoder, and the HDZero one for its OSD painter alone. The parts from other folders are in
`third_party/fpvdroid-extra` and `third_party/fpvdroid-osd`.

The changes, all faster on a PC and the same picture to the bit: pixels are rounded to bytes by the conversion SSE2 has
(`pixels.h`); the weak signal's filter takes one vector of outputs at a time, not three, where there are 16 registers
(`even_fir.*`); the middle block's power is found by counting (`carrier_strength.cpp`).
And where the build has AVX2 and FMA (`fpvnow-v3`), the passes that take the most time have eight floats to a vector
(`vec8.h` and what includes it): the same picture but for the last bit of some sums, up to a few pixels in a fading signal.

For arm64, the same picture to the bit (`radxa/README.md` has what each brings): NEON's own instructions where g++ makes scalar code of
the vectors, builds with `-mcpu`, samples that the mixer need not turn, its table asked for ahead, and the drawing on a thread
of its own (`draw_stage.h`, `DecoderOpts::draw_thread`, off by default, for any processor; the fields into the frame on a third, `deinterlace.h`). A frame says which field it is of (`Frame::field`).

To update, in a clone of fpvDROID, REV being the new commit, and then the commit above:

```sh
rm -r $FPVNOW/third_party/fpvdroid/dsp && git archive --prefix=dsp/ REV:native/dsp | tar x -C $FPVNOW/third_party/fpvdroid
git -C $FPVNOW apply third_party/fpvdroid/fpvnow.patch   # (what it has taken over: out of the patch)
git show REV:LICENSE > $FPVNOW/third_party/fpvdroid/LICENSE
```

wsdr-studio's merge modules (`third_party/wsdr-studio/kp`) build against `<fpvdroid/analog.h>`: a decoder with another
interface can need newer ones.
