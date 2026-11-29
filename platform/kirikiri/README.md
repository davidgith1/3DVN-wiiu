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

Still to do for G-Senjou: `layerExImage` effects and `extrans` transitions (stand-ins now),
the opening movie (`krmovie`), playing through to check the rest.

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
