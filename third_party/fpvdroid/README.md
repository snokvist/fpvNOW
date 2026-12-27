# fpvDROID's video decoders

`dsp/` is the folder `native/dsp/` of [fpvDROID](https://github.com/Auburn/fpvDROID) by Auburn, whole and unchanged, and
`LICENSE` its licence (GPL-2.0, as this project's), at commit `cf090d62d56de4f6adde26dd0710f5bf13ed45a2` (after v1.3.1,
2026-12-26). fpvNOW uses the analog decoder, and the HDZero one for its OSD painter alone. The parts from other folders are in
`third_party/fpvdroid-extra` and `third_party/fpvdroid-osd`.

To update, in a clone of fpvDROID, REV being the new commit, and then the commit above:

```sh
rm -r $FPVNOW/third_party/fpvdroid/dsp && git archive --prefix=dsp/ REV:native/dsp | tar x -C $FPVNOW/third_party/fpvdroid
git show REV:LICENSE > $FPVNOW/third_party/fpvdroid/LICENSE
```

wsdr-studio's merge modules (`third_party/wsdr-studio/kp`) build against `<fpvdroid/analog.h>`: a decoder with another
interface can need newer ones.
