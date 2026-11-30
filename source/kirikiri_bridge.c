/* Carrying a save between a KiriKiri game and its 3DVN conversion: see kirikiri_bridge.h. */
#include "kirikiri_bridge.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- the KAG scenario, as the converter reads it (tools/import_gsenjou.py) ---------- */

typedef struct {
	int line;      /* 0-based */
	char *key;     /* gs_text_key of the text: what the 3DVN script's line is compared by */
} Segment;

typedef struct {
	char **lines;
	int line_count;
	Segment *segments;
	int count, cap;
	char pending[GS_TEXT_LEN * 4];
	size_t pending_used;
} Scenario;

static int has_japanese(const char *text)
{
	for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
		if ((p[0] & 0xF0) != 0xE0 || (p[1] & 0xC0) != 0x80 || (p[2] & 0xC0) != 0x80) continue;
		unsigned c = (unsigned)(p[0] & 0x0F) << 12 | (unsigned)(p[1] & 0x3F) << 6 | (p[2] & 0x3F);
		if ((c >= 0x3040 && c <= 0x30FF) || (c >= 0x4E00 && c <= 0x9FFF)) return 1;
	}
	return 0;
}

/* the converter's add_segment: one say line (before it splits long ones into sentences) */
static void end_segment(Scenario *ks, int line)
{
	ks->pending[ks->pending_used] = '\0';
	ks->pending_used = 0;
	char *text = ks->pending;
	/* U+3000 (ideographic space) counts as a space; trimmed */
	for (char *p; (p = strstr(text, "\xe3\x80\x80")) != NULL;) memmove(p, p + 2, strlen(p + 2) + 1), *p = ' ';
	while (*text == ' ' || *text == '\t') ++text;
	if (*text == '\0' || has_japanese(text)) return;
	char key[GS_TEXT_LEN];
	gs_text_key(text, key, sizeof(key));
	if (ks->count == ks->cap) {
		int cap = ks->cap ? ks->cap * 2 : 256;
		Segment *segments = realloc(ks->segments, (size_t)cap * sizeof(*segments));
		if (segments == NULL) return;
		ks->segments = segments;
		ks->cap = cap;
	}
	Segment *segment = &ks->segments[ks->count];
	segment->line = line;
	segment->key = malloc(strlen(key) + 1);
	if (segment->key == NULL) return;
	strcpy(segment->key, key);
	++ks->count;
}

static void add_text(Scenario *ks, const char *text, size_t length)
{
	if (ks->pending_used + length >= sizeof(ks->pending)) length = sizeof(ks->pending) - 1 - ks->pending_used;
	memcpy(ks->pending + ks->pending_used, text, length);
	ks->pending_used += length;
}

static void text_line(Scenario *ks, const char *line, int number)
{
	const char *p = line;
	while (*p) {
		const char *open = strchr(p, '[');
		if (open == NULL) {
			add_text(ks, p, strlen(p));
			break;
		}
		const char *name = open + 1, *name_end = name;
		while (isalnum((unsigned char)*name_end) || *name_end == '_') ++name_end;
		const char *close = name_end > name ? strchr(name_end, ']') : NULL;
		const char *spaced = open + 1 + strspn(open + 1, " ");
		if (close == NULL && spaced > open + 1 && (!strncmp(spaced, "font", 4) || !strncmp(spaced, "resetfont", 9))
			&& strchr(spaced, ']') != NULL) {
			/* "[ font italic="true" ]": italics in the conversion (gsenjou-tools/fix_leaked_commands.py) */
			add_text(ks, p, (size_t)(open - p));
			p = strchr(spaced, ']') + 1;
			continue;
		}
		if (close == NULL) {   /* not a tag: text */
			add_text(ks, p, (size_t)(open + 1 - p));
			p = open + 1;
			continue;
		}
		add_text(ks, p, (size_t)(open - p));
		size_t length = (size_t)(name_end - name);
		if ((length == 2 && !strncmp(name, "nm", 2)) || (length == 1 && name[0] == 'l')
			|| (length == 3 && !strncmp(name, "wvl", 3)) || (length == 4 && !strncmp(name, "wveh", 4))
			|| (length == 2 && !strncmp(name, "np", 2))) {
			end_segment(ks, number);
		} else if (length == 1 && name[0] == 'r') {
			add_text(ks, " ", 1);
		}
		p = close + 1;
	}
	end_segment(ks, number);
}

static const char *trimmed(const char *line)
{
	while (*line == ' ' || *line == '\t') ++line;
	return line;
}

static int scenario_read(Scenario *ks, const char *text)
{
	memset(ks, 0, sizeof(*ks));
	int cap = 1;
	for (const char *p = text; *p; ++p) cap += *p == '\n';
	ks->lines = calloc((size_t)cap, sizeof(char *));
	if (ks->lines == NULL) return 0;
	const char *p = text;
	while (*p && ks->line_count < cap) {
		size_t length = strcspn(p, "\n");
		char *line = malloc(length + 1);
		if (line == NULL) break;
		memcpy(line, p, length);
		line[length] = '\0';
		if (length > 0 && line[length - 1] == '\r') line[length - 1] = '\0';
		ks->lines[ks->line_count++] = line;
		p += length + (p[length] == '\n');
	}
	int skipping = 0;
	for (int n = 0; n < ks->line_count; ++n) {
		const char *probe = trimmed(ks->lines[n]);
		if (skipping) {
			if (!strncmp(probe, "@endscript", 10)) skipping = 0;
			continue;
		}
		if (!strncmp(probe, "@iscript", 8) || !strncmp(probe, "[iscript]", 9)) {
			skipping = 1;
			continue;
		}
		if (*probe == '\0' || *probe == ';' || *probe == '*' || *probe == '@') continue;
		text_line(ks, ks->lines[n], n);
	}
	return 1;
}

