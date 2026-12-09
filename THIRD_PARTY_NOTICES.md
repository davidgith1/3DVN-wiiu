# Third-party notices

This fork's own changes are offered as-is (upstream [baxoik/3DVN](https://github.com/baxoik/3DVN)
has no license). The builds and tools use the following third-party code, under their own
licenses. No game content is included anywhere in this repository or its releases.

## In the engine (all builds)

- **stb_image**, **stb_image_write** and **stb_vorbis** (`source/stb_image.h`,
  `source/stb_image_write.h`, `source/stb_vorbis.h`) by Sean Barrett and contributors: public
  domain or MIT, at your choice (see the end of each file).

- **Clay** (`third_party/clay/clay.h`, by Nic Barker, v0.14): the layout library for 3DVN's own
  screens. zlib license (`third_party/clay/LICENSE.md`).

- **libunibreak** (`third_party/libunibreak/`, by Wu Yongwei and contributors, 8.0.1, only the
  line-breaking files, unmodified): Unicode line breaking (UAX #14) for wrapping dialogue.
  zlib license (`third_party/libunibreak/LICENCE`).

- **dr_flac** (`third_party/dr_libs/dr_flac.h`, by David Reid, in the PC, Wii U and Android
  builds): public domain or MIT No Attribution, at your choice (see the end of the file).

## Nintendo 3DS build

- **libctru**, **citro3d**, **citro2d** (devkitPro, linked into `3dvn.3dsx`): zlib license.

## Wii U build

- **wut** (devkitPro, linked into the `.rpx` / `.wuhb`): zlib license.
- **SDL2** and **SDL2_ttf** (Wii U ports, devkitPro portlibs): zlib license.
  Copyright (C) 1997-2025 Sam Lantinga.
- **FreeType** (through SDL2_ttf): see the FreeType notice below.

## PC build

- **SDL2** and **SDL2_ttf**, from your system: zlib license.
- **SDL_GameControllerDB** (<https://github.com/mdqinc/SDL_GameControllerDB>, community game
  controller mappings, `third_party/sdl_gamecontrollerdb/gamecontrollerdb.txt` at commit 7593c5f,
  compiled in by `tools/gen_gamecontrollerdb.py`; also in the Android app): zlib license,
  Copyright (C) 1997-2025 Sam Lantinga (`third_party/sdl_gamecontrollerdb/LICENSE`).

## Android app

- **SDL2** 2.32.10 and **SDL2_ttf** 2.24.0 (built into the APK): zlib license.
  Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>.
- **SDL_GameControllerDB** (Android mappings, compiled in): zlib license, see the PC build.
- **FreeType** (vendored by SDL2_ttf, built into the APK): FreeType License (FTL).
  Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org).
  All rights reserved.

## KiriKiri engine (`kirikiri-engine` branch, PC and Android)

- **Kirikiri SDL2** (<https://github.com/krkrsdl2/krkrsdl2>, fetched at a fixed commit by
  `platform/kirikiri/build_linux.sh` and patched by `platform/kirikiri/patches/`): MIT license,
  Copyright (C) Kirikiri SDL2 Developers. It contains **Kirikiri Z** (W.Dee and contributors),
  under Kirikiri Z's own BSD-style license (`LICENSE` in its sources, which also lists the
  libraries it bundles).
- **KAGParser** (W.Dee and contributors; the KAG plugin, fetched at commit b26f476 and built into
  the engine or as `libkagparser.so`): Kirikiri 2 / Kirikiri Z license, as above.
- **FAudio** (bundled with Kirikiri SDL2 for its sound output): zlib license, Copyright (c)
  2011-2024 Ethan Lee, Luigi Auriemma, and the MonoGame Team.
- **SIMDe** (SIMD Everywhere, bundled with Kirikiri SDL2; portable SSE routines on ARM): MIT
  license, Copyright (c) Evan Nemerson and contributors.
- **SDL2** and **zlib** (bundled with Kirikiri SDL2): zlib license; SDL2 Copyright (C) 1997-2025
  Sam Lantinga, zlib Copyright (C) 1995-2024 Jean-loup Gailly and Mark Adler.
- **pl_mpeg** (`third_party/pl_mpeg/pl_mpeg.h`, by Dominic Szablewski; MPEG-1 video and MP2
  audio for KiriKiri games' movies, compiled into the engine): MIT license (text in
  `third_party/pl_mpeg/README.md`). No FFmpeg is used.
