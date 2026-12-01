# NScripter / ONScripter games in 3DVN (branch `onscripter-engine`, work in progress)

Goal, as for KiriKiri ([../kirikiri/README.md](../kirikiri/README.md)): play NScripter games
**unconverted** in a real ONScripter engine inside the 3DVN apps on **PC** and **Android**, with
3DVN's extras around them (the shared game list, guides, the endings checklist, save sync, the
TV remote / controller). Test game: Tsukihime with mirror moon's English patch (v1.2), as
installed for Windows / Linux (`nscript.dat`, `arc.sar`, `arc.nsa`, `arc1.nsa`, `CD/trackNN.ogg`,
`default.ttf`, its own `onscripter-en` binary). The consoles keep playing the conversion
(`tools/import_tsukihime.py`).

## Which ONScripter (survey, December 2026)

All are GPL (ONScripter by Ogapee is "GPL version 2 or later"; every fork keeps that).

| fork | SDL | Android | English text | state |
|---|---|---|---|---|
| [ONScripter](https://github.com/ogapee/onscripter) (Ogapee, the original; osdn.jp releases) | SDL 1.2 | an old SDL 1.2 port (pelya's), not maintained | `` ` `` 1-byte mode: fixed half-width cells, breaks lines inside words | last commit 2023-08; save format 2.8 |
| [ONScripter-EN](https://github.com/Galladite27/ONScripter-EN) (insani, Haeleth, Uncle Mion; now Galladite) | **SDL 1.2** (bundled 1.2.15) | none ("maybe", via a separate repo nobody did) | the best: word wrap, proportional fonts in UTF-8 mode, English menus | maintained (2026-01); Tsukihime's bundled `onscripter-en` is its 20240721 'Senbei' build; save format 2.6 |
| [onscripter-insani](https://github.com/insani-org/onscripter-insani) | SDL 1.2 | none | as Ogapee's | close to Ogapee's, macOS / Windows builds; 2023 |
| [ponscripter](https://github.com/sekaiproject/ponscripter-fork) (Sekai Project fork) | SDL2 | none | proportional, but **UTF-8 scripts only** (`0.utf`): Shift-JIS NScripter games need their script converted | 2021 |
| [ONScripter-Jh](https://github.com/jh10001/ONScripter-Jh) | SDL2 | yes | as Ogapee's (GBK / Shift-JIS) | 2022, continued as Yuri |
| [**ONScripter-Yuri**](https://github.com/YuriSizuku/OnscripterYuri) (YuriSizuku, from Jh) | **SDL2** | **yes** (Google Play; Android 5.1+, 16 KB pages; Android Studio project, CMake) | `` ` `` 1-byte mode as Ogapee's (half-width cells), UTF-8 scripts | **maintained** (v0.7.7beta 2026-06, commits 2026-11), CI for Linux / Windows / macOS / Android / web / libretro / PS Vita |

**Recommendation: ONScripter-Yuri**, with 3DVN's patches. It is the only maintained fork on
**SDL2** (what 3DVN runs on: on Android the engine can use the app's own `libSDL2.so`, as
`libkrkr.so` does) with an **Android** build (a CMake project whose libraries are SDL2,
SDL2_image / _ttf / _mixer, Lua, libjpeg, bzip2), a game-controller mapping, long-press for the
menu, a GLES sharpness filter and a `--save-dir` option. It reads Ogapee's and ONScripter-EN's
saves (Tsukihime's own 2.6 saves load, below) and writes Ogapee's 2.8 format, which
`tools/nscripter.py` / `tsukihime_saves.py` already read. What it lacked for English games was
ONScripter-EN's text handling; the parts Tsukihime needs are patched in (below). ONScripter-EN
renders English best but is SDL 1.2 only (no Android, no shared SDL); porting it to SDL2 would
be a much bigger job than the patches.

### Licence: how 3DVN ships it

3DVN itself has no licence (upstream has none); ONScripter-Yuri is GPL-2.0-or-later. 3DVN
must not link it into its own program; it ships it as a **separate GPL program / library**:

- **PC**: `onsyuri` is a separate executable next to `3dvn-pc` (or in `onscripter/`); 3DVN only
  starts it with command-line options and reads the files it writes (saves): an "aggregate"
  in the GPL's terms, which leaves 3DVN's licence alone.
- **Android**: `libonsyuri.so` in the same APK, but loaded only by an activity of its own in a
  **separate process** (as `libkrkr.so` is in `:kirikiri`), started from 3DVN's process by an
  Intent: again no linking with 3DVN's code. The Java glue that loads it (an `SDLActivity`
  subclass, the callbacks ONScripter-Yuri calls) should be released under the GPL too
  (decision for the owner of this fork).
- **Both**: ship `COPYING` (in `build-onscripter/dist/`) and the **corresponding source**: the
  pinned ONScripter-Yuri commit (`build_linux.sh`), the versions of the libraries its scripts
  fetch (SDL2 2.26.3, SDL2_image 2.6.3, SDL2_ttf 2.20.2, SDL2_mixer 2.6.3, Lua 5.4.4, libjpeg 9,
  bzip2 1.0.8), and `patches/*.patch`, e.g. as a source archive next to each release, or a
  written offer. The statically linked libraries are zlib / MIT / BSD / IJG / FreeType (dual
  FTL or GPLv2): GPL-compatible.

## Status (PC, Linux)

**Tsukihime (English) runs unmodified in ONScripter-Yuri** (checked headless, screenshots):
mirror moon's notices, the terms choice (mouse-over highlight, choice taken), the first-start
prologue text, the logo and the title screen, its "START GAME" sub-menu, Resume → the load
menu with the user's saves (copies), a save made by `onscripter-en` (format 2.6) loaded with its
background, sprite and text, the right-click menu, saving to a new slot (format 2.8, read back
by `tools/nscripter.py`), skip (Ctrl) through the prologue, the lookback (wheel up; the
previous page, wrapped the same way), sprite changes while reading.

```
platform/onscripter/build_linux.sh                 # -> build-onscripter/dist/onsyuri (static, glibc 2.36+)
build-onscripter/dist/onsyuri --root GAME --save-dir SAVES --enc:sjis --english [--render-scale 2 --width 1280 --height 960]
GAME=... SAVES=/tmp/x platform/onscripter/test/go.sh "wait:6 shot:title click:640,480 ..." "--enc:sjis --english"
```

Run it in the game's folder (or pass `--font GAME/default.ttf`): ONScripter-Yuri opens
`default.ttf` from the current folder, not from `--root`. Tsukihime's `default.ttf` is an 11 KB
special font (Sazanami Gothic's ASCII, with `|` drawn as an ellipsis, which the patch uses for
"..."): always use the game's own.

3DVN's patches (`patches/`):

- `onsyuri-english.patch`:
  - English (1-byte, `` ` ``) text **wraps at spaces** (ONScripter-EN does; Ogapee's / Yuri's
    broke "o / f" in the middle of words); a space that would start a line is left out.
  - no ruby in 1-byte text (`(tm)` lost its brackets: `(` starts ruby in Ogapee's code); a ruby
    replayed from the page buffer must start with a 2-byte character.
  - `--english`: the system menus in English as ONScripter-EN's (`Memory  1   10/11 14:07`,
    "Load from slot Memory 1?", Yes / No) and numbers as 1-byte digits. Without it a Shift-JIS
    game gets Japanese menus with full-width digits, which Tsukihime's font cannot draw (the
    load menu showed only "Memory" and boxes).
- `onsyuri-renderscale.patch`: `--render-scale N`, `--sharp-pixels` (below).

Not yet checked: sound (headless runs use SDL's dummy driver; `CD/trackNN.ogg` is found
through the engine's case-insensitive lookup), effects one by one, auto mode, the
whole game, its gallery / Eclipse extras.

## In 3DVN's game list (PC)

A folder in `games/` (or the `VN_GAMES_DIRS` folders) with an NScripter script (`nscript.dat`,
`0.txt`, `00.txt`, `nscr_sec.dat`, `onscript.nt*`, `0.utf`) is listed as "<title> (ONScripter)";
a converted copy of the same game is a separate entry. Picking it opens 3DVN's menu for it
(`source/onscripter.c`, `start_onscripter_menu` in `source/main.c`, next to the KiriKiri code):

- **Play (ONScripter)**: starts the engine (`$VN_ONSCRIPTER`, else `onsyuri` next to 3DVN or in
  its `onscripter/` folder) as a separate program, in the game's folder, with `--root` the game,
  `--save-dir saves/onscripter/<name>/` in 3DVN's folder, `--enc:sjis` (NScripter's encoding;
  Yuri's default is GBK) and `--english` when most text lines of the script start with `` ` ``,
  plus the `args` line; 3DVN's window is hidden until it exits. The game folder is only read.
- **Endings**: the checklist, ticked from `gloval.sav` (NScripter's global variables 200 and up).
  A name is the variable: `g_v216` (as the 3DVN conversion names it), `v216` or `%216`. The list
  is `games/<name>.endings.txt`, else the conversion's (`converted <name>`: its
  `games/<converted>.endings.txt`, or the `endings.txt` in its folder or `.3vp`): Tsukihime's
  conversion lists its nine endings as `g_v216` ... `g_v225`, the same variables.
- **Guide**: `games/<name>.txt`, the one named by `guide`, else the conversion's (`tsukihime.txt`).
- **Import saves** (shown while there is something newer to import): copies `saveN.dat`,
  `gloval.sav`, `envdata`, `kidoku.dat`, `NScrflog.dat` from the game folder (where NScripter and
  Tsukihime's bundled ONScripter-EN keep them) or the folder named by `saves`, when missing or
  older here; a replaced file is kept as `.bak`; dates are kept (the engine's save list shows
  file dates). The source is only read.

```
games/<name>.onscripter.txt    title Tsukihime
                               converted tsukihime       (3DVN conversion: guide, endings; save bridge later)
                               guide tsukihime           (games/tsukihime.txt; default: the converted name)
                               args --render-scale 2 --width 1280 --height 960
                               saves /path/to/old/saves  (Import saves from there instead of the game folder)
```

Checked headless (`test/go3dvn.sh`, 3DVN's PC build image): the list shows "Tsukihime" and
"Tsukihime (ONScripter)"; the menu shows Play, Endings (4 / 9 ticked from the imported
`gloval.sav`), Guide, Import saves; Play opens the engine on the title screen (the imported
saves skip the first-start notices); quitting it returns to the menu, Import saves gone.

Not yet: Sync Saves (below), Windows (process start), Continue / Load from 3DVN's menu.

## Text at screen resolution and sharp scaling

ONScripter draws the game into a 640x480 surface (Tsukihime's size) and SDL scales that texture
to the window (Yuri: linear, or its GLES "sharpness" shader with `--sharpness`), so text is soft
when enlarged. Unlike KiriKiri (where 3DVN records and re-draws text runs on an overlay),
ONScripter already has what is needed: its **screen ratio** (`screen_ratio1 / screen_ratio2`),
used by Ogapee's PDA builds to draw *smaller*. `--render-scale N` sets it to N / 1: the whole
game is drawn at N times its size, pictures enlarged when loaded (the engine's `resizeSurface`),
**text drawn by FreeType at N times the size** (sharp), menus, dialogs, effects and the mouse
follow (49 places in the command code already scale by it). Checked at 2x (1280x960): title,
load menu, yes / no dialog, text, sprites, right-click menu, all in place, text visibly sharper
than the scaled 1x picture.

Costs: every picture and effect is N² the pixels (CPU blending; 4x of 640x480 = 2560x1920 is
~5 M pixels, ~20 MB a full-screen picture); fine on PC, to be measured on the Shield (pick N as
the largest whole multiple that fits the screen, at most 3). `--sharp-pixels` (with
`--render-scale`) enlarges pictures with sharp pixels (each an N x N block, as KiriKiri's sharp
scaling) instead of the engine's smoothing; text stays drawn at full resolution. To do: the
window's own final scaling (when the window is not exactly N times the game) nearest at whole
multiples.

## Design: save sync

What an NScripter game keeps in its save folder:

| file | what | sync |
|---|---|---|
| `saveN.dat` | slot N: `ONS` + version (2.6 ONScripter-EN, 2.8 Ogapee / Yuri), the screen, variables 0-199, call stack (byte offsets into the script), the text pages, the script **line** it restarts at | whole files, the newer wins |
| `gloval.sav` | global variables 200-4095 (int + string each): endings, unlocks | merged: per variable the larger number (flags only grow), a string from the side whose number won |
| `kidoku.dat` | read marks (`kidokuskip`) | merged: OR |
| `NScrflog.dat` | files shown (CG / music unlocks) | merged: union |
| `envdata` | the engine's settings (window, volume) | per device, not synced |

**(a) Through the sync server**, as KiriKiri's (a): `saves/onscripter/<name>/` against
`/3dvn/onscripter/<name>/`, with the same review screen. A slot's time is the file's date (the
save itself holds none; ONScripter's own save list shows the file date), so the date must be
kept when a file is copied (Import does) and sent with it (a small `times.txt` on the server,
as FTP has no reliable way to set a date). The merge rules above make a round trip lose nothing.

**(b) Continue on the other side (ONScripter Tsukihime <-> 3DVN's converted Tsukihime).**
- ONScripter -> 3DVN: `tools/tsukihime_saves.py` already turns every `saveN.dat` into a 3DVN
  save at the same click (part, instruction, variables, calls in progress, picture, sprites,
  tint, music, page, backlog), and `gloval.sav` into `tsukihime.3vglobal`. It runs the
  converter's translator in Python to map a script line to an instruction, so for the in-app
  sync (C, PC only, as the KiriKiri bridge): `import_tsukihime.py` writes that map into the
  conversion (`onscripter.map`: NScripter line -> part and instruction; return offsets ->
  instructions; image spec -> 3DVN picture name), and C code reads `saveN.dat` (the fields
  `nscripter.read_save` reads) and writes the `.3vsav` with `savefile.c`, as `make_3vsav` does.
- 3DVN -> ONScripter (not done anywhere yet): the resume's part / instruction is mapped back
  (the same map, inverse: the NScripter line of the instruction's text line; an ONScripter save
  restarts at the start of a line, and Tsukihime's lines are single sentences, so nothing is
  replayed); call stack -> return byte offsets; variables 0-199 as they are (the conversion
  keeps NScripter's numbers: `v50` is `%50`); bg / sprites / music back to their specs. The
  save is written by taking the newest `saveN.dat` of the game as a template (all the window,
  font and sprite fields as the game sets them) and replacing those fields, into a free slot
  (or the slot 3DVN's resume came from), dated with the resume's time.
- Endings and the other globals need no mapping: 3DVN's `g_vN` **is** `gloval.sav`'s variable N
  (merge: the larger). Read text: `kidoku.dat` positions <-> `.3vread` lines through the map.

What is Tsukihime-specific: the map (it comes from Tsukihime's converter, as G-Senjou's bridge
from its own), the endings' variables. General for NScripter games: (a) sync, Import, endings by
variable, `--english`, word wrap, `--render-scale`.

## Design: Android

As `libkrkr.so` (platform/android): the engine as a second native library in the 3DVN app, on
the app's SDL2 / SDL2_ttf, in an activity of its own in its own process.

- **Build**: `build_linux.sh --sources` (pinned, patched sources; its `thirdparty/port` holds the
  library sources once fetched), then the app's `app/jni/CMakeLists.txt` adds, when present:
  SDL2_image, SDL2_mixer (stb_vorbis, minimp3; no Opus / FLAC / MOD), Lua, libjpeg, bzip2 and
  `onsyuri` as `libonsyuri.so`, with `ANDROID USE_GLES USE_LUA ENABLE_1BYTE_CHAR
  SDL_JAVA_PACKAGE_PATH=io_github_davidgith1_threedvn` (Yuri's `src/onsyuri_android/app/cpp/
  CMakeLists.txt` lists the files and flags; its SDL2 2.26.3 is replaced by the app's SDL2).
  About 3-4 MB per ABI.
- **ONScripterActivity** (`:onscripter` process): an `SDLActivity` loading `SDL2`, `SDL2_ttf`,
  `lua`, `jpeg`, `bz2`, `onsyuri`; `getArguments()` = `--root <game> --save-dir
  <3dvn/saves/onscripter/<name>> --enc:sjis [--english] --render-scale N <args>`; the callbacks
  Yuri's native code calls on its Java class (`playVideo`, `getFD`, `mkdir`: SAF helpers, not
  needed for the app's own folders: plain files). Started from the game list through JNI
  (`ThreeDvnActivity.startONScripter`, `onscripterRunning`, as `startKiriKiri`); games from the
  app's `onscripter/` or `3dvn/games/` folders (USB drives: each drive's app folder).
  NScripter games are a few archives, no listing problem as KiriKiri's 23,000 loose files.
- **Controls** (Yuri already maps an SDL game controller and turns a long press into the menu):
  D-pad -> arrow keys (ONScripter moves through choices and menus with them), centre / A ->
  Enter, Back / B / Menu -> right click (the right-click menu; Esc in a yes / no dialog = No),
  Back held -> the quit question, right shoulder held -> Ctrl (skip), Y -> `a` (auto mode),
  X / rewind -> wheel up (lookback). Phones: Tsukihime is 4:3, so the side bars are wide: the
  KiriKiri touch bar (`KiriKiriTouchBar`) with these keys (Skip, Auto, Log, Menu, Quit; quick
  save / load have no keys in NScripter: the menu's Save / Load).
- **Resolution**: `--render-scale` = the largest whole multiple of 480 that fits the screen's
  height (1080p: 2, 4K: 4, capped at 3 until measured), then the window scaled to fit.
- First steps: the emulator (own AVD), then measure on a Shield (render-scale 2 vs 3).
