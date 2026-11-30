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
| `extrans.dll` (mosaic, wave, turn, ripple, rotatezoom / rotatevanish / rotateswap transitions) | **built in** (`src/Effects3dvn.cpp`, ported from KiriKiri 2's plugin) |
| `layerExImage.dll` (Layer.light, colorize, modulate, noise, gaussianBlur ...) | **built in** (`src/Effects3dvn.cpp`) |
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

Still to do for G-Senjou: text at screen resolution (below), a full play-through. (`extrans`
and `layerExImage` are built in: G-Senjou's scenario uses the mosaic transition 54 times,
`bg_mosaic` / `ev_mosaic` / `displeasure`; its other extrans macros and the layerExImage calls
are defined but not reached by the scenario. The opening movie plays: see Movies.)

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

## In 3DVN's game list (PC)

3DVN's PC build lists KiriKiri games next to its own, marked "(KiriKiri)": a folder in
`games/` (or the `VN_GAMES_DIRS` folders) with `data.xp3`, a `startup.tjs` (laid out by
`prepare_game.py`), or a Windows `.exe` with its XP3 data appended. A converted copy of the
same game shows as a separate entry. Picking one opens 3DVN's menu for it:

- **Play (KiriKiri)**: starts `krkrsdl2` as a separate program and hides 3DVN's window until
  it exits. The engine is `$VN_KIRIKIRI`, else `krkrsdl2` next to the 3DVN program, else in
  its `kirikiri/` folder (with `libkagparser.so` and `font.ttf` beside it). It is handed the
  game folder (prepared folder), `data.xp3` or the `.exe`, and `-datapath=`: the game's own
  `savedata/` folder when it has one (a Windows install: the same saves as there), else
  `saves/kirikiri/<name>/` in 3DVN's folder. Without `-datapath` Kirikiri SDL2 keeps every
  game's saves together in `~/.local/share/krkrsdl2/`: to keep saves made that way, copy
  them (for G-Senjou `gsst*`) to `saves/kirikiri/<name>/`.
- **Endings**: the checklist, ticked from the game's system save (below).
- **Guide**: `games/<name>.txt`, or the one named in `<name>.kirikiri.txt`.

Optional files next to the game folder (examples for G-Senjou in `games/` here):

```
games/<name>.kirikiri.txt     title G-Senjou no Maou
                              args -realfontscale=1.17       (engine options)
                              guide g-senjou-no-maou         (games/g-senjou-no-maou.txt)
games/<name>.endings.txt      Kanon - good end = kanon_clear gked.trail_p154
```

An ending's names are numbers in the system save's `sflags` (KAG's `sf`): `kanon_clear` is
`sf.kanon_clear`; `gked.trail_p154` is how often label `*p154` of `gked.ks` was passed (KAG's
read marks; G-Senjou keeps them per scenario file). Any non-zero one ticks the ending.

Not yet: Android (the plan below), Windows (starting a process differs), save sync (design
below), Continue / Load from 3DVN's menu (the game's own title screen does that).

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
- Speaker colours (G-Senjou): every character is multiplied with a 28x30 block of the speaker's
  colour, which also reaches the next character; items are numbered in the order they happened,
  and runs merged into the message layer replay each drawText / tint once, in that order. Checked
  at 2x and 1.5x against `-hirestext=no` (same colours, shadow, borders option on). G-Senjou
  (English) shows no speaker names in the text window (only the face); the names in Config ->
  Text Color are stretchCopy'd from a temporary layer (not followed: shown scaled).
- Status: G-Senjou at 2x (2560x1440) and 1.5x: checked in screenshots against `-hirestext=no`:
  narration and speaker-coloured text, menus, dialogs and history over the text. Not yet tested
  on real GPUs / Android. `copyRect` and `stretchCopy` from text layers aren't followed (logged;
  shown scaled).
- Debugging: `KRKR_HIRES_DUMP=DIR` checks each frame that the text-free picture differs from the
  game's only where text was drawn (logs "hires BAD" and writes PPMs otherwise);
  `KRKR_HIRES_NOOV=1` shows the text-free picture without the text. krkr bitmaps are bottom-up:
  read them row by row with `GetScanLine`, never with a pitch from one row.
- Speed: a present compares the runs (each change gives a run a new serial), layers, places and the
  game's picture in U with last time's: nothing changed -> only G is uploaded again; only runs
  added/changed/removed or the picture changed in part -> G, the mask and the overlay are redone
  only there (D); the window is drawn once per frame (Linux/Android draw every frame whole) and
  the overlay only where it has text. `KRKR_HIRES_PROF=1` logs per-phase ms every 2 s (also with
  `-hirestext=no`); `KRKR_HIRES_DUMP` also checks each partial present against a whole one.
  Untracked: a change of the layers under the text wholly hidden under opaque text pixels.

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
   endings checklist from 3DVN. *Done on Linux (above); Windows still to do.*