static void scenario_free(Scenario *ks)
{
	for (int i = 0; i < ks->line_count; ++i) free(ks->lines[i]);
	for (int i = 0; i < ks->count; ++i) free(ks->segments[i].key);
	free(ks->lines);
	free(ks->segments);
	memset(ks, 0, sizeof(*ks));
}

/* Whether line n is the label ("*p20" matches "*p20|" and "*p20|title"). */
static int is_label(const Scenario *ks, int n, const char *label)
{
	const char *line = ks->lines[n];
	size_t length = strlen(label);
	return line[0] == '*' && !strncmp(line, label, length)
		&& (line[length] == '\0' || line[length] == '|' || line[length] == ' ' || line[length] == '\t');
}

static int find_label_line(const Scenario *ks, const char *label, int near)
{
	int best = -1;
	for (int n = 0; n < ks->line_count; ++n) {
		if (is_label(ks, n, label) && (best < 0 || abs(n - near) < abs(best - near))) best = n;
	}
	return best;
}

/* A 3DVN line's key matches a segment's: the same, or the first sentence of it (the
   converter splits long lines). */
static int key_matches(const char *say, const char *segment)
{
	size_t length = strlen(say);
	if (length == 0) return 0;
	if (!strcmp(say, segment)) return 1;
	return length >= 8 && !strncmp(segment, say, length);
}

/* ...or any sentence of it (a later piece of a split line) */
static int key_within(const char *say, const char *segment)
{
	return key_matches(say, segment) || (strlen(say) >= 12 && strstr(segment, say) != NULL);
}

/* the converted chapter's dialogue lines, as keys */
typedef struct {
	int pc;
	char *key;
} Say;

/* The chapter's dialogue instructions with their keys (malloc'd; -1 on an error). */
static int chapter_says(const GsProgram *chapter, Say **out)
{
	int code = gs_code_count(chapter), count = 0;
	Say *says = malloc(sizeof(*says) * (size_t)(code > 0 ? code : 1));
	*out = says;
	if (says == NULL) return -1;
	char key[GS_TEXT_LEN];
	for (int pc = 0; pc < code; ++pc) {
		if (gs_say_text(chapter, pc, key, sizeof(key)) == NULL) continue;
		says[count].key = malloc(strlen(key) + 1);
		if (says[count].key == NULL) break;
		strcpy(says[count].key, key);
		says[count++].pc = pc;
	}
	return count;
}

static void says_free(Say *says, int count)
{
	for (int i = 0; i < count; ++i) free(says[i].key);
	free(says);
}

/* kirikiri_find_in_program on a read scenario and the chapter's dialogue: the index in
   `says` of the first line after the label on line `at`, or -1. */
static int label_start(const Scenario *ks, const Say *says, int say_count, int code, int at)
{
	int first = 0;
	while (first < ks->count && ks->segments[first].line <= at) ++first;
	int start = first;
	while (start < ks->count && ks->segments[start].key[0] == '\0') ++start;
	if (start >= ks->count) return -1;
	int skipped = start - first, result = -1, best_score = -1, best_gap = 0;
	double where = (double)at / (ks->line_count ? ks->line_count : 1), best_distance = 0;
	for (int i = 0; i < say_count; ++i) {
		if (!key_matches(says[i].key, ks->segments[start].key)) continue;
		/* how many of the next lines follow it in the same order, and how many other
		   lines come between them (the same line twice in a scene: the closer follow) */
		int score = 0, gap = 0, from = i;
		for (int s = start + 1; s < ks->count && s <= start + 6; ++s) {
			if (ks->segments[s].key[0] == '\0') continue;
			for (int next = from + 1; next < say_count && next <= from + 8; ++next) {
				if (key_within(says[next].key, ks->segments[s].key)) {
					++score;
					gap += next - from - 1;
					from = next;
					break;
				}
			}
		}
		double distance = fabs((double)says[i].pc / (code ? code : 1) - where);
		if (score > best_score || (score == best_score && (gap < best_gap || (gap == best_gap && distance < best_distance)))) {
			best_score = score;
			best_gap = gap;
			best_distance = distance;
			result = i;
		}
	}
	if (result >= 0) result = result > skipped ? result - skipped : 0;   /* back over the wordless lines */
	return result;
}

/* ---------- KiriKiri -> 3DVN ---------- */

int kirikiri_find_in_program(const GsProgram *chapter, const char *ks_text, const char *label, int line)
{
	Scenario ks;
	if (chapter == NULL || ks_text == NULL || !scenario_read(&ks, ks_text)) return -1;
	Say *says = NULL;
	int at = find_label_line(&ks, label, line), result = -1, count = chapter_says(chapter, &says);
	if (at >= 0 && count > 0) {
		int index = label_start(&ks, says, count, gs_code_count(chapter), at);
		if (index >= 0) result = says[index].pc;
	}
	says_free(says, count > 0 ? count : 0);
	scenario_free(&ks);
	return result;
}

int kirikiri_slot_position(const TjsValue *slot, char *storage, size_t storage_size, char *label,
	size_t label_size, int *line)
{
	const char *name = tjs_string_at(slot, "core.mainConductor.storageName");
	const char *where = tjs_string_at(slot, "core.mainConductor.curLabel");
	double number = 0;
	if (name == NULL || where == NULL || where[0] != '*') return 0;
	tjs_number_at(slot, "core.mainConductor.curLine", &number);
	snprintf(storage, storage_size, "%s", name);
	snprintf(label, label_size, "%s", where);
	*line = (int)number;
	return 1;
}

