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

/* ---------- KiriKiri -> 3DVN ---------- */

int kirikiri_find_in_program(const GsProgram *chapter, const char *ks_text, const char *label, int line)
{
	Scenario ks;
	if (chapter == NULL || ks_text == NULL || !scenario_read(&ks, ks_text)) return -1;
	int at = find_label_line(&ks, label, line), result = -1;
	int first = 0;
	while (at >= 0 && first < ks.count && ks.segments[first].line <= at) ++first;
	int start = first;   /* the first line after the label; lines without words ("......") skipped */
	while (start < ks.count && ks.segments[start].key[0] == '\0') ++start;
	int skipped = start - first, code = gs_code_count(chapter);
	if (at >= 0 && start < ks.count) {
		double where = (double)at / (ks.line_count ? ks.line_count : 1);
		int best_score = -1;
		double best_distance = 0;
		char key[GS_TEXT_LEN];
		for (int pc = 0; pc < code; ++pc) {
			if (gs_say_text(chapter, pc, key, sizeof(key)) == NULL || !key_matches(key, ks.segments[start].key)) continue;
			/* how many of the next lines follow it in the same order */
			int score = 0, from = pc;
			for (int s = start + 1; s < ks.count && s <= start + 6; ++s) {
				if (ks.segments[s].key[0] == '\0') continue;
				int looked = 0;
				for (int next = from + 1; next < code && looked < 8; ++next) {
					if (gs_say_text(chapter, next, key, sizeof(key)) == NULL) continue;
					++looked;
					if (key_within(key, ks.segments[s].key)) {
						++score;
						from = next;
						break;
					}
				}
			}
			double distance = fabs((double)pc / (code ? code : 1) - where);
			if (score > best_score || (score == best_score && distance < best_distance)) {
				best_score = score;
				best_distance = distance;
				result = pc;
			}
		}
		/* back over the wordless lines before it */
		for (int back = 0; result >= 0 && back < skipped; ++back) {
			int pc = result - 1;
			while (pc >= 0 && gs_say_text(chapter, pc, NULL, 0) == NULL) --pc;
			if (pc < 0) break;
			result = pc;
		}
	}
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
	int best = -1, best_score = -1;
	double best_distance = 0;
	for (int i = 0; i < ks.count; ++i) {
		if (!key_within(keys[0], ks.segments[i].key)) continue;
		int score = 0, from = i;
		for (int k = 1; k < count; ++k) {   /* the lines before it, before it here too */
			for (int back = from - 1; back >= 0 && back >= from - 8; --back) {
				if (key_within(keys[k], ks.segments[back].key)) {
					++score;
					from = back;
					break;
				}
			}
		}
		double distance = where >= 0 ? fabs((double)ks.segments[i].line / (ks.line_count ? ks.line_count : 1) - where) : 0;
		if (score > best_score || (score == best_score && distance < best_distance)) {
			best = i;
			best_score = score;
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
