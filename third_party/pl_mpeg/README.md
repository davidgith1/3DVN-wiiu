# pl_mpeg

`pl_mpeg.h` from [phoboslab/pl_mpeg](https://github.com/phoboslab/pl_mpeg), commit
`c871f2be022ece7ef4f64230b4fb8e1fb9eb6023` (2025-12-30), by Dominic Szablewski. MIT license
(`SPDX-License-Identifier: MIT` at the top of the file):

> Permission is hereby granted, free of charge, to any person obtaining a copy of this software
> and associated documentation files (the "Software"), to deal in the Software without
> restriction, including without limitation the rights to use, copy, modify, merge, publish,
> distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
> Software is furnished to do so, subject to the following conditions:
>
> The above copyright notice and this permission notice shall be included in all copies or
> substantial portions of the Software.
>
> THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING
> BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
> NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
> DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
> OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

MPEG-1 video, MPEG-1 Audio Layer II (MP2) and the MPEG program stream (`.mpg`): the format of
KiriKiri games' movies played through `krmovie.dll` (G-Senjou no Maou's `video/op_movie.mpg`).
Used by the KiriKiri engine's `VideoOverlay` (`platform/kirikiri/src/Movie3dvn.cpp`), on every
platform (no FFmpeg needed). The MPEG-1 and MP2 patents have expired.
