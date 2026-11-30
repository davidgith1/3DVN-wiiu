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
| `krmovie.dll` (movies) | later |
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
`extrans` transitions (stand-ins now), the opening movie (`krmovie`), a full play-through.

## Text at screen resolution (work in progress)

Implemented in `src/HiresText3dvn.cpp` (hooks in `patches/`), on by default, `-hirestext=no` turns
it off, `KRKR_HIRES_DEBUG=1` logs per layer why its text is or isn't shown. As built:

- every `drawText` is recorded as a run (text, font, colours, shadow, before/after pixels of what
  it touched); runs are **verified at present time** newest first (pixels must still be "after",
  then "before" is put back in a scratch copy), so no other drawing op needs intercepting: drawn
  over = forgotten = shown scaled as before. The unwound copy is the layer without its text.
- `operateRect` from a layer with runs carries them to the destination (KAG's line layer ->
  message layer) when the text-free source blends as a no-op (checked with krkr's own Blt);
  `operateRect` onto a layer's own text (G-Senjou tints every character with the speaker colour,
  `omPsMultiplicative`) is applied to the runs' pixels and replayed on the high-res text.
- present: text-free layers swapped in, the text region composed again (G), mask = where the
  normal frame differs from G, runs drawn with krkr's DrawText at k x into a premultiplied overlay
  over G; whole-window redraw while active; off during transitions / cached layers.
- Text is replayed the way the layer drew it: `drawText`'s method follows the layer's draw face
  (add-alpha layers are premultiplied, as G-Senjou's are), and such runs go into the overlay as
  premultiplied pixels.
- Menus, dialogs, history over the text: where visible layers drawn after a text layer overlap
  its text, the screen is composed once more with each text layer's text box filled with a
  marker colour (W); where the marker doesn't come out unchanged the text is covered (also by
  a translucent or fading screen, which the F/G mask alone lets through) and the game's pixels
  are shown there. Strings of several characters (G-Senjou's history draws whole lines) are
  drawn a character at a time at the game's advances, so they don't drift from the game's text.
  Checked at 2x: config / save / load screens and their fades, history open / close, hiding
  the message window, the Yes/No dialog (a separate window, shown at 1x).
- Status: G-Senjou at 2x (2560x1440), first scene: checked in screenshots: sharp white text with
  its shadow over the panning background, identical in colour to the scaled text. Not yet tested
  at non-integer scales, with speaker names / coloured text, menus or history over the text, or
  for speed. `copyRect` from text layers isn't followed (logged).
- Debugging: `KRKR_HIRES_DUMP=DIR` checks each frame that the text-free picture differs from the
  game's only where text was drawn (logs "hires BAD" and writes PPMs otherwise);
  `KRKR_HIRES_NOOV=1` shows the text-free picture without the text. krkr bitmaps are bottom-up:
  read them row by row with `GetScanLine`, never with a pitch from one row.

### Original design notes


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
