# KiriKiri games in 3DVN (branch `kirikiri-engine`, work in progress)

Goal: play KiriKiri (吉里吉里 2 / Z, KAG3 + TJS2) games **unconverted** in the 3DVN apps on
**Android** and **PC**, next to converted 3DVN games, with 3DVN's own extras around them:
the shared game list, guides (`games/<name>.txt`), the endings checklist, save sync and the
TV remote / controller.

The consoles (3DS, PSP, Wii U) keep playing converted games: a full TJS engine is too heavy
for them.

## Engine

[Kirikiri SDL2](https://github.com/krkrsdl2/krkrsdl2) (MIT; KiriKiri Z on SDL2, with an
Android project). 3DVN already runs on SDL2 on PC and Android, so both engines can share the
SDL layer and the Android app.

What KiriKiri 2 games need (tested: G-Senjou no Maou; next: True Remembrance, Midsummer
Haze, Collage, Summer Cicadas and the Girl, Until We Meet Again):

| Game needs | Status |
|---|---|
| data in the game's `.exe` (XP3 appended) | supported by the XP3 reader |
| `wuvorbis.dll` (Ogg Vorbis music and voices) | **built in** (stb_vorbis), under that name |
| `extrans.dll` (rotating, ripple, mosaic ... transitions) | to add, or fall back to cross-fades |
| `wump3.dll` (MP3) | to add (dr_mp3), or convert the files |
| `krmovie.dll` (movies) | **built in** for MPEG-1 `.mpg` (pl_mpeg): `src/Movie3dvn.cpp` |
| Windows-only plugins (DirectX, custom DLLs) | not supported: per game |
| encrypted `.xp3` (many commercial games, G-Senjou) | unpack your own copy once (e.g. KrkrExtract), then `prepare_game.py` |

## Status (PC, Linux)

**G-Senjou no Maou (Steam, English) runs unmodified**: logos, the title screen, a new game with
its text, art, interface and music. Built with `build_linux.sh`; the game folder laid out
from your own unpacked archives with `prepare_game.py`:

```
platform/kirikiri/build_linux.sh                                  # -> build-kirikiri/dist/
python3 platform/kirikiri/prepare_game.py UNPACKED/ gsenjou/ --link
build-kirikiri/dist/krkrsdl2 gsenjou/
```

What 3DVN adds to Kirikiri SDL2 (`patches/`, `src/Builtin3dvn.cpp`):

- built-in Ogg Vorbis (`wuvorbis.dll`), stand-ins for Windows-only plugins (`windowEx`,
  `layeredwindow`, `MenuFocus`, ...); a plugin that is neither is logged and skipped
- a TJS prelude run before the game: `MenuItem` / `Window.menu` (menu bar, never shown),
  windowEx's Window members, `KAGParser` (loaded from `libkagparser.so`), a default font
  (`font.ttf` next to the engine)
- KiriKiri 2 members Kirikiri Z calls obsolete (`USE_OBSOLETE_FUNCTIONS`)
- fixes: a game folder given on the command line was ignored; `KRKR_LOG=1` prints the log

Since then: the game's text is drawn in a real font (Liberation Serif, `-realfontscale=1.17`
for G-Senjou's sizes) instead of its pre-rendered bitmap fonts; fullscreen at an exact multiple
of the game's size (2x at 1440p) scales with sharp pixels.

Still to do for G-Senjou: text at screen resolution (below), `layerExImage` effects and
`extrans` transitions (stand-ins now), a full play-through.

## Movies (`src/Movie3dvn.cpp`)

KiriKiri's `VideoOverlay` (krmovie.dll on Windows; Kirikiri SDL2's own does nothing elsewhere)
is replaced by one built on [pl_mpeg](../../third_party/pl_mpeg/) (MIT): MPEG-1 video + MP2
sound in `.mpg` files, which is what KiriKiri 2 games of that era ship. Same code on Linux,
Windows and Android, no FFmpeg. Other codecs (WMV, MPEG-4) are not supported: such a game
would need its movies converted (`ffmpeg -i in.wmv -c:v mpeg1video -q:v 2 -c:a mp2 out.mpg`).