static void set_var(GsState *state, const char *name, const char *text, long number, int is_text)
{
	int at = 0;
	while (at < state->var_count && strcmp(state->vars[at].name, name)) ++at;
	if (at == state->var_count) {
		if (state->var_count >= GS_MAX_VARS) return;
		++state->var_count;
		memset(&state->vars[at], 0, sizeof(state->vars[at]));
		snprintf(state->vars[at].name, GS_NAME_LEN, "%s", name);
	}
	GsValue *value = &state->vars[at].value;
	memset(value, 0, sizeof(*value));
	value->is_str = is_text;
	value->num = number;
	if (is_text) snprintf(value->str, GS_STR_LEN, "%s", text);
}

/* The KAG game flags the converted scripts use: user.flag_*, user.badflag_* (numbers). */
static void set_flags(GsState *state, const TjsValue *slot)
{
	const TjsValue *user = tjs_get(slot, "user");
	for (int i = 0; user != NULL && user->type == TJS_DICT && i < user->count; ++i) {
		const char *key = user->keys[i];
		if (strncmp(key, "flag_", 5) && strncmp(key, "badflag_", 8)) continue;
		if (strlen(key) >= GS_NAME_LEN || user->items[i]->type != TJS_NUMBER) continue;
		set_var(state, key, NULL, (long)user->items[i]->number, 0);
	}
}

static void log_line(Backlog *log, const GsEvent *say)
{
	int slot;
	if (log->count < BACKLOG_MAX) {
		slot = (log->start + log->count++) % BACKLOG_MAX;
	} else {
		slot = log->start;
		log->start = (log->start + 1) % BACKLOG_MAX;
	}
	snprintf(log->entries[slot].speaker, GS_NAME_LEN, "%s", say->speaker);
	snprintf(log->entries[slot].text, GS_TEXT_LEN, "%s", say->text);
	log->entries[slot].color = say->color;
}

static void scene_event(Scene *scene, const GsEvent *e)
{
	if (e->type == GS_EV_BG || e->type == GS_EV_BGLOOP) {
		snprintf(scene->bg, GS_STR_LEN, "%s", e->asset);
		scene->bg_prev[0] = '\0';
		scene->bg_elapsed = scene->bg_duration = 0.0f;
	} else if (e->type == GS_EV_MUSIC) {
		snprintf(scene->music, GS_STR_LEN, "%s", e->asset);
	} else if (e->type == GS_EV_SHOW) {
		Sprite *sprite = NULL;
		for (int i = 0; i < MAX_SPRITES && sprite == NULL; ++i) {
			if (scene->sprites[i].active && !strcmp(scene->sprites[i].name, e->name)) sprite = &scene->sprites[i];
		}
		for (int i = 0; i < MAX_SPRITES && sprite == NULL; ++i) {
			if (!scene->sprites[i].active) sprite = &scene->sprites[i];
		}
		if (sprite == NULL) return;
		memset(sprite, 0, sizeof(*sprite));
		sprite->active = 1;
		snprintf(sprite->name, GS_NAME_LEN, "%s", e->name);
		snprintf(sprite->asset, GS_STR_LEN, "%s", e->asset);
		snprintf(sprite->pos, GS_NAME_LEN, "%s", e->pos);
		sprite->alpha = sprite->from = sprite->to = 1.0f;
	} else if (e->type == GS_EV_HIDE) {
		for (int i = 0; i < MAX_SPRITES; ++i) {
			if (scene->sprites[i].active && (!strcmp(e->name, "*") || !strcmp(scene->sprites[i].name, e->name))) {
				memset(&scene->sprites[i], 0, sizeof(scene->sprites[i]));
			}
		}
	}
}

