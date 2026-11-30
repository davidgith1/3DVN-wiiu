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

#endif
