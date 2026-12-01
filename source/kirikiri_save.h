/* KiriKiri save folders, for save sync (see platform/kirikiri/README.md, "Save sync"):
   TJS2 structures as Dictionary.saveStruct writes them (read into a tree, written back as
   text), the .ksd/.kdt file encodings, and the rules for merging two save folders of the
   same game: the system flags (<name>su.ksd) merged value by value, the bookmark list in
   <name>sc.ksd following the slots, a slot's time. Plain C, no platform code: unit-tested
   by tests/test_kirikiri_save.c. */
#ifndef KIRIKIRI_SAVE_H
#define KIRIKIRI_SAVE_H

#include <stddef.h>

typedef enum { TJS_VOID, TJS_NUMBER, TJS_STRING, TJS_OCTET, TJS_ARRAY, TJS_DICT, TJS_OTHER } TjsType;

typedef struct TjsValue {
	TjsType type;
	int is_const;             /* written with "(const)" */
	char *text;               /* NUMBER / OCTET / OTHER: the source text; STRING: the string (UTF-8) */
	double number;            /* NUMBER: its value */
	int count, cap;
	char **keys;              /* DICT: the keys (UTF-8) */
	struct TjsValue **items;  /* DICT / ARRAY: the values */
} TjsValue;

/* Reads TJS2 structure text (UTF-8). NULL if it is not one. */
TjsValue *tjs_parse(const char *text);
/* Writes a structure as TJS2 text (UTF-8, malloc'd). */
char *tjs_write(const TjsValue *value);
void tjs_free(TjsValue *value);
TjsValue *tjs_copy(const TjsValue *value);
TjsValue *tjs_new(TjsType type);
TjsValue *tjs_new_number(double number);
TjsValue *tjs_new_string(const char *text);

/* A dictionary's value for key (NULL if missing or not a dictionary). */
TjsValue *tjs_get(const TjsValue *dict, const char *key);
/* Keys joined with dots: "core.mainConductor.storageName"; a number is an array index. */
TjsValue *tjs_path(const TjsValue *value, const char *path);
/* Sets (adds or replaces) a dictionary's key; takes the value. */
void tjs_set(TjsValue *dict, const char *key, TjsValue *value);
/* Appends to an array or dictionary (key ignored for arrays); takes the value. */
void tjs_append(TjsValue *container, const char *key, TjsValue *value);
/* The string at path, or NULL. */
const char *tjs_string_at(const TjsValue *value, const char *path);
/* The number at path into *out: 1, else 0. */
int tjs_number_at(const TjsValue *value, const char *path, double *out);

/* A save file's contents to text: a .bmp thumbnail skipped, then the "FE FE mode FF FE"
   encodings (0 XOR, 1 bit swap, 2 zlib) or plain UTF-16 / UTF-8. Malloc'd UTF-8, or NULL. */
char *kirikiri_decode_save(const unsigned char *data, size_t size);
/* Text (UTF-8) as a file KiriKiri reads: UTF-16LE with a byte order mark. */
unsigned char *kirikiri_encode_text(const char *text, size_t *size);

/* A save folder's file names. <prefix> is the game's data name (G-Senjou: "gsst").
   KIRIKIRI_FILE_SLOT: <prefix><n>.bmp|.kdt|.ksd (*number = n); _SYSTEM: <prefix>su.ksd;
   _SETTINGS: <prefix>sc.ksd; _OTHER: anything else (not synced). With prefix NULL or "",
   any <letters><n>.bmp|.kdt|.ksd is a slot and any *su.ksd / *sc.ksd the system files. */
enum { KIRIKIRI_FILE_OTHER, KIRIKIRI_FILE_SLOT, KIRIKIRI_FILE_SYSTEM, KIRIKIRI_FILE_SETTINGS };
int kirikiri_file_kind(const char *name, const char *prefix, int *number);
/* The prefix from a settings or system file's name ("gsstsc.ksd" -> "gsst"): 1, else 0. */
int kirikiri_file_prefix(const char *name, char *prefix, size_t size);

/* When a slot was saved, in seconds since 1970: the save's own storeTime (core.storeTime,
   or user.storeTime; KAG games that keep it), else the bookmark date in the settings
   (bookMarkDates[n], "YYYY/MM/DD HH:MM", local time), else 0. Either may be NULL. */
long long kirikiri_slot_time(const TjsValue *slot, const TjsValue *settings, int number);