int kirikiri_build_save(const GsProgram *chapter, const char *chapter_name, int say_pc, const TjsValue *slot,
	const GsState *previous, long long saved_at, unsigned script_hash, SaveData *out)
{
	if (chapter == NULL || gs_say_text(chapter, say_pc, NULL, 0) == NULL) return 0;
	memset(out, 0, sizeof(*out));
	GsState *state = &out->state;
	gs_state_init(chapter, state);
	if (previous != NULL) {   /* the 3DVN side's own variables (nonero: adult scenes or not) */
		for (int i = 0; i < previous->var_count; ++i) state->vars[i] = previous->vars[i];
		state->var_count = previous->var_count;
	}
	set_var(state, "_script", chapter_name, 0, 1);
	set_flags(state, slot);
	/* the chapter from its start to the line: its scene and the lines before it (at a
	   choice the first option; if that never gets there, the second, ...) */
	GsEvent event;
	int reached = 0;
	for (int choice = 0; choice < 4 && !reached; ++choice) {
		GsState run = *state;
		run.pc = 0;
		run.call_depth = 0;
		run.pending_menu = -1;
		run.pending_count = 0;
		memset(&out->scene, 0, sizeof(out->scene));
		memset(&out->backlog, 0, sizeof(out->backlog));
		int menus = 0;
		for (int step = 0; step < 400000 && !reached; ++step) {
			memset(&event, 0, sizeof(event));
			gs_next(chapter, &run, &event);
			if (event.type == GS_EV_SAY) {
				if (run.pc == say_pc + 1) reached = 1;
				log_line(&out->backlog, &event);
			} else if (event.type == GS_EV_MENU) {
				++menus;
				if (!gs_choose(chapter, &run, choice < event.choice_count ? choice : 0)) break;
			} else if (event.type == GS_EV_END || event.type == GS_EV_ERROR || event.type == GS_EV_SCRIPT) {
				break;
			} else {
				scene_event(&out->scene, &event);
			}
		}
		if (menus == 0) break;   /* no choices on the way: another try goes the same way */
	}
	if (reached) {
		out->event = event;
	} else {   /* not on the way (a branch went elsewhere): the line alone, no scene */
		memset(&out->scene, 0, sizeof(out->scene));
		memset(&out->backlog, 0, sizeof(out->backlog));
		memset(&out->event, 0, sizeof(out->event));
		out->event.type = GS_EV_SAY;
		snprintf(out->event.text, GS_TEXT_LEN, "%s", gs_say_text(chapter, say_pc, NULL, 0));
		log_line(&out->backlog, &out->event);
	}
	/* the KAG flags are the truth at the label (the replay may have set some on its way) */
	set_flags(state, slot);
	state->pc = say_pc + 1;
	state->call_depth = 0;
	state->pending_menu = -1;
	state->pending_count = 0;
	out->header.magic = SAVE_MAGIC;
	out->header.script_hash = script_hash;
	out->header.saved_at = saved_at;
	char preview[GS_TEXT_LEN + GS_NAME_LEN + 8];
	if (out->event.speaker[0]) snprintf(preview, sizeof(preview), "%s: %s", out->event.speaker, out->event.text);
	else snprintf(preview, sizeof(preview), "%s", out->event.text);
	for (char *c = preview; *c; ++c) if (*c == '\n') *c = ' ';
	size_t length = strlen(preview);
	if (length >= sizeof(out->header.preview)) {
		length = sizeof(out->header.preview) - 1;
		while (length > 0 && ((unsigned char)preview[length] & 0xC0) == 0x80) --length;
	}
	memcpy(out->header.preview, preview, length);
	out->header.preview[length] = '\0';
	return 1;
}

/* ---------- 3DVN -> KiriKiri ---------- */

int kirikiri_find_label(const char *ks_text, const SaveData *save, const GsProgram *chapter, char *label,
	size_t label_size, int *line)
{
	/* the lines, newest last: the backlog (it ends with the line on screen) */
	char keys[8][GS_TEXT_LEN];
	int count = 0, wordless = 0;   /* lines without words ("......") after the newest with words */
	const Backlog *log = &save->backlog;
	if (log->count > 0 && log->count <= BACKLOG_MAX && log->start >= 0 && log->start < BACKLOG_MAX) {
		for (int age = log->count - 1; age >= 0 && count < 8; --age) {
			char key[GS_TEXT_LEN];
			gs_text_key(log->entries[(log->start + age) % BACKLOG_MAX].text, key, sizeof(key));
			if (key[0]) snprintf(keys[count++], GS_TEXT_LEN, "%s", key);   /* keys[0]: the newest */
			else if (count == 0) ++wordless;
		}
	}
	if (save->event.type == GS_EV_SAY) {
		char key[GS_TEXT_LEN];
		gs_text_key(save->event.text, key, sizeof(key));
		if (key[0] && (count == 0 || strcmp(keys[0], key))) {
			memmove(keys[1], keys[0], sizeof(keys[0]) * (size_t)(count < 7 ? count : 7));
			snprintf(keys[0], GS_TEXT_LEN, "%s", key);
			if (count < 8) ++count;
		}
	}
	Scenario ks;
	if (count == 0 || ks_text == NULL || !scenario_read(&ks, ks_text)) return 0;
	double where = chapter != NULL && gs_code_count(chapter) > 0 ? (double)save->state.pc / gs_code_count(chapter) : -1.0;
	int best = -1, best_score = -1, best_gap = 0;
	double best_distance = 0;
	for (int i = 0; i < ks.count; ++i) {
		if (!key_within(keys[0], ks.segments[i].key)) continue;
		int score = 0, gap = 0, from = i;
		for (int k = 1; k < count; ++k) {   /* the lines before it, before it here too (the closer the better) */
			for (int back = from - 1; back >= 0 && back >= from - 8; --back) {
				if (key_within(keys[k], ks.segments[back].key)) {
					++score;
					gap += from - back - 1;
					from = back;
					break;
				}
			}
		}
		double distance = where >= 0 ? fabs((double)ks.segments[i].line / (ks.line_count ? ks.line_count : 1) - where) : 0;
		if (score > best_score || (score == best_score && (gap < best_gap || (gap == best_gap && distance < best_distance)))) {
			best = i;
			best_score = score;
			best_gap = gap;
			best_distance = distance;
		}
	}
	int found = 0;
	if (best >= 0) {   /* forward over the wordless lines shown after it */
		for (int k = 0; k < wordless && best + 1 < ks.count && ks.segments[best + 1].key[0] == '\0'; ++k) ++best;
	}
	for (int n = best >= 0 ? ks.segments[best].line : -1; n >= 0; --n) {
		const char *text = ks.lines[n];
		if (text[0] != '*' || strchr(text, '|') == NULL) continue;   /* saveable labels only */
		size_t length = strcspn(text, "| \t");
		if (length >= label_size) break;
		snprintf(label, label_size, "%.*s", (int)length, text);
		*line = n;
		found = 1;
		break;
	}
	scenario_free(&ks);
	return found;
}