- **LibAtrac9** (<https://github.com/Thealexbarney/LibAtrac9>, C decoder, fetched at commit
  efca2e3 by `platform/kirikiri/build_linux.sh`; ATRAC9 voices, `.at9`, e.g. Fate/hollow
  ataraxia's voice patch): MIT license, Copyright (c) 2018 Alex Barney. Permission is hereby
  granted, free of charge, to any person obtaining a copy of this software and associated
  documentation files (the "Software"), to deal in the Software without restriction, including
  without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense,
  and/or sell copies of the Software, and to permit persons to whom the Software is furnished
  to do so, subject to the following conditions: The above copyright notice and this
  permission notice shall be included in all copies or substantial portions of the Software.
  THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED,
  INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR
  PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR
  ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
  ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
  SOFTWARE.
- **libopus** and **opusfile** (Xiph.Org; Ogg Opus voices, `.opus`): part of Kirikiri Z's
  sources (`external/krkrz/external/opus`, `opusfile`) and built into the engine as they are;
  BSD 3-clause licenses (texts: `COPYING` in each of those folders).
- **Liberation Serif** 2.1 (the engine's default font: `font.ttf` next to the PC build, and
  `platform/android/app/src/main/assets/kirikiri/LiberationSerif-Regular.ttf` in the APK):
  SIL Open Font License 1.1, Digitized data copyright (c) 2010 Google Corporation with Reserved
  Font Arimo, Tinos and Cousine; Copyright (c) 2012 Red Hat, Inc. with Reserved Font Name
  Liberation. Full text next to the font as `LiberationSerif-LICENSE.txt`.

- `platform/kirikiri/src/XorDec3dvn.cpp`, `GameFolder3dvn.cpp` and
  `patches/krkrsdl2-gamefolder.patch`, `krkrz-realfontaa.patch` come from the KiriKiri drop-in
  AppImage (`krkr-dropin`), a repository derived from 3DVN by the same author: no third-party
  code. The XP3 readers (`tools/xp3.py`, `source/xp3.c`) are 3DVN's own; the format and the
  Steam G-Senjou scheme are described in them.

## PSP build (`psp-port` branch)

Linked into `EBOOT.PBP`. The full license texts ship in the release zip's `licenses/` folder
(copied from the pspdev toolchain by `platform/psp/make_release.sh`).

- **Tremor** (`third_party/tremor/`, Xiph.Org's integer Ogg Vorbis decoder): BSD license,
  Copyright (c) 2002, Xiph.org Foundation. Full text in `third_party/tremor/COPYING`.
- **libogg** (pspdev): BSD license, Copyright (c) 2002, Xiph.org Foundation.
- **SDL2** and **SDL2_ttf** (pspdev ports): zlib license.
  Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>.
- **FreeType** (through SDL2_ttf): FreeType License (FTL).
  Portions of this software are copyright © 2024 The FreeType Project (www.freetype.org).
  All rights reserved.
- **HarfBuzz** (through SDL2_ttf): "Old MIT" license, Copyright © 2010-2022 Google, Inc. and
  the other holders listed in its COPYING file.
- **libpng**: PNG Reference Library License v2, Copyright (c) 1995-2025 The PNG Reference
  Library Authors.
- **zlib**: zlib license, (C) 1995-2024 Jean-loup Gailly and Mark Adler.
- **bzip2** / libbzip2: BSD-style license, copyright (C) 1996-2010 Julian R Seward.
- **intraFont** by BenHur (pspdev, used by `platform/sdl/psp_pgf.c` to draw with the PSP's
  own fonts): Creative Commons Attribution-ShareAlike 3.0
  (https://creativecommons.org/licenses/by-sa/3.0/). The fonts themselves are read from the
  console's flash and are not included.
- **PSPSDK**: BSD license, Copyright (c) 2005 adresd, Marcus R. Brown, James Forshaw,
  John Kelley, Jesper Svennevid.
- **newlib** (the C library): BSD and similar licenses, Copyright (c) 1994-2009 Red Hat, Inc.
  and others (see `COPYING.NEWLIB`).
- **DejaVu Sans** (`font.ttf` in the release, the fallback for characters the PSP fonts lack):
  Bitstream Vera Fonts license with DejaVu changes in the public domain; Arev glyphs
  (c) Tavmjong Bah. Full text in the release as `font-LICENSE.txt`.

## Tools

- `ever17-tools/`: GPLv2, ported from Ever17Converter (see that folder).
- **Inconsolata** (`ever17-tools/fonts/`, packed into the PC / Wii U Ever17 archive): SIL Open
  Font License 1.1, Copyright 2006 The Inconsolata Project Authors. Full text in
  `ever17-tools/fonts/OFL.txt`.
- The converters (`tools/*.py`) use Python's standard library, Pillow (HPND license) and
  call FFmpeg (LGPL/GPL) as separate programs; neither is included.
- **greatest** (`third_party/greatest/greatest.h`, by Scott Vokes, v1.5.0): the C unit tests'
  framework (`tests/`, not in any build). ISC license (`third_party/greatest/LICENSE`).

## Sync server (`sync-server/`)

- **pyftpdlib** 2.0.1 (MIT), installed by its Dockerfile when you build the image, on the
  official Python image (PSF license). Neither is included in this repository.

## KiriKiri engine: built-in extrans and layerExImage (`platform/kirikiri/src/Effects3dvn.cpp`)

- Ported from the **extrans** plugin of KiriKiri 2 (`src/plugins/win32/extrans/` in
  <https://github.com/krkrz/krkr2>), Copyright (C) W.Dee <dee@kikyou.info>, and the
  **layerExImage** plugin (`src/plugins/win32/layerExImage/`, by Go Watanabe), both under the
  KiriKiri 2 license: a dual license, the KiriKiri license (free for any use; copyright notices
  must be kept) or the GNU GPL, at the user's choice. Used here under the KiriKiri license.
- layerExImage contains code from **CxImage** 7.0.2, Copyright (C) 2001 - 2011, Davide
  Pizzolato; original CImage and CImageIterator implementation Copyright (C) 1995, Alejandro
  Aguilar Sierra. CxImage license: permission is granted to use, copy, modify, and distribute
  this source code, or portions hereof, for any purpose, including commercial applications,
  freely and without fee, subject to: 1. the origin of this software must not be
  misrepresented; 2. altered source versions must be plainly marked as such (the 3DVN file is
  altered: ported into the engine); 3. this notice may not be removed or altered from any
  source distribution. Provided "as is", without warranty of any kind.

## zlib license (SDL2, SDL2_ttf, SDL_GameControllerDB, zlib, libctru, citro2d, citro3d, wut)

    This software is provided 'as-is', without any express or implied warranty. In no event
    will the authors be held liable for any damages arising from the use of this software.

    Permission is granted to anyone to use this software for any purpose, including
    commercial applications, and to alter it and redistribute it freely, subject to the
    following restrictions:

    1. The origin of this software must not be misrepresented; you must not claim that you
       wrote the original software. If you use this software in a product, an acknowledgment
       in the product documentation would be appreciated but is not required.
    2. Altered source versions must be plainly marked as such, and must not be
       misrepresented as being the original software.
    3. This notice may not be removed or altered from any source distribution.

## ONScripter engine (`onscripter-engine` branch, PC and Android)

- **ONScripter-Yuri** (<https://github.com/YuriSizuku/OnscripterYuri>, from ONScripter-Jh and
  Ogapee's ONScripter): GNU GPL version 2 or later. Built by `platform/onscripter/build_linux.sh`
  from a pinned commit with 3DVN's patches (`platform/onscripter/patches/`) into a **separate
  program** (`onsyuri`), which 3DVN starts; it is not linked into 3DVN. Ship its licence
  (`COPYING`) and its corresponding source (the pinned commit, the patches and the library
  versions below) with it.
- **Android**: the same engine as `libonsyuri.so` in the APK, a **separate library** loaded only
  by `ONScripterActivity` in a process of its own (`:onscripter`), never by 3DVN's code, on the
  app's SDL2 / SDL2_ttf; with `libSDL2_image.so` and `libSDL2_mixer.so` 2.6.3 (zlib licence) and
  Lua 5.4.4 (MIT) and bzip2 1.0.8 (BSD-style) linked into it. The APK carries the GPL's text
  and where the source is as `assets/onscripter/COPYING` and `assets/onscripter/SOURCE.txt`
  (the pinned commit, `platform/onscripter/patches/`, `platform/android/app/jni/CMakeLists.txt`).
- Linked into `onsyuri`: SDL2 2.26.3, SDL2_image 2.6.3, SDL2_ttf 2.20.2 (with FreeType, used under
  its GPLv2 option), SDL2_mixer 2.6.3 (zlib licence); Lua 5.4.4 (MIT); libjpeg 9 (IJG licence);
  bzip2 1.0.8 (BSD-style).
- **M PLUS 1 Code** (<https://github.com/coz-m/MPLUS_FONTS>, the variable font from Google Fonts'
  repository, pinned in `build_linux.sh`): SIL Open Font License 1.1, Copyright 2021 The M+ FONTS
  Project Authors; no Reserved Font Name. 3DVN ships a **modified version**,
  `fonts/MPLUS1CodeNS-Regular.ttf` next to `onsyuri` and in the APK as
  `assets/onscripter/fonts/` (the `font smooth` option for English
  NScripter games), made by `platform/onscripter/make_font.py`: the Regular instance, renamed
  "M PLUS 1 Code NS", with NScripter's vertical metrics, `|` drawn as an ellipsis and `-` as a
  whole-cell dash (as Tsukihime's English `default.ttf`), and ■ □ added. Licence text next to it
  as `fonts/OFL-MPLUS1Code.txt`; the font may be used, changed and redistributed under the OFL
  (not sold by itself).


## STEINS;GATE converter (`tools/import_steinsgate.py`)

- **sc3tools character table** (`tools/data/sghd_charset.utf8`, from
  <https://github.com/CommitteeOfZero/sc3tools> at commit 2945fe1, `resources/sghd/charset.utf8`):
  MIT license, Copyright (c) Committee of Zero. It maps the game's glyph numbers to characters.
- `tools/sg_sc3.py`: the instruction layouts were worked out with the help of Impacto's opcode
  numbering (<https://github.com/CommitteeOfZero/impacto>, ISC license) and 3DVN's own Never7 SC3
  decoder. No game data is in the repository: the converter reads your own copy.
- The converted game's font is copied from your system: Noto Sans (or Open Sans), SIL Open Font
  License 1.1, with its licence as ui/sgfont-LICENSE.txt.
