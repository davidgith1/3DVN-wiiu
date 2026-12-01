/* Saves of games played in their own engine (KiriKiri, ONScripter): the engine-independent
   file helpers of 3DVN's "engine saves" sync (main.c, "Engine saves"), and the NScripter save
   files ONScripter's adapter merges (platform/onscripter/README.md, "Save sync"). No 3DVN
   state: tests/test_engine_saves.c tests them on their own. */
#ifndef ENGINE_SAVES_H
#define ENGINE_SAVES_H

#include <stddef.h>

/* ---------- files and their dates ---------- */

/* A file's modification time (seconds since 1970), or 0 if there is none. */
long long engine_file_time(const char *path);
/* Sets it (where the platform can: PCs, Android); 0 on success. */
int engine_set_file_time(const char *path, long long when);

/* times.txt: what a server that cannot keep a file's date holds for it. Lines
   "<seconds> <name>". The time of `name`, 0 if not listed. */
long long engine_times_get(const char *text, const char *name);
/* A new times.txt (malloc'd) with `name` at `when` (added or replaced), lines in name order. */
char *engine_times_set(const char *text, const char *name, long long when);

/* ---------- NScripter save folders ---------- */

/* What an NScripter game keeps: 1 for saveN.dat, gloval.sav, kidoku.dat, NScrflog.dat and
   envdata (all of them imported), else 0. */
int nscripter_is_save_file(const char *name);
/* saveN.dat: N (>= 0), else -1. */
int nscripter_slot_number(const char *name);

/* gloval.sav: the global variables from 200 on, each an int32 (little-endian) and a
   '\0'-terminated string. Per variable the larger number, the string of the side whose number
   won (equal numbers: local's, unless it is empty); a variable only one side has (a longer
   file) as it is. Either side may be NULL. malloc'd; *size. */
unsigned char *nscripter_merge_globals(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size);
/* kidoku.dat (read marks: a bit per script byte): OR, the longer length. */
unsigned char *nscripter_merge_kidoku(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size);
/* NScrflog.dat / NScrllog.dat (files / labels seen): "<count>\n" then each name in quotes,
   XOR 0x84. The union: local's names in their order, then remote's that local lacks. */
unsigned char *nscripter_merge_log(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, size_t *size);

/* gloval.sav's numbers: values[i] = variable border + i (0 past the file's end). How many
   the file holds; -1 when it is not a gloval.sav. */
int nscripter_globals_read(const unsigned char *data, size_t size, int border, int *values, int count);
/* gloval.sav with variable `number` (>= border) set to `value`, the strings kept; NULL if the
   file does not hold that variable. malloc'd; *out_size. */
unsigned char *nscripter_globals_set(const unsigned char *data, size_t size, int border, int number, int value,
	size_t *out_size);

#endif