static int command_is(const char *line, const char *name)
{
	size_t length = strlen(name);
	return line[0] == '@' && !strncmp(line + 1, name, length)
		&& (line[1 + length] == '\0' || line[1 + length] == ' ' || line[1 + length] == '\t');
}

char *kirikiri_start_script(const char *ks_text, const char *storage, const char *label, int line, const GsState *vars)
{
	Scenario ks;
	if (!scenario_read(&ks, ks_text)) return NULL;
	/* what the scenario had set up before the label: picture, display mode, music */
	const char *picture = NULL, *mode = "@avg", *music = NULL;
	int skipping = 0;
	for (int n = 0; n < line && n < ks.line_count; ++n) {
		const char *probe = trimmed(ks.lines[n]);
		if (skipping) {
			skipping = strncmp(probe, "@endscript", 10) != 0;
			continue;
		}
		if (!strncmp(probe, "@iscript", 8)) skipping = 1;
		else if (command_is(probe, "bg") || command_is(probe, "ev") || command_is(probe, "black") || command_is(probe, "white")) picture = probe;
		else if (command_is(probe, "avg") || command_is(probe, "novel")) mode = probe;
		else if (command_is(probe, "bgm")) music = probe;
		else if (command_is(probe, "fobgm") || command_is(probe, "stopbgm")) music = NULL;
	}
	size_t cap = 4096 + (size_t)GS_MAX_VARS * 80;
	char *out = malloc(cap);
	if (out == NULL) {
		scenario_free(&ks);
		return NULL;
	}
	size_t used = (size_t)snprintf(out, cap,
		"; written by 3DVN: continue a 3DVN save of this game (run once by 3DVN's TJS prelude)\n"
		"*start\n"
		"@eval exp=\"kag.rightClickHook.clear()\"\n"
		"@full_clear\n"
		"@call storage=\"gameinit.ks\"\n"
		"@history output=true enabled=true\n");
	for (int i = 0; vars != NULL && i < vars->var_count && used + 128 < cap; ++i) {
		const GsVar *var = &vars->vars[i];
		if (var->value.is_str || (strncmp(var->name, "flag_", 5) && strncmp(var->name, "badflag_", 8))) continue;
		int ok = 1;
		for (const char *c = var->name; *c; ++c) ok &= isalnum((unsigned char)*c) || *c == '_';
		if (ok) used += (size_t)snprintf(out + used, cap - used, "@eval exp=\"f.%s=%ld\"\n", var->name, var->value.num);
	}
	used += (size_t)snprintf(out + used, cap - used, "@black\n%s\n", mode);
	if (music != NULL) used += (size_t)snprintf(out + used, cap - used, "%s\n", music);
	if (picture != NULL && (command_is(picture, "bg") || command_is(picture, "ev"))) {
		used += (size_t)snprintf(out + used, cap - used, "%.300s\n@show\n", picture);
	}
	snprintf(out + used, cap - used, "@jump storage=\"%s\" target=\"%s\"\n", storage, label);
	scenario_free(&ks);
	return out;
}

/* ---------- progress shared by the two games ---------- */

/* The next label line after line n (or the end). */
static int next_label_line(const Scenario *ks, int n)
{
	for (++n; n < ks->line_count; ++n) {
		if (ks->lines[n][0] == '*') return n;
	}
	return ks->line_count;
}

/* After the label's last line in `says`: its own lines followed from `first` (each within
   the next 8), then the pieces of the last one (the converter splits long lines) and lines
   without words. */
static int label_walk_end(const Scenario *ks, const Say *says, int say_count, int first, int line)
{
	int next = next_label_line(ks, line), cursor = first;
	const char *last = NULL;
	for (int s = 0; s < ks->count; ++s) {
		const Segment *segment = &ks->segments[s];
		if (segment->line <= line || segment->line >= next || segment->key[0] == '\0') continue;
		for (int k = cursor; k < say_count && k <= cursor + 8; ++k) {
			if (key_within(says[k].key, segment->key)) {
				cursor = k;
				last = segment->key;
				break;
			}
		}
	}
	while (last != NULL && cursor + 1 < say_count) {
		const char *key = says[cursor + 1].key;
		if (key[0] != '\0' && (strlen(key) < 4 || strstr(last, key) == NULL)) break;
		++cursor;
	}
	return cursor + 1;
}

