/* An NScripter save <-> its 3DVN conversion's (onscripter_bridge.h). */
#include "onscripter_bridge.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* ---------- onscripter.map ---------- */

typedef struct {
	int ns, part, line;     /* NScripter line (1-based) on: ch/partPART.3vs line LINE (0-based) */
} OnsMapLine;

typedef struct {
	char stem[96], kind[8], tint[8], path[160];
	int masked, w, h;
} OnsMapImage;

struct OnsMap {
	long script_size;
	int src_w, src_h, screen_x;
	double scale;
	OnsMapLine *lines;
	int line_count;
	OnsMapImage *images;
	int image_count;
};

OnsMap *ons_map_parse(const char *text)
{
	if (text == NULL || strncmp(text, "onscripter-map 1", 16) != 0) return NULL;
	OnsMap *map = calloc(1, sizeof(*map));
	if (map == NULL) return NULL;
	int lines_cap = 0, images_cap = 0;
	for (const char *p = text; *p;) {
		const char *end = strchr(p, '\n');
		size_t length = end != NULL ? (size_t)(end - p) : strlen(p);
		char row[400];
		snprintf(row, sizeof(row), "%.*s", (int)(length < sizeof(row) ? length : sizeof(row) - 1), p);
		p += length + (end != NULL);
		if (row[0] == 'L' && row[1] == ' ') {
			OnsMapLine entry;
			if (sscanf(row + 2, "%d %d %d", &entry.ns, &entry.part, &entry.line) != 3) continue;
			if (map->line_count >= lines_cap) {
				lines_cap = lines_cap ? lines_cap * 2 : 4096;
				OnsMapLine *more = realloc(map->lines, sizeof(*more) * (size_t)lines_cap);
				if (more == NULL) break;
				map->lines = more;
			}
			map->lines[map->line_count++] = entry;
		} else if (row[0] == 'I' && row[1] == ' ') {
			OnsMapImage image;
			int used = 0;
			memset(&image, 0, sizeof(image));
			if (sscanf(row + 2, "%95s %7s %d %7s %d %d %n", image.stem, image.kind, &image.masked, image.tint,
				&image.w, &image.h, &used) < 6 || used == 0) continue;
			snprintf(image.path, sizeof(image.path), "%s", row + 2 + used);
			if (!strcmp(image.tint, "-")) image.tint[0] = '\0';
			if (map->image_count >= images_cap) {
				images_cap = images_cap ? images_cap * 2 : 512;
				OnsMapImage *more = realloc(map->images, sizeof(*more) * (size_t)images_cap);
				if (more == NULL) break;
				map->images = more;
			}
			map->images[map->image_count++] = image;
		} else if (!strncmp(row, "script ", 7)) {
			map->script_size = atol(row + 7);
		} else if (!strncmp(row, "place ", 6)) {
			sscanf(row + 6, "%d %d %d %lf", &map->src_w, &map->src_h, &map->screen_x, &map->scale);
		}
	}
	if (map->line_count == 0 || map->src_w <= 0) {
		ons_map_free(map);
		return NULL;
	}
	return map;
}

void ons_map_free(OnsMap *map)
{
	if (map == NULL) return;
	free(map->lines);
	free(map->images);
	free(map);
}

long ons_map_script_size(const OnsMap *map)
{
	return map != NULL ? map->script_size : 0;
}

/* NScripter line `ns` (1-based): its part and 0-based line there. 1 if mapped. */
static int map_forward(const OnsMap *map, int ns, int *part, int *line)
{
	int lo = 0, hi = map->line_count - 1, found = -1;
	while (lo <= hi) {   /* the last entry at or before ns */
		int mid = (lo + hi) / 2;
		if (map->lines[mid].ns <= ns) found = mid, lo = mid + 1;
		else hi = mid - 1;
	}
	if (found < 0) return 0;
	*part = map->lines[found].part;
	*line = map->lines[found].line;
	return 1;
}

/* The NScripter line (1-based) of a 3DVN line: part, 1-based source line. The entry of that
   part placed last at or before it. 0 if none. */
