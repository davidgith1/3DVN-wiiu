# Tsukihime → 3DVN

Converts Tsukihime with the 2006 mirror moon English patch (v1.2, NScripter /
ONScripter-EN) and carries ONScripter saves and completion progress over.

```
python3 tools/import_tsukihime.py GAME_DIR OUT_DIR          # GAME_DIR: nscript.dat, arc*.sar/nsa, CD/
python3 tools/make_pack.py OUT_DIR tsukihime.3vp --ogg        # PC, Wii U, Android, e-ink (~220 MB)
python3 tools/make_pack.py OUT_DIR tsukihime-3ds.3vp --ogg --exclude hd   # 3DS, PSP (~65 MB)

cc -O1 -Isource -o tools/gs_lines tools/gs_lines.c -lm
cc -O1 -Isource -o tools/make_3vsav tools/make_3vsav.c source/savefile.c source/nvl_page.c source/gs.c -lm
python3 tools/tsukihime_saves.py GAME_DIR OUT_DIR 3DVN_ROOT   # saveN.dat, gloval.sav -> 3DVN_ROOT/saves/
```

Copy the pack as `games/tsukihime.3vp` (the saves are named after the game: `tsukihime`).

What it does:

- **Script**: NScripter's own control flow is kept. Labels become labels, `gosub`/`return`
  call/return, `goto` jump, `skip N` a jump to a label on that line, `if`/`notif` the rest
  of their line in an if block. Variables keep their numbers (`%50` → `v50`, `$495` →
  `s495`); 200 and up are global as with `globalon` (`g_v200` …), so endings seen and
  scene-skip flags survive new games. Text keeps its pages: `@` is a click, `\` a page end,
  `br` a blank line (NVL, `nvl_accumulate 1`). `|` is the patch's ellipsis (…).
- **Story files**: the 4.5 MB story is split into ~300 KB parts (`ch/part01.3vs` …) so a
  PSP (24 MB) holds only one at a time. Code that calls each other, and everything reached
  inside a call, stays in one part; a jump to another part sets `_entry` and switches to it,
  and each part starts with the labels it can be entered at. The day-title and credits
  routines are copied into every part that calls them.
- **Pictures**: 640×480 at half size for the 3DS (`bg/`, `sprites/`) and full size in `hd/`.
  NScripter masks (`:a;`, colour left, mask right) become alpha. `monocro` (tinted
  flashbacks) uses pre-tinted copies (`NAME_mRRGGBB`), tinted as ONScripter does.
  Transitions (shutters, curtains, scrolls, masks) are cross-fades of the same length.
- **Replaced by 3DVN**: the title, game-start, option, ending-list and gallery screens and
  the debug menus. main.3vs offers "Begin the story" and the prologue (shown once on the
  first start, as in the original); Extras has the prologue, Eclipse (after all nine
  endings) and the staff room (after one); Endings lists the nine endings.
- **Saves**: ONScripter-EN (2.6) and Ogapee ONScripter / Android (2.8, sometimes with extra data after the position) saves. Each resumes
  at the same click with its variables, subroutine return points, picture, characters,
  tint, music, the page of text and a backlog. `gloval.sav` is merged into
  `saves/tsukihime.3vglobal`. The newest save is also the "Continue" point. Saves name
  instructions by number, so convert them against the exact scripts of the pack you play
  (re-run tsukihime_saves.py after reconverting).
