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

## Android (branch `kirikiri-android`)

**On the emulator (Android 16, x86_64 phone image) G-Senjou runs from the 3DVN app**: logos,
title, a new game with its text and music, the right-click menu (Config), the backlog, the
quit question, and back to 3DVN's game list when the game ends. Not yet tried on a real
device, nor started from 3DVN's game list (that is the integration step: for now `adb`).

Build: the 3DVN app's Gradle build (platform/android/README.md) adds the engine when the
patched sources are present:

```
platform/kirikiri/build_linux.sh --sources     # fetch + patch into build-kirikiri/ (git, python3)
cd platform/android && ./get-deps.sh && ./gradlew assembleDebug
```

The APK then holds `libkrkr.so` (Kirikiri SDL2 on the app's SDL) and `libkagparser.so` for
arm64, armv7 and x86_64 (about 12 MB more per ABI, installed).

Game files: the prepared game folder (`prepare_game.py`) in the app's own `kirikiri/` folder,
on internal storage or **on a USB drive / SD card** (each drive has its own app folder, no
permission needed; Android 11+ lets only the app itself write there):

    Android/data/io.github.davidgith1.threedvn/files/kirikiri/<game>/    (startup.tjs, system/, ...)

Start (what 3DVN's game list will do):

    adb shell am start -n io.github.davidgith1.threedvn/.KiriKiriActivity \
        --es game /storage/<drive>/Android/data/io.github.davidgith1.threedvn/files/kirikiri/<game>

`KiriKiriActivity` runs in a process of its own (`:kirikiri`); only folders inside the app's
`kirikiri/` folders are accepted (a game is a program). The game's saves are written in its
folder (`savedata/`), so on the drive with the game. Voices are optional for a first try
(G-Senjou is 1.0 GB without `voice/`, 1.6 GB with).

How it is wired (platform/android/app/src/main/java/.../KiriKiriActivity.java,
KiriKiriInput.java, app/jni/, patches/krkrsdl2-android.patch):

- the engine lower-cases storage paths and finds each part again by listing folders, which
  an app may not do in `/data/app/~~Xy...` or `/storage/1A2B-3C4D`: the game folder and font
  are reached through lower-case links in `files/krkr/`; KAGParser is found through
  `-krkrsdl2_pluginsearchpath` (the native library folder)
- default font: the system's Noto Serif
- always landscape; the picture is drawn again on return from the background
- one SDL window on Android: KAG's dialog windows (yes / no, quit) share it, drawn centred
  over the darkened game, as modal windows
- `roundevenf` for 32-bit ARM (missing from Android's libm)

Controls:

| Touch | | Remote / controller | |
|---|---|---|---|
| tap | left click | centre, Enter, A | Enter (next line, choose) |
| hold, or two-finger tap | right click (G-Senjou: Config) | Back, Menu, B, START | Esc (right click, back out, No) |
| drag | left drag (sliders) | Back / SELECT held 1.5 s | the game's quit question |
| | | D-pad | arrow keys (moves between buttons) |
| | | X, left shoulder, rewind | wheel up (backlog) |
| | | Y, play / pause | A (auto mode) |
| | | right shoulder / trigger, fast-forward | Ctrl held (skip) |
| | | left trigger, SELECT | F (skip to the next choice) |

Keys are held for at least 150 ms (KAG reads the key state when it handles a key; a remote's
short press was missed). On Android 13+ a Back *gesture* comes as a callback, so it gives Esc
but cannot be held; held Back works with remotes' and controllers' Back keys.

Limits / to do on Android: dialogs show white where the Windows game window was transparent
(layered window corners); a D-pad press on the title only focuses a button first (KAG); the
video (`krmovie`), effects and hi-res text as on the PC (other branches); launching from the
game list and save sync (integration); the device itself (Shield: arm64, Android 11, games on
its USB drive).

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
   controller mapped to KiriKiri's keys and mouse.  *Runs on the emulator (see Android above).*
5. **Save sync**: KiriKiri keeps its saves as files (`savedata/`): sync that folder per game
   through the existing sync server.
6. **Endings / progress per game**: read the "seen" flags from KiriKiri's system save, with a
   small per-game table (like `endings.txt`).
