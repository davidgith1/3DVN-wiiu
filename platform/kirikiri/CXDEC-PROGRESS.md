# CxDec (Fate/hollow ataraxia) — progress note (paused)

Branch `kirikiri-cxdec` (off kirikiri-engine 64d3578), worktree `~/3dvn-gsenjou/3DVN-krkr-cxdec`.
Disc: `/run/media/david/FATEFD/setup/` (read-only, never modified).

## Done / found

- **Scheme**: classic CxEncryption (TVPCx v3, "cx_v3" build path in cxdec.tpm), as in GARbro
  `ArcFormats/KiriKiri/KiriKiriCx.cs` (MIT, morkt). GARbro's `Formats.dat` (zlib after a 12-byte
  `GARbroDB` header, .NET BinaryFormatter) lists "Fate/hollow ataraxia" -> CxEncryption with
  **Mask 0x143, Offset 0x787, PrologOrder {0,1,2}, OddBranchOrder {0..5}, EvenBranchOrder {0..7}**
  (identity orders) and an embedded control block. The control block is also in the disc's
  `cxdec.tpm` at file offset 17136 (dword aligned), starting " Encryption control block -- ...";
  1024 dwords, used raw by the VM (GARbro stores ~dword and NOTs again on read).
  Key = XP3 `adlr` hash; base = (hash & mask) + offset; before base key=hash, after key=hash^(hash>>16).
- **Verified**: `platform/kirikiri/test/cxdec_proto.py` (Python port) decrypts `startup.tjs` from
  data.xp3 into readable Shift-JIS TJS on first try; all scripts decrypt (scratch copy in
  `build-kirikiri/fha-data/`, gitignored, ~13 MB, NOT game data for the repo).
- **Embedded exe options**: startup.tjs does `if(System.getArgument("-debugwin") == void) System.exit();`.
  FateFD.exe carries `XOPT_EMBED_AREA_` + u32 size + `debugwin:"\x6E\x6F"\0debug,forcelog,...\0`
  (KiriKiri 2 options embedded by krconfig). Kirikiri SDL2 has `TVPGetEmbeddedOptions` under `#if 0`
  (SysInitImpl.cpp ~1718/1905). Need: read the area from a .exe in the game folder (or pass
  `-debugwin=no` in `.kirikiri.txt` args as a stopgap).
- **Archives**: data.xp3 (725: scenario 525, rule 88, etc 65, system 33, plugin 12), bgimage/fgimage/
  image (tlg + png), sound (695 .wav: check for MS-ADPCM/TCWF -> wumsadp.dll/wutcwf.dll), bgm (ogg + .sli),
  video.xp3 (2 .mpg: fd_op01.mpg ...; MPEG-1 vs 2 not yet checked). All entries flag 0x80000000.
  KAG 3.25 beta 10 "TYPE-MOON customized"; Initialize.tjs uses useArchiveIfExists(System.exePath+"*.xp3")
  incl. patch.xp3, patch2.xp3... (English patch layering point).
- **Plugins in data.xp3/plugin/** (so TVP3dvnPluginMissing will NOT skip them: each needs a stand-in):
  util.dll (enumFont, GetDatetime, file/dir ops, clipboard, IME, CalcPCID...), resize.dll
  (AreaAverageReducation), filter.dll (Blur/Noise/Lens/Haze/Contrast/Vortex/...), slideopen.dll,
  drawer.dll (drawLine/drawAALine/drawAATriangle), dirlist.dll (getDirList), wallpaper.dll,
  firespark.dll, extrans.dll (built in), wuvorbis.dll (built in), wumsadp.dll, wutcwf.dll.
  Link sites: startup.tjs + `grep -rn Plugins.link build-kirikiri/fha-data`.
- Engine builds in this worktree (build-kirikiri/ copied from main checkout; dist/ OK). Harness copied
  to build-kirikiri/t/ (cycle.sh, go.sh, run2.sh, font.ttf).

## Next steps (resume here)

1. `src/CxDec3dvn.cpp`: built-in cxdec.tpm stand-in. In TVP3dvnRunPrelude (before startup.tjs) or
   TVPLoadPluigins: find `*.tpm` in System.exePath with the control-block signature, read 4 KB at run
   time; params from `-cxdec=MASK,OFFSET[,PROLOG,ODD,EVEN]` else a small table (FHA entry, origin
   GARbro) validated by decrypting `data.xp3>startup.tjs` (text check); pre-generate all 128 programs
   (thread safety), `TVPSetXP3ArchiveExtractionFilter`. Add to sources.txt in build_linux.sh.
2. Patch SysInitImpl.cpp (new patches/krkrsdl2-exeoptions.patch): embedded options from the game's .exe
   (game folder from the first non-dash argv), lowest priority.
3. Plugin stand-ins for the list above (no-ops first, then what the title/text need), register in
   TVP3dvnBuiltinPlugin.
4. Game folder build/fha/game of symlinks (setup/*.xp3, cxdec.tpm, FateFD.exe); run with
   GAME=.../data.xp3; fonts (MS Gothic/Mincho -> Noto CJK/IPAex); movie format; screenshots; README;
   G-Senjou regression shot.
