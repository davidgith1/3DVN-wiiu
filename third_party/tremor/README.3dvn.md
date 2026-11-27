# Tremor (vendored)

Xiph.Org's integer-only Ogg Vorbis decoder, used by the PSP build of 3DVN through
`source/vorbis_tremor.h`. BSD license (`COPYING`).

- Source: https://gitlab.xiph.org/xiph/tremor, commit
  `820fb3237ea81af44c9cc468c8b4e20128e3e5ad` (2025-04-03). Only the library's sources
  and headers are copied; the build system, examples and packaging are left out. Unchanged.
- Needs libogg (pspdev ships it).
- **Build it with `-fno-strict-aliasing`.** Tremor breaks C's strict-aliasing rules, and
  optimised PSP builds without the flag decode full-scale noise (pspdev's prebuilt
  `libvorbisidec` does). With the flag, output matches stb_vorbis and ffmpeg within 2 LSB
  (`tests/psp/audio_bench.c`). GCC 14+ also needs `-Wno-error=incompatible-pointer-types`
  (harmless on PSP, where `long` and `int` are both 32 bits).
