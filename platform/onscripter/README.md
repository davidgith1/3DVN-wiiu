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
"..."): use the game's own, or the smooth font made from it (below), never a plain font.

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
- `onsyuri-windowscale.patch`: `--render-scale auto`, the window's last scaling step,
  `--integer-fit` (below).
- `onsyuri-timing.patch`: the frame log's blending time (with `onsyuri-framelog.patch`).
- `onsyuri-tvcontrols.patch`: the TV remote / game controller mapping, D-pad navigation, the
  AUTO / SKIP badge (Controls, below).

Not yet checked: sound (headless runs use SDL's dummy driver; `CD/trackNN.ogg` is found
through the engine's case-insensitive lookup), effects one by one, the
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
  file dates). The source is only read. **On Play with an empty save folder** (never played
  through 3DVN on this device) the same import happens first, said for a moment ("Imported 7
  saves from the game folder") before the engine starts.
- **Sync Saves**: through the sync server, and around Play with auto sync on (below, "Save sync").

```
games/<name>.onscripter.txt    title Tsukihime
                               converted tsukihime       (3DVN conversion: guide, endings; save bridge later)
                               guide tsukihime           (games/tsukihime.txt; default: the converted name)
                               args --render-scale 2 --width 1280 --height 960
                                                         (without a --render-scale: auto, from the screen)
                               saves /path/to/old/saves  (Import saves from there instead of the game folder)
                               font smooth               (the smooth font below; `font game`: the game's
                                                          default.ttf, the default; `font FILE.ttf`: any font,
                                                          relative to games/)
```

Checked headless (`test/go3dvn.sh`, 3DVN's PC build image): the list shows "Tsukihime" and
"Tsukihime (ONScripter)"; the menu shows Play, Endings (4 / 9 ticked from the imported
`gloval.sav`), Guide, Import saves; Play opens the engine on the title screen (the imported
saves skip the first-start notices); quitting it returns to the menu, Import saves gone.

Not yet: Windows (process start), Continue / Load from 3DVN's menu.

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
~5 M pixels, ~20 MB a full-screen picture); measured below (4K). `--sharp-pixels` (with
`--render-scale`) enlarges pictures with sharp pixels (each an N x N block, as KiriKiri's sharp
scaling; once, when the picture is loaded) instead of the engine's smoothing (which let a
button image's neighbouring cell bleed in: a thin line above Tsukihime's option entries);
text stays drawn at full resolution.

**Choosing N and the last step** (`onsyuri-windowscale.patch`):

- `--render-scale auto`: the largest whole N with 480 N within the screen's usable height (less
  40 px for the title bar on PC), at most 4: a 1080p screen 2 (a 1280x960 window, as the
  settings above), 1440p 3, 4K 4 (2560x1920); without `--width` / `--height` the window opens
  at that size. 3DVN passes `--render-scale auto` when the settings file has no scale (PC and
  Android; an explicit `--render-scale 2 --width 1280 --height 960` stays as it is on PC).
