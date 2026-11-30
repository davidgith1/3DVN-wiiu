/* KiriKiri games next to 3DVN's own (PC, Android): finding them in the games folders, starting the
   KiriKiri engine (Kirikiri SDL2, platform/kirikiri/) on one as a child process, and reading
   the flags in a KiriKiri save file (TJS structures, as Dictionary.saveStruct writes them). */
#ifndef KIRIKIRI_H
#define KIRIKIRI_H

#include <stddef.h>

/* Starting the engine: Linux / BSD / macOS PCs (a child process) and Android (KiriKiriActivity,
   a process of its own: platform/android). Reading saves: everywhere. */
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__) && !defined(_WIN32)
#define VN_KIRIKIRI 1
#endif

/* Whether the folder `dir` holds a KiriKiri game: data.xp3, a startup.tjs (a folder laid out
   by platform/kirikiri/prepare_game.py), or a Windows .exe with its XP3 data appended.
   `target` gets what to hand the engine: the folder, or the .exe. */
int kirikiri_game_target(const char *dir, char *target, size_t size);

/* Starts the engine on `target` with its saves in `datapath` and extra options `args`
   (separated by spaces, may be empty). The engine is $VN_KIRIKIRI, or krkrsdl2 next to this
   program (or in its kirikiri/ folder). Returns 1 when it started; else 0 and a reason. */
int kirikiri_launch(const char *target, const char *datapath, const char *args, char *error, size_t error_size);
/* While the engine runs: 1. Once it has exited: 0 (and *status = its exit status). */
int kirikiri_running(int *status);
#ifdef __ANDROID__
/* Where the engine saves without -datapath (Kirikiri SDL2's SDL_GetPrefPath: the app's
   internal files folder), for Import saves. Returns 1 and the folder. */
int kirikiri_default_datapath(char *out, size_t size);
#endif

/* Reads a KiriKiri save file (.ksd / .kdt, or the data after a .bmp thumbnail): plain,
   scrambled (modes 0 and 1) or zlib-compressed (mode 2) UTF-16, or UTF-8 text. Returns the
   text as UTF-8 (free it), or NULL. */
char *kirikiri_read_save(const char *path);
/* The number at `path` in a saved structure: keys of dictionaries joined with dots
   ("kanon_clear", "g23.trail_p281"). Returns 1 and *value when it is a number (true is 1),
   0 when it is missing or not a number. */
int kirikiri_save_number(const char *text, const char *path, double *value);

#endif
