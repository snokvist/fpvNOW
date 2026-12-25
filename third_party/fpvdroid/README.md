# fpvDROID's video decoders

`dsp/` is the folder `native/dsp/` of [fpvDROID](https://github.com/Auburn/fpvDROID) by Auburn, whole and unchanged, and
`LICENSE` its licence (GPL-2.0, as this project's), at commit `5d6176089d3b4eb1a6c653d5c0021991215b4347` (after v1.2.2,
2026-12-24). fpvNOW uses the analog decoder, and the HDZero one for its OSD painter alone. The parts from other folders are in
`third_party/fpvdroid-extra` and `third_party/fpvdroid-osd`.

To update, in a clone of fpvDROID, REV being the new commit, and then the commit above:

```sh
rm -r $FPVNOW/third_party/fpvdroid/dsp && git archive --prefix=dsp/ REV:native/dsp | tar x -C $FPVNOW/third_party/fpvdroid
git show REV:LICENSE > $FPVNOW/third_party/fpvdroid/LICENSE
```

wsdr-studio's merge modules (`third_party/wsdr-studio/kp`) build against `<fpvdroid/analog.h>`: a decoder with another
interface can need newer ones.