- The picture to the window: SDL's default was *nearest* at any size (960 -> 1080 doubled
  every 8th row); now nearest only at whole multiples, linear otherwise (e.g. 2560x1920 to a
  4K screen's 2880x2160, a 1.125 step). The engine logs it: `3dvn output 3840x2160: the
  2560x1920 picture shown at 2880x2160 (linear)`.
- `--integer-fit`: the picture at the largest whole multiple instead (4K: 2560x1920 at 1:1,
  black bars 120 px above and below, 640 px beside), every pixel sharp but 11 % smaller.
- Compared on a 3840x2160 screen (emulator and PC, zoomed crops of title, Graphic Mode, Ending
  List, load menu, text): scale 4 + the 1.125 linear step keeps the font's text clearly sharp
  (it is drawn 4x, then barely softened) and the art's sharp pixels; `--integer-fit` is a little
  crisper but smaller. Default: filled (the linear step); `--integer-fit` in `args` for 1:1.
  Also tried: drawing at 4.5 (ratio 9 / 2, the engine allows halves), text at the final pixel
  size: a little crisper still, but rectangles of half pixels (a button cell cut from a larger
  picture) drew a stray 1-px line in Graphic Mode, so whole scales only.

**Speed at 4K** (Android emulator, x86_64 on a Ryzen 7 7700X, 3840x2160 screen, `ONSYURI_FRAMELOG=1`;
per frame during the opening logos' fades, all at the display's 60 Hz):

| scale | picture | blend (effects) | draw (refresh + texture upload) | engine CPU skipping text (peak, one core) | memory (PSS) |
|---|---|---|---|---|---|
| 2 | 1280x960 | 0.3 ms | 0.3 ms | 20 % of a core | 84 MB |
| 3 | 1920x1440 | 0.8 ms | 1.0 ms | 36 % | 120 MB |
| 4 | 2560x1920 | 1.5 ms | 1.8 ms | 48 % | 196 MB |

The hot paths (simpleperf, scale 4): the effects' blending (already SIMD, NEON on arm64, split
over a thread pool: `USE_PARALLEL`), the texture upload (only the changed rectangle each
frame; a fade changes all of it, ~20 MB) and, on the emulator only, its GPU pipe. Pictures are
enlarged once when loaded (now a row widened once and copied N times). A Shield's Cortex-A57
is roughly 5-7 times slower a core than this PC: a full-screen fade at scale 4 may need ~15-25
ms a frame there (fewer frames during the fade; effects are timed, so they keep their length),
reading pages costs little (only the text's rectangle changes). To check on the Shield; if fades
stutter, `args --render-scale 3` (below) is 44 % fewer pixels.

## Smooth font (`font smooth`)

Tsukihime's `default.ttf` (Sazanami Gothic's ASCII, 2003) is a plain gothic with a hand-made
pixel look and, below 22 px, no anti-aliasing (its `gasp` table): at 1x the text is jagged, at
`--render-scale 2` sharp but dated. `font smooth` in `games/<name>.onscripter.txt` starts the
engine with `--font <onsyuri's folder>/fonts/MPLUS1CodeNS-Regular.ttf` instead; without it the
game's own font is used, as before. The engine needs no change for it: the font is made to fit.

**Which font.** NScripter's 1-byte text is a grid: every character a half-width cell (17 x 17 px
font, 8.5 px cells at 1x; Yuri's English wrap counts cells), the glyph drawn at the cell's left
with no use of its own advance. So the replacement must be monospaced with an advance of 0.5 em
and, to look the same size, default.ttf's proportions (cap height 0.73 em, x-height 0.52 em).
Compared in the engine at `--render-scale 2` (notices, text pages, menus):

| font (SIL OFL 1.1) | advance | cap / x-height | Japanese | look |
|---|---|---|---|---|
| default.ttf (Sazanami) | 0.5 | 0.73 / 0.52 | none | angular, jagged at 1x |
| **M PLUS 1 Code** | 0.5 | 0.73 / 0.52 | kana, 5,289 kanji | clean, round, same size and weight |
| Noto Sans Mono ExtraCondensed | 0.5 | 0.71 / 0.54 | none | close second (no Japanese, slightly lighter) |
| Inconsolata | 0.5 | 0.62 / 0.46 | none | visibly smaller text |

(Source Code Pro, Fira Mono, IBM Plex Mono, Noto Sans Mono are 0.6 em wide: they would overlap
or have to be drawn smaller; Plex, Fira and Source also have reserved font names.) M PLUS 1 Code
is a Japanese coding font whose Latin is exactly the shape of a Japanese half-width cell, so
glyphs keep default.ttf's size, weight (Regular; 500 was heavier than the original) and line
breaks, and it has the Japanese a menu may still show.

**What `make_font.py` changes** (build_linux.sh runs it in the build container; the source is a
pinned, checksummed Google Fonts file): the Regular instance, renamed "M PLUS 1 Code NS"; the
vertical metrics of default.ttf (ascent 0.995, descent 0.203 em), so the engine's centring puts
the baseline on the same pixel row; `gasp` smoothing at every size; and what default.ttf draws
differently from ASCII (each of its 95 glyphs rendered and compared with a standard font):

- `|` is an ellipsis there (33,001 in the script: `"Wha|"`, `"Wha||"`) -> mapped to the font's
  half-width "…". Done in the font rather than in the engine: it applies everywhere (text,
  lookback, menus, sprites) with no engine patch, and it is what the game's own font does.
- `-` fills its cell there, so the script's dashes (`to----she`, 12,700 runs of 2 to 49) join into
  one line -> mapped to the font's em dash (a whole half-width cell at hyphen height). Single
  hyphens (`Kohaku-san`) are as long as in default.ttf.
- `'` and `"` are drawn there as Japanese-style ’ and ″ (`` ` `` as ‘, never shown in text):
  styles, not remaps; the new font keeps straight quotes.
- ■ □ (Tsukihime's `savename "□■Save game■□"`; default.ttf has neither and draws its small
  empty-glyph boxes), missing in M PLUS 1 Code -> added as plain full-width squares.

Checked headless at `--render-scale 2`, old and new side by side: the notices and the terms
choice (hover), a loaded save's text pages (`"Wha…"`, `to——she`, dialogue), the right-click
menu, the save and load menus (■□ headings, joined `-----------` empty slots), the yes / no
dialog: identical line breaks and positions; at 1x the new font is anti-aliased. Through 3DVN
(`test/go3dvn.sh`): `font smooth` starts the engine with the font; without it, none is passed.
The font is 1.6 MB (its kanji kept for other games' leftover Japanese).

## Controls: TV remote and game controller

The mapping is in the engine (`patches/onsyuri-tvcontrols.patch`, `ONScripter_event.cpp`), the
same on PC (any SDL game controller, in 3DVN's `onsyuri` or alone) and on Android, where SDL
delivers a TV remote's keys as SDL keys and a gamepad as an SDL game controller: the future
ONScripterActivity needs nothing of its own for them. It replaces Yuri's controller table (A
Enter, B Esc, X / LS Ctrl, Y space, Back `0`, Guide F10, Start `a`, LB `o`, RB `s`; no
long press, no lookback). Picture: [controls.png](controls.png) ([svg](controls.svg)).

| remote (Android key → SDL key) | controller (SDL button) | does (as NScripter's key / mouse) |
|---|---|---|
| centre (DPAD_CENTER → `SELECT`), Enter | A | Enter: next line; press the highlighted entry |
| Back (`AC_BACK`), Menu (`MENU`) | B, BACK (Share), START (Options) | right click: the right-click menu; closes it, the save / load menu, the lookback, the hidden text; No in a yes / no |
| ... held 0.8 s | ... held 0.8 s | the quit question ("Quit the game?"; Yes ends the engine → 3DVN) |
| D-pad (`UP` ...) | D-pad | arrow keys: to the nearest choice / entry / button that way; up in the text: lookback |
| rewind (`AUDIOREWIND`) | X | wheel up: the lookback, a page further back each press |
| play / pause (`AUDIOPLAY`) | Y | `a`: auto mode on / off |
| fast-forward (`AUDIOFASTFORWARD`), held | RB, right trigger, held | Ctrl: skips while held |
| next track (`AUDIONEXT`) | LB, left trigger | `s`: skip to the next choice (the menu's "Progress to Next Choice"; any press stops it) |
| | L3 (left stick pressed) | hide / show the text window (the menu's windowerase) |
| | Guide, R3, sticks | nothing (Guide: the system's) |

Keyboard and mouse are unchanged, but for: up / down / left / right move by position as the
D-pad (Yuri's up / down went through the list in its own order; left / right did nothing in a
yes / no), Enter in auto mode as A, and the badge.

What the engine does for it (all in the patch):

- **D-pad between buttons** (`moveCursorOnButton3dvn`): up / down to the nearest button in the
  same column (round to the other end at the end of a list), left / right in the same row (no
  wrap: Yes / No); with nothing highlighted any direction highlights the first (the first
  choice, menu entry, Yes). It highlights by itself, not only through the mouse it warps there
  (Yuri's way), as on Android the warped mouse sends no motion. `btn` buttons with nothing to
  show (Tsukihime's title logo, a secret button: its picture lies outside the button image) are
  passed over; the mouse still finds them. Choices (`select`), the right-click menu, save / load
  (20 slots), yes / no dialogs, the lookback, the title's `btnwait` menus: all the same code.
- **Right click** (B / Back): the engine's own right click where the mouse is (the menu, Esc
  in its dialogs). While a line is typed (no menu there in NScripter) it opens at the end of the
  line.
- **Held Back / B (0.8 s)**: a timer event, so the question comes while the button is still
  held; from an open menu, the lookback or a yes / no it first backs out (one right click per
  wait), then asks at the game's next wait (as the `end` system call; English text from
  `--english`). A release before 0.8 s is the right click.
- **Auto mode**: NScripter ends auto mode on any key or click. Enter / space / A / centre now
  go on at once (the rest of the line, the next line) and **auto mode stays on** (as 3DVN's
  KiriKiri change); Ctrl leaves it on too; other keys, clicks and Y end it, as before.
- **AUTO / SKIP badge**: ONScripter shows nothing in auto mode or while skipping (`s`, the
  menu's skip, Ctrl held). A small "AUTO" / "SKIP" box at the picture's bottom right (scaled
  with `--render-scale`), drawn into the texture only: screenshots, effects and saves do not
  see it.
- **Lookback**: up / down page it (up: further back, down: forward, past the end it closes),
  Enter / A closes it, as does B.
- **Android**: the engine sets `SDL_HINT_ANDROID_TRAP_BACK_BUTTON`, so Back reaches the game
  instead of closing the activity.

Quick save / load: NScripter has no keys for them (only the menu's Save / Load, and the
`savegame` / `loadgame` commands a script may bind). A 3DVN quick slot would be small to add
in the engine (`writeSaveFile(N)` / `loadSaveFile(N)` on, e.g., L3 / R3 held, into a slot the
game's menu does not show, e.g. `save99.dat`; NScripter's `savenumber` caps the menu at 20),
but it bypasses the game's `saveon` / `saveoff` guards and `loadgosub`: left out for now.

**Tests** (headless, `test/go.sh`): `TESTPAD=1` starts the engine with `ONSYURI_TEST_PAD`, which
attaches an SDL virtual game controller (`SDL_JoystickAttachVirtual`) and turns keypad keys into
its buttons, so the real controller path runs (`pad:BUTTON`, `padhold:BUTTON:SECONDS`,
`paddown:` / `padup:` steps; BUTTON `a b x y back start lb rb lt rt l3 r3 up down left right`).
The remote's keys are sent as keys (`key:XF86Back`, `XF86AudioRewind`, `XF86AudioPlay`,
`XF86AudioForward`, `XF86AudioNext`; SDL's `SELECT` and `MENU`, Android's centre and Menu, have
no X11 key xdotool reaches: not checked on PC). Checked on Tsukihime with screenshots, controller only from the title:
title menu up / down (round, the hidden logo button passed over), START GAME → its sub-menu →
Resume → the load menu (D-pad over 20 slots, A on a slot) → "Load from slot Memory 14?" (left /
right between Yes / No, B = No, Yes loads), A advances text, Y → AUTO badge and auto mode, A
in auto mode goes on and auto stays on, Y off, B / Start / Back open and close the right-click
menu, D-pad through it (round), Save → the save menu → a new slot saved (`save11.dat`), X / up
→ lookback, X / up again further back, down forward, A / B close it, RB held → SKIP badge and
skipping (gone on release), LB / left trigger → skip to the next choice (the badge until the
choice), D-pad through the choice and A takes "2. Don't skip", L3 hides / shows the text (also
pressed while a line is typed), Back / B held from the text, the save menu, the lookback and
"Return to the title?" → "Quit the game?" (No → back to the text; Yes → the engine ends), B
while typing → the menu after the line, the remote's keys as above, and all at
`--render-scale 2`. Not checked: a physical pad (no hardware here), Android (no ONScripter
activity yet).

## Save sync

What an NScripter game keeps in its save folder, and how 3DVN syncs it:

| file | what | sync |
|---|---|---|
| `saveN.dat` | slot N: `ONS` + version (2.6 ONScripter-EN, 2.8 Ogapee / Yuri), the screen, variables 0-199, call stack (byte offsets into the script), the text pages, the script **line** it restarts at | whole files, the newer wins (file date) |
| `gloval.sav` | global variables 200-4095 (int + string each): endings, unlocks | merged: per variable the larger number (flags only grow), the string of the side whose number won |
| `kidoku.dat` | read marks (`kidokuskip`; Tsukihime has none) | merged: OR |
| `NScrflog.dat` | files shown (CG / music unlocks) | merged: union |
| `envdata` | the engine's settings (window, volume) | per device, not synced |

The engine-independent part is the "engine saves" layer in `source/main.c` (`EngineSaves`,
shared with KiriKiri: the save folder `saves/<engine>/<name>/`, the server's
`/3dvn/<engine>/<name>/`, the review, copying slots, the sync around Play and after the engine
exits, the import on the first Play); ONScripter's adapter is `onscripter_sync_scan` /
`onscripter_sync_apply`; the file merges are in `source/engine_saves.c`
(`tests/test_engine_saves.c`).

**(a) Through the sync server.** **Sync Saves** in the ONScripter game's menu, and with auto
sync on before Play and when the engine exits (the same code on PC and Android): the review
(Pull / Push / Newest of each) lists the slots by number. A slot's time is its file's date (the
save holds none; ONScripter's own save list shows the date): kept when a file is copied here,
and sent along in the server's `times.txt` (`<seconds> <name>` per line; FTP servers are not
trusted to keep a date, and 3DVN's FTP client has no `MFMT`, although the sync server's
pyftpdlib would take one). Replaced files keep a `.bak`, here and on the server. The merges above
run both ways on every sync, so a round trip loses nothing and a second sync changes nothing.

**(b) Continue on the other side (ONScripter Tsukihime <-> 3DVN's converted Tsukihime).** With
`converted <name>` in `<name>.onscripter.txt` and the conversion in the game list, the review
has a **3DVN** row, as KiriKiri's: the newest `saveN.dat` (here or on the server) against the
conversion's resume (`saves/<converted>_resume.3vsav`, here or on the server).
- The conversion carries `onscripter.map` (written by `import_tsukihime.py`): from each
  NScripter line on, the part and line of the 3DVN script it became; each picture's 3DVN name,
  kind, mask, tint, original size and archive path; `nscript.dat`'s size (the map belongs to that
  script). `source/onscripter_bridge.c` reads it and the saves, so no translator runs in 3DVN.
  An older conversion without the map: no 3DVN row, and the review and the result say why
  ("the conversion has no onscripter.map (convert it again)"). The scripts of a conversion do
  not change when it is made again: `import_tsukihime.py GAME OUT --script-only` and
  `OUT/onscripter.map` copied into `games/tsukihime/` (the override folder next to
  `tsukihime.3vp`) is enough (checked: the 20 scripts of the existing pack are byte for byte
  those of a new conversion).
- **ONScripter -> 3DVN** (ONScripter newer; Push or Newest): the newest `saveN.dat` becomes the
  resume, here and on the server: what `tools/tsukihime_saves.py` does (the same click, calls
  in progress, variables 0-199, the globals, picture, characters, tint, music, NVL page,
  backlog, the conversion's fingerprint), ported to C: the same `.3vsav`, byte for byte, for
  all 7 of the test saves (`tests/test_onscripter_bridge.c` against the Python's output).
  ONScripter's save is at the line after the one on screen (the click before it was the save
  point): 3DVN shows the line on screen waiting, ONScripter types the next one at once after
  loading: the same point.
- **3DVN -> ONScripter** (the resume newer; Pull or Newest): a `saveN.dat` made from the newest
  one as the template (window, font and engine fields as the game sets them), with the
  picture, characters (placed as `ld` places them), tint, CD track, variables 0-199 and the
  gosub return points (the byte after the gosub's label, where ONScripter returns) replaced,
  no sound-effect loop, an empty page and the line: the start of the NScripter line of the
  3DVN line on screen (ONScripter restarts at a line's start; a line with several click waits
  shows its first parts again). It goes into a free slot (1 to the game's `savenumber`; the same
  one the next time: `3dvn-slot.txt`), dated with the resume's time (so the two are the same
  age afterwards and nothing goes back), and to the server with `times.txt`. ONScripter's Load
  lists it ("Memory 3  12/1 14:47").
- **Endings** (c) need no map: 3DVN's `g_vN` in `saves/<converted>.3vglobal` **is**
  `gloval.sav`'s variable N. Each side gets the larger value of every variable, never anything
  taken away: in the sync (the `.3vglobal` first merged with the server's copy, both written
  here and there) and, without a server, on this device before the engine starts and after it
  exits. Read text (`kidoku.dat` <-> `.3vread`) is not shared: Tsukihime does not use
  `kidokuskip` (it writes no `kidoku.dat`), so there is nothing to map.

**Limits**: (b) needs the conversion's map (Tsukihime's converter; other NScripter games have
none: their sync is (a) and the endings by variable); a 3DVN line whose NScripter line has
several click waits restarts at its first part; an ONScripter save made by the bridge, converted
back without being played on, comes back one line earlier (the bridge never does that by
itself: the two have the same time); `for` loops in progress and array variables are not
carried (Tsukihime has neither at a save point); a sound-effect loop is not carried to
ONScripter.

Verified headless (podman, Xvfb, a local sync server, copies of the saves): device A pushes 7
slots; device B (a newer `save2`, a raised global, its own `envdata`) takes Newest of each (6
down with their dates, 1 up, `gloval.sav` merged); A pulls `save2` (date kept); `gloval.sav`
the same on A, B and the server, `envdata` each its own; Play with no save folder -> "Imported
7 saves from the game folder" -> sync -> the engine -> sync after it exits. Endings: Arcueid /
Ciel / Akiha in `gloval.sav`, Arcueid good end + Hisui true end in 3DVN -> Sync -> 6 / 9 on both
sides. Bridge: `save1.dat` -> Sync -> 3DVN Continue at "Please. Stop calling me that. I'm calling
you Shiki-kun..."; played on in 3DVN to "Yumizuka is still like before." -> Sync -> ONScripter's
Load, Memory 3 -> that line, Yumizuka centred, and on. Android (emulator, Android 14 TV AVD, the
debug APK, a sync server at 10.0.2.2): Tsukihime in `files/onscripter/` with its saves, no save
folder in 3DVN -> Play -> "Imported 7 saves from the game folder. Syncing saves before
playing..." -> the review (a slot only on the server) -> Newest of each: 7 up, 1 down dated from
`times.txt` -> the engine -> its quit question, Yes -> "Merging the game's progress..." ->
`gloval.sav` merged to the server.

## Android (branch `onscripter-android`)

The engine is `libonsyuri.so` in the 3DVN app, on the app's own SDL2 / SDL2_ttf (no second
SDL), loaded only by **ONScripterActivity** in a process of its own (`:onscripter`), as
`libkrkr.so` in `:kirikiri`. 3DVN's code never links or loads it (GPL: see Licence above);
the activity is started by an Intent with the engine's command line.

- **Build**: `platform/onscripter/build_linux.sh --sources` (pinned, patched sources in
  `build-onscripter/onsyuri`, with its `thirdparty/port` libraries), then `./gradlew
  assembleDebug` in `platform/android` builds, when those sources are there,
  `libonsyuri.so` (`USE_LUA USE_BUILTIN_LAYER_EFFECTS ENABLE_1BYTE_CHAR ANDROID USE_PARALLEL
  USE_GLES UTF8_FILESYSTEM`, NEON blends on arm64, SSE2 on x86_64; Lua 5.4.4 and bzip2 linked
  in) and `libSDL2_image.so` / `libSDL2_mixer.so` 2.6.3 (stb_image for JPEG / PNG; stb_vorbis,
  dr_mp3, dr_flac, timidity, WAVE: nothing else fetched; libjpeg is not needed). arm64-v8a,
  armeabi-v7a, x86_64. APK: +3.9 MB (libraries 2.3 MB for the three ABIs, the smooth font
  1.6 MB); `assets/onscripter/` also holds `COPYING` (GPL-2.0) and `SOURCE.txt` (where the
  corresponding source is).
- `patches/onsyuri-android.patch`: Yuri's Android build reaches files through Java callbacks
  (SAF) when `fopen` fails; 3DVN's games are plain folders, so without a Java object the
  engine just reports the file missing (no callbacks, no Yuri Java code in the app). And
  `exit()` ends the process at once (`_exit` after flushing): `exit()` from the engine's
  thread while SDL's threads run crashed in static destructors.
- `patches/onsyuri-framelog.patch`: `ONSYURI_FRAMELOG=1` logs, every 2 s, the frames shown and
  the time spent drawing / in `SDL_RenderPresent` / blending effects (`onsyuri-timing.patch`)
  (logcat tag `## onsyuri`; also on PC).
- **Games**: as on PC, any folder with an NScripter script in the app's `3dvn/games/` (internal
  storage or a drive's `Android/data/io.github.davidgith1.threedvn/files/3dvn/games/`) or its
  `onscripter/` folders (`Android/data/.../files/onscripter/`, internal and drives), with
  `<name>.onscripter.txt`, `<name>.txt` (guide), `<name>.endings.txt` next to the folder.
  Folders chosen in the folder picker cannot hold them (as KiriKiri games). The menu is the
  PC's (`source/onscripter.c`): Play, Endings, Guide, Sync Saves, Import saves. Saves go to the app's
  internal `3dvn/saves/onscripter/<name>/`. A `converted <name>` whose conversion is not
  there leaves out Endings (no list) and the Guide unless `<name>.txt` / `guide` is there.
- **Start**: Play calls `ThreeDvnActivity.startONScripter(game, args)` through JNI (args one
  per line, built as on PC: `--root`, `--save-dir`, `--enc:sjis`, `--english`, `--font`, the
  `args` line); 3DVN waits (`onscripterRunning`: the `:onscripter` process alive) and is back
  on the game's menu when the engine ends (the quit question's Yes, END GAME). On Android
  the game's own `default.ttf` is passed as `--font` (the engine looks in the current folder,
  `/`); `font smooth` is the APK's font, copied to the app's `files/onscripter/fonts/` on the
  first Play.