static int map_back(const OnsMap *map, int part, int source_line)
{
	int best = -1;
	for (int i = 0; i < map->line_count; ++i) {
		const OnsMapLine *entry = &map->lines[i];
		if (entry->part != part || entry->line + 1 > source_line) continue;
		if (best < 0 || entry->line > map->lines[best].line
			|| (entry->line == map->lines[best].line && entry->ns > map->lines[best].ns)) best = i;
	}
	return best >= 0 ? map->lines[best].ns : 0;
}

/* NScripter image paths compare without case, either slash. */
static int same_path(const char *a, const char *b)
{
	for (;; ++a, ++b) {
		char x = *a == '/' ? '\\' : (char)tolower((unsigned char)*a), y = *b == '/' ? '\\' : (char)tolower((unsigned char)*b);
		if (x != y) return 0;
		if (x == '\0') return 1;
	}
}

/* An image spec (":a;image\x.jpg", "image\x.jpg"): its path and whether it is masked. */
static const char *spec_path(const char *spec, int *masked)
{
	*masked = 0;
	if (spec[0] == ':' && isalpha((unsigned char)spec[1])) {
		const char *semicolon = strchr(spec, ';');
		if (semicolon != NULL) {
			*masked = spec[1] == 'a';
			return semicolon + 1;
		}
	}
	return spec;
}

