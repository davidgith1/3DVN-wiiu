# Never7: the Steam remaster's features vs. 3DVN's converted Never7

Branch `never7-features` (December 2026). Investigation of what the 2022 Steam release
**Never 7 -The End of Infinity-** (MAGES. engine, `GameN7_Steam.exe`, `Data/*.mpk`) offers,
what 3DVN's own converted Never7 (made by `tools/import_never7.py` from the LÖVE fan port
`n7e.love`, optionally with the Steam music) already has, and what could be brought over.
The original-engine path (Impacto, branches `mages-engine` / `mages-ui`) is a separate effort
and is only referred to here.

Nothing game-derived is committed: every finding below was made from the user's own files at
analysis time, into the git-ignored `build/` folder. A converter that reads the Steam folder at
conversion time (as `--steam` already does for the music) is the model for everything proposed.

## How this was checked

- Steam data listed / extracted with the `mages-engine` branch's `mpkls.py` / `mpkx.py` (MPK v2:
  `MPK\0`, 256-byte entries, uncompressed), scripts disassembled with `n7disasm.py --dump`
  (116 scripts, 97.6% of label blocks decode), the English system messages
  (`mes01.mpk/_system.msb`, `_startup.msb`, `clrflg.msb`) decoded with the glyph table that
  branch extracted from the exe.
- Images measured with Pillow; the Steam pictures registered against the fan port's
  (`upscale/background`, `upscale/foreground`) by a brute-force scale / offset search.