int kirikiri_label_lines(const GsProgram *chapter, const char *ks_text, KirikiriLabel **out)
{
	*out = NULL;
	Scenario ks;
	if (chapter == NULL || ks_text == NULL || !scenario_read(&ks, ks_text)) return -1;
	Say *says = NULL;
	int say_count = chapter_says(chapter, &says), code = gs_code_count(chapter), cap = 1, count = 0;
	for (int n = 0; n < ks.line_count; ++n) cap += ks.lines[n][0] == '*';
	KirikiriLabel *labels = calloc((size_t)cap, sizeof(*labels));
	if (labels == NULL || say_count < 0) {
		free(labels);
		says_free(says, say_count > 0 ? say_count : 0);
		scenario_free(&ks);
		return -1;
	}
	for (int n = 0; n < ks.line_count; ++n) {
		const char *text = ks.lines[n];
		size_t length = text[0] == '*' ? strcspn(text + 1, "| \t") : 0;
		if (length == 0 || length > 40 || text[2] == '-') continue;   /* "*-x": a local label, no read mark */
		/* KAG names the n-th label of a repeated name "name:n" */
		int same = 1;
		for (int k = 0; k < count; ++k) {
			same += !strncmp(labels[k].name, text + 1, length) && (labels[k].name[length] == '\0' || labels[k].name[length] == ':');
		}
		KirikiriLabel *label = &labels[count++];
		if (same > 1) snprintf(label->name, sizeof(label->name), "%.*s:%d", (int)length, text + 1, same);
		else snprintf(label->name, sizeof(label->name), "%.*s", (int)length, text + 1);
		label->line = n;
		label->first = label->end = -1;
		/* only a label with text of its own has lines */
		int next = next_label_line(&ks, n), own = 0;
		for (int s = 0; s < ks.count; ++s) own += ks.segments[s].line > n && ks.segments[s].line < next && ks.segments[s].key[0];
		if (own > 0) label->first = label_start(&ks, says, say_count, code, n);
	}
	/* a label's lines end where the next label found after it starts, or after its own last
	   line (the converter puts the scenes a chapter calls after its end) */
	for (int i = 0; i < count; ++i) {
		if (labels[i].first < 0) continue;
		int end = say_count;
		for (int j = i + 1; j < count; ++j) {
			if (labels[j].first > labels[i].first) {
				end = labels[j].first;
				break;
			}
		}
		int walked = label_walk_end(&ks, says, say_count, labels[i].first, labels[i].line);
		labels[i].end = walked < end ? walked : end;
	}
	for (int i = 0; i < count; ++i) {
		if (labels[i].first < 0) continue;
		labels[i].lines = labels[i].end - labels[i].first;
		labels[i].first = says[labels[i].first].pc;
		labels[i].end = labels[i].end < say_count ? says[labels[i].end].pc : code;
	}
	says_free(says, say_count);
	scenario_free(&ks);
	*out = labels;
	return count;
}

/* the converted game's globals ("name value" lines) */
typedef struct {
	char name[GS_NAME_LEN];
	long value;
} Global;

/* its read lines: records [u8 name length][name][u32 LE size][bits] */
typedef struct {
	char name[256];
	unsigned char *bits;
	unsigned size;
} ReadRecord;

typedef struct {
	char name[64];
	char vars[6][64];
	int count;
} EndingEntry;

static int parse_endings(const char *text, EndingEntry *list, int max)
{
	int count = 0;
	while (text != NULL && *text && count < max) {
		size_t length = strcspn(text, "\n");
		char line[256];
		snprintf(line, sizeof(line), "%.*s", (int)(length < sizeof(line) ? length : sizeof(line) - 1), text);
		text += length + (text[length] == '\n');
		char *equals = strrchr(line, '='), *start = line;
		while (*start == ' ' || *start == '\t') ++start;
		if (equals == NULL || *start == '#') continue;
		*equals = '\0';
		char *end = equals;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
		EndingEntry *entry = &list[count];
		snprintf(entry->name, sizeof(entry->name), "%.63s", start);
		entry->count = 0;
		for (char *word = strtok(equals + 1, " \t\r,|"); word != NULL && entry->count < 6; word = strtok(NULL, " \t\r,|")) {
			if (!strncmp(word, "sf.", 3)) word += 3;
			snprintf(entry->vars[entry->count++], sizeof(entry->vars[0]), "%s", word);
		}
		if (entry->name[0] && entry->count > 0) ++count;
	}
	return count;
}

static int same_name(const char *a, const char *b)
{
	for (; *a && *b; ++a, ++b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
	}
	return *a == *b;
}

static int system_seen(const TjsValue *system, const char *path)
{
	double value = 0;
	return system != NULL && tjs_number_at(system, path, &value) && value != 0;
}

/* sets "name" or "chapter.key" to 1 in the additions; 1 if it was not there yet */
static int add_flag(TjsValue *add, const char *path)
{
	const char *dot = strchr(path, '.');
	TjsValue *dict = add;
	char chapter[128];
	if (dot != NULL) {
		snprintf(chapter, sizeof(chapter), "%.*s", (int)(dot - path), path);
		dict = tjs_get(add, chapter);
		if (dict == NULL) {
			dict = tjs_new(TJS_DICT);
			if (dict == NULL) return 0;
			tjs_set(add, chapter, dict);
		}
		path = dot + 1;
	}
	if (tjs_get(dict, path) != NULL) return 0;
	tjs_set(dict, path, tjs_new_number(1));
	return 1;
}

static long *global_value(Global *globals, int count, const char *name)
{
	for (int i = 0; i < count; ++i) {
		if (!strcmp(globals[i].name, name)) return &globals[i].value;
	}
	return NULL;
}

static ReadRecord *read_record(ReadRecord *records, int *count, int max, const char *name, int create)
{
	for (int i = 0; i < *count; ++i) {
		if (!strcmp(records[i].name, name)) return &records[i];
	}
	if (!create || *count >= max || strlen(name) >= sizeof(records[0].name)) return NULL;
	ReadRecord *record = &records[(*count)++];
	snprintf(record->name, sizeof(record->name), "%s", name);
	record->bits = NULL;
	record->size = 0;
	return record;
}

static int bit_set(const ReadRecord *record, int index)
{
	return record != NULL && index >= 0 && (unsigned)index / 8 < record->size && (record->bits[index / 8] >> (index % 8) & 1);
}

static int set_bit(ReadRecord *record, int index)
{
	if (index < 0 || bit_set(record, index)) return 0;
	if ((unsigned)index / 8 >= record->size) {
		unsigned size = (unsigned)index / 8 + 64;
		unsigned char *grown = realloc(record->bits, size);
		if (grown == NULL) return 0;
		memset(grown + record->size, 0, size - record->size);
		record->bits = grown;
		record->size = size;
	}
	record->bits[index / 8] |= (unsigned char)(1u << (index % 8));
	return 1;
}