- **Resolution**: a TV box may run apps at 1080p on a 4K TV and upscale the whole screen: the
  Shield reports (`adb shell wm size`) physical 3840x2160, override 1920x1080. The engine's
  surface then gets buffers of the display mode's real size (`NativeSizeSurface`, shared with
  KiriKiri: `SurfaceHolder.setFixedSize`;
  the size from `Display.getMode().getPhysicalWidth/Height()`, or for TVs whose mode reports
  the UI's size the `vendor.display-size` / `sys.display-size` property, as androidx's
  `DisplayCompat` does), when it is larger than the apps' size: Android's documentation of
  `Display.Mode` ("applications running on a 4K display may have their UI laid out and
  rendered in 1080p and then scaled up. Applications can take advantage of the extra
  resolution by rendering content through a SurfaceView using full size buffers"), and what
  Kodi does for its 4K GUI (`ANativeWindow_setBuffersGeometry` with the mode's physical size,
  `xbmc/windowing/android/AndroidUtils.cpp`). SDL then sees a 3840x2160 window; touch and mouse
  positions (the view's, 1080p) are scaled to it. 1080p TVs and phones (no larger mode) are
  left as before. The activity adds `--render-scale N` from that height (480 N within it, at
  most 4: 1080p 2, 1440p 3, 4K 4) and `--sharp-pixels`; the engine shows the picture filled to
  the height (4K: 2560x1920 at 2880x2160, linear; above). A `--render-scale` in `args` counts
  only without `--width` / `--height`: with them it is a PC window's (the PC settings file's
  `args --render-scale 2 --sharp-pixels --width 1280 --height 960` gives 4 on a 4K TV); alone
  it is used on Android too (e.g. `args --render-scale 3` for a slow box). `--width` /
  `--height` are always left out on Android: with both the engine stretches the picture over
  the whole screen (`flushDirect`), without them it fills the screen's height at 4:3, black
  bars beside. `--integer-fit` in `args` shows it at a whole multiple (1:1 at 4K, a border).
- **Controls**: no key code in the activity: SDL hands the remote's keys and a controller to
  the engine, whose mapping is above (Controls). Only the Menu key (Android would open its own
  menu) and Android 13+'s back gesture (a callback, no key: a short Back) are passed on. On
  touch screens (`android.hardware.touchscreen`; not the Shield) the touch bar
  (`TouchBar.java`, shared with KiriKiri) sits in the side bars: Quit, Log | Menu, Auto,
  Skip (Quit = Back held 1 s: the quit question; Log = rewind: the lookback; Menu = Back:
  the right-click menu; Auto = `a`; Skip = Ctrl, held or latched); `touchbar` in
  `<name>.onscripter.txt` as for KiriKiri (`off`, `on`, the buttons). Touch on the picture is
  Yuri's: a tap on a button highlights it, a second tap chooses it; a tap on text advances.
- **By hand / tests**: `adb shell am start -n io.github.davidgith1.threedvn/.ONScripterActivity
  --es game GAME_FOLDER [--es args 'LINES'] [--es env 'NAME=VALUE;...']` (game folders in the
  app's folders only). `env` sets variables before SDL starts, e.g.
  `SDL_AUDIODRIVER=disk;SDL_DISKAUDIOFILE=/data/data/io.github.davidgith1.threedvn/files/audio.raw`
  (the sound as raw 44.1 kHz 16-bit stereo), `ONSYURI_FRAMELOG=1` or `ONSCRIPTER_RENDER_SCALE=3`
  (that scale, whatever the screen).

Checked in the emulator (Android 14 x86_64 images: a 1920x1080 "TV" AVD and a 2400x1080 phone
AVD; screenshots, `adb shell input keyevent`): the game list shows "Tsukihime (ONScripter)"
from `onscripter/` and from `3dvn/games/` (the Shield's layout, with the PC's settings file);
its menu (Play, Endings 0 / 9, Guide, Import saves: 10 files imported, dates kept); Play: the
title screen, START GAME, Resume, the load menu with the imported saves, a save made by
`onscripter-en` loaded, text pages in the smooth font (`"Wha…"`, `to——she`); DPAD_CENTER
next line / choose, D-pad through menus and Yes / No, MEDIA_PLAY_PAUSE the AUTO badge,
MEDIA_REWIND the lookback, BACK closes it / opens and closes the right-click menu, BACK held
1.3 s (a real key hold) "Quit the game?" (`input keyevent --longpress` holds only ~0.5 s: a
short Back, the menu), Yes returns to 3DVN's menu, Ctrl held the SKIP badge and skipping.
Sound: with SDL's disk driver the engine wrote silence for the notices, then the title music
(RMS ~1,200-6,000 of 32,767 from second 9). Phone: the touch bar beside the 4:3 picture,
each button as above, taps advance the text and choose (two taps). The KiriKiri path:
listed, its menu, Play starts `:kirikiri` and returns. Timing (indicative, emulator on a fast
PC): `:onscripter` up and the engine's window 0.35 s after Play; Tsukihime's own logos then
take ~8 s to the title. Frames over the logo / title fades: scale 2 (1280x960) draw 0.8 ms,
scale 3 (1920x1440) 1.8 ms a frame (both at the display's 60 Hz), engine CPU ~35 % vs ~52 %,
memory 160 vs 200 MB; first frame after a load 140-280 ms.

To check on the Shield: the remote's keys arrive as above (centre = `SELECT`, Back held as
AC_BACK down ... up, play / pause, rewind, fast-forward), the controller's D-pad (a hat:
KiriKiri had to map it itself; SDL opens controllers here, "GameController found"), sound
(real audio output), that no touch bar shows, the game on the USB drive. 4K: logcat shows
`ONScripter: surface 3840x2160 (apps get 1920x1080)`, SDL's `Window size: 3840x2160` and the
engine's `3dvn output 3840x2160: the 2560x1920 picture shown at 2880x2160 (linear)`; text
visibly sharper than before; speed of fades at 4 and 3 (`--es env
'ONSYURI_FRAMELOG=1;ONSCRIPTER_RENDER_SCALE=3'`, the opening logos and a skip through a
scene: frames per 2 s near 120 while fading, blend + draw well under 16 ms).

Checked in the emulator for 4K (December 2026): an Android 14 x86_64 AVD with a 3840x2160
screen and `wm size 1920x1080` (the Shield's setup; no Android TV x86_64 image), the PC's
settings file (`args --render-scale 2 --sharp-pixels --width 1280 --height 960`, `font
smooth`): surface 3840x2160, scale 4, the title, Option, Graphic Mode, Ending List (no stray
lines), the load menu, a loaded save's text pages, by keys and taps (positions scaled); the
screenshots compared at the screen's real size (`adb emu screenrecord screenshot`: `screencap`
gives the 1080p UI size). A 1920x1080 AVD: no fixed size, scale 2, as before.