4. **Android**: the KiriKiri engine as a second native library in the 3DVN app (one SDL),
   an activity of its own; games from the same folders (USB drives included); remote and
   controller mapped to KiriKiri's keys and mouse.
5. **Save sync**: KiriKiri keeps its saves as files (`savedata/`): sync that folder per game
   through the existing sync server.
6. **Endings / progress per game**: read the "seen" flags from KiriKiri's system save, with a
   small per-game table (like `endings.txt`).  *Done (above).*

## KiriKiri save files

What KAG games keep in the save folder (`<dataName>` is the game's, G-Senjou: `gsst`):

| file | what |
|---|---|
| `<dataName>sc.ksd` | system settings (`kag.scflags`): text speed, volumes, fullscreen, the bookmark list (`bookMarkNames`, `bookMarkDates`, ...) |
| `<dataName>su.ksd` | system flags (`kag.sflags`, `sf` in scripts): flags that outlive a play-through (`kanon_clear`), read marks, CG / music unlocks |
| `<dataName><n>.bmp` / `.kdt` | save slot `n`: a thumbnail BMP (when the game saves thumbnails, as G-Senjou does) followed by the data, or the data alone |
| `<dataName>999.ksd` ... | special slots (quick save, the "continue" save; per game) |
| `<exe name>.cfu` | the engine's per-user options (rare) |

Each data file is `Dictionary.saveStruct` output: TJS2 source text of a structure, read
back with `Scripts.evalStorage`. Its encoding is given by a 5-byte header:

```
FE FE mode FF FE      (FF FE: UTF-16LE byte order mark)
mode 0: UTF-16LE text, each unit >= 0x20 XOR-ed: c ^= ((c & 0xFE) << 8) ^ 1
mode 1: UTF-16LE text, odd and even bits swapped: c = ((c & 0xAAAA) >> 1) | ((c & 0x5555) << 1)
        (also the scenario files of G-Senjou's Steam release)
mode 2: int64 compressed size, int64 original size (little-endian), then zlib data of
        UTF-16LE text (G-Senjou writes this)
```

Without the header (a plain `FF FE` text file) KiriKiri reads it too. The text, e.g. from
`gsstsu.ksd`:

```
(const) %[
 "kanon_clear" => 1,
 "vol椿姫" => 0x1.CCCCCCCCCCCCDp-1 /* 0.900000000000000 */,
 "g01" => (const) %[ "trail_p1" => 4, "trail_p6" => 4, ... ],
 ...
]
```

Dictionaries `%[ "key" => value, ... ]`, arrays `[ ... ]`, strings, integers, reals as
C99 hex floats with the decimal in a comment, `void`, octets `<% .. %>`. KAG's read marks
are `sflags["trail_<storage>_<label>"]`; G-Senjou's `override.tjs` keeps them per scenario
instead: `sflags[<storage without .ks>]["trail_<label>"]`, counting each pass.

A save slot holds `"core"` (layers, sounds, message layers, `mainConductor` with
`storageName` "g01.ks", `curLabel` "*p20", `curLine`, `callStack`, `lineBuffer`), `"user"`
(the game flags, `f`: `flag_tubaki`, `flag_kanon`, `badflag_kanon`, ... and
`storeTime`), `"history"` (the backlog) and `"id"` (the game's `saveDataID`, a GUID).
KAG saves only at "saveable" labels (`*p20|`): loading restarts the scenario at that label
with the saved layers, sounds and flags.

`source/kirikiri.c` reads all of these (`kirikiri_read_save`, `kirikiri_save_number`).

## Save sync (design, not started)

### (a) KiriKiri saves through the sync server

3DVN's sync (`Sync Saves`, and the automatic sync after saving) talks to the FTP server in
`sync-server/`: `/3dvn/saves/<game>_<n>.3vsav` (whole files, newest by the time stored
inside each save wins, after the player reviews the differences) and merged files in
`/3dvn/settings` (globals, read marks: union / maximum).

For a KiriKiri game, sync its save folder file by file to `/3dvn/kirikiri/<name>/`:

- **Slots** (`<dataName><n>.bmp|.kdt|.ksd`): whole files, as 3DVN's slots. Which is newer:
  `user.storeTime` inside the save (ms since 1970, written by G-Senjou; other games:
  `bookMarkDates[n]` in `sc.ksd`), else the file time. The review screen lists them with
  the bookmark's date and title from `sc.ksd`.
- **`sc.ksd`**: settings plus the bookmark list. The bookmark arrays must match the slots
  that exist, so after slots are copied, take each slot's `bookMark*[n]` entries from the
  side its slot came from; other settings: the newer file.
- **`su.ksd`** (flags, read marks): merge like 3DVN's globals: every number the larger of
  the two (trail counts, `*_clear`), dictionaries by key; write it as plain UTF-16 text with
  a BOM (KiriKiri reads that; no zlib writer needed, or stb's deflate if size matters).
- When: before **Play (KiriKiri)** (pull) and after the engine exits (push), from 3DVN's
  KiriKiri menu, with the same review screen; nothing while the engine runs (it rewrites
  `sc`/`su` when it quits).
- The same folder serves KiriKiri on Android later (`-datapath` there too) and Windows
  (where the game's own `savedata/` or AppData folder is the local side).

Feasible with what exists: FTP client (`ftp.c`), save reader (`kirikiri.c`); needs a TJS
structure writer for the merged `su`/`sc` (small) and a per-file review list.

### (b) Continue a save on the other side (KiriKiri G-Senjou <-> converted G-Senjou)

The converted game (`tools/import_gsenjou.py`, `gsenjou-tools/`) turns each scenario
`gNN.ks` into `ch/gNN.3vs`: one 3VS say line per sentence (texts split and normalized), KAG
macros into `bg`/`show`/`music`/`sfx`, the game flags `f.flag_*` into variables of the same
name (`flag_tubaki`); `sf` evals are dropped (3DVN sets `g_end_<chapter>` itself at an
ending); the `*pNN|` labels are dropped. A 3DVN save (`savefile.h`) is the GsState (`_script` = chapter, `pc` = instruction
index in its compiled 3VS, variables), the scene (bg, sprites, music), the event on screen
and a backlog. A KAG save is a position at a saveable label plus the full engine state.

**KiriKiri -> 3DVN** (feasible):
1. Read the slot: `core.mainConductor.storageName` (`g23.ks`), `curLabel` (`*p281`), and
   `user` (game flags). Note: labels can repeat within a file (g23's bad route reuses
   `*p223`..`*p281`), so also use `curLine` to pick the right one.
2. Find the label in the scenario (`scenario/gNN.ks`, mode-1 text) and take the first
   dialogue text after it.
3. In `ch/gNN.3vs`, find that text (3DVN already relocates saves by text:
   `gs_find_say`, used by `relocate_save` for saves from other script versions). Better: let
   the importer emit a marker per saveable label (`label ks_p281`, or a side table
   `ch/gNN.labels` label -> 3VS line), so the position is exact and duplicate labels resolve
   by line.
4. Build a 3DVN save: `_script` = `ch/gNN`, `pc` = the marker, variables from `user`
   (`flag_*` names match), the scene from the KAG layers (`core.foreCharacterLayers` /
   base layer `loadParams.storage` -> 3DVN names; the importer's asset naming keeps the
   stems, `bg_01a1111`), music from the BGM state, an empty backlog (or `history.data`).
   Simpler and robust alternative for the scene: 3DVN replays the chapter from its start to
   the marker without showing it (applying only bg/show/hide/music), then continues.

**3DVN -> KiriKiri** (feasible with help from the engine side):
1. From the 3DVN save: chapter (`_script`), `pc`, variables, scene.
2. Map `pc` back to the last saveable label before it (the importer's markers / side table;
   without them: the last say line's text, searched in `gNN.ks`, then the label above it).
3. Writing a complete KAG save from nothing is impractical (layers, message layers,
   sound buffers, plugin state: ~34 KB of game-specific structure). Two ways:
   - **Template**: take an existing slot of the same game (any) and replace
     `mainConductor` (`storageName`, `storage`, `curLabel`, `curLine`, empty `callStack`
     and `lineBuffer`), `user` flags, the base layer's image (`loadParams.storage`) and BGM;
     write it as a new slot plus its `sc.ksd` bookmark entry. Risk: leftovers of the
     template's state (sprites, effects) until the scene's next commands.
   - **Start request** (preferred): 3DVN writes `3dvn-start.txt` (storage, label, flags,
     bg, sprites, bgm) into the save folder and starts the engine; 3DVN's TJS prelude
     (`src/Builtin3dvn.cpp`) checks for it after the game's title is up, sets `f` from it,
     loads the bg / sprites / music through the game's own macros and calls
     `kag.process(storage, label)`. Nothing game-wide is forged; the player then saves in
     KiriKiri normally.
4. `sf` flags (endings, unlocks): from 3DVN's `g_end_*` globals to the game's flags
   (`g_end_gked` -> `kanon_clear`, a per-game table like `endings.txt`), into `su.ksd` with
   the (a) merge.

**Open**: the mapping of 3DVN's renamed assets back to KAG storages (most keep their stems;
a table from the importer would make it exact); choices (KAG saves at labels, a 3DVN save
can sit on a menu: map it to the label before the choice); positions inside a label (KAG
replays the whole label: a few lines repeat); voice / effect state is not carried; Wii U
reads the 3DVN save, so all conversion runs on the PC side (or in the sync step).