- A minimal MVL reader (the sprite mesh format; layout as in Impacto's `character2d.cpp`)
  composed Steam sprites to compare them with the fan port's.
- Movies probed with ffprobe.
- 3DVN side: `source/main.c`, `documentation.txt`, `tools/import_never7.py`,
  `tools/import_vnds.py`, and a conversion made in `build/` (`vnds-converted/never7-love`
  for the existing output).

## The Steam release's data, in short

| file | contents | relevance |
|---|---|---|
| `bg.mpk` (295) | backgrounds and CGs, **WebP 1920x1080** (tall pans 1920x2520), plus `score_*` tennis score overlays, `fl_*` flashback / "thinking" frames, `eff_yuge` (steam), `ed_spachun*`, logos | HD art (see below) |
| `bg_eng.mpk` | 2 English notices | — |
| `chara.mpk` (896) | sprites: each a WebP **tile sheet** (4096 x 128-160) + `.mvl` mesh (quads placing the tiles); 36 sets: `yu/ha/sa/ku/iz/ok` x `l` (close) / `s` (normal) x outfit `a/b/c/d` x expression `NN` | HD sprites need MVL composition (done in a prototype, see below) |
| `mask.mpk` | 27 transition masks (PNG) | wipes |
| `voice_ogg.mpk` (8,897) | voices, Ogg; `system.mpk/wavtable.dat` is the voice table | same recordings as the fan port's WAVs, more compressed |
| `bgm_ogg.mpk` (52) | `bgmNN` / `bgmNNnl` (loop / no-loop), `songNN` | already used by `--steam` |
| `se_ogg`, `sysse_ogg` | effects, UI sounds | — |
| `movie/webmv/*.webm` (10) | **VP9 1920x1080 30 fps**, Vorbis 48 kHz: `mv_op`, five heroine clips, `mv_ed_good`, `mv_ed_bad`, `mv_ed_cure` (no audio), `mv_sdrlogo` | fan port's movies are Theora 304x224 |
| `system.mpk` + `system_eng_win.mpk` | UI sheets: title, menu, message box, save, backlog, config, album (+ thumbnail sheet), music, movie, clear list, help, guide, date / clock plates (`data01`), fog (`fog_chip` 4096²), lens flare, distance-field fonts | screens; nothing to reuse directly |
| `achievement.mpk` | 20 icons 64x64 + `message.png` (Japanese achievement texts) | 18 endings + "all good endings" + "complete" |
| `script.mpk`, `mes00/01/02.mpk` | SC3 scripts, JP / EN / zh-Hant messages | scene titles, ending names, music titles |

No layout files: positions live in the exe (as the `mages-ui` branch found).

## Feature by feature

Effort: S = hours, converter only; M = a day or two, or engine work on one screen; L = days,
several platforms or a new subsystem. Value: for a player of 3DVN's Never7.

### 1. Endings list / Clear List / achievements

- **Steam:** CLEAR LIST screen (`clearlist_chip_eng.png`): play time, "Number of endings x/18",
  a 6x3 grid of **18 endings**: Yuka / Haruka / Saki / Kurumi good + bad, Izumi good + bad 1 +
  bad 2, Izumi Cure A good, Izumi Cure B normal, Izumi Cure bad, Grand Finale, Yuka Cure good 1 +
  good 2 + bad. Ending names also in `_system.msb` 30000-30060, route names 35000-35070,
  unlock notices in `clrflg.msb`. The 20 Steam achievements are the same 18 endings plus
  "all good endings" and "play Never7 completely" (`achievement.mpk/message.png`; set by
  `00:2F SetAchievement` in `clrflg.scx`).
- **3DVN:** the endings checklist (`endings.txt`, title menu and game menu, ticked from
  globals) and the playtime counter are exactly this screen's content. The converted Never7
  had **no endings.txt**, and its bad ends set no flag (they only showed `<<Bad End>>`).
- **Done in this branch:** `import_never7.py` writes `endings.txt` with the 18 endings in the
  clear list's naming (15 with `--no-append`) and sets a global at each bad end, as the fan port
  does (`ybadend`, `hbadend`, `sbadend`, `kbadend`, `icbadend`, `ibadenda/b`, `ycbadend`; good
  ends use the game's own flags `a0_cb` ... `a0_d2`, `ycgoodenda/b`). Effort S, value high.
  Achievements as such: no equivalent needed (3DVN has no achievement system; the endings list
  is the same information).

### 2. TIPS / glossary

- **Steam:** **no TIPS content.** `_tips.scx` exists but its message file is empty; the
  `10:33` instruction Impacto calls `Tips` occurs only in `_startup.scx` (8 times, system
  use). No tips sheet in `system*.mpk`.
- **Fan port:** `tips.lua` holds **114 entries** (characters, places, terms: "Curé
  Syndrome", "Infinite Loop", ...), 230-2000 characters each, each unlocked by endings
  (codes: y = Yuka's good end `a0_cb`, h, s, k, a = Cure A `a0_d0`, b = Cure B, Y = Yuka Cure;
  several codes = any of them).
- **3DVN:** `glossary.3vg` with `@unlock VARIABLE` per term, but limits **64 terms of 500
  characters** (documentation section 10) and one variable per unlock.
- **To do:** converter writes `glossary.3vg` from `tips.lua` with one derived global per unlock
  class (set alongside the ending flags, e.g. `g_tip_ye`), and the engine's glossary limits are
  raised (128 terms, ~2 KB each: static arrays in `gamecfg.c`, ~256 KB, fine on every target).
  Effort M (S converter + S/M engine limits and tests), value medium-high (it is the fan port's
  feature, not Steam's).

### 3. Day / date / clock display, day transitions

- **Steam:** date plates "1 April mon." ... "7 April sun." in day (blue) and evening (brown)
  colours and clock digits with AM/PM (`data01.png`); calendar backgrounds `bgcal1`-`bgcal7`,
  `bgcal5ha/iz/ku/sa/yu` for the route days. Day-transition scene titles "4/1 → 4/2" ...
  (`_system.msb` 20010-20060, 22140).
- **Fan port:** `showClock` (543 times) shows a sliding clock with the time from variables
  `a0_fc:a0_fd` (date `a0_fa/a0_fb`); `dayIntro` shows the calendar background.
- **3DVN:** `dayIntro` → calendar `bg` + 1.5 s wait (works). `showClock` is dropped: the time of
  day is never shown, which matters in a story built on the hours before the bell.
- **To do:** an engine overlay command, e.g. `clock TEXT [SECONDS]` (a small transient plate at
  the top right of the scene, text with `{var}` substitution, not saved), and the converter
  emitting `clock {v_v_a0_fa}/{v_v_a0_fb} {v_v_a0_fc}:{v_v_a0_fd}` at `showClock`. Effort M
  (engine: 3DS + SDL drawing, save-neutral; converter S), value medium-high.

### 4. Scene titles

- **Steam:** ~210 scene titles ("April 4th Strategy Meeting", "Crabs! Crabs EVERYWHERE!", ...;
  `_system.msb` 20070-22160), used for save slots and the scene list.
- **3DVN:** save slots show the line on screen and the date. No chapter / scene name.
- **To do:** needs the Steam script's scene markers (where each title starts) mapped to the fan
  scripts (alignment: the `never7-align` tool already matches every Steam message to the fan
  text, so scene starts can be placed), and an engine "scene name" shown in save slots.
  Effort M-L, value low-medium.

### 5. Choices

- **Steam:** `01:12 Sel` / `01:13 Select` (options are messages; conditional options, types
  129 / 130), SC3 `SysSel`. Never7's choices are plain lists, as in the original.
- **3DVN:** `menu`/`choice` (up to 8 per menu, paging beyond), already used. Equivalent.
  Only difference: the Steam one autosaves at each choice (config "AUTO QUICK SAVE: each
  selection"); 3DVN's resume file is written per chapter and on leaving.

### 6. Backlog with voice replay

- **Steam:** backlog (`MesRev`, `backlog_chip.png`) with voice replay.
- **3DVN:** backlog with speaker colours and a replay button for voiced lines
  (`main.c`, "voice replay in the backlog"), 40 entries. Equivalent; no work.

### 7. Auto / skip and settings

- **Steam CONFIG:** voice / BGM / SE / movie volume; sync voice; skip voice; text speed
  Instant / Fast / Normal / Slow; auto delay Short / Normal / Long; skip Read / All; auto quick
  save (each selection / scene / both / off); vibration; language; window transparency;
  resolution 1920x1080 / 1280x720 / 1024x576; window / full screen.
- **3DVN Options:** text speed Slow / Normal / Fast / Instant, auto speed Short / Normal / Long,
  fast-forward Read only / All, master / music / voice volume, textbox, display style
  (ADV / NVL / Reader), Pictures (PC/Android), TV screen (Wii U). Nearly the same set.
- **Gaps:** no separate SE volume (master covers it), no "sync voice" toggle (auto mode always
  waits for the voice), no window transparency. **No per-character voice volume in the Steam
  version either** (nothing in config; `wavtable.dat` is the voice table). Effort S each, value
  low.

### 8. CG gallery, music and movie modes, extras unlocks

- **Steam:** EXTRA menu: CG GALLERY (`album_chip`, a 4096x2048 thumbnail sheet), MUSIC
  GALLERY (25 tracks with titles and composer credits: `_system.msb` 40000-40590, "YUKA" ...
  "TREASURE DREAM"), MOVIE (`movie_chip`), CLEAR LIST; entries are added as routes are cleared
  (`clrflg.msb`: "... was added to the EXTRA menu").
- **3DVN:** `extras.3vs` (title-menu Extras, a normal script), the `gallery` command
  (`gallery/thumbs/`, all thumbnails shown, no per-CG unlock), `video`, `music`.
- **To do (converter, S):** write `extras.3vs` with a Music Room (the fan port's `bgm_names`
  list, which matches Steam's titles; paged menus of 8), Movies (the converted `video/` files)
  and the CG gallery (thumbnails of the `ev_*` CGs the scripts use), offered once any ending is
  seen. **Engine (M):** per-CG unlock ("seen" globals set when a `bg` is shown, the gallery
  greying unseen ones), so the gallery is not a spoiler list. Value medium.

### 9. Help screen

- **Steam:** HELP (`help_chip_eng_win.png`: controls per device) and a button guide strip.
- **3DVN:** its own controls are documented; the optional per-game Guide text
  (`games/<game>.txt`) could carry a Never7 route guide (not game data: user-written). Nothing
  to port.

### 10. System effects

- **Steam:** `10:36 BGeffect` (34 uses, types 0-9), `10:30 BGeffectWave` (281 uses: waves /
  ripples), fog (`fog_chip`), lens flare (`eff_lenzflare`), rain, sakura petals (`data01`),
  flashback frame (`fl_kaisou1/2`), "thinking" frame (`fl_fullwin`), masks for wipes.
- **Fan port (`conv.lua`):** the original's effect command `cmd1 N` / clear `cmd2 N`: shakes
  (3-6), earthquakes (12-14), sakura (15-18), fog (19-24), "thinking" water frame (25),
  rain (26), sun rays (27-30), the falling iron lump (31), flashback filter (32). Counts in the
  scripts: rain 55, thinking 34, flashback 33, shakes / quakes 56, sun rays 37, fog 19,
  sakura 10.
- **3DVN:** `shake`, `flash`, `camera`, `hop`, `bgloop`, background fades. The converter
  dropped every effect.
- **Done in this branch:** shakes and earthquakes become 3DVN `shake` (S).
- **To do:** flashback (33) and "thinking" (34) as a full-scene overlay sprite (the fan
  port's `filter.png` / `fullwin.png`, or Steam's `fl_kaisou1` / `fl_fullwin` with `--steam`)
  kept by the converter's sprite tracker until the matching clear (S-M); the iron lump as
  `flash` (S); rain / fog / sakura need an engine particle or scrolling-overlay layer (M-L,
  value medium for atmosphere, low for the story).

### 11. Sprite animation (blinking, lip-sync)

- **Steam:** Impacto's MVL loader knows eye (`..E`) and lip (`..L`) states; **Never7's MVL
  files have one state each** (`YU_LA01` ...), so the remaster has **no blinking and no
  lip-sync**. Expression = a separate sprite.
- **3DVN:** static sprites. Equivalent; nothing to do.

### 12. Screen layout (16:9, message box)

- **Steam:** 1920x1080 design; the 4:3 art is **cropped to 16:9** (see HD art); message box from
  `mes_chip`; NVL mode for a few scenes (`SetMesModeFormat`, 2 modes).
- **3DVN:** the 800x600 canvas shown 4:3 (pillarboxed on 16:9 / the 3DS 400x240 screen), its own
  ADV / NVL / Reader boxes. A 16:9 option is part of the HD-art plan below.

### 13. HD art, voices, movies from the Steam release (special attention)

**Backgrounds and CGs.** Steam's are WebP, 1920x1080. Registered against the fan port's
1600x1200 upscales (12 checked), every one is the **same 800x600 original art enlarged 2.4x and
cropped to 16:9: full width, 450 of 600 rows, the vertical offset chosen per picture**
(0, 28, 36, 40, 44, 76 (most), 112, 120 units). Tall panning CGs likewise (`ev_yu01`:
1920x2520 = 800x1050 of the 800x1200 original). 273 of the fan port's 314 backgrounds exist in
Steam under the same names; Steam-only: `score_*`, `fl_*`, `bg13nrlight`, `ed_spachun*`,
`eff_yuge`, logos, notices; fan-only: 41 (time-of-day variants such as `bg05e`, `bg24e`,
`ev_ky04b/c`, title / album pictures, `black` / `white`). The Steam upscale is cleaner (less of
the painterly upscaler texture) — see `build/n7f/cmp/*.jpg` when re-run.

**Sprites.** Steam's are the same art at 2.4x (a composed `yu_sa01` equals the fan port's
`yu01aa` x1.2 to within compression noise, offset (184, 88): transparent margin and the
rows above the 16:9 frame trimmed). The Steam engine keeps the sprites' 4:3 vertical placement
(top of the figure at the top of the screen, feet below the frame) while each background is
cropped by its own offset. Names map as fan `yuNN{outfit}{a|b}` → Steam
`yu_{s|l}{outfit}NN` (a = normal, b = close); the fan port's three-letter variants
(`yu01aaa`) correspond to Steam's numbers 21-32 (image matching settles each). Composition:
the `.mvl` file is a header, state table and a vertex array (x, y, z, u, v floats) indexing
30x30 tiles of the WebP sheet; a 40-line Python reader composes them exactly
(prototype in this investigation; Pillow reads WebP). Layout (little-endian): `u32 ?`,
`u32 states`, 0x68 bytes skipped, `u32 vertex_count`, `u32 vertex_offset`, then per state
`u32 index_count`, `u32 index_offset`, `char name[32]`, 0x18 bytes; indices are `u16`
triangles; vertices are 5 floats (x, y relative to the screen centre in 1920x1080 units, z,
u, v in the sheet). Mock-ups made from the user's files (not committed):
`build/n7f/cmp/mock_current_1080p.jpg` (today: 4:3 in a 16:9 window) and
`mock_steam169_1080p.jpg` (Steam background + composed Steam sprite, full screen).

**What it takes in 3DVN.** Two options for a `--steam-art` converter switch:

1. **Keep 4:3** and use the Steam pictures only where they cover the frame: not possible for
   backgrounds (they lack the top / bottom quarter); a hybrid (Steam band + fan port above and
   below) would show seams between two upscalers. Not recommended.
2. **A 16:9 Never7 (recommended):** canvas 800x450 (Steam art density 2.4: 1920 px per 800
   units); backgrounds and pans from Steam (pan pieces cut at 16:9); sprites unchanged in
   position (x from the slot as now, y = 0), from Steam (composed from MVL, cropped at the
   frame bottom) or from the fan port cropped to the top 900 px; the 41 fan-only backgrounds
   cropped by the converter at the most common offset (76 units) or by matching the closest
   Steam variant (`bg05e` ↔ `bg05a`). `import_vnds.py` already supports the factor
   (`LoveAssets.factor`) and the canvas (`img.ini`); a canvas of 800x450 makes the 3DS
   picture 400x225 (full width, instead of 320x240 pillarboxed), PSP 480x270 (exact 16:9),
   Wii U / PC / Android full-screen 16:9.

**How it looks at 1080p / 4K** (PC / Android / Wii U draw `hd/`):
- Today (fan port, 4:3): the scene is 1440x1080 in a 1080p window (the 1600x1200 art reduced
  0.9x) and 2880x2160 at 4K (enlarged 1.8x, non-integer). *Pixel perfect* cannot show
  1600x1200 at 1x in 1080 rows; *Sharp pixels* has nothing to sharpen (the art is already
  upscaled).
- Steam 16:9: **1920x1080 at 1080p is 1:1, at 4K exactly 2x**, at 1440p 1.33x. *Pixel perfect*
  and *Sharp pixels* both give exact full-screen pictures at 1080p and 4K; *Smooth* is the
  better choice at 1440p. Text stays font-rendered at screen resolution as now.
- Memory: 1920x1080 RGBA is 8 MB per texture on PC / Android (fine); `hd/` grows from ~350 MB
  (PNG) to about the same as JPEG q92; the 3DS keeps its downscaled `bg/` (400x225).

**Voices.** Steam `voice_ogg.mpk`: 8,897 Ogg files of the same recordings as the fan port's
uncompressed WAVs (already compared earlier: the converter keeps the fan port's). No change
proposed; if size matters, Steam's Ogg can be copied unchanged instead of re-encoding
(saves conversion time only).

**Movies.** Steam: VP9 1920x1080 30 fps (opening 2:26, good end 4:56, bad end 2:25, Cure end
3:54 without audio). Fan port: Theora 304x224. 3DVN's `.3vv` (JPEG frames) is capped at
512x256 and 256 KB per frame on every platform, so the gain today is a sharper source for
448x252 16:9 movies (vs 304x224) — S in the converter (ffmpeg reads WebM). Real HD movies on
PC / Android need an engine video path (a raised `.3vv` limit on SDL builds, or a system decoder):
L, value medium (the opening and endings are the most-watched content).

**Remastered music:** already done (`--steam`: 25 of the fan tracks matched to `bgm_ogg`).

### 14. Append Story

- **Steam:** APPEND STORY on the title menu (scripts `n7_a1_c_yuka0` ... `a8_c_yuka7`, the
  "Yuka Cure" route, endings Yuka Cure good 1 / 2 and bad).
- **3DVN:** the converter's title offers "Append Story" (`--no-append` removes it). Equivalent;
  its three endings are now in the endings list.

### 15. Quick save / auto save

- **Steam:** QUICK SAVE / QUICK LOAD (title and system menu), auto quick save per choice / scene,
  save locking.
- **3DVN:** 15 slots, the resume file ("Continue") written per chapter and on leaving, save sync.
  A "Quick save" (one slot, one button) and an autosave at each choice would match; engine S-M,
  value medium (Never7 has many choices that loop back).

### 16. Never7-specific mechanics (the infinity loop, route locks)

- Global flags `a0_c8`-`a0_f9` (routes cleared, Cure unlocks) are converted as 3DVN globals
  (`g_v_a0_cb` ...), so the route locks, the Izumi Cure route after all heroines, the "watch this
  ending once more for the Grand Finale" rule and the title's heroines all work as in the game.
  Equivalent; no work.
- The tennis mini-scene: Steam has score overlays (`score_15_15` ... `40_40`, 1920x1080 RGBA);
  the fan scripts call `showTennisScore` (9 times), dropped by 3DVN. With `--steam` the converter
  could show them as an overlay sprite (S, value low).

## Bug found and fixed on the way

`import_vnds.py --speakers` also took Kanon's `Name "text"` form, so in Never7 narration such as
`The "8 of Clubs" and the "8 of Diamonds".` became a line by a speaker "The" (23 lines, 12 fake
speakers: "The", "Because I", "Some", "She", ...). Never7's converter now passes
`--bracket-speakers` (only `[Name] text` names a speaker).

## Licensing

- Reading the user's own Steam files at conversion time and writing the converted game to the
  user's device is the same model as the existing `--steam` music option; nothing from the game
  (pictures, text, scene titles, music titles, tip texts) goes into the repository. Tests use
  synthetic data.
- The MVL layout is documented by Impacto's source (ISC licence); a reader written for 3DVN from
  that description has no licence obligations beyond credit.
- The fan port's data (tips, music titles, ending names) is read from `n7e.love` at conversion
  time, as the converter already does for its scripts.

## Prioritised top 10

| # | item | where | effort | value | status |
|---|---|---|---|---|---|
| 1 | Endings list (18 endings, clear-list names) + bad-end flags | converter | S | high | **done** |
| 2 | Shakes / earthquakes as 3DVN `shake` | converter (+ `import_vnds` passthrough) | S | medium | **done** |
| 3 | Fake speakers in narration (`--bracket-speakers`) | converter | S | medium | **done** |
| 4 | 16:9 HD art from Steam (`--steam-art`: bgs, pans, sprites via MVL, canvas 800x450) | converter | M | high (PC/TV/PSP/3DS all fill the screen; 1:1 at 1080p, 2x at 4K) | planned |
| 5 | Clock / date overlay (`showClock`) | engine command + converter | M | medium-high | planned |
| 6 | TIPS → glossary (114 terms, unlock by endings) | converter + glossary limits | M | medium-high | planned |
| 7 | Extras: music room with titles, movies, CG gallery (with per-CG unlock in the engine) | converter S; engine M | S/M | medium | planned |
| 8 | Flashback / "thinking" overlays (and the iron-lump flash) | converter | S-M | medium | planned |
| 9 | Steam movies as source (16:9, 448x252 now; HD video path later) | converter S; engine L | S/L | medium | planned |
| 10 | Quick save + autosave at choices | engine | S-M | medium | planned |

Later / low: scene titles in save slots, rain / fog / sakura particles, tennis score overlay,
separate SE volume and "sync voice" option, window transparency.

## Implemented in this branch

- `tools/import_never7.py`: `endings.txt` (18 / 15 entries), bad-end globals (`ybadend`,
  `hbadend`, `sbadend`, `kbadend`, `icbadend`, `ibadenda`, `ibadendb`, `ycbadend`), effect
  ids 3-6 and 12-14 → `shake`, `--bracket-speakers`.
- `tools/import_vnds.py`: `--bracket-speakers`; `shake` / `flash` lines passed through as 3DVN
  commands (like `video`).
- Tests: `tests/test_import_never7.py`, `tests/test_import_vnds.py`.
- Verified (December 2026): a full conversion from `n7e.love` with `--steam --no-movies`
  (7.5 min; 109 scripts, 290 backgrounds, 586 sprites, 9,018 sounds; 74 shake lines; 8 bad-end
  flags; 22 speakers instead of 34); `tests/walk_story.c` over it, 300 random runs: 0 problems,
  bad-end and good-end globals set as expected (Yuka good / bad, Kurumi bad, Yuka Cure good 1 /
  2 / bad reached by the random walk); the PC build (podman `localhost/3dvn-krkr-integ`,
  `make -f platform/sdl/Makefile.pc`) headless with a scratch play folder and seeded globals:
  the title menu offers Endings and the list shows the 18 entries, "3 / 18", the seeded three
  ticked.
