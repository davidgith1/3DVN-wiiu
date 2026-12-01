/* Carrying a save between an NScripter game played in ONScripter and its 3DVN conversion
   (platform/onscripter/README.md, "Save sync" (b)), for Tsukihime's converter: the
   conversion's onscripter.map (written by tools/import_tsukihime.py) says which 3DVN line an
   NScripter line became and what each picture is called, so no translator is needed here.
   ONScripter -> 3DVN is what tools/tsukihime_saves.py does; 3DVN -> ONScripter writes a
   saveN.dat from a template (the game's newest one), its scene, variables, calls and line
   replaced. No 3DVN state: main.c gives it the files and compiled scripts. */
#ifndef ONSCRIPTER_BRIDGE_H
#define ONSCRIPTER_BRIDGE_H

#include <stddef.h>
#include "gs.h"
#include "savefile.h"
#include "nvl_page.h"

/* ---------- onscripter.map ---------- */

typedef struct OnsMap OnsMap;
/* Reads the map's text; NULL if it is not one. */
OnsMap *ons_map_parse(const char *text);
void ons_map_free(OnsMap *map);
/* The size of nscript.dat the map was made from (the game's must be the same). */
long ons_map_script_size(const OnsMap *map);

/* ---------- saveN.dat ---------- */

#define NS_SAVE_VARS 200    /* variables 0..199 (globalon: 200 and up are in gloval.sav) */
#define NS_SAVE_CALLS 32
typedef struct {
	size_t start, end;      /* bytes [start, end) of the file */
} NsSpan;
typedef struct {
	int version;            /* 206: ONScripter-EN 2.6, 208: ONScripter 2.8 / Yuri */
	const char *bg, *tachi[3];
	int tachi_x[3], tachi_y[3];
	int nums[NS_SAVE_VARS];
	const char *strs[NS_SAVE_VARS];
	int returns[NS_SAVE_CALLS], return_count;   /* gosub return points: byte offsets in the script */
	int monocro, monocro_color[3];
	const char *wave;
	int cd_track;
	int underline;
	int line, colons;       /* where it restarts: script line (0-based), statements on it done */
	/* the fields replaced when a save is written from this one as a template */
	NsSpan pictures, vars, nest, monocro_span, sound, pages, position;
} NscripterSave;

/* Reads a saveN.dat (version 2.6 / 2.8; strings point into data, which must stay). 1 if it
   is one, else 0. */
int nscripter_save_read(const unsigned char *data, size_t size, NscripterSave *save);

/* ---------- the two directions ---------- */

/* A part of the conversion, compiled ("ch/part12"); the bridge frees it with gs_free. */
typedef GsProgram *(*OnsLoadPart)(const char *part, void *context);

/* ONScripter -> 3DVN: the save as the conversion's (tsukihime_saves.py's describe): at the
   same click (the line on screen, calls in progress), variables 0..199 and the globals
   (`globals`: gloval.sav's variables from 200 on, `global_count` of them), picture,
   characters, tint, music, the page of text and the backlog. script: nscript.dat decoded
   (its byte offsets are the calls' return points). script_hash: the conversion's
   fingerprint (main.3vs and its includes). page: the NVL page of the line on screen.
   1 done; else 0 and why. */
int ons_to_3dvn(const OnsMap *map, const NscripterSave *ns, const char *script, size_t script_size,
	OnsLoadPart load_part, void *context, const int *globals, int global_count, unsigned script_hash,
	long long saved_at, SaveData *out, NvlPage *page, char *why, size_t why_size);

/* 3DVN -> ONScripter: a saveN.dat from `template_data` (a save of the same game) with the 3DVN
   save's position (restarting at the start of the NScripter line of the line on screen,
   with an empty page: that line is shown again), calls in progress, variables 0..199,
   background, characters, tint and music. malloc'd; *size. NULL and why if it can't. */
unsigned char *ons_from_3dvn(const OnsMap *map, const unsigned char *template_data, size_t template_size,
	const SaveData *save, OnsLoadPart load_part, void *context, const char *script, size_t script_size,
	size_t *size, char *why, size_t why_size);

/* A 3DVN save file's bytes (the main block, the loop block, variables past the main block,
   the NVL page) as 3DVN writes them. malloc'd; *size. */
unsigned char *ons_encode_3vsav(const SaveData *save, const NvlPage *page, size_t *size);

#endif