/* The images a label's part of the scenario shows: KAG's simg (behind @bg, @ev, ...) sets
   sf[storage], which unlocks it in the game's CG mode. */
static int add_label_images(TjsValue *add, const TjsValue *system, const Scenario *ks, int line)
{
	static const char *const commands[] = {"bg", "ev", "addimg", "strans", "simg", "bg_mosaic", "ev_mosaic"};
	int added = 0, end = next_label_line(ks, line);
	for (int n = line + 1; n < end; ++n) {
		const char *probe = trimmed(ks->lines[n]);
		int image = 0;
		for (size_t c = 0; c < sizeof(commands) / sizeof(commands[0]) && !image; ++c) image = command_is(probe, commands[c]);
		const char *at = image ? strstr(probe, " storage=") : NULL;
		if (at == NULL) continue;
		at += 9;
		if (*at == '"') ++at;
		size_t length = strcspn(at, "\" \t");
		if (length == 0 || length > 60 || *at == '&' || *at == '%') continue;
		char storage[64];
		snprintf(storage, sizeof(storage), "%.*s", (int)length, at);
		if (strchr(storage, '.') != NULL || system_seen(system, storage)) continue;
		added += add_flag(add, storage);
	}
	return added;
}

int kirikiri_share_progress(const TjsValue *system, const char *globals_text, const unsigned char *reads, size_t reads_size,
	const char *kirikiri_endings, const char *converted_endings, KirikiriScenarioFn scenario, KirikiriChapterFn chapter,
	void *context, KirikiriShared *out)
{
	enum { MAX_GLOBALS = 1024, MAX_RECORDS = 512, MAX_ENDINGS = 40, MAX_CHAPTERS = 512 };
	memset(out, 0, sizeof(*out));
	TjsValue *add = tjs_new(TJS_DICT);
	Global *globals = calloc(MAX_GLOBALS, sizeof(*globals));
	ReadRecord *records = calloc(MAX_RECORDS, sizeof(*records));
	EndingEntry *endings = calloc(2 * MAX_ENDINGS, sizeof(*endings));
	char (*chapters)[64] = calloc(MAX_CHAPTERS, sizeof(*chapters));
	int global_count = 0, record_count = 0, chapter_count = 0, globals_changed = 0, reads_changed = 0, ok = 0;
	if (add == NULL || globals == NULL || records == NULL || endings == NULL || chapters == NULL) goto done;
	for (const char *p = globals_text; p != NULL && *p;) {
		char name[GS_NAME_LEN];
		long value;
		if (global_count < MAX_GLOBALS && sscanf(p, "%31s %ld", name, &value) == 2) {
			long *known = global_value(globals, global_count, name);
			if (known != NULL) {
				if (value > *known) *known = value;
			} else {
				snprintf(globals[global_count].name, GS_NAME_LEN, "%s", name);
				globals[global_count++].value = value;
			}
		}
		p = strchr(p, '\n');
		if (p != NULL) ++p;
	}
	for (size_t pos = 0; reads != NULL && pos + 5 <= reads_size;) {
		unsigned length = reads[pos];
		if (pos + 1 + length + 4 > reads_size) break;
		const unsigned char *s = reads + pos + 1 + length;
		unsigned size = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
		if (size > reads_size || pos + 5 + length + size > reads_size) break;
		char name[256];
		memcpy(name, reads + pos + 1, length);
		name[length] = '\0';
		ReadRecord *record = read_record(records, &record_count, MAX_RECORDS, name, 1);
		for (unsigned k = 0; record != NULL && k < size * 8; ++k) {
			if (s[4 + k / 8] >> (k % 8) & 1) set_bit(record, (int)k);
		}
		if (record != NULL && record->size < size) {   /* keep the record's length */
			unsigned char *grown = realloc(record->bits, size);
			if (grown != NULL) {
				memset(grown + record->size, 0, size - record->size);
				record->bits = grown;
				record->size = size;
			}
		}
		pos += 5 + length + size;
	}

	/* endings, paired by name */
	EndingEntry *ours = endings, *theirs = endings + MAX_ENDINGS;
	int our_count = parse_endings(kirikiri_endings, ours, MAX_ENDINGS);
	int their_count = parse_endings(converted_endings, theirs, MAX_ENDINGS);
	for (int e = 0; e < our_count; ++e) {
		const EndingEntry *other = NULL;
		for (int t = 0; t < their_count && other == NULL; ++t) {
			if (same_name(ours[e].name, theirs[t].name)) other = &theirs[t];
		}
		if (other == NULL) continue;
		int kirikiri_seen = 0, converted_seen = 0;
		for (int v = 0; v < ours[e].count; ++v) kirikiri_seen |= system_seen(system, ours[e].vars[v]);
		for (int v = 0; v < other->count; ++v) {
			long *value = global_value(globals, global_count, other->vars[v]);
			converted_seen |= value != NULL && *value != 0;
		}
		if (kirikiri_seen && !converted_seen && global_count < MAX_GLOBALS && strlen(other->vars[0]) < GS_NAME_LEN) {
			long *value = global_value(globals, global_count, other->vars[0]);
			if (value == NULL) {
				snprintf(globals[global_count].name, GS_NAME_LEN, "%.31s", other->vars[0]);
				value = &globals[global_count++].value;
			}
			*value = 1;
			globals_changed = 1;
			++out->endings_to_3dvn;
		} else if (converted_seen && !kirikiri_seen) {
			for (int v = 0; v < ours[e].count; ++v) add_flag(add, ours[e].vars[v]);
			++out->endings_to_kirikiri;
		}
	}

	/* read marks: the chapters either side has some for */
	for (int i = 0; system != NULL && system->type == TJS_DICT && i < system->count && chapter_count < MAX_CHAPTERS; ++i) {
		if (system->items[i]->type == TJS_DICT && strlen(system->keys[i]) < 60) {
			snprintf(chapters[chapter_count++], 64, "%s", system->keys[i]);
		}
	}
	for (int i = 0; i < record_count && chapter_count < MAX_CHAPTERS; ++i) {
		const char *name = records[i].name;
		if (strncmp(name, "ch/", 3) || strlen(name) >= 63) continue;
		int known = 0;
		for (int c = 0; c < chapter_count && !known; ++c) known = !strcmp(chapters[c], name + 3);
		if (!known) snprintf(chapters[chapter_count++], 64, "%s", name + 3);
	}
	for (int c = 0; c < chapter_count; ++c) {
		char storage[80], script[80];
		snprintf(storage, sizeof(storage), "%s.ks", chapters[c]);
		snprintf(script, sizeof(script), "ch/%s", chapters[c]);
		if (strchr(chapters[c], '/') != NULL || strstr(chapters[c], "..") != NULL) continue;
		char *ks_text = scenario(storage, context);
		GsProgram *program = ks_text != NULL ? chapter(script, context) : NULL;
		KirikiriLabel *labels = NULL;
		int count = program != NULL ? kirikiri_label_lines(program, ks_text, &labels) : -1;
		Scenario ks;
		int have_ks = count > 0 && scenario_read(&ks, ks_text);
		const TjsValue *marks = tjs_get(system, chapters[c]);
		ReadRecord *record = read_record(records, &record_count, MAX_RECORDS, script, 0);
		int *read_here = have_ks ? calloc((size_t)count, sizeof(int)) : NULL;
		/* read in 3DVN: every line of the label; a label without text of its own: as the
		   next label that has some */
		for (int i = count - 1; read_here != NULL && i >= 0; --i) {
			if (labels[i].first < 0) {
				read_here[i] = i + 1 < count && read_here[i + 1];
				continue;
			}
			int all = labels[i].lines > 0;
			for (int pc = labels[i].first; pc < labels[i].end && all; ++pc) {
				if (gs_say_text(program, pc, NULL, 0) != NULL) all = bit_set(record, pc + 1);
			}
			read_here[i] = all;
		}
		for (int i = 0; read_here != NULL && i < count; ++i) {
			char key[80];
			snprintf(key, sizeof(key), "trail_%s", labels[i].name);
			int read_there = system_seen(marks, key);
			if (read_there && !read_here[i] && labels[i].first >= 0) {
				/* 3DVN marks a line read at the instruction after it */
				if (record == NULL) record = read_record(records, &record_count, MAX_RECORDS, script, 1);
				for (int pc = labels[i].first; record != NULL && pc < labels[i].end; ++pc) {
					if (gs_say_text(program, pc, NULL, 0) != NULL && set_bit(record, pc + 1)) {
						++out->lines_to_3dvn;
						reads_changed = 1;
					}
				}
			} else if (read_here[i] && !read_there) {
				char path[160];
				snprintf(path, sizeof(path), "%s.%s", chapters[c], key);
				if (add_flag(add, path)) ++out->labels_to_kirikiri;
				out->images_to_kirikiri += add_label_images(add, system, &ks, labels[i].line);
			}
		}
		free(read_here);
		if (have_ks) scenario_free(&ks);
		free(labels);
		gs_free(program);
		free(ks_text);
	}

	if (globals_changed) {
		out->globals = malloc((size_t)global_count * (GS_NAME_LEN + 24) + 1);
		if (out->globals == NULL) goto done;
		size_t used = 0;
		out->globals[0] = '\0';
		for (int i = 0; i < global_count; ++i) {
			used += (size_t)sprintf(out->globals + used, "%s %ld\n", globals[i].name, globals[i].value);
		}
	}
	if (reads_changed) {
		size_t total = 0;
		for (int i = 0; i < record_count; ++i) total += 5 + strlen(records[i].name) + records[i].size;
		out->reads = malloc(total ? total : 1);
		if (out->reads == NULL) goto done;
		for (int i = 0; i < record_count; ++i) {
			size_t length = strlen(records[i].name);
			unsigned size = records[i].size;
			unsigned char *at = out->reads + out->reads_size;
			at[0] = (unsigned char)length;
			memcpy(at + 1, records[i].name, length);
			at[1 + length] = (unsigned char)size;
			at[2 + length] = (unsigned char)(size >> 8);
			at[3 + length] = (unsigned char)(size >> 16);
			at[4 + length] = (unsigned char)(size >> 24);
			if (size > 0) memcpy(at + 5 + length, records[i].bits, size);
			out->reads_size += 5 + length + size;
		}
	}
	if (add->count > 0) {
		out->system = add;
		add = NULL;
	}
	ok = 1;
done:
	tjs_free(add);
	for (int i = 0; records != NULL && i < record_count; ++i) free(records[i].bits);
	free(records);
	free(globals);
	free(endings);
	free(chapters);
	if (!ok) kirikiri_shared_free(out);
	return ok;
}

void kirikiri_shared_free(KirikiriShared *shared)
{
	tjs_free(shared->system);
	free(shared->globals);
	free(shared->reads);
	memset(shared, 0, sizeof(*shared));
}