/* The system flags of two save folders merged (a new tree): dictionaries by key (keys of
   either side); a number inside a nested dictionary (G-Senjou's read marks per scenario:
   counts) is the larger; a top-level number that is 0 / void on one side takes the other
   (a flag set on either side stays set), otherwise this side's ("local") value, so
   settings kept there (volumes, colours) are not mixed; anything else: local's.
   Either may be NULL (then a copy of the other). */
TjsValue *kirikiri_merge_system(const TjsValue *local, const TjsValue *remote);

/* Bookmark list: copies slot n's entries of every "bookMark..." array of `from` into `to`
   (created / lengthened with void as needed; void when `from` has none). */
void kirikiri_take_bookmark(TjsValue *to, const TjsValue *from, int number);

/* G-Senjou's "Continue" loads sf.newest_save: points it at slot n (only if the key exists). */
void kirikiri_set_newest(TjsValue *system, int number);

/* The files of save folders, as bytes (merged in memory, written by the caller). Each
   returns a malloc'd file (UTF-16 text) and its size, or NULL.
   System flags: local and remote merged (kirikiri_merge_system); newest >= 0 sets
   newest_save. Either side may be NULL / 0 bytes. */
unsigned char *kirikiri_merge_system_file(const unsigned char *local, size_t local_size,
	const unsigned char *remote, size_t remote_size, int newest, size_t *size);
/* Settings: `base` (this side's) with the bookmark entries of each slot in `slots` (count
   of them) taken from `other`. Without base: other's settings. */
unsigned char *kirikiri_settings_file(const unsigned char *base, size_t base_size,
	const unsigned char *other, size_t other_size, const int *slots, int count, size_t *size);

/* ---------- save folders on disk ---------- */

#define KIRIKIRI_MAX_FILES 400
typedef struct {
	char name[64];
	int kind, number;          /* kirikiri_file_kind */
	long long time;            /* slots: kirikiri_slot_time */
} KirikiriFile;
typedef struct {
	char prefix[64];
	int count;
	KirikiriFile files[KIRIKIRI_MAX_FILES];
} KirikiriFolder;

/* Reads a folder's file list (slot times from each slot and the settings file). With
   prefix NULL / "", the prefix of the first settings / system file found (none: any).
   Returns the number of files of the game (slots, settings, system); -1 if no folder. */
int kirikiri_folder_scan(const char *dir, const char *prefix, KirikiriFolder *folder);
/* The different prefixes of settings / system files in a folder (a folder several games
   share, like Kirikiri SDL2's own): count found, up to max. */
int kirikiri_folder_prefixes(const char *dir, char prefixes[][64], int max);
/* The game's save name (KAG's dataName) from its scripts: assignments `dataName = "gsst";`
   in the .tjs files of the game folder and its subfolders (plain or scrambled text; the
   game's own scripts first, system/Config.tjs last, KAG's default "data" left out).
   Returns how many were found, up to max. A game installed with its archives and no loose
   scripts (data.xp3 and patch*.xp3: G-Senjou's Steam folder) is read from them (source/xp3.c);
   an .exe's appended archive or a CxDec-protected one (Fate/hollow ataraxia) gives none. */
int kirikiri_game_data_names(const char *game_dir, char names[][64], int max);
/* Which prefix to import from a folder: the first of the game's data names with files
   there, else the folder's only prefix. 1 and prefix, else 0 (none, or several games'). */
int kirikiri_pick_prefix(const char *dir, const char *game_dir, char *prefix, size_t size);
/* A slot of the folder, or NULL. */
const KirikiriFile *kirikiri_folder_slot(const KirikiriFolder *folder, int number);

/* Copies the game's saves (prefix) from one folder to another: slots replace the same
   slots there (the replaced file kept as NAME.bak), the system flags are merged, the
   settings get the imported slots' bookmark entries (or are copied when there are none).
   The source is only read. Returns the slots copied, -1 on an error (message says why). */
int kirikiri_import(const char *from, const char *to, const char *prefix, char *message, size_t message_size);

/* Writes a file safely: NAME.new, the old NAME kept as NAME.bak, then renamed. 0 on success. */
int kirikiri_write_file(const char *path, const unsigned char *data, size_t size);
/* Reads a whole file (malloc'd, a '\0' after it), or NULL. */
unsigned char *kirikiri_read_file(const char *path, size_t *size);

#endif
