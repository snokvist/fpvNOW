# The HDZero goggles' OSD font

`BTFL_000.bmp`: the Betaflight OSD font of the HDZero goggles, from
[hdzero-goggle](https://github.com/hd-zero/hdzero-goggle) (`mkapp/app/resource/OSD/FC/BTFL_000.bmp`), unmodified; fpvDROID
has it too (`android/app/src/main/assets/osd/`). Built into fpvnow, which draws its figures with it (src/osd.h) and
fpvDROID's OSD painter (`osd_draw.*`, with the decoder: wsdr-studio's copy, through the submodule). Its licence:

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