/* The conversion's name of a picture (Assets.name): the map's, else made by its rules. */
static void picture_name(const OnsMap *map, const char *spec, const char *kind, const char *tint, char *out, size_t size)
{
	int masked;
	const char *path = spec_path(spec, &masked);
	for (int i = 0; i < map->image_count; ++i) {
		const OnsMapImage *image = &map->images[i];
		if (image->masked == masked && !strcmp(image->kind, kind) && !strcmp(image->tint, tint != NULL ? tint : "")
			&& same_path(image->path, path)) {
			snprintf(out, size, "%s", image->stem);
			return;
		}
	}
	char stem[200];
	size_t used = 0;
	const char *p = path;
	if (!strncasecmp(p, "image\\", 6) || !strncasecmp(p, "image/", 6)) p += 6;
	const char *dot = strrchr(p, '.');
	size_t length = dot != NULL && strspn(dot + 1, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789")
		== strlen(dot + 1) ? (size_t)(dot - p) : strlen(p);
	for (size_t i = 0; i < length && used + 1 < sizeof(stem); ++i) {
		char c = (char)tolower((unsigned char)p[i]);
		stem[used++] = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ? c : '_';
	}
	stem[used] = '\0';
	if (tint != NULL && tint[0]) snprintf(out, size, "%s_m%s", stem, tint);
	else snprintf(out, size, "%s", stem);
}

/* A picture's size in the original, from the map (0 if not known). */
static int picture_size(const OnsMap *map, const char *spec, int *w, int *h)
{
	int masked;
	const char *path = spec_path(spec, &masked);
	for (int i = 0; i < map->image_count; ++i) {
		const OnsMapImage *image = &map->images[i];
		if (image->masked == masked && image->w > 0 && same_path(image->path, path)) {
			*w = image->w;
			*h = image->h;
			return 1;
		}
	}
	return 0;
}

/* The map's picture of a 3DVN name: its entry, or NULL. */
static const OnsMapImage *picture_of(const OnsMap *map, const char *stem, const char *kind)
{
	for (int i = 0; i < map->image_count; ++i) {
		if (!strcmp(map->images[i].stem, stem) && (kind == NULL || !strcmp(map->images[i].kind, kind))) return &map->images[i];
	}
	return NULL;
}

/* ---------- saveN.dat ---------- */

typedef struct {
	const unsigned char *data;
	size_t size, pos;
	int bad;
} Reader;

static int read_int(Reader *r)
{
	if (r->pos + 4 > r->size) {
		r->bad = 1;
		return 0;
	}
	const unsigned char *p = r->data + r->pos;
	r->pos += 4;
	return (int)((unsigned)p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16 | (unsigned)p[3] << 24);
}

static int read_char(Reader *r)
{
	if (r->pos >= r->size) {
		r->bad = 1;
		return 0;
	}
	return r->data[r->pos++];
}

static const char *read_str(Reader *r)
{
	if (r->pos >= r->size) {
		r->bad = 1;
		return "";
	}
	const unsigned char *start = r->data + r->pos, *end = memchr(start, '\0', r->size - r->pos);
	if (end == NULL) {
		r->bad = 1;
		return "";
	}
	r->pos += (size_t)(end - start) + 1;
	return (const char *)start;
}

static void skip_ints(Reader *r, int n)
{
	for (int i = 0; i < n; ++i) read_int(r);
}

int nscripter_save_read(const unsigned char *data, size_t size, NscripterSave *s)
{
	memset(s, 0, sizeof(*s));
	if (data == NULL || size < 5 || memcmp(data, "ONS", 3) != 0) return 0;
	s->version = data[3] * 100 + data[4];
	if (s->version != 206 && s->version != 208) return 0;   /* the same fields */
	Reader r = {data, size, 5, 0};
	skip_ints(&r, 5);
	skip_ints(&r, 3);                     /* text colour */
	read_str(&r); read_str(&r);           /* cursors */
	read_int(&r); read_int(&r); read_str(&r);   /* window effect */
	skip_ints(&r, 8);                     /* text position, size, pitch */
	for (int i = 0; i < 4; ++i) read_char(&r);  /* window colour, transparency */
	read_int(&r);                         /* wait time */
	skip_ints(&r, 4);                     /* window rectangle */
	read_str(&r);                         /* window image */
	skip_ints(&r, 6);                     /* cursor positions */
	s->pictures.start = r.pos;
	s->bg = read_str(&r);
	for (int i = 0; i < 3; ++i) s->tachi[i] = read_str(&r);
	for (int i = 0; i < 3; ++i) s->tachi_x[i] = read_int(&r);
	for (int i = 0; i < 3; ++i) s->tachi_y[i] = read_int(&r);
	s->pictures.end = r.pos;
	skip_ints(&r, 6);
	for (int i = 0; i < 1000 && !r.bad; ++i) {   /* sprites */
		read_str(&r);
		skip_ints(&r, 5);
	}
	s->vars.start = r.pos;
	for (int i = 0; i < NS_SAVE_VARS; ++i) {
		s->nums[i] = read_int(&r);
		s->strs[i] = read_str(&r);
	}
	s->vars.end = s->nest.start = r.pos;
	int nest = read_int(&r);
	for (int i = 0; i < nest && !r.bad;) {
		int value = read_int(&r);
		if (value >= 0) {   /* a gosub's return point */
			if (s->return_count < NS_SAVE_CALLS) s->returns[s->return_count++] = value;
			++i;
		} else {            /* the end of a for loop's four: var, to, step, -offset */
			++i;
		}
	}
	s->nest.end = s->monocro_span.start = r.pos;
	s->monocro = read_int(&r);
	for (int i = 0; i < 3; ++i) s->monocro_color[2 - i] = read_int(&r);
	s->monocro_span.end = r.pos;
	read_int(&r);                         /* nega */
	read_str(&r);                         /* midi */
	s->sound.start = r.pos;
	s->wave = read_str(&r);
	s->cd_track = read_int(&r);
	s->sound.end = r.pos;
	skip_ints(&r, 5);
	read_str(&r);                         /* music */
	read_int(&r); read_int(&r);
	skip_ints(&r, 100 * 7);               /* bars */
	skip_ints(&r, 100 * 6);               /* prnums */
	skip_ints(&r, 3);
	read_str(&r);                         /* btndef */
	/* array variables: none in Tsukihime */
	read_int(&r);
	for (int i = 0; i < 4; ++i) read_char(&r);
	read_str(&r); read_str(&r);           /* loop bgm */
	skip_ints(&r, 3);
	read_str(&r);                         /* ruby font */
	read_int(&r);
	for (int i = 0; i < 256 && !r.bad; ++i) {   /* sprite2 */
		read_str(&r);
		skip_ints(&r, 8);
	}
	skip_ints(&r, 7);
	read_char(&r);
	skip_ints(&r, 4);
	s->underline = read_int(&r);
	s->pages.start = r.pos;
	int pages = read_int(&r);
	for (int i = 0; i < pages && !r.bad; ++i) read_str(&r);
	int tags = read_int(&r);
	for (int i = 0; i < tags && !r.bad; ++i) read_str(&r);
	s->pages.end = s->position.start = r.pos;
	s->line = read_int(&r);
	s->colons = read_int(&r);
	s->position.end = r.pos;
	return !r.bad && pages >= 0 && tags >= 0 && nest >= 0;
}

/* ---------- ONScripter -> 3DVN ---------- */

static void set_var(GsState *state, const char *name, long number, const char *text)
{
	if (state->var_count >= GS_MAX_VARS) return;
	GsVar *var = &state->vars[state->var_count++];
	memset(var, 0, sizeof(*var));
	snprintf(var->name, sizeof(var->name), "%s", name);
	if (text != NULL) {
		var->value.is_str = 1;
		snprintf(var->value.str, sizeof(var->value.str), "%s", text);
	} else {
		var->value.num = number;
	}
}

static const char *get_var(const GsState *state, const char *name, long *number)
{
	for (int i = 0; i < state->var_count; ++i) {
		if (strcmp(state->vars[i].name, name)) continue;
		if (state->vars[i].value.is_str) return state->vars[i].value.str;
		if (number != NULL) *number = state->vars[i].value.num;
		return NULL;
	}
	return NULL;
}

/* The first instruction from 1-based source line `line` on, in a part. */
static int instruction_at(const GsProgram *part, int line)
{
	int count = gs_code_count(part);
	for (int pc = 0; pc < count; ++pc) {
		int at = 0;
		gs_code_info(part, pc, &at);
		if (at >= line) return pc;
	}
	return count;
}

/* The script line (1-based) holding byte `offset`. */
static int line_of(const char *script, size_t size, size_t offset)
{
	int line = 1;
	for (size_t i = 0; i < offset && i < size; ++i) line += script[i] == '\n';
	return line;
}

static int is_image_spec(const char *text)
{
	int masked;
	const char *path = spec_path(text, &masked);
	return !strncasecmp(path, "image\\", 6) || !strncasecmp(path, "image/", 6);
}

static void part_name(int part, char *out, size_t size)
{
	snprintf(out, size, "ch/part%02d", part);
}

int ons_to_3dvn(const OnsMap *map, const NscripterSave *ns, const char *script, size_t script_size,
	OnsLoadPart load_part, void *context, const int *globals, int global_count, unsigned script_hash,
	long long saved_at, SaveData *out, NvlPage *page, char *why, size_t why_size)
{
	int part = 0, line = 0;
	char name[32];
	memset(out, 0, sizeof(*out));
	nvl_page_clear(page);
	if (!map_forward(map, ns->line + 1, &part, &line)) {
		snprintf(why, why_size, "line %d is not in the conversion", ns->line + 1);
		return 0;
	}
	part_name(part, name, sizeof(name));
	GsProgram *code = load_part(name, context);
	if (code == NULL) {
		snprintf(why, why_size, "%s is not in the conversion", name);
		return 0;
	}
	int target = instruction_at(code, line + 1), say = target - 1;
	while (say >= 0 && gs_code_info(code, say, NULL) != GS_CODE_SAY) --say;
	if (say < 0) {
		snprintf(why, why_size, "no line before line %d", ns->line + 1);
		gs_free(code);
		return 0;
	}
	GsState *state = &out->state;
	state->pc = say + 1;
	state->pending_menu = -1;
	for (int i = 0; i < ns->return_count; ++i) {   /* the calls in progress */
		size_t offset = (size_t)ns->returns[i];
		int at = line_of(script, script_size, offset), mid = offset > 0 && offset <= script_size && script[offset - 1] != '\n';
		int call_part = 0, call_line = 0, ret = -1;
		if (map_forward(map, mid ? at + 1 : at, &call_part, &call_line) && call_part == part) {
			for (int pc = instruction_at(code, call_line + 1) - 1; pc >= 0 && ret < 0; --pc) {
				if (gs_code_info(code, pc, NULL) == GS_CODE_CALL) ret = pc + 1;
			}
		}
		if (ret < 0 || state->call_depth >= GS_MAX_CALLS) {
			snprintf(why, why_size, "a call in progress (return at line %d) is not in %s", at, name);
			gs_free(code);
			return 0;
		}
		state->call_stack[state->call_depth++] = ret;
	}
	set_var(state, "_script", 0, name);
	char text[GS_STR_LEN];
	for (int i = 0; i < NS_SAVE_VARS; ++i) {
		if (ns->nums[i] == 0) continue;
		snprintf(text, sizeof(text), "v%d", i);
		set_var(state, text, ns->nums[i], NULL);
	}
	for (int i = 0; i < NS_SAVE_VARS; ++i) {
		if (ns->strs[i] == NULL || ns->strs[i][0] == '\0') continue;
		char value[GS_STR_LEN], key[16];
		if (is_image_spec(ns->strs[i])) {
			int masked;
			spec_path(ns->strs[i], &masked);
			picture_name(map, ns->strs[i], ns->strs[i][0] == ':' && ns->strs[i][1] == 'a' ? "sprite" : "bg", NULL, value, sizeof(value));
		} else {
			snprintf(value, sizeof(value), "%s", ns->strs[i]);
		}
		snprintf(key, sizeof(key), "s%d", i);
		set_var(state, key, 0, value);
	}
	for (int i = 0; i < global_count; ++i) {
		if (globals[i] == 0) continue;
		snprintf(text, sizeof(text), "g_v%d", i + NS_SAVE_VARS);
		set_var(state, text, globals[i], NULL);
	}
	/* the scene */
	char tint[8] = "";
	if (ns->monocro) snprintf(tint, sizeof(tint), "%02x%02x%02x", ns->monocro_color[0] & 255, ns->monocro_color[1] & 255, ns->monocro_color[2] & 255);
	Scene *scene = &out->scene;
	if (ns->bg[0] == '#') snprintf(scene->bg, sizeof(scene->bg), "%s", !strcasecmp(ns->bg, "#ffffff") ? "white" : "black");
	else if (ns->bg[0]) picture_name(map, ns->bg, "bg", tint, scene->bg, sizeof(scene->bg));
	static const char slots[3][2] = {"l", "c", "r"};
	int sprites = 0;
	for (int i = 0; i < 3 && sprites < MAX_SPRITES; ++i) {
		if (ns->tachi[i][0] == '\0') continue;
		Sprite *sprite = &scene->sprites[sprites++];
		sprite->active = 1;
		snprintf(sprite->name, sizeof(sprite->name), "%s", slots[i]);
		picture_name(map, ns->tachi[i], "sprite", tint, sprite->asset, sizeof(sprite->asset));
		int w = 0, h = 0;
		if (picture_size(map, ns->tachi[i], &w, &h)) {   /* Translator.place */
			int centre = map->src_w * (i + 1) / 4;
			double x = map->screen_x + (centre - w / 2.0) * map->scale, y = (map->src_h - h) * map->scale;
			/* Python's round(): halves to even */
			long rx = (long)(x >= 0 ? x + 0.5 : x - 0.5), ry = (long)(y >= 0 ? y + 0.5 : y - 0.5);
			if (x - (double)(long)x == 0.5 && (rx & 1)) --rx;
			if (y - (double)(long)y == 0.5 && (ry & 1)) --ry;
			snprintf(sprite->pos, sizeof(sprite->pos), "%ld,%ld", rx, ry);
		} else {
			snprintf(sprite->pos, sizeof(sprite->pos), "%s", i == 0 ? "left" : i == 2 ? "right" : "center");
		}
		sprite->alpha = sprite->from = sprite->to = 1.0f;
	}
	if (ns->cd_track > 0) snprintf(scene->music, sizeof(scene->music), "track%02d", ns->cd_track);
	/* the line on screen, its page, the backlog */
	const char *said = gs_say_text(code, say, NULL, 0);
	out->event.type = GS_EV_SAY;
	snprintf(out->event.text, sizeof(out->event.text), "%s", said != NULL ? said : "");
	/* the preview: text.strip()[:70] (characters), cut to the field as make_3vsav does */
	const char *preview = out->event.text;
	while (*preview == ' ' || *preview == '\n' || *preview == '\t') ++preview;
	size_t length = strlen(preview), chars = 0, cut = 0;
	while (length > 0 && strchr(" \n\t", preview[length - 1]) != NULL) --length;
	while (cut < length && chars < 70) {
		++cut;
		while (cut < length && ((unsigned char)preview[cut] & 0xC0) == 0x80) ++cut;
		++chars;
	}
	snprintf(out->header.preview, sizeof(out->header.preview), "%.*s", (int)cut, preview);
	int first = say;
	while (first - 1 >= 0 && gs_code_info(code, first - 1, NULL) != GS_CODE_PAGE && say - first < 40) --first;
	for (int pc = first; pc <= say; ++pc) {
		const char *line_text = gs_say_text(code, pc, NULL, 0);
		if (line_text != NULL) nvl_page_append_dialogue(page, NULL, 0, line_text, strlen(line_text));
	}
	int lines[BACKLOG_MAX], count = 0;
	for (int pc = say > 400 ? say - 400 : 0; pc <= say; ++pc) {
		if (gs_code_info(code, pc, NULL) != GS_CODE_SAY) continue;
		if (count == BACKLOG_MAX) memmove(lines, lines + 1, sizeof(lines[0]) * (BACKLOG_MAX - 1)), --count;
		lines[count++] = pc;
	}
	Backlog *log = &out->backlog;
	for (int i = 0; i < count; ++i) {
		const char *line_text = gs_say_text(code, lines[i], NULL, 0);
		while (line_text != NULL && (*line_text == ' ' || *line_text == '\n')) ++line_text;
		if (line_text == NULL || *line_text == '\0') continue;
		BacklogEntry *entry = &log->entries[log->count++];
		snprintf(entry->text, sizeof(entry->text), "%s", line_text);
		size_t end = strlen(entry->text);
		while (end > 0 && (entry->text[end - 1] == ' ' || entry->text[end - 1] == '\n')) entry->text[--end] = '\0';
	}
	out->header.magic = SAVE_MAGIC;
	out->header.script_hash = script_hash;
	out->header.saved_at = saved_at;
	gs_free(code);
	return 1;
}

unsigned char *ons_encode_3vsav(const SaveData *save, const NvlPage *page, size_t *size)
{
	size_t cap = SAVE_FILE_SIZE + GS_BGLOOP_SAVE_SIZE + (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8
		+ NVL_PAGE_SAVE_MAX_BYTES;
	unsigned char *out = malloc(cap);
	if (out == NULL) return NULL;
	save_encode(save, out);
	size_t used = SAVE_FILE_SIZE;
	GsBgLoop none;
	memset(&none, 0, sizeof(none));
	gs_bgloop_encode(&none, out + used);   /* the variables block follows the loop block */
	used += GS_BGLOOP_SAVE_SIZE;
	if (save->state.var_count > SAVE_FILE_VARS) used += save_encode_vars(save, out + used, cap - used);
	size_t page_size = 0;
	if (page != NULL && page->length > 0 && nvl_page_encode(page, out + used, cap - used, &page_size) == NVL_PAGE_OK) {
		used += page_size;
	}
	*size = used;
	return out;
}

/* ---------- 3DVN -> ONScripter ---------- */

typedef struct {
	unsigned char *data;
	size_t size, cap;
	int failed;
} Writer;

static void put_bytes(Writer *w, const void *data, size_t size)
{
	if (w->size + size > w->cap) {
		size_t cap = w->cap ? w->cap * 2 : 65536;
		while (cap < w->size + size) cap *= 2;
		unsigned char *more = realloc(w->data, cap);
		if (more == NULL) {
			w->failed = 1;
			return;
		}
		w->data = more;
		w->cap = cap;
	}
	memcpy(w->data + w->size, data, size);
	w->size += size;
}

static void put_int(Writer *w, int value)
{
	unsigned v = (unsigned)value;
	unsigned char bytes[4] = {(unsigned char)v, (unsigned char)(v >> 8), (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
	put_bytes(w, bytes, 4);
}

static void put_str(Writer *w, const char *text)
{
	put_bytes(w, text != NULL ? text : "", text != NULL ? strlen(text) + 1 : 1);
}

/* The byte offset just after the last `gosub *label` of 0-based script line `line` (where
   ONScripter returns to), or -1. */
static long gosub_return(const char *script, size_t size, int line)
{
	size_t start = 0;
	for (int n = 0; n < line && start < size; ++start) n += script[start] == '\n';
	size_t end = start;
	while (end < size && script[end] != '\n') ++end;
	long found = -1;
	for (size_t i = start; i + 5 <= end; ++i) {
		if (strncasecmp(script + i, "gosub", 5) != 0 || (i > start && (isalnum((unsigned char)script[i - 1]) || script[i - 1] == '_'))) continue;
		size_t p = i + 5;
		while (p < end && (script[p] == ' ' || script[p] == '\t')) ++p;
		if (p < end && script[p] == '*') ++p;
		while (p < end && (isalnum((unsigned char)script[p]) || script[p] == '_')) ++p;
		found = (long)p;
	}
	return found;
}

/* A 3DVN picture name back to its NScripter spec; its tint, if any, in *tint (RRGGBB). */
static int picture_spec(const OnsMap *map, const char *stem, const char *kind, char *out, size_t size, char *tint)
{
	const OnsMapImage *image = picture_of(map, stem, kind);
	if (image == NULL) image = picture_of(map, stem, NULL);
	if (image == NULL) return 0;
	if (image->masked) snprintf(out, size, ":a;%s", image->path);
	else snprintf(out, size, "%s", image->path);
	if (tint != NULL && image->tint[0]) snprintf(tint, 8, "%s", image->tint);
	return 1;
}

unsigned char *ons_from_3dvn(const OnsMap *map, const unsigned char *template_data, size_t template_size,
	const SaveData *save, OnsLoadPart load_part, void *context, const char *script, size_t script_size,
	size_t *size, char *why, size_t why_size)
{
	NscripterSave ns;
	if (!nscripter_save_read(template_data, template_size, &ns)) {
		snprintf(why, why_size, "the template save can't be read");
		return NULL;
	}
	const GsState *state = &save->state;
	const char *script_name = get_var(state, "_script", NULL);
	int part = 0;
	if (script_name == NULL || sscanf(script_name, "ch/part%d", &part) != 1) {
		snprintf(why, why_size, "the 3DVN resume is not in the story");
		return NULL;
	}
	GsProgram *code = load_part(script_name, context);
	if (code == NULL) {
		snprintf(why, why_size, "%s is not in the conversion", script_name);
		return NULL;
	}
	int say = state->pc - 1;
	while (say >= 0 && gs_code_info(code, say, NULL) != GS_CODE_SAY) --say;
	int say_line = 0;
	int ns_line = say >= 0 && gs_code_info(code, say, &say_line) >= 0 ? map_back(map, part, say_line) : 0;
	if (ns_line <= 0) {
		snprintf(why, why_size, "the 3DVN line has no NScripter line");
		gs_free(code);
		return NULL;
	}
	long returns[GS_MAX_CALLS];
	for (int i = 0; i < state->call_depth; ++i) {
		int call_line = 0, at = state->call_stack[i] - 1;
		if (gs_code_info(code, at, &call_line) != GS_CODE_CALL) {
			snprintf(why, why_size, "a call in progress is not a call");
			gs_free(code);
			return NULL;
		}
		int line = map_back(map, part, call_line);
		long offset = -1;
		/* the gosub is on that line or on the next ones before the next mapped line */
		for (int k = 0; k < 8 && offset < 0 && line > 0; ++k) offset = gosub_return(script, script_size, line - 1 + k);
		if (offset < 0) {
			snprintf(why, why_size, "no gosub at line %d for a call in progress", line);
			gs_free(code);
			return NULL;
		}
		returns[i] = offset;
	}
	gs_free(code);
	/* the scene */
	char tint[8] = "", spec[200];
	char bg[200] = "black", tachi[3][200] = {"", "", ""};
	if (!strcmp(save->scene.bg, "white") || !strcmp(save->scene.bg, "black") || save->scene.bg[0] == '\0') {
		snprintf(bg, sizeof(bg), "%s", save->scene.bg[0] ? save->scene.bg : "black");
	} else if (picture_spec(map, save->scene.bg, "bg", spec, sizeof(spec), tint)) {
		snprintf(bg, sizeof(bg), "%s", spec);
	}
	int tachi_x[3], tachi_y[3];
	memcpy(tachi_x, ns.tachi_x, sizeof(tachi_x));
	memcpy(tachi_y, ns.tachi_y, sizeof(tachi_y));
	for (int i = 0; i < MAX_SPRITES; ++i) {
		const Sprite *sprite = &save->scene.sprites[i];
		int slot = !strcmp(sprite->name, "l") ? 0 : !strcmp(sprite->name, "c") ? 1 : !strcmp(sprite->name, "r") ? 2 : -1;
		if (!sprite->active || slot < 0 || !picture_spec(map, sprite->asset, "sprite", spec, sizeof(spec), tint)) continue;
		snprintf(tachi[slot], sizeof(tachi[slot]), "%s", spec);
		int w = 0, h = 0;
		if (picture_size(map, spec, &w, &h)) {   /* where `ld` puts it */
			tachi_x[slot] = map->src_w * (slot + 1) / 4 - w / 2;
			tachi_y[slot] = map->src_h - h;   /* bottom-aligned, as ONScripter-EN saves it */
		}
	}
	int cd = -1;
	if (sscanf(save->scene.music, "track%d", &cd) != 1 || cd <= 0) cd = -1;
	/* the file: the template with these fields replaced */
	Writer w = {NULL, 0, 0, 0};
	put_bytes(&w, template_data, ns.pictures.start);
	put_str(&w, bg);
	for (int i = 0; i < 3; ++i) put_str(&w, tachi[i]);
	for (int i = 0; i < 3; ++i) put_int(&w, tachi_x[i]);
	for (int i = 0; i < 3; ++i) put_int(&w, tachi_y[i]);
	put_bytes(&w, template_data + ns.pictures.end, ns.vars.start - ns.pictures.end);
	for (int i = 0; i < NS_SAVE_VARS; ++i) {
		char key[16];
		long number = 0;
		snprintf(key, sizeof(key), "v%d", i);
		get_var(state, key, &number);
		put_int(&w, (int)number);
		snprintf(key, sizeof(key), "s%d", i);
		const char *text = get_var(state, key, NULL);
		char converted[GS_STR_LEN];
		if (text != NULL && ns.strs[i][0] && is_image_spec(ns.strs[i])) {   /* a picture name: the template's if the same */
			picture_name(map, ns.strs[i], ns.strs[i][0] == ':' && ns.strs[i][1] == 'a' ? "sprite" : "bg", NULL, converted, sizeof(converted));
			if (!strcmp(converted, text)) text = ns.strs[i];
		}
		if (text != NULL && !is_image_spec(text) && picture_spec(map, text, NULL, spec, sizeof(spec), NULL)) text = spec;
		put_str(&w, text);
	}
	put_int(&w, state->call_depth);
	for (int i = 0; i < state->call_depth; ++i) put_int(&w, (int)returns[i]);
	put_int(&w, tint[0] ? 1 : 0);
	unsigned colour = tint[0] ? (unsigned)strtoul(tint, NULL, 16) : 0;
	int rgb[3] = {(int)(colour >> 16) & 255, (int)(colour >> 8) & 255, (int)colour & 255};
	for (int i = 0; i < 3; ++i) put_int(&w, tint[0] ? rgb[2 - i] : ns.monocro_color[2 - i]);
	put_bytes(&w, template_data + ns.monocro_span.end, ns.sound.start - ns.monocro_span.end);
	put_str(&w, "");   /* no sound effect loop */
	put_int(&w, cd);
	put_bytes(&w, template_data + ns.sound.end, ns.pages.start - ns.sound.end);
	put_int(&w, 0);    /* an empty page: the line is shown again from its start */
	put_int(&w, 0);
	put_int(&w, ns_line - 1);
	put_int(&w, 0);
	put_bytes(&w, template_data + ns.position.end, template_size - ns.position.end);
	if (w.failed) {
		free(w.data);
		snprintf(why, why_size, "out of memory");
		return NULL;
	}
	*size = w.size;
	return w.data;
}
