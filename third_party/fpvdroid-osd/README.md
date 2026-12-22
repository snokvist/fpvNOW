# fpvDROID's OSD painter, and the HDZero goggles' font

From fpvDROID (github.com/Auburn/fpvDROID, commit ff8e664), unchanged. GPL-2.0 (fpvDROID's README: "License:
GPL-2.0"), as is this project. fpvNOW draws its figures over the picture with these (src/osd.h); an HDZero decoder
would fill the same grid (`hdz::Osd`) from the VTX's data link.

- `osd_draw.cpp`, `osd_draw.h` (`native/radio/`): the OSD's characters drawn into a layer, laid out as the HDZero
  goggles lay them out.
- That layer, `picture_layer.h` (`native/dsp/`), comes with the decoder (wsdr-studio's copy, through the submodule).
- `datalink.h` (`native/dsp/hdz/`): for its `hdz::Osd`, the grid of characters (the data link itself is not built).
- `BTFL_000.bmp` (fpvDROID's `android/app/src/main/assets/osd/`): the Betaflight OSD font of the HDZero goggles, from
  [hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) (`mkapp/app/resource/OSD/FC/BTFL_000.bmp`), unmodified.
  Built into fpvnow. Its licence:

```
MIT License

Copyright (c) 2022 The HDZero Goggle Project

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
