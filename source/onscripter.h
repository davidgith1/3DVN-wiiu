/* NScripter / ONScripter games next to 3DVN's own (PC, Android): finding them in the games
   folders, starting the ONScripter engine (ONScripter-Yuri, platform/onscripter/) on one as a
   separate program (Android: ONScripterActivity, a process of its own), and reading the global
   variables of its gloval.sav (endings). */
#ifndef ONSCRIPTER_H
#define ONSCRIPTER_H

#include <stddef.h>

/* Starting the engine: Linux / BSD / macOS PCs (a child process) and Android (ONScripterActivity,
   platform/android, started through ThreeDvnActivity.startONScripter). Reading saves: everywhere. */
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__) && !defined(_WIN32)
#define VN_ONSCRIPTER 1
#endif

/* Whether the folder `dir` holds an NScripter game: its script (nscript.dat, 0.txt, 00.txt,
   nscr_sec.dat, onscript.nt / .nt2 / .nt3, 0.utf). */
int onscripter_game_target(const char *dir);

/* Whether the game's script is mostly English text (lines in 1-byte mode, starting with '`'),
   as in Tsukihime's English patch: the engine then gets --english (English system menus). */
int onscripter_is_english(const char *dir);

/* Starts the engine on the game folder `dir` with its saves in `savedir` and extra options
   `args` (separated by spaces, may be empty). The engine is $VN_ONSCRIPTER, or onsyuri next
   to this program (or in its onscripter/ folder); on Android libonsyuri.so in the app, its
   fonts/ folder the app's internal files/onscripter/fonts (from the APK). `font_choice`: NULL, "" or "game" (the game's
   own default.ttf, else the engine's), "smooth" (ONSCRIPTER_SMOOTH_FONT in the engine's fonts/
   folder: anti-aliased, the same character cells; platform/onscripter/make_font.py) or a font
   file; an --font in `args` wins. Returns 1 when it started; else 0 and a reason. */
#define ONSCRIPTER_SMOOTH_FONT "MPLUS1CodeNS-Regular.ttf"
int onscripter_launch(const char *dir, const char *savedir, const char *args, const char *font_choice,
                      char *error, size_t error_size);
/* While the engine runs: 1. Once it has exited: 0 (and *status = its exit status). */
int onscripter_running(int *status);

/* gloval.sav: the global variables from `border` (NScripter's globalon: 200) on, each an
   int32 and a string. Fills values[0 .. count-1] with variables border .. border+count-1
   (0 where the file ends). Returns how many were read, or -1 when there is no file. */
int onscripter_read_globals(const char *path, int border, int *values, int count);

#endif
