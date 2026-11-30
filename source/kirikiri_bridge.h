/* Carrying a save between a KiriKiri game and its 3DVN conversion (G-Senjou no Maou:
   tools/import_gsenjou.py): a KAG save is a scenario file and a saveable label in it
   (core.mainConductor: storageName "g01.ks", curLabel "*p20", curLine) plus the game
   flags (user); a 3DVN save is a chapter script, an instruction and variables. The two are
   matched by the dialogue text after the label, which the converter keeps (see
   platform/kirikiri/README.md, "Save sync"). Plain C: tests/test_kirikiri_bridge.c. */
#ifndef KIRIKIRI_BRIDGE_H
#define KIRIKIRI_BRIDGE_H

#include <stddef.h>
#include "gs.h"
#include "kirikiri_save.h"
#include "savefile.h"

/* KiriKiri -> 3DVN. In the chapter's compiled script, the dialogue instruction for the first
   line shown after `label` (e.g. "*p20") of the KAG scenario text `ks` (UTF-8; the label
   nearest line `line` when it occurs more than once). -1 if it is not found. */
int kirikiri_find_in_program(const GsProgram *chapter, const char *ks, const char *label, int line);

/* A 3DVN save at dialogue instruction say_pc of `chapter` (script name e.g. "ch/g01"): the
   chapter replayed from its start up to that line for its scene (background, sprites,
   music) and backlog, variables from `previous` (a 3DVN save's, may be NULL), then the
   KAG slot's game flags (user.flag_*, user.badflag_*). 1 on success. */
int kirikiri_build_save(const GsProgram *chapter, const char *chapter_name, int say_pc, const TjsValue *slot,
	const GsState *previous, long long saved_at, unsigned script_hash, SaveData *out);

/* A KAG slot's position: storage ("g01.ks"), label ("*p20"), line. 1 if it has one. */
int kirikiri_slot_position(const TjsValue *slot, char *storage, size_t storage_size, char *label,
	size_t label_size, int *line);

/* 3DVN -> KiriKiri. The saveable label ("*p281", with its line) before the save's line in
   the KAG scenario `ks`: the line on screen (or the backlog's last for a choice), matched
   with the lines before it, the nearest to the save's place in its chapter (`chapter`
   may be NULL). 1 if found. */
int kirikiri_find_label(const char *ks, const SaveData *save, const GsProgram *chapter, char *label,
	size_t label_size, int *line);

/* The scenario KiriKiri runs to continue there (3dvn-start.ks, see Builtin3dvn.cpp): the
   game's own "new game" set-up (G-Senjou: gameinit.ks), the save's game flags, the
   picture, display mode and music the scenario had set before the label, then a jump to
   storage / label. Malloc'd UTF-8. */
char *kirikiri_start_script(const char *ks, const char *storage, const char *label, int line, const GsState *vars);

/* ---------- progress shared by the two games (README "Save sync", (c)) ---------- */

/* A label of a KAG scenario and the converted chapter's dialogue lines it shows: KAG's read
   mark name ("p20"; the n-th label of a repeated name "p100:n", as KAG names them), its line,
   and the dialogue instructions [first, end) of the chapter (first -1: none: no translated
   text of its own, or not found). `lines`: how many of those are dialogue. */
typedef struct {
	char name[64];
	int line, first, end, lines;
} KirikiriLabel;

/* The labels of a scenario with their lines in the converted chapter (malloc'd, *labels;
   returns how many, -1 on an error). A label's lines start where kirikiri_find_in_program
   puts it and end where the next label found after it starts. */
int kirikiri_label_lines(const GsProgram *chapter, const char *ks, KirikiriLabel **labels);

/* What one side has seen and the other has not (see the README for the rules):
   - system: flags for KiriKiri's sf (a dictionary of additions: merge it into the system
     save with kirikiri_merge_system), NULL if none;
   - globals: the converted game's .3vglobal text with its additions, NULL if unchanged;
   - reads / reads_size: its .3vread with the lines read on the KiriKiri side, NULL if unchanged.
   The counts are for the sync's message and the tests. */
typedef struct {
	TjsValue *system;
	char *globals;
	unsigned char *reads;
	size_t reads_size;
	int endings_to_kirikiri, endings_to_3dvn, labels_to_kirikiri, lines_to_3dvn, images_to_kirikiri;
} KirikiriShared;

/* The scenario file "g01.ks" as text (UTF-8), the converted chapter "ch/g01" compiled; NULL
   if there is none. The caller's, called once per chapter either side has read marks for. */
typedef char *(*KirikiriScenarioFn)(const char *storage, void *context);
typedef GsProgram *(*KirikiriChapterFn)(const char *chapter, void *context);

/* Endings, read marks and image unlocks between KiriKiri's system flags (`system`, sf) and
   the converted game's globals (.3vglobal text) and read lines (.3vread); the two endings
   lists (endings.txt format, paired by name) may be NULL. Nothing is ever taken away. 1 on
   success (out filled; free with kirikiri_shared_free). */
int kirikiri_share_progress(const TjsValue *system, const char *globals, const unsigned char *reads, size_t reads_size,
	const char *kirikiri_endings, const char *converted_endings, KirikiriScenarioFn scenario, KirikiriChapterFn chapter,
	void *context, KirikiriShared *out);
void kirikiri_shared_free(KirikiriShared *shared);

#endif
