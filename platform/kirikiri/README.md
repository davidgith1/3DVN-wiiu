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
| encrypted `.xp3` (many commercial games) | G-Senjou's Steam release (`sys.tpm`, a checksum XOR): **built in** (`src/XorDec3dvn.cpp`, below); CxDec (`cxdec.tpm`): **built in** (`src/CxDec3dvn.cpp`, see Fate/hollow ataraxia); others: unpack your own copy once (e.g. KrkrExtract), then `prepare_game.py` |

## Status (PC, Linux)

**G-Senjou no Maou (Steam, English) runs unmodified**: logos, the title screen, a new game with
its text, art, interface and music. Built with `build_linux.sh`; the engine runs the Steam
folder as it is installed (nothing unpacked or copied; it is only read):

```
platform/kirikiri/build_linux.sh                                  # -> build-kirikiri/dist/
build-kirikiri/dist/krkrsdl2 "$HOME/.local/share/Steam/steamapps/common/G-senjou no Maou - The Devil on G-String/" \
    -realfontscale=1.17
```

(A folder laid out by `prepare_game.py` from unpacked archives, with loose `scenario/` files,
still works the same way: `krkrsdl2 gsenjou/`. `prepare_game.py --from-steam STEAM_FOLDER OUT
[--link]` lays one out straight from the Steam folder's archives, without unpacking them
first: data.xp3's and the patches' files loose, each `arc/*.xp3` written again unencrypted,
`video/` copied or linked; a few seconds. Its title and first text are the same as the Steam
folder's.)

### G-Senjou's Steam folder as installed (`src/XorDec3dvn.cpp`, `src/GameFolder3dvn.cpp`)

The Steam release's archives (`data.xp3`, `patch.xp3`, `patch2.xp3`, `arc/*.xp3`) are
protected by `plugin/sys.tpm`, which on Windows installs an XP3 extraction filter: every byte
of a file from offset 5 on is XORed with `(adler32 >> 12) & 0xff`, the adler32 being the file's
checksum in the archive's index (of the plain file). `src/XorDec3dvn.cpp` is that filter,
built in (as `CxDec3dvn.cpp` stands in for `cxdec.tpm`): turned on only when it turns the
game's own `startup.tjs` into the file its checksum describes and the plain file does not
match (nothing game-specific is built in); `-xp3xor=no` / `yes` turns it off / forces it.
For a folder as installed, `src/GameFolder3dvn.cpp` (`patches/krkrsdl2-gamefolder.patch`):

- a folder without `startup.tjs` given to the engine starts from its `data.xp3` (else a
  `data/` folder, else the `.exe`'s appended archive), as the `.exe` would; 3DVN's game list
  hands the engine `data.xp3` itself;
- the game's `<exe>.cf` (`g_senjou_no_maou.cf`: `datapath`, `drawthread`, `debugwin`) is read
  as KiriKiri 2 on Windows reads it; its `datapath`
  (`$(appdatapath)\AkabeiSoft2\G_Senjou_no_Maou`) is used only when no `-datapath` is given,
  mapped to `$XDG_DATA_HOME/AkabeiSoft2/G_Senjou_no_Maou/` (`~/.local/share/...`; a save
  folder inside a game folder that cannot be written moves to `$XDG_DATA_HOME/krkrsdl2/`).
  3DVN always gives `-datapath=saves/kirikiri/<name>/`, so the saves stay in 3DVN's folder.

Both come from the KiriKiri drop-in AppImage (`krkr-dropin`, a repository derived from 3DVN,
same author). `plugin/*.dll` are stood in for as before (Builtin3dvn.cpp); the movie
`video/op_movie.mpg` is a plain file in the Steam folder. `patch2.xp3` (the unrated patch:
longer scenes in 13 chapters, e.g. `gm04.ks`) is used as the game uses it, which a prepared
folder made from an unpacked copy without it is not.

In 3DVN's game list: a link `games/g-senjou-kirikiri` -> the Steam folder and
`games/g-senjou-kirikiri.kirikiri.txt` (example in `games/` here). `tools/xp3.py` (Python)
and `source/xp3.c` (3DVN, for the save bridge) read the same archives.

Checked headless (Xvfb in podman, the Steam folder mounted read-only, 2560x1440 with the text
at screen resolution): logos, title, the first text, quick save and load, the opening movie
(`-3dvn-test-eval=kag.process('title.ks','*extra_movie')` after starting a game), a voice
and a BGM opened from `arc/voice.xp3` / `arc/bgm.xp3` with their full lengths. The title and
first-text screenshots are the same, pixel for pixel, as the prepared folder's
(`gsenjou-kirikiri`, which in turn is the same as with the engine before this).

What 3DVN adds to Kirikiri SDL2 (`patches/`, `src/Builtin3dvn.cpp`):

- built-in Ogg Vorbis (`wuvorbis.dll`), stand-ins for Windows-only plugins (`windowEx`,
  `layeredwindow`, `MenuFocus`, ...); a plugin that is neither is logged and skipped
- a TJS prelude run before the game: `MenuItem` / `Window.menu` (menu bar, never shown),
  windowEx's Window members, `KAGParser` (loaded from `libkagparser.so`), a default font
  (`font.ttf` next to the engine)
- KiriKiri 2 members Kirikiri Z calls obsolete (`USE_OBSOLETE_FUNCTIONS`)
- fixes: a game folder given on the command line was ignored; `KRKR_LOG=1` prints the log
- `Layer.pileRect` / `blendRect`, dropped by Kirikiri Z (`patches/krkrz-pilerect.patch`):
  G-Senjou's save thumbnails pile the message text onto the screen with it
- the sound buffers' lock order (`patches/krkrz-audio.patch`): the FAudio callback waited for a
  lock the main thread held while flushing the FAudio voice, so the engine could freeze when
  the music changed. `tests/audio/stress.sh GAME_FOLDER [SECONDS] [INSTANCES]` switches the
  music and plays sounds every few ms in parallel headless instances (before the fix all 8 froze
  within seconds); `SCRIPT=audiocheck.tjs` checks looping, ends, fades and seeking instead
- `System.exePath` is the game's folder (where the `.exe` is on Windows), not the engine's:
  games open their archives there (`arc/voice.xp3`); folder listings are kept (see Android)
- the arrow keys move the focus to the nearest focusable layer that way
  (`patches/krkrz-focus.patch`), and a key script for remotes / controllers in KAG games
  (`TVP3dvnPadScript` in `src/Builtin3dvn.cpp`, Android Back in `patches/krkrsdl2-keys.patch`;
  see Android, Controls)

Since then: the game's text is drawn in a real font (Liberation Serif, `-realfontscale=1.17`
for G-Senjou's sizes) instead of its pre-rendered bitmap fonts; fullscreen at an exact multiple
of the game's size (2x at 1440p) scales with sharp pixels.

The real font is always drawn anti-aliased (`patches/krkrz-realfontaa.patch`, from the
krkr-dropin AppImage, same author): KAG's "anti-aliased" setting (`chDefaultAntialiased` in
`<dataName>sc.ksd`, set from the Windows version's menu bar) was meant for the game's
pre-rendered fonts, and settings or saves brought over from Windows / Proton often have it
at 0, which drew the real font bilevel (jagged) at every size. `-realfontaa=no` follows the
game's setting.

Still to do for G-Senjou: text at screen resolution (below), a full play-through. (`extrans`
and `layerExImage` are built in: G-Senjou's scenario uses the mosaic transition 54 times,
`bg_mosaic` / `ev_mosaic` / `displeasure`; its other extrans macros and the layerExImage calls
are defined but not reached by the scenario. The opening movie plays: see Movies.)

## Fate/hollow ataraxia: CxDec-protected archives (branch `kirikiri-cxdec`)

**Fate/hollow ataraxia** (TYPE-MOON, 2005, Japanese DVD, KiriKiri 2.25) runs from the disc's
original, unmodified files: its XP3 archives are encrypted by the CxDec plugin (`cxdec.tpm`,
"TVPCx"), and the engine decrypts them itself, as the plugin would. The English fan translation
(Beast's Lair, "Voice Patch v1.0.1" package) runs on top of it.

### The game folder

The installer only copies files; a folder of links to the disc is enough (nothing is copied,
the disc / ISO is only read). The game writes `config.ksc` (where its saves are) into this folder:

```
fate-hollow-ataraxia/           (e.g. games/fate-hollow-ataraxia in 3DVN's folder)
  data.xp3 bgimage.xp3 fgimage.xp3 image.xp3 sound.xp3 bgm.xp3 video.xp3   -> DISC/setup/*.xp3
  cxdec.tpm                    -> DISC/setup/cxdec.tpm   (read for its control block)
  FateFD.exe                   -> DISC/setup/FateFD.exe  (read for its embedded options)
  patch.xp3 patch2.xp3 patch3.xp3 patch_lang_english.xp3 settings.tjs   (English patch: optional)
  patch_voice.xp3 patch_vita.xp3 patch_op.xp3 patch_decensor.xp3       (its optional parts)
```

Known limit: the game's first start writes `config.ksc` with the save folder's full path (its
"where to put the saves?" question, answered here with the engine's `-datapath`); later starts
use that path, so if the save folder moves (another `-datapath`, the 3DVN folder moved, the same
game folder used from Android), delete `config.ksc` from the game folder.

The `.sig` files, `label.dat`, the `.cab`s and `krmovie.dll` are not needed (the cabs hold the
installer's engine files only). Start it with the folder's `data.xp3`:
`build-kirikiri/dist/krkrsdl2 fate-hollow-ataraxia/data.xp3` (3DVN's game list does that).

### What the engine does for it

| what | where |
|---|---|
| **CxDec**: the XP3 extraction filter of `cxdec.tpm` (TVPSetXP3ArchiveExtractionFilter), built in. Its 4 KB control block is read at run time from the game folder's `.tpm` (found by its " Encryption control block" text); nothing of the game is in this repository | `src/CxDec3dvn.cpp` |
| the per-game numbers: `-cxdec=MASK,OFFSET[,PROLOG,ODD,EVEN]`, else a table of known games, each checked by decrypting the game's `startup.tjs` (`-cxdec=no`: off) | `src/CxDec3dvn.cpp` |
| the plugin's disc check (`CheckDisc()` / `PreCheckDisc()` in `title.ks`): answers `useful` | `src/CxDec3dvn.cpp` |
| options embedded in the game's `.exe` (`XOPT_EMBED_AREA_`, written by KiriKiri 2's krconfig): FateFD.exe has `debugwin:"no"`, and its `startup.tjs` quits without it | `patches/krkrsdl2-exeoptions.patch` |
| scripts in Shift_JIS without a BOM (KiriKiri 2 on Japanese Windows): text that is not UTF-8 is read as Shift_JIS; CP932's user area (lead bytes F0..F9, the game's heart mark) maps to U+E000.. | `patches/krkrz-sjis.patch` |
| Japanese text: a Japanese face name the system lacks ("ＭＳ ゴシック") is drawn with `font-ja.otf` next to the engine (Noto Sans JP, SIL OFL, from Fedora's `google-noto-sans-jp-fonts` at build time; `-fontfileja=FILE` for another; on Android the system's Noto Sans CJK) | `patches/krkrz-fontja.patch`, prelude in `src/Builtin3dvn.cpp` |
| TYPE-MOON's plugins and the patch's (below) | `src/Kr2Plugins3dvn.cpp` |
| `Plugins.unlink` of a built-in plugin (the game unlinks `util.dll` after each use) | `patches/krkrsdl2-unlink.patch` |

**CxDec, the scheme.** As GARbro documents it (`ArcFormats/KiriKiri/KiriKiriCx.cs`, MIT,
(C) morkt, https://github.com/morkt/GARbro): each file's key is its XP3 `adlr` hash; a small
"program" generated from the hash's low 7 bits (a linear congruential generator choosing
x86-like operations, constants from the control block) turns the rest of the hash into two
32-bit values: one XOR byte for the whole file, two more for two positions in it. From
`(hash & MASK) + OFFSET` on, the key is `hash ^ (hash >> 16)`. Fate/hollow ataraxia (an early,
"cx_v3" CxDec) has MASK 0x143, OFFSET 0x787 and the generator's branches in their plain order
(PROLOG 012, ODD 012345, EVEN 01234567): GARbro's scheme database (`Formats.dat`) lists these.
Other CxDec games differ in these numbers (and their `.tpm`'s control block): add them with
`-cxdec=` in `<name>.kirikiri.txt` (`args`), or to the table in `src/CxDec3dvn.cpp` with their
origin. `test/cxdec_proto.py` is the same in Python (decrypts one archive member).

**Plugins** (`Plugins.link`; the DLLs are inside `data.xp3`, so each needs a stand-in):

| plugin | stand-in |
|---|---|
| `util.dll` (TYPE-MOON: files, folders, date, clipboard, font list, IME) | built in (script); the first start's "where to put the save folder?" question answers the engine's data folder (`-datapath`): saves go to `DATAPATH/FateHA_Savedata/` |
| `resize.dll` (AreaAverageReducation: thumbnails) | smooth stretching |
| `filter.dll` | Blur, Stretch (zoom), Noise (white noise), haze (rows waved); Lens, Smudge, Vortex, Contrast do nothing yet |
| `slideopen.dll` | a wipe from the middle (the original's shapes are not known) |
| `drawer.dll` (flow chart lines) | lines and triangles |
| `dirlist.dll`, `wallpaper.dll`, `firespark.dll` | folder listing; nothing (desktop wallpaper); nothing yet (sparks) |
| `extrans.dll`, `wuvorbis.dll` | built in already |
| `wumsadp.dll`, `wutcwf.dll` (MS-ADPCM / TCWF sound) | not needed: all 695 sounds in `sound.xp3` are PCM |
| English patch: `fstat.dll`, `scriptsEx.dll`, `kri18n.dll`, `addFont.dll` | `Storages.fstat` / `dirlist` / `isExistentDirectory` / `createDirectory` / `deleteFile` / `moveFile` / `copyFile`, `Scripts.getObjectKeys` (C++); translations read from the `.po` beside each `.mo`; `System.addFont` |
| English patch: `KAGParser.dll`, `menu.dll`, `win32dialog.dll` | built in (libkagparser), the prelude's MenuItem (the menu bar: F10, below); nothing |
| English patch: `kratrac9.dll` (or Sony's `libatrac9.dll`), `kropus.dll` | ATRAC9 voices (`.at9`): built in, `src/Atrac9Dec3dvn.cpp` on LibAtrac9 (MIT); Ogg Opus (`.opus`): Kirikiri Z's own decoder (opusfile), always there |

**Movies**: `video.xp3`'s `fd_op01.mpg` / `fd_op02.mpg` are MPEG-1 (system stream, MP2 sound,
800x608): Movie3dvn (pl_mpeg) plays them. The English patch brings subtitled copies.

### The English patch

KiriKiri 2 lays `patch.xp3`, `patch2.xp3`, ... over `data.xp3` by itself (the game's
`Initialize.tjs`: `useArchiveIfExists`), and `patch3.xp3`'s scripts add every `patch_*.xp3`
next to the game. The patch's archives are CxDec-encrypted like the disc's (the real plugin
decrypts every archive the same way), so the same filter reads them. Its scripts check
`@if(kirikiriz)` (true here: Kirikiri Z) and take its Kirikiri Z path (`k2compat.tjs` etc.,
written for Kirikiroid2); `Android/xp3filter.tjs` (Kirikiroid2's decryption in TJS) is not used.
Needed: `patch.xp3`, `patch2.xp3` (TYPE-MOON's official patches), `patch3.xp3` (the patch's
core), `patch_lang_english.xp3` (the translation; its font `calibri.ttf` is in it),
`settings.tjs`. Saves of the patched game live in the same `FateHA_Savedata` (the patch's
`config.ksc` for Kirikiroid2 names `FateHA_Savedata_krkrz`).

Optional, from the same package ("Voice Patch v1.0.1"; its `README-patch.html` lists them),
each found by `patch3.xp3` next to the game and switched in the patch's menu (below):

| archive | what | here |
|---|---|---|
| `patch_voice.xp3` (1.6 GB) | Japanese voices from the PS Vita release (24157 `.at9`: ATRAC9, RIFF, 48 kHz mono) and the PSP hanafuda (4679 `.opus`: Ogg Opus, 48 kHz) | both decoded (table above); per-character volume (Config > Voices), voice stop on click and its switch, history replay as the game does them |
| `patch_vita.xp3` | Vita content: censored H images (`censored_h/`, on by default: Patch > Censor), mature-content images, H-alt scene, wallpapers, about page, credits, `bgm101b.ogg` | loads; its images are found from its folders |
| `patch_op.xp3` | the Vita openings `psvita_op1.mpg` / `psvita_op2.mpg` (MPEG-1 960x544 30 fps, MP2 48 kHz stereo) + menu pictures | Movie3dvn plays them: in the movie menu (once seen) and in the game ("Play Vita OP in-game", on by default) |
| `patch_decensor.xp3` | decensored H images (`decensored/`) | Patch > Censor > Decensor H content |

Two things the patch's Kirikiri Z path needed:

- **MP4 names**: on Kirikiri Z its scripts ask for `psvita_op1.mp4` (Kirikiroid2's copies) where
  `patch_op.xp3` has the `.mpg`: a missing `.mp4` is answered with the `.mpg` of that name
  (`patches/krkrz-moviealias.patch`, in `TVPGetPlacedPath`, logged "(3DVN) movie X.mp4 not there").
- **Full screen**: its window code (`ZOOM_WINDOW`) refuses a second `fullScreen` change until an
  idle AsyncTrigger ran, and the wide opening in full screen changes it twice in a row
  (Kirikiroid2 is always full screen, so it never met that): the KAG window's
  `screenModeChangedTrigger` runs at once here (`TVP3dvnScreenModeScript`, `src/Builtin3dvn.cpp`).

**The menu bar.** KiriKiri 2 on Windows shows the window's menu (`Window.menu`); the patch puts
its options there only (Patch > Censor: Censor / Uncensor / Decensor H content, Censor mature
content; Voice: unmatched voices, custom wait-voice tags, fade BGM with voice, custom replay
icons, don't stop the voice on click, typing SE; Vita Additions; Options), next to KAG's own
(System, Display, Language, Help). Kirikiri SDL2 has no menu bar: **F10** (on Android: Menu
held, or L3, in a game with `quicksave off`) shows it as a list over the game, one level at a
time (mouse / touch, ↑ ↓, Enter / →, Esc / ← / Back / right click back a level; a leaf does
what the menu item does and the list closes). `TVP3dvnMenuBarScript`; the prelude's MenuItem
also unchecks the other radio items of a group, as Windows does. Picture:
`build-kirikiri/shots/` of a test run (not in the repository).

Tested headless with `tests/fha/` (podman, Xvfb; `en.sh NAME "STEPS"` / `ja.sh`: a fresh
save folder per run, window at 2x; the game folder of links in `build-kirikiri/fha/game`, or
`FHA=`; `AUDIO=disk` writes the sound to `audio.raw`, 48 kHz stereo float). Voices checked
by that output: the prologue's lines (真・冒頭-08, page 47 on) played and matched ffmpeg's
decoding of the same `.at9` (correlation 0.99999+), Makidera's voice silent after her volume
went to 0 in Config > Voices, a line replayed from the history. `test/atrac9_test.sh FILES.at9`
checks the decoder alone against ffmpeg (300 of the patch's voices: 99-111 dB SNR; LibAtrac9's
polarity is ffmpeg's inverted, which is inaudible) and its seeking.

### Controls (remote, controller, touch)

Hollow ataraxia's own keys (KAG 3, TYPE-MOON's): Enter / Space / ↓ next, ↑ / wheel up / R /
PgUp history, Esc / right click the game menu (a ribbon: Auto Read, Go To Next, Flag List,
Save&Title, History, Graphic, Config, Save&Exit, Exit Menu; in menus Esc backs out), A auto,
F skip to the next unread / choice, Ctrl skip (held), C config, Delete / BackSpace hide the
text; Tab / arrows move between buttons. No quick save / load: saving is the game menu's
Save&Title / Save&Exit (a "ticket"); Continue on the title resumes. So its
`fate-hollow-ataraxia.kirikiri.txt` has two lines more than G-Senjou's:

- `args -backkey=escape`: Back (remote, controller B / START, the touch bar's Menu) is Esc,
  the game's own menu / back key, instead of G-Senjou's right click at the top middle (which
  this game ignores there). In `TVP3dvnPadScript` (`src/Builtin3dvn.cpp`); without the option
  nothing changes.
- `quicksave off` (Android app): Menu held and L3 are F10, the game's menu bar (they were
  G-Senjou's F4 quick save); play / pause held and R3 send nothing more (F5); Menu and play /
  pause are plain Back and auto; the touch bar has no Q.Save / Q.Load
  (`quit history | menu auto skip`). `KiriKiriInput` / `KiriKiriActivity`.

Everything else is the shared mapping (picture: `docs/fha-shield-controls.png`): centre / A
next and press the focused button, D-pad the arrow keys (in the game ↑ history, ↓ next; in
menus the nearest button that way), Y / play-pause auto, X / L1 / rewind history (wheel up),
R1 / R2 / fast-forward held skip, L2 / SELECT skip to the next choice, Back / SELECT held the
quit question (the game asks "Game will be closed. Proceed?").

Checked on PC (headless, the keys Android sends; Back by calling the key hook with
VK_BROWSER_BACK, as xdotool's XF86Back reaches SDL as no key): ticket counter and title with
the arrows and Enter; in the game Enter / ↓ next, ↑ and the wheel open the history, Esc / Back
open the game menu and close the history, A auto, Ctrl skip; the menu ribbon with ↓ and Enter
(Flag List opened). Not yet: Config's and the yes / no dialogs' D-pad focus, the Android
emulator (the game is ~2.8 GB: links to a mounted disc don't go onto a device).

### In 3DVN's game list

Like G-Senjou: `games/fate-hollow-ataraxia` (the folder above, or a link to it) and
`games/fate-hollow-ataraxia.kirikiri.txt` (example in `games/` here):

```
title Fate/hollow ataraxia
args -backkey=escape
quicksave off
```

(`-realfontscale` stays 1: the English patch's own font metrics.) The list
finds `data.xp3` and starts it; saves go to `saves/kirikiri/fate-hollow-ataraxia/` via
`-datapath` (inside it, `FateHA_Savedata/`). Import of Windows saves, endings and the
3DVN-side sync are not set up for this game yet (its `dataName` is `data`).

## Movies (`src/Movie3dvn.cpp`)

KiriKiri's `VideoOverlay` (krmovie.dll on Windows; Kirikiri SDL2's own does nothing elsewhere)
is replaced by one built on [pl_mpeg](../../third_party/pl_mpeg/) (MIT): MPEG-1 video + MP2
sound in `.mpg` files, which is what KiriKiri 2 games of that era ship. Same code on Linux,
Windows and Android, no FFmpeg. Other codecs (WMV, MPEG-4) are not supported: such a game
would need its movies converted (`ffmpeg -i in.wmv -c:v mpeg1video -q:v 2 -c:a mp2 out.mpg`).
A movie asked for as `.mp4` that is not there is the `.mpg` of the same name, when there is one
(scripts written for Kirikiri Z / Kirikiroid2: Fate/hollow ataraxia's Vita openings).

- **layer mode** (KAG `[video mode=layer]` + `[videolayer]`): every frame is drawn into the
  game's layer, as krmovie does; **overlay / mixer modes**: into a layer of our own on top
  (clicks pass through to the game).
- Sound: a `WaveSoundBuffer` with a decoder for the movie's MP2 stream (the engine's sound
  device and volume; KAG's `[video volume=]` applies).
- Events as on Windows: `onStatusChanged` (`play`, `stop` at the end), `onPeriod` (prepare,
  loop, segment loop, period frame), `onFrameUpdate`; so `[preparevideo]`, `[wp]`, `[wv]`,
  `[stopvideo]` and click-to-skip work.
- Video is decoded on a thread of its own, up to 4 pictures ahead (Y, Cb, Cr planes); the main
  thread, against a clock, takes the newest picture due and converts it straight into the
  layer's pixels (`src/Yuv3dvn.h`: pl_mpeg's colours bit for bit, NEON on arm64 / armv7; checked
  by `test/yuv_test.sh` on every Y/Cb/Cr combination, PC + arm64 + armv7 under qemu). A picture
  that is late is dropped without being converted. Rewind, seek, loop, stop and close take the
  decoder's lock and drop the pictures decoded ahead; closing joins the thread.
  `test/movie_stress.tjs` opens / plays / seeks / rewinds / pauses / stops / closes a movie every
  37 ms, then plays G-Senjou's movie. The MP2 sound is decoded on the sound thread (the
  WaveSoundBuffer's decoder), ~1-2 ms a second.

  Cost per picture of `op_movie.mpg` (PC: Ryzen 7700X, `-krkrprof`'s `movie prof` line; arm64:
  instructions executed under qemu, 8 pictures from 0:30):

  | | PC before | PC after | arm64 instructions |
  |---|---|---|---|
  | decoding (pl_mpeg) | 4.05 ms, main thread | 4.4 ms, decoder thread | 32.6 M |
  | YUV -> RGB | 1.63 ms + 0.29 ms copy, main | 1.06 ms into the layer, main | 22.4 M (pl_mpeg C) -> 2.4 M (NEON) |
  | movie on the main thread | ~180 ms/s | ~31 ms/s | ~55 M -> ~2.4 M |

  On the Shield (Cortex-A57, 1.9 GHz) that is roughly 30-40 ms of the main thread per picture
  before (more than a 30 fps picture's 33 ms: the movie fell behind and input and drawing
  waited) and ~2-3 ms after, with 15-25 ms per picture on the decoder thread's own core.
- Not done: play rate, the mixer's picture/colour controls, seeking the sound to other than
  the start (`frame=` on a playing movie keeps the sound going).

G-Senjou plays `video/op_movie.mpg` (1280x720, 30 fps, MP2 44.1 kHz, 97 s) at the end of the
prologue (scenario `g06.ks`, macro `play_movie` in `macro.ks`); the movie is a plain file in
the game's `video/` folder (not in an archive): put that folder into the unpacked folder
before `prepare_game.py`, or next to the engine. To test without playing that far:
`-3dvn-test-eval=kag.process('title.ks','*extra_movie')` (the game's unused movie-test label;
`-3dvn-test-evaldelay=MS` after start, default 10000, when the title screen is up).

## Transitions on the GPU (`src/GpuTrans3dvn.cpp`)

KiriKiri computes every step of a transition on the CPU (both pages composed, blended by the
transition handler, the whole frame uploaded). When a transition covers the whole window, its
steps are drawn on the GPU instead; on by default, `-gputrans=no` turns it off.

- **Which**: `crossfade`, `universal` (rule image, `vague`) and extrans's `mosaic`, of a layer
  that is the window's whole picture: the primary layer, or an opaque layer filling it under
  opaque parents that fill theirs, with nothing visible above it (layers above that add nothing,
  e.g. G-Senjou's empty message layer, don't count), `children=true` (KAG's default), and the
  layer types without alpha. That is KAG's `[trans layer=base]` / `@bg` / `@black`; G-Senjou's
  `fore.base` sits under a primary layer of its own.
- **How**: the two pictures the handler blends (the layer with its children, and its source,
  the back page) are taken once from the layers' caches (plus the rule image) and uploaded as
  textures; every step still runs the handler's `StartProcess` / `EndProcess` on the engine's
  ticks (timing, the end, `onTransitionCompleted` as before) and a shader does the handler's
  arithmetic on bytes (`s1 + floor((s2 - s1) * opa / 256)`, `TVPInitUnivTransBlendTable`, the
  mosaic's blocks), at the game's size into a render target that is scaled like the normal
  picture. OpenGL / OpenGL ES 2 SDL renderers only.
- **Back on the CPU** (for the rest of that transition, from the whole frame): anything drawn
  in the window meanwhile (an animation, text, a click, a layer moving, the hidden back page
  changing), the layer or window changing, the window not presenting, a GL error. Other
  transitions (other methods, partial layers, `children=false`) never leave the CPU. Hi-res text
  stays off during transitions as before.
- **Checked** (Linux, Mesa llvmpipe, G-Senjou at 2x): with `KRKR_GPUTRANS_CHECK=1` every GPU
  step is read back and compared with the handler's own CPU `Process` on the same pictures, and
  the window's picture before / after with the captured ones: crossfade, universal (rule_c_l)
  and mosaic, also skipped by a click, all identical (max difference 0); the same on the Android
  emulator (OpenGL ES 2, x86_64). `KRKR_LOG=1` (or `-gputranslog=yes`, Android: logcat) logs
  per transition GPU / CPU (and why), frames and the main thread's CPU time;
  `-gputranscheck=yes` is the check.
- **Speed** (Android emulator, debug APK, host GPU): the main thread spent 17-35 ms per frame on
  a transition (always busy, 27-50 fps); on the GPU 1-5 ms per frame at 60 fps (a 1 s crossfade:
  999 -> 74 ms of CPU; G-Senjou's 2 s mosaic: 2029 -> 137 ms). On PC with llvmpipe (software
  GL) the gain is small, the shader runs on the CPU there. Not yet measured on the Shield.

## In 3DVN's game list (PC)

3DVN's PC build lists KiriKiri games next to its own, marked "(KiriKiri)": a folder in
`games/` (or the `VN_GAMES_DIRS` folders) with `data.xp3`, a `startup.tjs` (laid out by
`prepare_game.py`), or a Windows `.exe` with its XP3 data appended. A converted copy of the
same game shows as a separate entry. Picking one opens 3DVN's menu for it:

- **Play (KiriKiri)**: starts `krkrsdl2` as a separate program and hides 3DVN's window until
  it exits. The engine is `$VN_KIRIKIRI`, else `krkrsdl2` next to the 3DVN program, else in
  its `kirikiri/` folder (with `libkagparser.so` and `font.ttf` beside it). It is handed the
  game folder (prepared folder), `data.xp3` (a game folder as installed, e.g. a link to
  G-Senjou's Steam folder) or the `.exe`, and `-datapath=`
  `saves/kirikiri/<name>/` in 3DVN's folder: every KiriKiri game keeps its saves there, in
  one place that Sync Saves syncs. (A Windows install's own `savedata/` is no longer used in
  place: Import saves copies from it.) With auto sync on, Play syncs the saves first and
  again when the engine exits (below).
- **Endings**: the checklist, ticked from the game's system save (below).
- **Guide**: `games/<name>.txt`, or the one named in `<name>.kirikiri.txt`.
- **Sync Saves**: the game's save folder with the sync server (below).
- **Import saves** (shown when there is something to import): copies the game's saves into
  `saves/kirikiri/<name>/` from the game's own `savedata/` (a Windows install, saves made on
  Windows or under Wine), a folder named by `saves` in `<name>.kirikiri.txt`, or Kirikiri
  SDL2's own folder (`~/.local/share/krkrsdl2/`, `$XDG_DATA_HOME/krkrsdl2/`; macOS
  `~/Library/Application Support/krkrsdl2/`; `$VN_KIRIKIRI_IMPORT` instead, for tests),
  which all games share: only this game's files are taken, by its save name (KAG's
  `dataName`, read from the game's scripts, e.g. `dataName = "gsst"` in G-Senjou's
  `main_setting.tjs`; else the folder's only one; else `savename` in `<name>.kirikiri.txt`).
  The review lists each slot with its date here and in the import ("new", "replaces an
  older one", "replaces a newer one"); Import copies them (a replaced slot is kept as
  `.bak`), merges the system flags as sync does and adds the slots' bookmark entries. The
  source folder is only read. Never automatic.

Optional files next to the game folder (examples for G-Senjou in `games/` here):

```
games/<name>.kirikiri.txt     title G-Senjou no Maou
                              args -realfontscale=1.17       (engine options)
                              guide g-senjou-no-maou         (games/g-senjou-no-maou.txt)
                              converted g-senjou-no-maou     (its 3DVN conversion: saves carry over)
                              savename gsst                  (only if it can't be found)
                              saves /path/to/savedata        (another folder to import from)
games/<name>.endings.txt      Kanon - good end = kanon_clear gked.trail_p154
```

An ending's names are numbers in the system save's `sflags` (KAG's `sf`): `kanon_clear` is
`sf.kanon_clear`; `gked.trail_p154` is how often label `*p154` of `gked.ks` was passed (KAG's
read marks; G-Senjou keeps them per scenario file). Any non-zero one ticks the ending.

The same on Android (below). Not yet: Windows (starting a process differs), Continue / Load
from 3DVN's menu (the game's own title screen does that).

## Android (branch `kirikiri-android`)

**On the emulator (Android 16, x86_64 phone image) G-Senjou runs from 3DVN's game list**:
"G-Senjou no Maou (KiriKiri)" in the list, its menu (Play, Endings, Guide, Sync Saves, Import
saves), Play starts the game (logos, title, a new game with its text and music, the
right-click menu, the backlog, the quit question), and quitting it is back in 3DVN's menu,
which reads the endings again (and syncs, with auto sync on) as on the PC. Played twice in a
row; Home during the game, then 3DVN's icon, brings the game back. Not yet tried on a real
device.

Build: the 3DVN app's Gradle build (platform/android/README.md) adds the engine when the
patched sources are present:

```
platform/kirikiri/build_linux.sh --sources     # fetch + patch into build-kirikiri/ (git, python3)
cd platform/android && ./get-deps.sh && ./gradlew assembleDebug
```

The APK then holds `libkrkr.so` (Kirikiri SDL2 on the app's SDL) and `libkagparser.so` for
arm64, armv7 and x86_64 (about 12 MB more per ABI, installed).

Game files: the prepared game folder (`prepare_game.py`) in the app's own `kirikiri/` folder
(or its `3dvn/games/`, next to 3DVN's games), on internal storage or **on a USB drive / SD
card** (each drive has its own app folder, no permission needed; Android 11+ lets only the
app itself write there), with the optional files as on the PC beside it:

    Android/data/io.github.davidgith1.threedvn/files/kirikiri/<name>/              (startup.tjs, system/, ...)
    Android/data/io.github.davidgith1.threedvn/files/kirikiri/<name>.kirikiri.txt  (title, args, guide, ...)
    Android/data/io.github.davidgith1.threedvn/files/kirikiri/<name>.endings.txt
    Android/data/io.github.davidgith1.threedvn/files/kirikiri/g-senjou-no-maou.txt (the guide it names)

Use the PC's `<name>` (`g-senjou-kirikiri`): it names the save folder on the sync server.

**Pack the game for Android** (a USB drive especially): a loose folder of 23,549 files is slow
there (the Shield's NTFS drive takes 12.5 s to list `voice/` alone, 22 s for the whole game),
so lay the asset folders out as archives, as the original game ships them:

```
python3 platform/kirikiri/prepare_game.py gsenjou-kirikiri/ gsenjou-kirikiri-packed/ --pack
```

The input is the prepared folder (or the unpacked archives, as without `--pack`); the output
is a new folder of 533 files (1.7 GB), copied to the drive as `kirikiri/<name>/`:

```
startup.tjs  system/  scenario/  alter/  bland_call/  font/  image/*.tjs   loose (523 files)
video/op_movie.mpg                                                          loose (the movie)
arc/bgimage.xp3 bgm.xp3 evimage.xp3 face.xp3 fgimage.xp3 image.xp3
    others.xp3 rule.xp3 sound.xp3 voice.xp3                                 10 archives
```

Each folder becomes an archive where the game's own scripts open it (`useArchiveIfExists`
in G-Senjou's `#path_setting.tjs`: `System.exePath + "arc/voice.xp3"`; a folder no script
names stays loose). The archives are plain XP3 (files stored, not compressed: they are
compressed images and Ogg already; index zlib-compressed; not encrypted). `scenario/` stays
loose because 3DVN reads `scenario/*.ks` (save sync's read marks), `video/` because the
movie is a loose file in the original too, scripts (`.tjs`, `.ks`) everywhere. The same
folder plays on the PC.

Folders shared through the folder picker (USB drives) hold only `.3vp` / `.txt` games, not
KiriKiri folders (the picker gives files, not paths the engine can read).

The game list lists the `kirikiri/` folders with the others (`VN_GAMES_DIRS`, set by
`ThreeDvnActivity`); Play calls `ThreeDvnActivity.startKiriKiri` through JNI
(source/kirikiri.c) with the game, `-datapath` = `3dvn/saves/kirikiri/<name>/` (as on the PC:
one place, synced) and the `args` line, and waits while the `:kirikiri` process lives
(`kiriKiriRunning`); the activity ends its process when the game ends. 3DVN shown again
while the game still runs (Home, then 3DVN's icon) brings the game back to the front. Import
saves also offers Kirikiri SDL2's own folder on Android, the app's internal `files/` (where
games started without `-datapath`, e.g. by `adb`, saved).

By hand, for tests:

    adb shell am start -n io.github.davidgith1.threedvn/.KiriKiriActivity \
        --es game /storage/<drive>/Android/data/io.github.davidgith1.threedvn/files/kirikiri/<name> \
        [--es datapath FOLDER] [--es args "-realfontscale=1.17"]

`KiriKiriActivity` runs in a process of its own (`:kirikiri`); only games inside the app's
`kirikiri/` or `3dvn/games/` folders are accepted (a game is a program). A `data.xp3` or
`.exe` game is handed over as its folder's link plus the file name (not yet tried on
Android). Voices are optional for a first try (G-Senjou is 1.0 GB without `voice/`, 1.6 GB
with).

How it is wired (platform/android/app/src/main/java/.../KiriKiriActivity.java,
KiriKiriInput.java, app/jni/, patches/krkrsdl2-android.patch):

- the engine lower-cases storage paths and finds each part again by listing folders (each
  folder listed once and kept, `patches/krkrsdl2-storage.patch`: listed again only when a name
  is missing and the folder changed since, e.g. a new save), which
  an app may not do in `/data/app/~~Xy...` or `/storage/1A2B-3C4D`: the game folder, the
  save folder and the font are reached through lower-case links in `files/krkr/` (`game`,
  `data`, `font.ttf`); KAGParser is found through
  `-krkrsdl2_pluginsearchpath` (the native library folder)
- default font: Liberation Serif, bundled in the APK (`assets/kirikiri/`, copied to
  `files/kirikiri-font/`), as on PC; the system's Noto Serif if that fails
- **4K under a 1080p UI** (the Shield: `wm size` physical 3840x2160, override 1920x1080): the
  engine draws into the display's real size (`NativeSizeSurface`, shared with ONScripter; see
  below)
- always landscape; the picture is drawn again on return from the background
- one SDL window on Android: KAG's dialog windows (yes / no, quit) share it, drawn centred
  over the darkened game, as modal windows
- `roundevenf` for 32-bit ARM (missing from Android's libm)
- Back (`SDLK_AC_BACK`) is Esc in a dialog drawn over the main window, else
  `VK_BROWSER_BACK` for the key script (`patches/krkrsdl2-keys.patch`)

Controls:

| Touch | | Remote / controller | |
|---|---|---|---|
| tap | left click | centre, Enter, A | Enter (next line; in a menu: press the focused button) |
| hold, or two-finger tap | right click (G-Senjou: Config) | Back, Menu, B, START | back / menu (below): Config, back out, No |
| drag sideways | left drag (sliders) | Back / SELECT held 1.5 s | the game's quit question |
| swipe down (one or two fingers) | wheel up: opens the backlog, then scrolls back in it | D-pad (or a controller's hat) | arrow keys: the focus moves to the nearest button that way |
| swipe up | wheel down: forward in the backlog, closes it at its end (a new swipe); in the game one step = the next line | X, left shoulder, rewind | wheel up (backlog) |
| touch bar (below) | Skip, Auto, Log, Menu, Q.Save, Q.Load, Quit | Y, play / pause | A (auto mode) |
| | | L3 / R3 (stick buttons); Menu held 0.8 s / play / pause held 0.8 s | F4 quick save / F5 quick load (the game asks first) |
| | | right shoulder / trigger, fast-forward | Ctrl held (skip) |
| | | left trigger, SELECT | F (skip to the next choice) |

**Back / menu** (remote, controller, the touch bar's Menu): Android's Back key goes to the
engine as it is; a yes / no dialog takes it as Esc ("No"), the game window as a right click
where nothing is (the top middle, where G-Senjou's own `first.ks` sends clicks from outside the
picture; `TVP3dvnPadScript` in `src/Builtin3dvn.cpp`). Esc itself is no longer sent: in
G-Senjou Esc is its own "Exit the game?" question (`kag.preProcessKeys` in `afterinit.tjs`),
even with Config open. What the keys do in G-Senjou (checked on the emulator; the logos, the
movie and Config's sub pages from its scripts):

| screen | Back / B / Menu / START | D-pad | centre / A |
|---|---|---|---|
| logos | (nothing) | - | next |
| title | (nothing; hold Back: quit question) | the menu (Start, Load, ...) | choose |
| opening movie | (nothing) | - | skips it (when the game allows) |
| reading | Config | into the button bar (Q.Load ... close): ← enters at the right end, → at the left | next line; on a bar button: press it, then the focus leaves the bar |
| a bar button focused | leaves the bar | the next button | press it |
| text hidden (Delete / the ✕ button) | shows it again | - | shows it again |
| Config | closes it (on a sub page: back) | between its buttons, tabs and colours | press |
| Save / Load | back to the game / title | between slots, page tabs and buttons | save / load the slot |
| backlog | closes it | (its own scrolling) | closes it |
| yes / no dialog (quit, quick load, save, title) | No | Yes / No (the first press focuses Yes) | the focused answer |

The D-pad moves the focus to the nearest focusable button that way (`patches/krkrz-focus.patch`:
the arrow keys in KiriKiri's default key handling were "next / previous in the focus chain"; Tab
still is). G-Senjou's in-game button bar takes only the mouse (`focusable = false`), so its
buttons join the focus chain while the D-pad is on them. Save / Load opened with a key focuses
a slot (the game leaves none after its fade in): on Load the quick save when it is the newest
save (one press of A loads it, after the game's question), else the game's own choice, the
newest save's slot on its page (Save: the same, or the page's first slot). With the mouse or
touch nothing changes. (On Windows `MenuFocus.dll` gives Alt the window's menu bar, nothing
else: a stand-in here.)

Swipes turn the wheel one step per 40 dp the finger moves. In the game KAG takes a step down
as a click, so a swipe up there gives one step only, unless the backlog was opened (a step up,
by a swipe, the Log button or the remote) in the last minute: then it is taken for scrolling the
backlog and every step counts. A swipe is up / down when it moves 1.5 times as far up / down as
sideways; anything else is a left drag as before (the backlog's scrollbar is no longer dragged:
swipe instead).

**Touch bar (phones).** Phones are wider than 16:9 (2400x1080 is 20:9), so the game's picture
has black bars left and right; the game's own buttons, made for a 1280x720 window, are about
5 mm tall there. `KiriKiriTouchBar` puts big buttons into those bars, never over the picture:

| left bar (top to bottom) | sends | right bar | sends |
|---|---|---|---|
| ✕ Quit | the game's quit question (as closing its window) | ≡ Menu | Back (G-Senjou: Config; in a menu: back out; in a dialog: No) |
| Q.Save | F4 (G-Senjou's quick save key) | ▶ Auto | A (auto mode on / off) |
| Q.Load | F5 (quick load; the game asks first) | ▶▶ Skip | held: Ctrl (skips while held); tapped: Ctrl stays down, the button lit, until Skip is tapped again or the game is touched |
| Log | wheel up (opens the backlog; in it, one line back) | | |

(G-Senjou's own S key, "skip to the next stop", only went on a line here, so Skip uses Ctrl:
it skips read and unread text alike, as holding Ctrl on a PC.) The keys are G-Senjou's defaults (`sf.optionKey` in its `init.ks`: F2 save, F3 load, A auto,
F4 quick save, F5 quick load, Backspace backlog, S skip, Ctrl held skip, Delete hide the text,
V replay the voice; changeable in its Config). Other KAG games may bind other keys: leave
those buttons out (below).

**Clicks in auto mode** (all platforms; `TVP3dvnAutoClickScript` in `src/Builtin3dvn.cpp`).
With G-Senjou's Config → Message → "Cancel automode by left click" off (the default), a click,
tap, Enter / space, A or the remote's centre in auto mode completes the line being typed (as
the game does) and, during auto mode's pause after a line or page (or its voice wait), goes on
to the next line or page at once; auto mode stays on. The game itself ignored a click in that
pause, and a click while typing showed the rest of the page at once (KAG ends that "skip to
the click" at a line only outside auto mode; here at every line). With the option on, a click
leaves auto mode, as before. The game's `onPrimaryClick` and `showLineBreak` are wrapped on its
KAG window once it exists; the game's files are not changed. Auto mode off and skipping: unchanged.

The bar keeps clear of the display cutout (a camera hole in a side bar) and, where the bar is
wide enough, of the edge back-gesture strip; a side too narrow takes no buttons and hands them
to the other side. It is dimmed after 4 s unused and lights up when touched; a touch anywhere
in a side bar belongs to the bar (not the game). Where the screen leaves no room beside the
picture (a 16:9 TV, a 16:9 phone) there is no bar; neither without a touch screen (TVs: the
remote / controller mapping above).

A line in the game's `<name>.kirikiri.txt` changes it (Android only; the PC ignores it):

```
touchbar off                                   no bar
touchbar on                                    also without side bars (over the picture's edges)
touchbar quit qsave qload history | menu auto skip    the buttons, left | right (the default)
touchbar on skip auto | menu history           both
```

Names: `skip auto history` (or `log`) `menu qsave qload quit`; without `|` the first half goes
left. For tests: `adb shell am start ... --es touchbar off` (instead of the file's line).

Keys are held for at least 150 ms (KAG reads the key state when it handles a key; a remote's
short press was missed). On Android 13+ a Back *gesture* comes as a callback, so it is back /
menu but cannot be held; held Back works with remotes' and controllers' Back keys. On a phone
the touch bar's Quit button asks the quit question instead. A controller whose D-pad is a hat
(AXIS_HAT_X / Y, e.g. the Shield controller) gives the arrow keys too (SDL opens no controllers
here, so the hat reached nothing before).

The PC's effects, movies (pl_mpeg) and hi-res text are built into `libkrkr.so` too (the
patched `sources.txt`); on the emulator the text is drawn at the screen's resolution. Not yet
checked there: effects and movies one by one, Sync Saves against a server.

**4K TVs (the Shield).** A TV box may run apps at 1080p on a 4K TV and scale the whole screen
up: the Shield gives apps 1920x1080 on its 3840x2160 mode, so the engine's SDL window was
1920x1080, the game's 1280x720 went up 1.5x (smooth; hi-res text on the CPU overlay at 1.5x)
and the system scaled that up again. Now `KiriKiriActivity`'s surface gets buffers of the
display mode's real size when that is larger than the apps' in both directions
(`NativeSizeSurface`, as ONScripter: `SurfaceHolder.setFixedSize` with
`Display.getMode().getPhysicalWidth/Height()`, or the `vendor.display-size` / `sys.display-size`
property on TVs; logcat: `KiriKiri: surface 3840x2160 (apps get 1920x1080)`, SDL's `Window
size: 3840x2160`). The engine reads its output size with `SDL_GetRendererOutputSize` as
before, so at 2160 = 3 x 720 the picture is shown 3x with sharp pixels
(`TVP3dvnSharpScaling`), hi-res text is drawn at 3x on the GPU overlay (whole multiples) and GPU
transitions are scaled the same way. Touch and mouse positions (the view's, 1080p) are scaled
to the buffer (`KiriKiriInput` hands its taps / drags to SDL through
`NativeSizeSurface.toBufferX/Y`); the touch bar works in view pixels as before (a 16:9 TV has
none); the remote / controller keys are unchanged. 1080p TVs and phones are left as they were.

**Back to 1080p**: `-native4k=no` in the game's `args` line (e.g. `args -realfontscale=1.17
-native4k=no` in `<name>.kirikiri.txt`, or `am start ... --es args "-native4k=no"`) keeps the
apps' size (the TV box upscales, as before), in case 4K is too slow on a device. The engine
ignores the option.

Cost (emulator, Android 14 x86_64, `profile_android.sh`, the same 116 s run): with the host GPU
the main thread spends the same at 4K and 1080p (present 140 / 148 ms/s, ~10 ms a picture: the
GPU work is the host's). Under SwiftShader (`-gpu swiftshader_indirect`, software GL: a stand-in
for a fill-bound GPU) 4K costs: present 300 ms/s at 4K vs 189 at 1080p, work per picture 74 vs
34 ms, reading (g01.ks) 13.1 vs 15.6 fps. `patches/krkrsdl2-clear.patch` then clears the screen
with `glClear` instead of drawing a black rectangle over it (twice a frame with hi-res text):
4K 258 ms/s, 69 ms a picture. What is left is the picture itself (3840x2160 drawn from the
1280x720 texture each frame) plus G and the text overlay over the text box. GPU memory at 4K:
the window's buffers (3 x 33 MB, the system's), the hi-res overlay's render target (33 MB) and
a scratch target of the same size when two text layers show (G-Senjou's history over the text);
G and the masks are game-size (3.7 MB each). On the Shield (Tegra X1, 25.6 GB/s shared with the
CPU) a 4K frame reads and writes ~200 MB: about 12 GB/s at 60 presents a second, only while the
picture changes (typing, fades; the idle loop draws nothing otherwise). Not yet measured there.

Checked in the emulator (December 2026; an Android 14 x86_64 AVD with a 3840x2160 screen and
`wm size 1920x1080`, the Shield's setup; screenshots at the screen's real size with `adb emu
screenrecord screenshot`): title, Config (by tap), a new game, the prologue, history (rewind),
face pages with speaker-coloured text, the quit question (Back held; No by tap), quick save
(Menu held) and quick load (play / pause held, Yes by D-pad), skip, the opening movie's end;
no misplaced or cut text at 3x. With `-native4k=no`: window 1920x1080 as before. A 1920x1080
AVD: no fixed size, window 1920x1080, taps as before. On the Shield, check: logcat shows the
4K surface; text sharp; fades, transitions and the movie smooth (`-krkrprof=5`, present ms/s);
otherwise `-native4k=no`.

Limits / to do on Android: dialogs show white where the Windows game window was transparent
(layered window corners); a D-pad press on the title only focuses a button first (KAG); the
first start with an empty save folder waits on the logo for a tap. Before a real Shield
(arm64, Android 11, games on its USB drive): install the debug APK there and copy the game to
the drive's `Android/data/io.github.davidgith1.threedvn/files/kirikiri/`; check speed (hi-res
text, effects, movies on a Tegra X1), the remote / controller through the whole game (title,
menus, quit question), Home / back with the remote, Sync Saves against the server, and the
voices (1.6 GB on the drive).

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
  narration and speaker-coloured text, menus, dialogs and history over the text; 3x (4K) and a
  4K window of another size too. `copyRect` and `stretchCopy` from text layers aren't followed
  (logged; shown scaled).
- ARM (Android): KiriKiri's pixel routines there are the C ones (x86 uses SSE2). Before
  `patches/krkrz-psalpha.patch` (see "Drawing speed on ARM") their Photoshop-style blends
  returned alpha 0, so G-Senjou's speaker tint (omPsMultiplicative over the line layer's
  add-alpha text) left white with alpha 0, which the add-alpha layer still showed as added light
  (and the text had no dark shadow). The overlay still keeps such pixels. Also, the C add-alpha
  blend darkens pixels under a transparent source by a level (`d * 255 >> 8`): KAG's line layer,
  blended in, does that to the bottom of the line above, so a blend is applied to the
  destination's other runs as well (else they failed verification and the old lines turned
  scaled, from the third line of a page on). Test the ARM path on PC with
  `-cpusse2=no -cpusse=no -cpummx=no -cpussse3=no`.
- Debugging: `KRKR_HIRES_DUMP=DIR` checks each frame that the text-free picture differs from the
  game's only where text was drawn (logs "hires BAD" and writes PPMs otherwise);
  `KRKR_HIRES_NOOV=1` shows the text-free picture without the text. `KRKR_FRAME_DUMP=DIR` writes
  every changed frame as drawn on the window (PPM, `NNNNN_<ms>_<on|off>.ppm`; limit it with
  `KRKR_FRAME_DUMP_RECT=x,y,w,h` and `KRKR_FRAME_DUMP_TIME=from,to` in ms): crop the old lines and
  diff consecutive frames to see text jump. With `KRKR_HIRES_DEBUG`, runs forgotten other than by
  a clear are logged ("hires forget"), and line blends ("hires blend"); `KRKR_HIRES_TRACE=1` logs
  each present's state. krkr bitmaps are bottom-up:
  read them row by row with `GetScanLine`, never with a pitch from one row.
- Speed: a present compares the runs (each change gives a run a new serial), layers, places and the
  game's picture in U with last time's: nothing changed -> only G is uploaded again; only runs
  added/changed/removed or the picture changed in part -> G, the mask and the overlay are redone
  only there (D); the window is drawn once per frame (Linux/Android draw every frame whole) and
  the overlay only where it has text. `KRKR_HIRES_PROF=1` logs per-phase ms every 2 s (also with
  `-hirestext=no`); `KRKR_HIRES_DUMP` also checks each partial present against a whole one.
  Untracked: a change of the layers under the text wholly hidden under opaque text pixels.
  Cheaper on ARM (branch `kirikiri-hiresarm`): the game's picture is compared with the last one
  only in the window's changed rectangle (`krkrsdl2-upload.patch` hands it over), text layers not
  shown are verified only when shown again (a hidden history page's text box was compared every
  present), G is redone and uploaded only where text is or was covered (G-Senjou's music title
  has a layer above it: all of U went up every frame), the masks / covered map are compared and
  reset only where they can change. PC, C routines, 2x, perf over 100 s of play: hi-res present
  2.54 % -> 1.54 % of the process (memcmp in it 0.79 -> 0.12 %), main thread 6.9 -> 6.0 %.
- A text layer fading by its own opacity (G-Senjou's music title) stays hi-res: the covered-text
  test composes the text layers' chains at full opacity (else the fade counted as covered and the
  text switched to the game's scaled glyphs on the first fade frame). While the box slides in,
  the scene's transition caches its parent: shown scaled then, hi-res from the end of the slide.
- The overlay on the GPU (whole multiples: 2x, 3x; render targets and custom blend modes): each
  run's picture is a texture of its own, uploaded once (premultiplied); G has a texture of its own
  (the window's texture keeps the game's picture: nothing put back, nothing uploaded when nothing
  changed) and only its changed part is uploaded; the mask is a game-size texture per text layer
  (alpha 255 where that layer's text shows, so a layer over another's text still hides it). When
  something changed, a screen-size render target is drawn again: per layer its runs (into a scratch
  target for the second and later layers), times its mask (blend: destination times source
  alpha), over the overlay. Every frame the window gets the picture, G over U, then the overlay.
  The CPU no longer composes or uploads a screen-size overlay. Same pixels as the CPU overlay
  except where two runs' pixels overlap (the GPU rounds the blend, the CPU truncated): +-1 in a
  few dozen pixels a page. `KRKR_HIRES_CPUOV=1` keeps the CPU overlay (also used at other scales,
  and when a texture can't be made). The text-free pixels are swapped into the text layers only
  where the present composes (a typed character's box, not the whole text box).
  `KRKR_HIRES_SLOW=MS` logs every present over MS ms with its phases ("hires slow") and every
  run drawn at the screen's scale ("hires render": size, items, ms). PC, C routines, 3x, typing
  the first pages: the slowest presents were 13-16 ms (the CPU overlay composed again whole),
  now at most ~6 ms (a line blended into the message layer drawn at 3x, ~2 ms; a blend added to
  the line above is drawn over its picture, not the whole line again). On PC under Xvfb the
  overlay's GPU steps run in llvmpipe (software) and show as uploadOv.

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

## Log and profiler (`src/Profile3dvn.cpp`)

Both are **off by default**: the engine's log (every KAG tag and macro, hundreds of lines a
second) went to logcat line by line on Android and cost CPU. Errors and the few "important"
lines (start-up, options) are still printed; script exceptions are in the log, so turn it on
when a game fails to start.

| | PC | Android |
|---|---|---|
| engine log | `KRKR_LOG=1`, or `-krkrlog=yes` (stderr) | `-krkrlog=yes` in the args (logcat, tag `SDL/APP`) |
| profiler | `KRKR_PROF=1` (every 5 s) or `=N` (every N s), or `-krkrprof=yes` / `=N` (stderr) | `-krkrprof=yes` / `=N` in the args (logcat, tag `krkrprof`) |

"The args": the `args` line of the game's `<name>.kirikiri.txt` (both PC and Android, e.g.
`args -realfontscale=1.17 -krkrprof=5`), or by hand `am start ... --es args "-krkrprof=5"`
(KiriKiriActivity turns these options into the environment variables before the engine
loads). `KRKR_PROF_SLOW=MS` changes the slow pass limit (50 ms).

Every period one line: fps (pictures presented), main loop passes, the main loop's work per
picture and its longest pass, main thread busy %, process / main thread CPU %, then **ms per
second** of each phase on the main thread (each phase's own time; 1000 = a whole core):
`events` (SDL events, timers, TJS / KAG script: all not below), `text` (Layer.drawText:
glyphs into the message layer), `compose` (layer composition,
LayerManager::UpdateToDrawDevice), `trans` (transition handlers), `upload`
(SDL_UpdateTexture), `present` (drawing to the screen, hi-res text included; its own phases
follow under `hires`), `image` (image loads that missed the cache, with their count), `sound`
and `movie` decoding (`+bg`: on other threads), and KAG's scenario, line and label. A pass
over 50 ms gets a `prof slow` line with its phases, the images it loaded and the main
thread's CPU time in it (far below the pass's time: it waited, on a lock or the disk).

    (3DVN) prof: t=25s fps=71.0 presents=355 loops=184667 work/frame=10.7 maxpass=109.9 busy=76% cpu=267% main=49% | ms/s: events=193.4 text=0.0 compose=151.2 trans=12.3 upload=24.2 present=352.5 image=23.8(3) sound=0.0+bg0.0 movie=0.0+bg0.0 bgimage=0.0(0) | hires ms/s: compose=23.9 mask=5.2 uploadG=6.9 overlay=7.5 uploadOv=1.9 | at g01.ks:12 *p1
    (3DVN) prof slow: 109.9 ms (CPU 104.2) at g01.ks:8 *start_game | events=9.8 compose=3.6 upload=0.3 present=2.7 image=93.6 | game_frame_novel 43.6 ev_other_09a 50.1

Measuring:

- Android: `platform/kirikiri/tests/profile_android.sh SERIAL [-g GAMEDIR] [-o DIR]` starts
  the game in the installed app with the profiler on (args from the game's `.kirikiri.txt`
  plus `-krkrprof=5`), taps through the logos to the title, starts a new game, reads 12
  lines, opens and closes the menu and the backlog, clicks fast, idles, and writes
  `report.txt` (per phase averages, CPU, fps, per scenario file, the slowest passes),
  `prof.txt` and `logcat.txt`. It installs and pushes nothing; it force-stops the app before
  and after (`-k` keeps it running); saves go to the app's internal `files/` (no
  `-datapath`). Game files pushed by `adb` into `Android/data/<app>/files/` need
  `chmod -R a+rX` there (else the app can't read them: "Cannot find storage startup.tjs").
- PC: `KRKR_PROF=5` with the game; `tests/profile_report.sh console.log` makes the same report.

## Main loop: waiting instead of spinning (`patches/krkrsdl2-idle.patch`)

Kirikiri calls the *continuous handlers* (KAG's animations and `[wait]`-like loops, layer
moves, transitions, G-Senjou's music-title box: everything registered with
`System.addContinuousHandler`) on every main loop pass, and the loop did not wait at all while
one was registered: up to 100,000 passes a second on PC (a whole core), 35,000 on the Shield,
for a screen that shows 60 pictures. Now they are called at most once per display frame (the
display's refresh rate; vsync paces the presents anyway) and the loop waits for events in
between (`SDL_WaitEventTimeout` until they are due; input and timers still wake it at once).
The handlers go by the tick they are given, so durations do not change (a transition ends on
the first frame after its time, as with vsync before). `-krkrfps=N` / `KRKR_FPS=N` sets the rate,
`-krkrfps=no` (or 0) brings back the old spin (to compare).

On Android SDL has no real event wait (`SDL_WaitEvent` polls every 1 ms: a thousand wake-ups
a second while the game only waits for a tap); there the loop waits on a semaphore that an
SDL event watch posts for every event pushed (touches and keys from the Java side, the
engine's timers, pause / resume), pumping at least every 100 ms all the same.

Only the changed part of the picture goes to the GPU (`patches/krkrsdl2-upload.patch`): the
window's update rectangle was never cleared, so every present uploaded the whole picture
(2 ms a frame on the Shield, for a blinking click-wait glyph or one more typed character).

## Plan

1. **PC prototype**: build krkrsdl2 on Linux, run the test games unmodified, list what fails.
2. **Built-in plugins**: Vorbis first (most games), then extrans and MP3, mapped from the
   plugin names games link.
3. **3DVN integration (PC)**: the game list shows KiriKiri games (a folder or archive with a
   KiriKiri `.exe` or `data.xp3`) and starts them in the KiriKiri engine; guides and the
   endings checklist from 3DVN. *Done on Linux (above); Windows still to do.*
4. **Android**: the KiriKiri engine as a second native library in the 3DVN app (one SDL),
   an activity of its own; games from the same folders (USB drives included); remote and
   controller mapped to KiriKiri's keys and mouse.  *Runs on the emulator (see Android above).*
5. **Save sync**: KiriKiri keeps its saves as files (`savedata/`): sync that folder per game
   through the existing sync server.  *Done on PC (below), with saves carried to and from
   the 3DVN conversion of G-Senjou, and its endings, read text and CG unlocks shared.*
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
(the game flags, `f`: `flag_tubaki`, `flag_kanon`, `badflag_kanon`, ...; G-Senjou keeps
the time saved in `core.storeTime`, ms since 1970), `"history"` (the backlog) and `"id"` (the game's `saveDataID`, a GUID).
KAG saves only at "saveable" labels (`*p20|`): loading restarts the scenario at that label
with the saved layers, sounds and flags.

`source/kirikiri.c` reads all of these (`kirikiri_read_save`, `kirikiri_save_number`);
`source/kirikiri_save.c` reads them into a tree, writes them back (as plain UTF-16 text with
a byte order mark, which KiriKiri reads like its own encodings), merges and imports them.

## Save sync (PC)

The engine-independent part of this sync is shared with ONScripter games ("engine saves" in
`source/main.c`: `EngineSaves`, one adapter per engine; platform/onscripter/README.md "Save
sync"): the save folder `saves/<engine>/<name>/`, the server's `/3dvn/<engine>/<name>/`, the
review, copying slots whole, the sync around Play and after the engine exits. **Play with an
empty save folder** first imports the game's own saves (its `savedata/` or the `saves FOLDER`
of its `.kirikiri.txt`), as Import saves does, and says so for a moment ("Imported 2 saves
from the game folder") before the engine starts.

### (a) KiriKiri saves through the sync server

**Sync Saves** in a KiriKiri game's menu, and around **Play** when auto sync is on (before
the engine starts, and when it exits; nothing while it runs: it rewrites `sc` / `su` when
it quits), syncs `saves/kirikiri/<name>/` with `/3dvn/kirikiri/<name>/` on the server in
`sync-server/`, with 3DVN's review screen (Pull / Push / Newest of each):

- **Slots** (`<dataName><n>.bmp|.kdt|.ksd`): whole files. The newer one by the time in the
  save (`core.storeTime`, or `user.storeTime`), else the bookmark's date in `sc.ksd`. The
  review lists them by the game's slot number (G-Senjou's quick save is 174).
- **`su.ksd`** (system flags): merged both ways. Dictionaries by key from both sides; a
  number in a nested dictionary (G-Senjou's read marks per scenario: pass counts) is the
  larger; a top-level number that is 0 / void on one side takes the other's (an ending or
  unlock seen on either side stays seen); otherwise this computer's value (volumes,
  colours, key settings stay per computer). `newest_save` (G-Senjou's Continue) is pointed
  at each side's newest slot.
- **`sc.ksd`** (settings, bookmark list): each side keeps its own settings and takes the
  bookmark entries (`bookMark*[n]`) of every slot it received from the other side.
- Both are written as plain UTF-16 text; replaced files keep a `.bak` (here and on the
  server). When nothing differs, the review is skipped (the flags are still merged).

Tests: `tests/test_kirikiri_save.c` (reader / writer, encodings, merge, bookmarks; give it
copies of real saves to round-trip, `--import SOURCE WORK` for the importer).

### (b) Continue a save on the other side (KiriKiri G-Senjou <-> converted G-Senjou)

With `converted <name>` in `<name>.kirikiri.txt` (the 3DVN conversion, listed in 3DVN's game
list on the same PC: a folder or `.3vp`), the review has a **3DVN** row: the newest
KiriKiri save (here or on the server) against the converted game's resume
(`saves/<converted>_resume.3vsav`, here or on the server). All conversion runs on the PC,
in the sync step; the consoles just sync and Continue as usual.

**KiriKiri -> 3DVN** (KiriKiri newer; Push or Newest): the newest slot's
`core.mainConductor` (`storageName` "g01.ks", `curLabel` "*p20", `curLine`) and its flags
become the converted game's resume, written here and uploaded:

1. The label is found in `scenario/<storage>` of the KiriKiri game folder: loose (a prepared
   folder), else read from the game's archives as the game finds it (`patch2.xp3` >
   `patch.xp3` > `data.xp3`, G-Senjou's Steam folder: `source/xp3.c`, which reads the XP3
   index, stored and zlib segments and the Steam release's checksum XOR); nearest `curLine`
   when a label repeats.
2. The scenario is read the way `tools/import_gsenjou.py` reads it (text split at
   `[l]` / `[wvl]` / `[np]` / `[nm]`, untranslated lines dropped) and the first line after
   the label is looked up in `ch/<storage>.3vs` by its text (`gs_find_say`'s comparison; a
   long line split into sentences matches by its first one), confirmed by the next five
   lines following in the same order; ties go to the nearer relative position.
3. The 3DVN save: the chapter replayed from its start to that line (choices: the first
   option, or the next if that never gets there) for the background, sprites, music and
   the backlog; variables from the existing resume (`nonero`: adult scenes or not), then
   the KAG flags `user.flag_*` / `user.badflag_*` (the same names in the conversion); the
   time saved is the slot's. Its script fingerprint is 0, so 3DVN finds the line by its text
   when loading (as for a save from another version of the game).

Checked on all 83 chapters (`tests/test_kirikiri_bridge.c`): of 34708 saveable labels,
34639 (99.8%) are found, and 34550 of those (99.7%) map back to the same label (below). Not found:
labels whose page has no translated text, the end of a chapter. (When a line occurs twice
close together, the candidate whose next lines follow most closely wins; the spaced
`[ font italic="true" ]` tags are dropped as `gsenjou-tools/fix_leaked_commands.py` does.)
From G-Senjou's Steam folder (the scenario read from its archives, with `patch2.xp3`'s longer
chapters) against a conversion of the same copy (`steam-build-v2`): 34854 of 34923 labels
found, 34767 map back; all 83 chapters pass.

**3DVN -> KiriKiri** (3DVN resume newer; Pull or Newest): a start request.

1. The resume's chapter (`_script` "ch/g23" -> `g23.ks`) and its line on screen (at a
   choice: the backlog's last), with the backlog's lines before it, are looked up in the
   scenario; the saveable label (`*pNN|`) before that line is where KAG continues (KAG can
   only restart at a label: the player may see a few lines again).
2. `3dvn-start.ks` is written into the save folder: G-Senjou's own new-game set-up
   (`@full_clear`, `@call storage="gameinit.ks"`, as its chapter select does), the flags
   (`f.flag_* = ...`), `@black`, the display mode, BGM and the last `@bg` / `@ev` the
   scenario had before the label, `@show`, then `@jump storage=... target=...`.
3. On the next Play, 3DVN's TJS prelude (`src/Builtin3dvn.cpp`) waits until the game sits
   on `title.ks` waiting for the player, then `kag.process()`es that file. 3DVN moves it
   to `.bak` when the engine exits; `3dvn-bridge.txt` remembers which resume was used, so
   it is not offered again.

**Limits**: G-Senjou only (the importer's text rules, the start request's set-up macros and
`title.ks`); the scenario files loose or in unprotected / Steam-XOR archives (not CxDec); only the newest save
and the 3DVN resume are carried, not every slot; sprites, effects, voices and the BGM's
position are not carried to KiriKiri (the scene's next commands set them); a 3DVN save in
the middle of a label goes back to the label; a 3DVN save on a choice menu restarts at the
label before the choice.

Verified end to end on Linux (Xvfb in podman, local sync server): G-Senjou's slot 0 at
`*p20` -> 3DVN Continue shows "Breakfast is always milk with toast." over the same
background; 3DVN played on to "Now, it's time for school." -> KiriKiri opened there (`*p23`,
same background); a quick save there at "Well, I'm ready to go." -> 3DVN Continue at that
line.

### (c) Endings, read text and unlocks shared with the conversion

The same sync (Sync Saves, or the auto sync around Play; with a server and a `converted`
game, as in (b)) also merges what was seen in either game, both ways, after the system flags
are merged: first the converted game's `saves/<converted>.3vglobal` (endings) and
`settings/<converted>.3vread` (read lines) are merged with the server's copies (as its own
sync does), then each side gets what only the other has seen, written here and on the
server (`su.ksd` too). Nothing is ever taken away (flags are only set, counts only raised,
read bits only added), so a round trip loses nothing and running it again changes nothing.
`kirikiri_share_progress` in `source/kirikiri_bridge.c`; `bridge_share_progress` in main.c.

- **Endings**: the two endings lists (`games/<name>.endings.txt`, else the game's own
  `endings.txt`) are paired by the ending's name ("Kanon - good end"; case ignored). Seen in
  KiriKiri (any of its flags non-zero: `kanon_clear`, `gked.trail_p154`) and not in 3DVN:
  the converted ending's first global is set (`g_end_gked 1`). Seen in 3DVN (any of its
  globals) and not in KiriKiri: every KiriKiri flag of that ending is set (`sf.kanon_clear`,
  and the label `gked.trail_p154` read). So G-Senjou's title music, `t_bg2` and, with
  Haru's true end (`game_clear`), its Sound mode and Chapter Jump unlock from a 3DVN ending.
- **Read text**, at label granularity. Every label of a scenario (KAG's read-mark name:
  `*p20` is `sf.g01.trail_p20`; the n-th label of a repeated name `p100:n`, as KAG names
  them) gets its lines in the converted chapter `ch/<scenario>.3vs`: from where the label is
  found (as in (b)) to the next found label, cut after the label's own last line (each of its
  text lines followed within the next 8, then the pieces of a split line and lines without
  words; the conversion appends the scenes a chapter calls after its end). A label without
  translated text of its own has no lines. 3DVN records a line as read at the instruction
  after it.
  - KiriKiri -> 3DVN: a label passed at least once (count > 0) marks all its lines read.
  - 3DVN -> KiriKiri: a label is read when **all** its lines are read in 3DVN (KAG itself
    counts a label only when it is left; a label read half-way stays unread); a label with
    no lines of its own is read when the next label that has some is. It gets count 1.
  Checked on all 83 chapters (`tests/test_kirikiri_share.c`): 33348 of 34763 labels have
  lines, 41429 of the 41706 lines of the chapters' own text (99.3%) belong to a label,
  none out of order; reading all of g01 in 3DVN marks every label with lines (891 of 893)
  and gives back all 924 lines.
- **CG / gallery unlocks**: G-Senjou's CG mode shows a picture when `sf[<image>]` is set,
  which KAG's `simg` (behind `@bg`, `@ev`, `@addimg`, `@strans`, `@simg`, `@bg_mosaic`,
  `@ev_mosaic`) sets for every image shown. For each label that becomes read from 3DVN, the
  images its part of the scenario shows are set too (`ev_kanon_01` once g02 is read in
  3DVN). The converted game's Extras gallery shows every picture in `gallery/thumbs`
  without unlocks, so nothing needs carrying that way: KiriKiri's own image flags stay in
  its `su.ksd` (merged, never cleared), and pictures seen in 3DVN reach KiriKiri through
  the read labels. Sound mode and Chapter Jump unlock with `game_clear` (an ending, above);
  this release has no scene replay (its button is commented out in `ex_cg.ks`).

**Limits**: G-Senjou only (its read-mark layout `sf.<scenario>.trail_<label>`, its image
macros, scenario files loose in the game folder); only with a sync server (not Import
saves); KiriKiri needs a system save first (after its first run); 3DVN -> KiriKiri images
come from the scenario text, so pictures shown by script code (`&` expressions) or in a label
without text of its own whose next label is unread are not set; the adult scenes the
conversion adds (the unrated patch's `g?h*.ks`, not in this release's scenario folder) have
no KiriKiri labels, so they are not shared; a few labels are not found (above) and are not
shared; other `sf` flags (`show_next_chapter`, `op_movie`, `h3_mizuha`, settings) stay
KiriKiri's own.

Verified end to end on Linux (podman, local sync server, copies of real saves): 3DVN with
`g_end_gted` and all of g02 read -> Sync -> KiriKiri's `su.ksd` (here and on the server) got
`tubaki_clear`, 873 labels and 17 images, and its CG mode shows `ev_kanon_01` (blank before);
then KiriKiri flags `kanon_clear` and 120 labels of g03 -> Sync -> 3DVN's Endings list ticks
"Kanon - good end" and 122 lines of g03 are read.

## Drawing speed on ARM (`src/Neon3dvn.cpp`)

KiriKiri composes every frame on the CPU. On x86 Kirikiri SDL2 uses its SSE2 routines; on
Android ARM it ran the plain C ones (`visual/gl/blend_function.cpp`, `visual/tvpgl.c`).
`src/Neon3dvn.cpp` replaces the ones G-Senjou spends its drawing time in with NEON versions
(arm64 and 32-bit ARM), hooked in after `TVPGL_SSE2_Init`: `TVPAlphaBlend` (+`_HDA`, `_o`,
`_HDA_o`), `TVPAdditiveAlphaBlend` (+`_HDA`, `_o`, `_HDA_o`, `_a`), `TVPConstAlphaBlend`
and `_SD` (crossfades), `TVPUnivTransBlend` and `_switch` (rule transitions). They give the
same pixels as the C, bit for bit:

    platform/kirikiri/test/neon_test.sh          # C against NEON, arm64 + armv7 under qemu-user
    platform/kirikiri/test/neon_test.sh bench 20 # also ms per 1280x720 frame (qemu: not representative)

(Android NDK + qemu-aarch64-static / qemu-arm-static; the armv7 run goes into a podman
container.) On a device: `adb push build-kirikiri/neon_test/neon_test-aarch64 /data/local/tmp/`,
then `adb shell /data/local/tmp/neon_test-aarch64 bench 20`.

The C routines themselves (`patches/krkrz-psalpha.patch`): Kirikiri Z's C versions of the
alpha blend (`bmAlpha`, the source's alpha ignoring the destination's), add-alpha, crossfade,
rule transition, stretched / affine blends, multiply / screen and all Photoshop-style blends
(`omPs*`) returned alpha 0 (add-alpha: the source's), where KiriKiri 2's MMX versions (what
Windows ran) and Kirikiri Z's SSE2 ones blend the destination alpha like a colour. G-Senjou
loads a sprite with a face (`*.pos`) as the body plus `operateRect` of the face image, before the
layer gets its alpha type: on ARM that rectangle came out with alpha 0, a transparent hole where
the face is (the Shield, school entrance). Now: alpha as MMX / SSE2 (an opaque source pixel of
`TVPAlphaBlend` copied, as MMX), the Photoshop-style blends computed as the MMX / SSE2 ones
(7-bit source alpha, every channel in 16 bits: same pixels as SSE2), and `TVPScreenBlend_o`
no longer inverted. Checked on PC against SSE2 (all 150 blend routines of `tvpgl.h` taking a
source line: the Photoshop ones, multiply, screen, crossfade, rule transitions the same pixel
for pixel; alpha blend, add-alpha differ by 1-2 in colour as before, and SSE2's own `_d` / `_a`
variants by rounding), and in the game: G-Senjou's first scenes with `-cpusse2=no ...` and
`-hirestext=no` give the same screenshots as SSE2, the face is there, the speaker-coloured text
has its shadow. `src/Neon3dvn.cpp` follows (same pixels as the new C, `neon_test.sh`).

Second round (branch `kirikiri-neon2`), from a profile of what was still C on the ARM path (PC,
`-cpusse2=no -cpusse=no -cpummx=no -cpussse3=no`, 2560x1440, perf `cpu-clock:u`; helpers in
`build-kirikiri/t/`: `goperf.sh "STEPS"` records, `report.sh` lists the engine's symbols).
Shares of the engine binary's own samples (the rest of the process is Mesa's software GL):

| routine | text pages, save / load / config / backlog | sprites (g01 *p103) | title |
|---|---|---|---|
| alpha blend, add-alpha (+`_o`, `_a`), crossfade (NEON already) | 54 % | 33 % | 26 % |
| `tTVP3dvnHires::Impl::Present` (3DVN's hi-res text, C++) | 7.8 % | - | - |
| `TVPAlphaBlend_d` (alpha onto alpha: thumbnails, menus) | 4.9 % | - | - |
| `TVPInterpStretchCopy` (bilinear stretch) | 1.8 % | 9.2 % | 18 % |
| `TVPStretchCopy` (nearest) | 0.9 % | 0.3 % | - |
| `TVPFillARGB` (clang already vectorizes it) | 0.8 % | 3.5 % | 6.4 % |
| `TVPPsMulBlend` (speaker tint) | 0.75 % | 0.95 % | - |
| `TVPApplyColorMap_a` (glyphs into the message layer) | 0.4 % | - | - |
| TLG5 decode / compose (compose: NEON already, `Tlg3dvn.cpp`) | 1.3 % | 3.6 % | 6.2 % |

Now NEON as well (same pixels as the patched C, `neon_test.sh`: 77,236 cases on arm64 and
armv7): `TVPAlphaBlend_d` / `_do` (the 64K opacity tables still looked up per pixel, indexes made
16 at a time), every Photoshop-style blend without a table (`TVPPs{Alpha,Add,Sub,Mul,Screen,
Overlay,HardLight,Lighten,Darken,Diff,Exclusion}Blend` + `_HDA`, `_o`, `_HDA_o`; soft light,
colour dodge / burn and the Photoshop 5 ones stay C), the glyph colour maps
(`TVPApplyColorMap` / `65` + `_HDA`, `_a`, `_o`, `_HDA_o`, `_ao`; a 65-level block with
coverage over 64 goes through the C formulas) and `TVPInterpStretchCopy`.

Executed instructions per 1280-pixel row (arm64, `neon_test.sh count NAME...`: qemu
`-one-insn-per-tb -d nochain,exec`, (3 calls - 1 call) / 2), C -O2 -> NEON:

| routine | C | NEON |
|---|---|---|
| `TVPAlphaBlend_d` / `_do` | 29463 / 30746 | 9388 / 9556 |
| `TVPPsMulBlend` / `_HDA_o` | 17309 / 14753 | 5224 / 4351 |
| `TVPPsScreenBlend_o` / `TVPPsOverlayBlend` | 17952 / 25311 | 6035 / 10349 |
| `TVPApplyColorMap_a` / `65_a` | 13582 / 14624 | 3325 / 4378 |
| `TVPApplyColorMap` / `65_HDA_o` | 4529 / 6543 | 2440 / 4060 |
| `TVPInterpStretchCopy` | 57631 | 22456 |
| (`TVPAlphaBlend`, first round, same counting) | 7068 | 3705 |

(The first round's figures below were counted differently; this way `TVPAlphaBlend` is
7068 -> 3705.) Left C on ARM: `TVPStretchCopy` (a gather), TLG5's LZSS, and the hi-res text's
own loops in `Present` (diff / mask / covered-pixel byte loops, ~8 % of the engine on PC; the
Shield's `hires mask` phase, ~9 ms/s).

Executed instructions per 1280-pixel row, arm64 (qemu, `neon_test calls`): alpha blend 6105
(C -O2, which clang already vectorizes) -> 2423 (NEON), at -O0 94766; add-alpha 8987 -> 1542;
crossfade 5793 -> 2435; rule transition 19864 -> 3679. The debug APK used to build all native
code but 3DVN's own -O0 (the NDK's Debug flags have no -O): `app/jni/CMakeLists.txt` adds -O2.

Where G-Senjou's engine time goes (PC, C routines forced with `-cpusse2=no`, perf, 3 minutes
of play at 2560x1440 with hi-res text): crossfade 12 %, alpha blend 10 + 3 %, add-alpha
10 + 5 %, rule transitions 2-3 %, bilinear stretch 0.7 %; besides drawing:
`tFreeTypeFace::EnsureGlyphMetricsCache` 11 % and `TJS_strcpy_maxlen` / `TJS_strlen` 9 %.
Both are fixed, and they were most of the delay of a click that shows the rest of a page:

- `patches/kagparser.patch`: G-Senjou's English word wrapping (`MainWindow.tjs`) reads
  `conductor.curLineStr[i]` for every character of the scenario line for every character it
  shows, and KAGParser copied the whole line (up to ~650 characters) on every read: showing a
  page was cubic in its length (the string copies). The getter now returns one string per line.
- `patches/krkrz-fontcache.patch`: the game switches between two font names for every
  character, and each switch made a new FreeType face, which filled a 65,535-entry metrics
  table (~6.5 MB) per height. The rasterizer now keeps the faces of the last 8 fonts, skips
  applying a font a bitmap already has, and builds the metrics in pages of 256 characters.

A click while text types, PC with the C routines, 4K, the passes that draw the rest of the
page: 137.7 / 72.7 / 45.4 / 59.1 / 123.3 ms before, 28.2 / 20.3 ms and the rest under 15 ms
after (screenshots pixel-identical where the text is). Measure: `KRKR_PROF=1
KRKR_PROF_SLOW=8`, the `prof slow` lines of the click passes (`events=`: script, the wrapping
included).

## Start-up on slow storage (the notice screen)

G-Senjou's black "This is a work of fiction" notice stays while `first.ks` `@call`s ~20 system
scripts; `staffroll.ks *staffroll_skip` loads 64 menu images in one pass. On the Shield (release
b7f8535, packed game on the USB drive) that pass took 8.0 s, of which 6.5 s image loads at
~100 ms each whatever their size, and 7.0 s went by before the first frame. The cause was not
decoding but file-system calls: Android 11 puts app storage behind FUSE (~2-3 ms a call there),
and the engine made ~45 per image:

- every image is looked for under ~20 names that are not there (each extension the engine knows,
  `_p` / `_m` companion images, `_on` / `_over` button states) in the game folder before the
  auto path table: a `stat` of the name plus a `stat` of the folder (is the kept listing current?);
- the auto path table was rebuilt 15 times at start, listing ~50 folders the packed game lacks
  (`opendir` each time) and going through all 23,548 archive names again each time;
- an archive member's reads came with ~200 seeks to where the file already was.

Fixes (each its own patch, same behaviour; screenshots of title, load, config, first page, save
and a saved slot identical before/after, the auto path table checked equal to a full rebuild):

| patch | what |
|---|---|
| `krkrsdl2-lookups.patch` | a name missing from a kept folder listing (or under a folder known missing) is missing without a system call; whether a folder changed is asked at most once a second; files and folders the engine writes, removes or creates drop their folder's listing |
| `krkrsdl2-filepos.patch` | a file read from knows its position: seeks to it are not system calls |
| `krkrz-autopath.patch` | auto paths added (or added again) extend the table instead of rebuilding it, after checking that its folders list the same files |
| `krkrsdl2-tlg.patch` + `src/Tlg3dvn.cpp` | TLG5 (all of G-Senjou's images) without SSE2: LZSS 8 literals / 8 match bytes at a time, NEON colour composing; same bytes (`test/tlg_test.sh` on random data and the game's images, x86-64 / arm64 / armv7 under qemu: menu images decompress 314 -> 204 ms, compose 199 -> 120 ms in qemu arm64) |

Measured on the PC, packed game, ARM code path (`-cpusse2=no -cpusse=no -cpummx=no
-cpussse3=no`), with `tests/slowfs/slowfs.c` (LD_PRELOAD: 2.5 ms per `stat` / `open` /
`opendir` on the game's paths; with it the old engine matches the Shield: 6.0 s to `first.ks`,
8.2 s of notice work):

| | before | after |
|---|---|---|
| system calls on game paths, start to `first.ks` (strace) | 1,276 stat + 921 open | 86 + ~130 |
| system calls, notice screen's work | 3,077 stat, 13,971 lseek | 4 stat, 682 lseek |
| slow storage model: engine start -> `first.ks` | 5.95 s | 0.68 s |
| slow storage model: notice screen's work | 8.19 s | 0.23 s |
| main thread CPU (perf), start -> `first.ks` | 207 ms | 165 ms |
| main thread CPU (perf), notice screen's work | 72 ms | 63 ms |

What is left of the notice's work is CPU: TJS compiling the plugins' `[iscript]` blocks (~30 %),
image decoding (~20 %), running the scripts. (Compiled scripts are now kept between runs: see
Script speed.) Shield estimate (CPU ~10x the PC): notice ~1 s instead of 8 s, ~2 s to the first frame
instead of 7 s; to be measured with `tests/profile_android.sh`.

## Script speed (`src/TjsSpeed3dvn.cpp`)

On the Shield a press while text types cost 190-240 ms of script (`events`) in one pass, and
compiling TJS took a large part of the start and the notice screen. Two changes
(`patches/krkrz-tjsspeed.patch` hooks them into TJS2's `tTJSScriptBlock::SetText`), both
keeping what scripts do exactly as it was:

- **The English patch's word wrapping.** Nagato's word wrap (`MainWindow.tjs`, the `ch`
  handler; fan translations of other KiriKiri games use it too) rebuilds the scenario line
  without its `[tags]` for *every character shown*, reading `conductor.curLineStr[i]` one
  character at a time in TJS: a 600-character line is ~6,000 property reads, string
  compares and concatenations per character, and a press while typing shows the rest of the
  page at once. When a script is compiled, that loop (matched statement for statement;
  comments and layout ignored; only in code, not in strings or comments) is compiled as
  `cleanStr = krkr3dvnWrapClean(conductor.curLineStr, cleanStr);`, a native function giving
  the same value (`cleanStr += c` for each character outside `[...]` that is not `\\`, nested
  brackets counted as the loop counts them). The replacement keeps the text's length and line
  breaks, so source positions and error lines stay. Log: `(3DVN) word wrapping loop compiled
  as a native call`.
- **Compiled scripts kept between runs.** The first time a statement script (`Scripts.exec` /
  `execStorage`, KAG's `[iscript]`; not expressions, not texts under 32 characters) is
  compiled, its compiled form goes into a cache file; the next run loads it instead of
  compiling. Not Kirikiri Z's bytecode exporter (it writes object constants as null, code as
  16 bits, and drops what compiling registers): its own format holding every context's code,
  data, source positions (as compiling left them, sorted or not), frame / argument counts and
  links, the members compiling registered into classes and functions in the order it did
  (including ones a later declaration of the same name replaced), and constant arrays /
  dictionaries rebuilt as the parser builds them (elements added, members set, in order).
  Looked up by the whole text (compared, not only hashed), the compile options and the
  engine's GNU build id (a new engine starts the file over). Scripts using the preprocessor
  (`@set`, `@if`) or holding a value it cannot rebuild are compiled as before (logged:
  `compiled script not kept: ...`). One file per game: `$XDG_CACHE_HOME/krkrsdl2-3dvn/`
  (else `~/.cache/krkrsdl2-3dvn/`) on PC, the app's `cache/krkr-tjs/` on Android (not the
  save folder: Sync Saves syncs that). `KRKR_TJSCACHE=0` turns it off, `KRKR_TJSCACHE=DIR`
  puts it in DIR. `KRKR_TJSCACHE_VERIFY=1` also compiles each script it loads and compares
  the two (what is kept, and every context's member table in its order): G-Senjou's 78
  scripts to the title and the first pages are the same. Compile warnings are not printed
  again for a loaded script. With the log on: `(3DVN) script NAME compiled / loaded in N ms
  (in all: ...)`.

Measured on the PC, ARM code path (`-cpusse2=no -cpusse=no -cpummx=no -cpussse3=no`), packed
game, 2560x1440, `build-kirikiri/t/presses.sh` (14 presses at a line / page end and 14
while the next text types, the script time of the longest pass after each press, two runs):

| | before | after |
|---|---|---|
| press while text types, script ms: max / median | 32.9 / 18.0, 32.5 / 16.7 | 14.7 / 7.0, 18.1 / 6.8 |
| press at a line / page end, script ms: max / median | 1.4 / 0.6 | 1.5 / 0.4 |
| compiling TJS, start to the title (notice included) | 67-70 ms | 13.5-15.6 ms loading (first run: 70 ms + writing the file, 5.8 MB) |
| of it before the notice screen / in the notice screen | 42 / 28 ms | 9-12 / ~4 ms |

(The Shield's CPU is ~7-10x slower: a press while typing ~70-150 ms instead of 190-240, and
~0.4-0.5 s less of compiling at start.) Same screenshots as before on 19 pages (presses while
typing and pages typed out), the title, load, config, save and a saved slot (only the save's
clock time differs). What is left of a press while typing: about half is hi-res text's
bookkeeping when the game blends each character with the speaker's colour
(`tTVP3dvnHires::BeforeBlt` -> `Tint` -> `BltPatch`, two temporary bitmaps per run per blend),
then KAG and the message layer (`processCh`, `drawText`, history).