- **layer mode** (KAG `[video mode=layer]` + `[videolayer]`): every frame is drawn into the
  game's layer, as krmovie does; **overlay / mixer modes**: into a layer of our own on top
  (clicks pass through to the game).
- Sound: a `WaveSoundBuffer` with a decoder for the movie's MP2 stream (the engine's sound
  device and volume; KAG's `[video volume=]` applies).
- Events as on Windows: `onStatusChanged` (`play`, `stop` at the end), `onPeriod` (prepare,
  loop, segment loop, period frame), `onFrameUpdate`; so `[preparevideo]`, `[wp]`, `[wv]`,
  `[stopvideo]` and click-to-skip work. Video runs on the main thread against a clock (a
  dropped frame is decoded but not drawn when the device is slow).
- Not done: play rate, the mixer's picture/colour controls, seeking the sound to other than
  the start (`frame=` on a playing movie keeps the sound going).

G-Senjou plays `video/op_movie.mpg` (1280x720, 30 fps, MP2 44.1 kHz, 97 s) at the end of the
prologue (scenario `g06.ks`, macro `play_movie` in `macro.ks`); the movie is a plain file in
the game's `video/` folder (not in an archive): put that folder into the unpacked folder
before `prepare_game.py`, or next to the engine. To test without playing that far:
`-3dvn-test-eval=kag.process('title.ks','*extra_movie')` (the game's unused movie-test label;
`-3dvn-test-evaldelay=MS` after start, default 10000, when the title screen is up).

## Text at screen resolution (design, not started)

Real fonts are drawn at the game's size (1280x720) and the whole picture is scaled, so text
is at best sharp-but-blocky (exact multiples) or soft. To draw it at the screen's resolution:

1. **Record text**: `tTJSNI_BaseLayer::DrawText` (external/krkrz/visual/LayerIntf.cpp) gets
   every string with position, font (face, height, bold, italic), colour, opacity and shadow /
   edge settings. Keep a list of runs per layer.
2. **Text-free copy**: before a layer's first run since its last clear, snapshot `MainImage`
   into a text-free bitmap. Every other image operation on that layer (fillRect, colorRect,
   copyRect, operateRect, loadImages, setImageSize, ... ~30 methods) must apply to both, or
   drop the copy and its runs (then the layer falls back to its scaled text).
3. **Compose twice**: when any visible layer has runs, compose a text-free frame
   (`tTJSNI_BaseLayer::Complete`, with a flag that makes layers use their text-free copy).
4. **Draw text over it** at the output multiple (FreeType at height x k), at each run's
   absolute position (parents' offsets, imageLeft/Top), with the layer chain's visibility and
   opacity; skip layers covered by later visible layers; during transitions fall back.
5. Present: the scaled text-free frame, then the sharp text (SDLApplication.cpp, after the
   texture copy where TVP3dvnSharpScaling is called).

Start with KAG's message layers (the reading view), then the history layer.

## Plan

1. **PC prototype**: build krkrsdl2 on Linux, run the test games unmodified, list what fails.
2. **Built-in plugins**: Vorbis first (most games), then extrans and MP3, mapped from the
   plugin names games link.
3. **3DVN integration (PC)**: the game list shows KiriKiri games (a folder or archive with a
   KiriKiri `.exe` or `data.xp3`) and starts them in the KiriKiri engine; guides and the
   endings checklist from 3DVN.
4. **Android**: the KiriKiri engine as a second native library in the 3DVN app (one SDL),
   an activity of its own; games from the same folders (USB drives included); remote and
   controller mapped to KiriKiri's keys and mouse.
5. **Save sync**: KiriKiri keeps its saves as files (`savedata/`): sync that folder per game
   through the existing sync server.
6. **Endings / progress per game**: read the "seen" flags from KiriKiri's system save, with a
   small per-game table (like `endings.txt`).
