/* A game's state on disk and its start: read lines, globals (endings, unlocks), playtime, the
   endings list, save slots and the resume, loading a game's script and title menu items. */

#include "app.h"

#define EXTRAS_FILE "extras.3vs"

/* ---------- read lines (for "Fast-forward: Read only") ----------
   One bit per script position, per script file, saved as settings/<game>.3vread:
   repeated [u8 name length][name][u32 little-endian byte count][bits]. */
#define READ_MAX_SCRIPTS 192
typedef struct {
	char name[64];
	unsigned char *bits;
	int bytes;
} ReadMap;
static ReadMap read_maps[READ_MAX_SCRIPTS];
int read_map_count, read_dirty;

static ReadMap *read_map(const char *name, int create)
{
	for (int index = 0; index < read_map_count; ++index) {
		if (!strcmp(read_maps[index].name, name)) return &read_maps[index];
	}
	if (!create || read_map_count == READ_MAX_SCRIPTS || strlen(name) >= sizeof(read_maps[0].name)) return NULL;
	ReadMap *map = &read_maps[read_map_count++];
	snprintf(map->name, sizeof(map->name), "%s", name);
	map->bits = NULL;
	map->bytes = 0;
	return map;
}

int line_read(const char *script, int pc)
{
	ReadMap *map = read_map(script, 0);
	return map != NULL && pc >= 0 && pc / 8 < map->bytes && (map->bits[pc / 8] >> (pc % 8) & 1);
}

void mark_read(const char *script, int pc)
{
	ReadMap *map = read_map(script, 1);
	if (map == NULL || pc < 0 || line_read(script, pc)) return;
	if (pc / 8 >= map->bytes) {
		int bytes = pc / 8 + 64;
		unsigned char *grown = realloc(map->bits, (size_t)bytes);
		if (grown == NULL) return;
		memset(grown + map->bytes, 0, (size_t)(bytes - map->bytes));
		map->bits = grown;
		map->bytes = bytes;
	}
	map->bits[pc / 8] |= (unsigned char)(1u << (pc % 8));
	++read_dirty;
}

/* Global variables: number variables whose names start with "g_" keep their value across
   new games and saves of the same game (e.g. endings seen, routes unlocked). They live in
   SAVES_DIR/<game>.3vglobal as "name value" lines, are put into the state when a game
   starts or a save is loaded, and the file is rewritten whenever one changes. */
#define MAX_GLOBALS GS_MAX_VARS   /* Tsukihime keeps ~310 (endings, scenes seen) */
static struct { char name[GS_NAME_LEN]; long number; } globals[MAX_GLOBALS];
static int global_count;
int autosync_resume_written;   /* the next auto sync uploads the resume whatever the clocks say */
int autosync_resume_ended;     /* the story ended: the next auto sync retires the server's resume */

int is_global_name(const char *name)
{
	return name[0] == 'g' && name[1] == '_';
}

void globals_path(char *path, size_t size)
{
	snprintf(path, size, SAVES_DIR "/%s.3vglobal", game_name);
}

void globals_load(void)
{
	global_count = 0;
	char path[220], line[96];
	globals_path(path, sizeof(path));
	FILE *file = fopen(path, "r");
	if (file == NULL) return;
	while (global_count < MAX_GLOBALS && fgets(line, sizeof(line), file) != NULL) {
		char name[GS_NAME_LEN];
		long number;
		if (sscanf(line, "%31s %ld", name, &number) == 2 && is_global_name(name)) {
			snprintf(globals[global_count].name, sizeof(globals[0].name), "%s", name);
			globals[global_count++].number = number;
		}
	}
	fclose(file);
}

static void globals_save(void)
{
	if (game_name[0] == '\0') return;
	if ((mkdir(ROOT_DIR, 0777) != 0 && errno != EEXIST) || (mkdir(SAVES_DIR, 0777) != 0 && errno != EEXIST)) return;
	char path[220], temporary[230];
	globals_path(path, sizeof(path));
	snprintf(temporary, sizeof(temporary), "%s.tmp", path);
	FILE *file = fopen(temporary, "w");
	if (file == NULL) return;
	int failed = 0;
	for (int index = 0; index < global_count && !failed; ++index) {
		failed = fprintf(file, "%s %ld\n", globals[index].name, globals[index].number) < 0;
	}
	if (fclose(file) != 0) failed = 1;
	if (!failed) {
		remove(path);
		failed = rename(temporary, path) != 0;
	}
	if (failed) remove(temporary);
}

/* Puts the stored globals into the running state (new game or loaded save). */
void globals_apply(void)
{
	for (int index = 0; index < global_count; ++index) {
		gs_variable_set_number(&state, globals[index].name, globals[index].number);
	}
}

/* Stores globals the script changed; called after the script runs. */
void globals_sync(void)
{
	int changed = 0;
	for (int index = 0; index < state.var_count; ++index) {
		const GsVar *var = &state.vars[index];
		if (!is_global_name(var->name) || var->value.is_str) continue;
		int found = 0;
		for (int known = 0; known < global_count && !found; ++known) {
			if (strcmp(globals[known].name, var->name) == 0) {
				found = 1;
				if (globals[known].number != var->value.num) {
					globals[known].number = var->value.num;
					changed = 1;
				}
			}
		}
		if (!found && global_count < MAX_GLOBALS) {
			snprintf(globals[global_count].name, sizeof(globals[0].name), "%s", var->name);
			globals[global_count++].number = var->value.num;
			changed = 1;
		}
	}
	if (changed) globals_save();
}

/* Playtime per game in SETTINGS_DIR/<game>.3vtime (seconds). It counts only while the
   story is on screen with no menu open, and not after 90 s without input or a new line. */
double playtime;
float playtime_unsaved;
u32 last_activity;

static void playtime_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vtime", game_name);
}

static void playtime_load(void)
{
	char path[220];
	playtime = 0.0;
	playtime_unsaved = 0.0f;
	playtime_path(path, sizeof(path));
	FILE *file = fopen(path, "r");
	if (file != NULL) {
		if (fscanf(file, "%lf", &playtime) != 1 || playtime < 0.0) playtime = 0.0;
		fclose(file);
	}
}

void playtime_save(void)
{
	if (game_name[0] == '\0' || playtime_unsaved <= 0.0f) return;
	if ((mkdir(ROOT_DIR, 0777) != 0 && errno != EEXIST) || (mkdir(SETTINGS_DIR, 0777) != 0 && errno != EEXIST)) return;
	char path[220];
	playtime_path(path, sizeof(path));
	FILE *file = fopen(path, "w");
	if (file == NULL) return;
	fprintf(file, "%.0f\n", playtime);
	fclose(file);
	playtime_unsaved = 0.0f;
}

/* "Playtime 1:05   14:32" (hours:minutes played, and the time of day in 24 h) */
void status_text(char *out, size_t size)
{
	long minutes = (long)(playtime / 60.0);
	char clock[8] = "";
	time_t now = VN_NOW();
	struct tm *parts = localtime(&now);
	if (parts != NULL) strftime(clock, sizeof(clock), "%H:%M", parts);
	snprintf(out, size, "Playtime %ld:%02ld   %s", minutes / 60, minutes % 60, clock);
}

/* "14:32   85%": the time of day (24 h) and the battery where the system tells it
   (SDL builds: PSP, laptops, Android; nothing on a desktop PC). */
void clock_battery_text(char *out, size_t size)
{
	char clock[8] = "";
	time_t now = VN_NOW();
	struct tm *parts = localtime(&now);
	if (parts != NULL) strftime(clock, sizeof(clock), "%H:%M", parts);
	int percent = -1;
#ifdef VN_SDL
	percent = vn_battery_percent();
#endif
	if (percent >= 0) snprintf(out, size, "%s   %d%%", clock, percent);
	else snprintf(out, size, "%s", clock);
}

/* ---- Endings checklist ----
   A game lists its endings in endings.txt (in the game folder / archive), or in
   games/<game>.endings.txt next to it (that one wins), one per line:
       Sora - good ending = g_0a g_10
   An ending counts as seen when any of the globals after "=" is non-zero. When a story
   ends ("stop", or a "return" with nothing to return to) the engine itself sets
   g_end_<chapter file>, e.g. g_end_gm04, so games without their own flags can use that.
   A KiriKiri game's names are flags in its system save (see kirikiri_flag_seen):
       Kanon - good end = kanon_clear gked.trail_p154 */
Ending endings[MAX_ENDINGS];
int ending_count, ending_top;

void endings_parse(const char *text)
{
	ending_count = 0;
	while (*text && ending_count < MAX_ENDINGS) {
		const char *end = strchr(text, '\n');
		size_t length = end != NULL ? (size_t)(end - text) : strlen(text);
		char line[256];
		if (length >= sizeof(line)) length = sizeof(line) - 1;
		memcpy(line, text, length);
		line[length] = '\0';
		text += length + (end != NULL);
		char *equals = strrchr(line, '=');
		char *start = line;
		while (*start == ' ' || *start == '\t' || *start == '\r') ++start;
		if (equals == NULL || *start == '#') continue;
		*equals = '\0';
		Ending *ending = &endings[ending_count];
		char *name_end = equals;
		while (name_end > start && (name_end[-1] == ' ' || name_end[-1] == '\t')) --name_end;
		*name_end = '\0';
		snprintf(ending->name, sizeof(ending->name), "%s", start);
		ending->var_count = 0;
		for (char *word = strtok(equals + 1, " \t\r,|"); word != NULL && ending->var_count < ENDING_VARS;
			word = strtok(NULL, " \t\r,|")) {
			if (is_global_name(word) || kirikiri_game || onscripter_game) {
				snprintf(ending->vars[ending->var_count++], GS_NAME_LEN, "%s", word);
			}
		}
		if (ending->name[0] != '\0' && ending->var_count > 0) ++ending_count;
	}
}

void endings_load(void)
{
	char path[256];
	ending_count = 0;
	snprintf(path, sizeof(path), "%s/%s.endings.txt", games_dir, game_name);
	FILE *file = vn_open_file(path, "rb");
	char *text = NULL;
	if (file != NULL) {
		text = calloc(1, 16384);
		if (text != NULL) fread(text, 1, 16383, file);
		fclose(file);
	} else {
		size_t size = 0;
		snprintf(path, sizeof(path), "%s/endings.txt", game_dir);
		unsigned char *data = read_file(path, &size);
		if (data != NULL) {
			text = calloc(1, size + 1);
			if (text != NULL) memcpy(text, data, size);
			free(data);
		}
	}
	if (text != NULL) endings_parse(text);
	free(text);
}

/* KiriKiri: a flag is a number in the system save's sflags (KAG's "sf"): "kanon_clear" is
   sf.kanon_clear; "gked.trail_p154" counts the times label *p154 of gked.ks was passed. */
static int kirikiri_flag_seen(const char *name)
{
	double value = 0.0;
	return kirikiri_save_number(kirikiri_system_save, name, &value) && value != 0.0;
}

/* ONScripter: an ending's name is a global variable: "g_v216" (as 3DVN's conversion of the
   game names it), "v216" or "%216": seen when variable 216 of gloval.sav is non-zero. */
static int onscripter_flag_seen(const char *name)
{
	if (name[0] == 'g' && name[1] == '_') name += 2;
	if (name[0] == 'v' || name[0] == '%') ++name;
	char *end = NULL;
	long number = strtol(name, &end, 10);
	if (end == name || *end != '\0') return 0;
	number -= ONSCRIPTER_GLOBAL_BORDER;
	return number >= 0 && number < ONSCRIPTER_GLOBALS && onscripter_globals[number] != 0;
}

int ending_seen(const Ending *ending)
{
	if (onscripter_game) {
		for (int v = 0; v < ending->var_count; ++v) {
			if (onscripter_flag_seen(ending->vars[v])) return 1;
		}
		return 0;
	}
	if (kirikiri_game) {
		for (int v = 0; v < ending->var_count; ++v) {
			if (kirikiri_flag_seen(ending->vars[v])) return 1;
		}
		return 0;
	}
	for (int v = 0; v < ending->var_count; ++v) {
		for (int g = 0; g < global_count; ++g) {
			if (globals[g].number != 0 && strcmp(globals[g].name, ending->vars[v]) == 0) return 1;
		}
	}
	return 0;
}

/* The story ended: remember in which chapter file (g_end_<chapter>). */
void record_story_end(void)
{
	const char *script = gs_variable_text(&state, "_script");
	const char *base = script != NULL && script[0] ? script : "main";
	const char *slash = strrchr(base, '/');
	if (slash != NULL) base = slash + 1;
	char name[GS_NAME_LEN];
	snprintf(name, sizeof(name), "g_end_%s", base);
	char *dot = strrchr(name, '.');
	if (dot != NULL && dot > name + 6) *dot = '\0';
	gs_variable_set_number(&state, name, 1);
	globals_sync();
}

void read_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vread", game_name);
}

static void read_clear(void)
{
	for (int index = 0; index < read_map_count; ++index) free(read_maps[index].bits);
	read_map_count = 0;
	read_dirty = 0;
}

void read_load(void)
{
	read_clear();
	char path[220];
	read_path(path, sizeof(path));
	FILE *file = fopen(path, "rb");
	if (file == NULL) return;
	int length;
	while ((length = fgetc(file)) != EOF) {
		char name[64];
		unsigned char size[4];
		if (length >= (int)sizeof(name) || fread(name, 1, (size_t)length, file) != (size_t)length
			|| fread(size, 1, 4, file) != 4) break;
		name[length] = '\0';
		long bytes = size[0] | size[1] << 8 | size[2] << 16 | (long)size[3] << 24;
		ReadMap *map = bytes > 0 && bytes < (1 << 20) ? read_map(name, 1) : NULL;
		if (map == NULL || map->bits != NULL) break;
		map->bits = calloc(1, (size_t)bytes);
		if (map->bits == NULL || fread(map->bits, 1, (size_t)bytes, file) != (size_t)bytes) break;
		map->bytes = (int)bytes;
	}
	fclose(file);
	read_dirty = 0;
}

void read_save(void)
{
	if (!read_dirty || game_name[0] == '\0') return;
	if ((mkdir(ROOT_DIR, 0777) != 0 && errno != EEXIST) || (mkdir(SETTINGS_DIR, 0777) != 0 && errno != EEXIST)) return;
	char path[220], temporary[230];
	read_path(path, sizeof(path));
	snprintf(temporary, sizeof(temporary), "%s.tmp", path);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL) return;
	int failed = 0;
	for (int index = 0; index < read_map_count && !failed; ++index) {
		const ReadMap *map = &read_maps[index];
		unsigned char head[4] = {(unsigned char)map->bytes, (unsigned char)(map->bytes >> 8),
			(unsigned char)(map->bytes >> 16), (unsigned char)(map->bytes >> 24)};
		size_t length = strlen(map->name);
		failed = fputc((int)length, file) == EOF || fwrite(map->name, 1, length, file) != length
			|| fwrite(head, 1, 4, file) != 4 || fwrite(map->bits, 1, (size_t)map->bytes, file) != (size_t)map->bytes;
	}
	if (fclose(file) != 0) failed = 1;
	if (!failed) {
		remove(path);
		failed = rename(temporary, path) != 0;
	}
	if (failed) {
		remove(temporary);
	} else {
		read_dirty = 0;
	}
}

/* A line "<key> <value>" of games/<name><suffix> (next to the game's folder). */
int engine_setting(const char *base, const char *name, const char *suffix, const char *key, char *out, size_t size)
{
	char path[400], line[512];
	size_t key_length = strlen(key);
	snprintf(path, sizeof(path), "%s/%s%s", base, name, suffix);
	FILE *file = vn_open_file(path, "rb");
	if (file == NULL) return 0;
	int found = 0;
	while (!found && fgets(line, sizeof(line), file) != NULL) {
		if (strncmp(line, key, key_length) != 0 || (line[key_length] != ' ' && line[key_length] != '\t')) continue;
		char *value = line + key_length;
		while (*value == ' ' || *value == '\t') ++value;
		size_t end = strlen(value);
		while (end > 0 && (value[end - 1] == '\r' || value[end - 1] == '\n' || value[end - 1] == ' ')) value[--end] = '\0';
		snprintf(out, size, "%s", value);
		found = 1;
	}
	fclose(file);
	return found;
}

/* games/<name>.kirikiri.txt (next to the KiriKiri game's folder). */
int kirikiri_setting(const char *base, const char *name, const char *key, char *out, size_t size)
{
	return engine_setting(base, name, ".kirikiri.txt", key, out, size);
}

/* games/<name>.onscripter.txt (next to the ONScripter game's folder). */
int onscripter_setting(const char *base, const char *name, const char *key, char *out, size_t size)
{
	return engine_setting(base, name, ".onscripter.txt", key, out, size);
}

/* ---------- saving ---------- */

void save_path(int slot, char *path, size_t size)
{
	if (slot == RESUME_SLOT) snprintf(path, size, SAVES_DIR "/%s_resume" SAVE_EXT, game_name);
	else snprintf(path, size, SAVES_DIR "/%s_%d" SAVE_EXT, game_name, slot + 1);
}

void options_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vopt", game_name);
}

int current_textbox_available(void)
{
	return display_options.nvl ? (custom_nvl_available || custom_textbox_available)
		: custom_textbox_available;
}

#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
/* The game's art pixels per top-screen unit (Pixel perfect scaling): an HD picture's size over
   the 3DS-size one it replaces (Ever17: 800x600 for 320x240, 2.5), 1 without HD art. */
float game_art_density = 1.0f;

float picture_density(const Picture *picture)
{
	return picture->tex.hd_data != NULL && picture->tex.density_y > 0.0f ? picture->tex.density_y : 1.0f;
}

static char first_hd_bg[64];
static void hd_bg_found(const char *name, void *ctx)
{
	(void)ctx;
	if (first_hd_bg[0] == '\0' && name[0] != '.' && strlen(name) < sizeof(first_hd_bg)) {
		snprintf(first_hd_bg, sizeof(first_hd_bg), "%s", name);
	}
}

/* At the start of a game, before any background is shown (its title menu): one of its HD
   backgrounds' density, so Pixel perfect does not change the scene's size once it starts. */
static void probe_art_density(void)
{
	char directory[340];
	snprintf(directory, sizeof(directory), "%s/hd/bg", game_dir);
	first_hd_bg[0] = '\0';
	game_art_density = 1.0f;
	if (vn_list(directory, hd_bg_found, NULL) <= 0 || first_hd_bg[0] == '\0') return;
	char *dot = strrchr(first_hd_bg, '.');
	if (dot != NULL) *dot = '\0';
	Picture *picture = get_picture("bg", first_hd_bg);
	if (picture != NULL && picture->height >= 200) game_art_density = picture_density(picture);
}
#endif

static void make_preview(char *out, size_t size)
{
	char text[GS_TEXT_LEN + GS_NAME_LEN + 8];
	if (event.type == GS_EV_SAY) {
		if (event.speaker[0] != '\0') {
			snprintf(text, sizeof(text), "%s: %s", event.speaker, event.text);
		} else {
			snprintf(text, sizeof(text), "%s", event.text);
		}
	} else if (event.type == GS_EV_MENU && event.choice_count > 0) {
		snprintf(text, sizeof(text), "[Choice] %s", event.choices[0]);
	} else if (event.type == GS_EV_END) {
		snprintf(text, sizeof(text), "The end");
	} else {
		snprintf(text, sizeof(text), "...");
	}
	for (char *c = text; *c != '\0'; ++c) {
		if (*c == '\n') {
			*c = ' ';
		}
	}
	size_t length = strlen(text);
	if (length >= size) {
		length = size - 1;
		while (length > 0 && ((unsigned char)text[length] & 0xC0) == 0x80) {
			--length;
		}
	}
	memcpy(out, text, length);
	out[length] = '\0';
}

SlotInfo resume_info;   /* the autosave (RESUME_SLOT), for the Saves screen */

static void read_slot_info(int slot, SlotInfo *info)
{
	char path[200];
	SaveHeader header;
	unsigned char head[SAVE_HEADER_SIZE];
	save_path(slot, path, sizeof(path));
	memset(info, 0, sizeof(*info));
	FILE *file = fopen(path, "rb");
	if (file == NULL) return;
	if (fread(head, sizeof(head), 1, file) == 1 && save_peek(head, sizeof(head), &header)) {
		info->used = 1;
		info->saved_at = header.saved_at;
		header.preview[sizeof(header.preview) - 1] = '\0';
		snprintf(info->preview, sizeof(info->preview), "%s", header.preview);
		char bg[256];
		if (fseek(file, 38156, SEEK_SET) == 0 && fread(bg, sizeof(bg), 1, file) == 1) {   /* savefile.h */
			bg[sizeof(bg) - 1] = '\0';
			snprintf(info->bg, sizeof(info->bg), "%s", bg);
		}
	}
	fclose(file);
}

void refresh_slots(void)
{
	for (int slot = 0; slot < SAVE_SLOTS; ++slot) read_slot_info(slot, &slots[slot]);
	read_slot_info(RESUME_SLOT, &resume_info);
}

/* Writes the game's state to a slot (RESUME_SLOT too). 1 on success. */
static int write_save(int slot)
{
	mkdir(ROOT_DIR, 0777);
	mkdir(SAVES_DIR, 0777);
	char path[200], temp_path[210];
	save_path(slot, path, sizeof(path));
	snprintf(temp_path, sizeof(temp_path), "%s.tmp", path);

	SaveData *data = calloc(1, sizeof(*data));
	FILE *file = data != NULL ? fopen(temp_path, "wb") : NULL;
	if (file == NULL) {
		free(data);
		if (slot != RESUME_SLOT) snprintf(notice, sizeof(notice), "save failed (cannot write)");
		return 0;
	}
	data->header.magic = SAVE_MAGIC;
	data->header.script_hash = script_hash;
	data->header.saved_at = (long long)VN_NOW();
	make_preview(data->header.preview, sizeof(data->header.preview));
	data->state = state;
	data->scene = scene;
	data->event = event;
	data->backlog = backlog;

	/* one format on every console and computer (savefile.c) */
	unsigned char *encoded = malloc(SAVE_FILE_SIZE);
	if (encoded != NULL) save_encode(data, encoded);
	unsigned char loop_data[GS_BGLOOP_SAVE_SIZE];
	int ok = encoded != NULL && gs_bgloop_encode(&bgloop, loop_data)
		&& fwrite(encoded, SAVE_FILE_SIZE, 1, file) == 1
		&& fwrite(loop_data, sizeof(loop_data), 1, file) == 1;
	if (ok && data->state.var_count > SAVE_FILE_VARS) {
		/* variables past the main block's 128 (large VNDS conversions) */
		size_t cap = (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8;
		unsigned char *vars = malloc(cap);
		size_t vars_size = vars != NULL ? save_encode_vars(data, vars, cap) : 0;
		ok = vars_size > 0 && fwrite(vars, 1, vars_size, file) == vars_size;
		free(vars);
	}
	if (ok && config.num[NUM_NVL_ACCUMULATE]) {
		unsigned char page_data[NVL_PAGE_SAVE_MAX_BYTES];
		size_t page_size = 0;
		ok = nvl_page_encode(&nvl_page, page_data, sizeof(page_data), &page_size) == NVL_PAGE_OK
			&& fwrite(page_data, 1, page_size, file) == page_size;
	}
	ok = fclose(file) == 0 && ok;
	free(data);
	free(encoded);
	if (ok) {
		remove(path);
		ok = rename(temp_path, path) == 0;
	}
	if (!ok) {
		remove(temp_path);
		if (slot != RESUME_SLOT) snprintf(notice, sizeof(notice), "save failed");
		return 0;
	}
	read_save();
	if (slot == RESUME_SLOT) write_resume_thumb();
	return 1;
}

int save_slot(int slot)
{
	if (!write_save(slot)) return 0;
	last_slot = slot;
	snprintf(notice, sizeof(notice), "Saved to slot %d", slot + 1);
	autosync_request();
	return 1;
}

/* "[i]" ... "[/i]" in dialogue: italic markers for renderers that support them (PC, Wii U);
   removed elsewhere (the 3DS system font has no italics). */
void apply_italics(char *text)
{
	if (strstr(text, "[i]") == NULL && strstr(text, "[/i]") == NULL
		&& strstr(text, "[h]") == NULL && strstr(text, "[/h]") == NULL) return;
	char *out = text;
	for (const char *in = text; *in; ) {
		if (!strncmp(in, "[h]", 3)) {   /* highlighted words (game.3vc highlight) */
#ifdef VN_HAS_HIGHLIGHT
			*out++ = VN_HIGHLIGHT_ON;
#endif
			in += 3;
		} else if (!strncmp(in, "[/h]", 4)) {
#ifdef VN_HAS_HIGHLIGHT
			*out++ = VN_HIGHLIGHT_OFF;
#endif
			in += 4;
		} else if (!strncmp(in, "[i]", 3)) {
#ifdef VN_HAS_ITALICS
			*out++ = VN_ITALIC_ON;
#endif
			in += 3;
		} else if (!strncmp(in, "[/i]", 4)) {
#ifdef VN_HAS_ITALICS
			*out++ = VN_ITALIC_OFF;
#endif
			in += 4;
		} else {
			*out++ = *in++;
		}
	}
	*out = '\0';
}

void show_event(void)
{
	switch (event.type) {
	case GS_EV_SAY:
		waiting = PLAY_TEXT;
		chars_shown = 0.0f;
		last_activity = now_ms();   /* a new line (also in auto mode) counts as playing */
		advance_visible = 0;
		auto_wait = 0.0f;
		line_voiced = voice_playing();
		text_pc = state.pc;
		break;
	case GS_EV_MENU:
		waiting = PLAY_MENU;
		menu_cursor = 0;
		break;
	case GS_EV_WAIT:
		waiting = PLAY_TIMER;
		timer_left = event.seconds;
		break;
	case GS_EV_WAITBG:
		waiting = scene.bg_prev[0] != '\0' ? PLAY_WAITBG : PLAY_NONE;
		break;
	case GS_EV_END:
		waiting = PLAY_END;
		break;
	default:
		waiting = PLAY_NONE;
		break;
	}
}

/* Rejects anything a damaged or stale save could use to index out of range. */
static int normalize_save(SaveData *data)
{
	GsEvent *e = &data->event;
	if ((e->type > GS_EV_WAIT && e->type != GS_EV_WAITBG) || e->choice_count < 0
		|| e->choice_count > GS_MAX_CHOICES
		|| data->backlog.count < 0 || data->backlog.count > BACKLOG_MAX
		|| data->backlog.start < 0 || data->backlog.start >= BACKLOG_MAX) {
		return 0;
	}
	if (e->type == GS_EV_MENU
		&& (data->state.pending_menu < 0 || e->choice_count != data->state.pending_count)) {
		return 0;
	}
	e->speaker[GS_NAME_LEN - 1] = '\0';
	e->text[GS_TEXT_LEN - 1] = '\0';
	for (int index = 0; index < GS_MAX_CHOICES; ++index) {
		e->choices[index][GS_STR_LEN - 1] = '\0';
	}
	Scene *s = &data->scene;
	s->bg[GS_STR_LEN - 1] = s->bg_prev[GS_STR_LEN - 1] = s->music[GS_STR_LEN - 1] = '\0';
	for (int index = 0; index < MAX_SPRITES; ++index) {
		s->sprites[index].name[GS_NAME_LEN - 1] = '\0';
		s->sprites[index].asset[GS_STR_LEN - 1] = '\0';
		s->sprites[index].pos[GS_NAME_LEN - 1] = '\0';
	}
	for (int index = 0; index < BACKLOG_MAX; ++index) {
		data->backlog.entries[index].speaker[GS_NAME_LEN - 1] = '\0';
		data->backlog.entries[index].text[GS_TEXT_LEN - 1] = '\0';
	}
	return 1;
}

/* A save from another version of the game: its position is an instruction index into the
   old script. Continue right after the same line of dialogue in the current script (the
   line on screen, or the last one before a choice menu), keeping variables and scene.
   Returns NULL on success, else why not. */
static const char *relocate_save(SaveData *data)
{
	if (data->state.call_depth != 0) {
		return "saved inside a subroutine; can't continue it in this version";
	}
	if (data->event.type != GS_EV_SAY) {
		const Backlog *log = &data->backlog;
		if (log->count <= 0 || log->count > BACKLOG_MAX || log->start < 0 || log->start >= BACKLOG_MAX) {
			return "save is from a different script version";
		}
		const BacklogEntry *last = &log->entries[(log->start + log->count - 1) % BACKLOG_MAX];
		GsEvent say;
		memset(&say, 0, sizeof(say));
		say.type = GS_EV_SAY;
		snprintf(say.speaker, sizeof(say.speaker), "%s", last->speaker);
		snprintf(say.text, sizeof(say.text), "%s", last->text);
		say.color = last->color;
		data->event = say;   /* resume at that line; the menu follows again */
	}
	int at = gs_find_say(program, data->event.text, data->state.pc - 1);
	if (at < 0) {
		return "this line is not in the updated game";
	}
	data->state.pc = at + 1;
	data->state.pending_menu = -1;
	data->state.pending_count = 0;
	return NULL;
}

int load_slot(int slot)
{
	char path[200];
	save_path(slot, path, sizeof(path));
	SaveData *data = malloc(sizeof(*data));
	FILE *file = data != NULL ? fopen(path, "rb") : NULL;
	unsigned char *encoded = data != NULL ? malloc(SAVE_FILE_SIZE) : NULL;
	int read_ok = file != NULL && encoded != NULL && fread(encoded, SAVE_FILE_SIZE, 1, file) == 1
		&& save_decode(encoded, SAVE_FILE_SIZE, data);
	free(encoded);
	GsBgLoop loaded_loop = {0};
	NvlPage loaded_page;
	nvl_page_clear(&loaded_page);
	int has_page = 0;
	if (read_ok) {
		unsigned char loop_data[GS_BGLOOP_SAVE_SIZE];
		size_t count = fread(loop_data, 1, 4, file);
		if (count != 0) {
			size_t loop_size = count == 4 && !memcmp(loop_data, "BGL1", 4) ? GS_BGLOOP_V1_SAVE_SIZE
				: count == 4 && !memcmp(loop_data, "BGL2", 4) ? GS_BGLOOP_SAVE_SIZE : 0;
			if (!loop_size || fread(loop_data + 4, 1, loop_size - 4, file) != loop_size - 4
				|| !gs_bgloop_decode_optional(&loaded_loop, loop_data, loop_size)) {
				read_ok = 0;
			} else {
				/* the rest: an optional VARX block (variables past 128), then an NVL page */
				size_t cap = (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8
					+ NVL_PAGE_SAVE_MAX_BYTES + 1;
				unsigned char *rest = malloc(cap);
				size_t rest_size = rest != NULL ? fread(rest, 1, cap, file) : 0;
				long vars_size = rest != NULL ? save_decode_vars(rest, rest_size, data) : -1;
				if (vars_size < 0) {
					read_ok = 0;
				} else if (rest_size > (size_t)vars_size) {
					size_t page_size = rest_size - (size_t)vars_size;
					has_page = 1;
					if (page_size > NVL_PAGE_SAVE_MAX_BYTES
						|| nvl_page_decode(rest + vars_size, page_size, &loaded_page) != NVL_PAGE_OK)
						read_ok = 0;
				}
				free(rest);
			}
		}
		if (ferror(file)) read_ok = 0;
	}
	if (file != NULL) {
		fclose(file);
	}

	const char *problem = NULL;
	char previous_script[sizeof(current_script)];
	int switched = 0;
	snprintf(previous_script, sizeof(previous_script), "%s", current_script);
	if (read_ok && data->header.magic == SAVE_MAGIC
		&& !extras_mode && data->state.var_count >= 0 && data->state.var_count <= GS_MAX_VARS) {
		const char *wanted = gs_variable_text(&data->state, "_script");
		wanted = wanted != NULL && wanted[0] ? wanted : "";
		if (strcmp(wanted, current_script) != 0 && strlen(wanted) < sizeof(current_script)) {
			switched = switch_script(wanted);
			if (!switched) {
				problem = "chapter script is missing";
			}
		}
	}
	if (problem != NULL) {
	} else if (!read_ok) {
		problem = file == NULL ? "slot is empty" : "cannot read save";
	} else if (data->header.magic != SAVE_MAGIC) {
		problem = "unsupported save file";
	} else if (data->header.script_hash != script_hash && (problem = relocate_save(data)) != NULL) {
		/* problem set */
	} else if (data->header.script_hash == script_hash && data->event.type == GS_EV_SAY && data->state.call_depth == 0
		&& gs_find_say(program, data->event.text, data->state.pc - 1) != data->state.pc - 1
		&& (problem = relocate_save(data)) != NULL) {
		/* The fingerprint covers main.3vs, not chapter scripts: a chapter updated since (lines
		   added before the saved one) has the saved line elsewhere; it is found by its text.
		   Saves at a choice need nothing: menus and options are counted, not placed. */
	} else if (data->header.script_hash != script_hash && (nvl_page_clear(&loaded_page), has_page = 0)) {
		/* relocated: the saved NVL page belongs to the old position, start a fresh one */
	} else if (!gs_state_valid(program, &data->state) || !normalize_save(data)) {
		problem = "save file is damaged";
	}
	if (!problem && (config.num[NUM_NVL_ACCUMULATE] || text_accumulates()) && data->event.type == GS_EV_SAY) {
		char prefix[GS_NAME_LEN + 3] = "";   /* as the page was written (nvl_names) */
		if (data->event.speaker[0] && config.num[NUM_NVL_NAMES])
			snprintf(prefix, sizeof(prefix), "%s: ", data->event.speaker);
		size_t prefix_len = strlen(prefix), text_len = strlen(data->event.text);
		if (!has_page) {
			if (nvl_page_append_dialogue(&loaded_page, prefix, prefix_len, data->event.text, text_len) != NVL_PAGE_OK)
				problem = "cannot restore NVL text";
		} else if (loaded_page.length - loaded_page.current_event_offset != prefix_len + text_len
			|| memcmp(loaded_page.text + loaded_page.current_event_offset, prefix, prefix_len)
			|| memcmp(loaded_page.text + loaded_page.current_event_offset + prefix_len, data->event.text, text_len)) {
			problem = "save file has invalid NVL text";
		}
	}
	if (problem != NULL) {
		if (switched) {
			switch_script(previous_script);
		}
		snprintf(notice, sizeof(notice), "%s", problem);
		free(data);
		return 0;
	}

	if (loaded_loop.active) {
		if (!prepare_bgloop(data->scene.bg, &loaded_loop)) {
			free(data);
			return 0;
		}
	} else {
		clear_bgloop();
	}
	state = data->state;
	say_held = 0;
	globals_apply();
	gloss_watch_ready = 0;   /* what is visible now is not new */
	scene = data->scene;
	bg_view_reset();   /* camera bg is not saved: the whole picture */
	rule_end();   /* nor a wipe in progress */
	leaving_count = hidden_now_count = 0;
	event = data->event;
	backlog = data->backlog;
	nvl_page = loaded_page;
	memset(log_layout, 0, sizeof(log_layout));
	memset(log_voice, 0, sizeof(log_voice));
	free(data);

	audio_stop_music(0.0f);
	audio_stop_sfx();
	if (scene.music[0] != '\0') {
		GsEvent resume = {0};
		snprintf(resume.asset, sizeof(resume.asset), "%s", scene.music);
		play_audio_event(&resume, 1);
	}
	show_event();
	if (event.type == GS_EV_SAY) {   /* the line read last: shown whole, not typed out again */
		size_t total = 0;
		for (const char *c = event.text; *c != '\0'; ++c) total += ((unsigned char)*c & 0xC0) != 0x80;
		chars_shown = (float)total;
	}
	ui_hidden = 0;
	if (slot == RESUME_SLOT) {
		snprintf(notice, sizeof(notice), "Continued where you left off");
	} else {
		last_slot = slot;
		snprintf(notice, sizeof(notice), "Loaded slot %d", slot + 1);
	}
	return 1;
}

/* ---------- resume: where the player left off ----------
   <game>_resume.3vsav (RESUME_SLOT) is written on every way of leaving a game: back to the
   title or the game list, closing the app, HOME and sleep on the 3DS, HOME on the Wii U,
   before a sync, and when a new chapter begins (in case the power goes). Only at a steady
   moment, a line or a choice on screen; otherwise the previous resume stays. The title
   offers it as Continue; the end of the story removes it. Same file on every console, the
   PC and the Android reader, and synced (see Sync). */
int resume_due;   /* a chapter began: write at the next steady moment */

int resume_exists(void)
{
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	FILE *file = fopen(path, "rb");
	if (file == NULL) return 0;
	fclose(file);
	return 1;
}

void resume_checkpoint(int sync)
{
	if (mode != MODE_PLAY || program == NULL || extras_mode || game_name[0] == '\0') return;
	if (waiting != PLAY_TEXT && waiting != PLAY_MENU) return;   /* keep the previous one */
	if (!write_save(RESUME_SLOT)) return;
	resume_due = 0;
	if (sync) {
		autosync_resume_written = 1;
		autosync_request();
	}
}

/* HOME and sleep: write the resume (only the file; the network may be going away) */
#ifdef __3DS__
void apt_hook(APT_HookType hook, void *param)
{
	(void)param;
	if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) resume_checkpoint(0);
}
#endif
#ifdef VN_SDL
void background_hook(void)
{
	resume_checkpoint(0);
}
#endif

void resume_forget(void)
{
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	remove(path);
	resume_due = 0;
	/* and the server's, or Continue would bring back a finished story */
	autosync_resume_written = 0;
	autosync_resume_ended = 1;
	autosync_request();
}

void fail_with(const char *text)
{
	snprintf(message, sizeof(message), "%s", text);
	mode = MODE_ERROR;
}

void set_game_font(const char *name)
{
	if (game_font != NULL) {
		font = system_font;
		C2D_FontFree(game_font);
		game_font = NULL;
	}
	if (name[0] != '\0') {
		char path[400];
#ifdef VN_SDL
		/* PC, Wii U, PSP, Android: a TrueType / OpenType font ui/<name>.ttf or .otf (the 3DS
		   needs its own .bcfnt, which these also read) */
		static const char *const types[] = {"ttf", "otf", "bcfnt"};
		for (int t = 0; t < 3 && game_font == NULL; ++t) {
			snprintf(path, sizeof(path), "%s/ui/%s.%s", game_dir, name, types[t]);
			if (vn_exists(path)) game_font = C2D_FontLoad(path);
		}
#else
		snprintf(path, sizeof(path), "%s/ui/%s.bcfnt", game_dir, name);
		game_font = C2D_FontLoad(path);
#endif
		if (game_font == NULL) {
			snprintf(notice, sizeof(notice), "font %.40s not found or invalid", name);
		}
	}
	font = game_font != NULL ? game_font : system_font;
}

/* Optional files: game.3vc (menu appearance) and glossary.3vg (terms). */
static void load_game_extras(void)
{
	char path[320];
	size_t size;
	config_defaults(&config);
	glossary.count = 0;
	gloss_layout_for = -1;
	snprintf(path, sizeof(path), "%s/game.3vc", game_dir);
	unsigned char *text = read_file(path, &size);
	if (text != NULL) {
		config_parse((const char *)text, &config);
		free(text);
	}
	set_game_font(config.font);
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
	vn_set_keyboard_mages(config.num[NUM_KEYBOARD_MAGES]);
#endif
	custom_textbox_available = config.images[IMG_TEXTBOX][0] != '\0'
		&& get_picture("ui", config.images[IMG_TEXTBOX]) != NULL;
	custom_nvl_available = config.images[IMG_NVL_TEXTBOX][0] != '\0'
		&& get_picture("ui", config.images[IMG_NVL_TEXTBOX]) != NULL;
	if (config.images[IMG_TEXTBOX][0] != '\0' && !custom_textbox_available) {
		size_t used = strlen(notice);
		snprintf(notice + used, sizeof(notice) - used, "%scustom textbox missing or invalid",
			used ? "; " : "");
	}
	if (config.images[IMG_NVL_TEXTBOX][0] != '\0' && !custom_nvl_available) {
		size_t used = strlen(notice);
		snprintf(notice + used, sizeof(notice) - used, "%sNVL textbox missing or invalid",
			used ? "; " : "");
	}
	advance_available = 0;
	if (config.images[IMG_ADVANCE][0] != '\0') {
		Picture *picture = get_picture("ui", config.images[IMG_ADVANCE]);
		advance_available = picture != NULL && picture->width % config.num[NUM_ADVANCE_FRAMES] == 0;
		if (!advance_available) {
			size_t used = strlen(notice);
			snprintf(notice + used, sizeof(notice) - used, "%sadvance image missing or invalid",
				used ? "; " : "");
		}
	}
#ifdef VN_HAS_HIGHLIGHT
	vn_set_highlight_color(config.has_highlight ? config.highlight : 0xFF7896);   /* [h] words */
#endif
	snprintf(path, sizeof(path), "%s/glossary.3vg", game_dir);
	text = read_file(path, &size);
	if (text != NULL) {
		int line = glossary_parse_checked((const char *)text, &glossary);
		if (line) {
			size_t used = strlen(notice);
			snprintf(notice + used, sizeof(notice) - used, "%sglossary: invalid unlock at line %d",
				used ? "; " : "", line);
		}
		free(text);
	}
	snprintf(path, sizeof(path), "%s/" EXTRAS_FILE, game_dir);
	extras_available = vn_exists(path);   /* in a folder or inside the game's .3vp */
}

static void hash_bytes(const unsigned char *data, size_t size)
{
	for (size_t index = 0; index < size; ++index) {
		script_hash = (script_hash ^ data[index]) * 16777619u;
	}
}

/* Reads an included script from the game folder; its text also counts towards the save fingerprint. */
static char *load_include(const char *name, void *context)
{
	(void)context;
	if (strstr(name, "..") != NULL || name[0] == '/' || strchr(name, ':') != NULL) {
		return NULL;
	}
	char path[320];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", game_dir, name);
	unsigned char *data = read_file(path, &size);
	if (data != NULL) {
		hash_bytes(data, size);
	} else if (vn_exists(path)) {
		data = calloc(1, 1);   /* an empty file is empty text, not a missing one */
	}
	return (char *)data;
}

/* Compiles a chapter script for the `script` command and makes it the running program. */
int switch_script(const char *name)
{
	TEST_LOG("SCRIPT %s", name);
	read_save();
	if (strstr(name, "..") != NULL || name[0] == '/' || strchr(name, ':') != NULL) {
		snprintf(notice, sizeof(notice), "Bad script name");
		return 0;
	}
	char path[320], error[GS_TEXT_LEN];
	size_t size;
	if (name[0]) {
		snprintf(path, sizeof(path), "%s/%s.3vs", game_dir, name);
	} else {
		snprintf(path, sizeof(path), "%s/" SCRIPT_FILE, game_dir);
	}
	unsigned char *source = read_file(path, &size);
	if (source == NULL) {
		snprintf(notice, sizeof(notice), "Could not read %.40s", path + strlen(game_dir) + 1);
		return 0;
	}
	/* The save fingerprint covers main.3vs and its includes as loaded at start. Includes of
	   chapter scripts must not change it, or saves made in a chapter fail to load
	   ("different script version") once the game is restarted. */
	unsigned fingerprint = script_hash;
	GsProgram *next = gs_compile_ex((const char *)source, load_include, NULL, error, sizeof(error));
	script_hash = fingerprint;
	free(source);
	if (next == NULL) {
		snprintf(notice, sizeof(notice), "%.40s: %.60s", name, error);
		return 0;
	}
	gs_free(program);
	program = next;
	snprintf(current_script, sizeof(current_script), "%s", name);
	return 1;
}

void start_game(const char *name)
{
	extras_mode = 0;
	current_script[0] = '\0';
	gs_free(program);
	program = NULL;
	clear_bgloop();
	clear_cache();
	clear_bgloop();
	audio_stop_music(0.0f);
	audio_stop_sfx();
	memset(&scene, 0, sizeof(scene));
	bg_view_reset();
	rule_end();
	leaving_count = hidden_now_count = 0;
	nvl_page_clear(&nvl_page);
	notice[0] = '\0';
	snprintf(game_name, sizeof(game_name), "%s", name);
	snprintf(games_dir, sizeof(games_dir), "%s", GAMES_DIR);
	for (int i = 0; i < game_count; ++i) {
		if (!strcmp(game_names[i], name)) snprintf(games_dir, sizeof(games_dir), "%s", game_bases[i]);
	}
	snprintf(game_dir, sizeof(game_dir), "%s/%s", games_dir, name);
	kirikiri_game = 0;
	for (int i = 0; i < game_count; ++i) {
		if (!strcmp(game_names[i], name)) kirikiri_game = game_is_kirikiri[i];
	}
	if (kirikiri_game) {
		pack_close();
		start_kirikiri_menu();
		return;
	}
	onscripter_game = 0;
	for (int i = 0; i < game_count; ++i) {
		if (!strcmp(game_names[i], name)) onscripter_game = game_is_onscripter[i];
	}
	if (onscripter_game) {
		pack_close();
		start_onscripter_menu();
		return;
	}
	{
		/* games/<name>.3vp: the game's archive. A folder games/<name>/ next to it holds
		   override files (patches, mods) that replace the archived ones. */
		char packed[400];
		struct stat info;
		snprintf(packed, sizeof(packed), "%s" PACK_SUFFIX, game_dir);
		pack_close();
		pack_open(packed, game_dir, stat(game_dir, &info) == 0 && S_ISDIR(info.st_mode));
	}

	char path[320];
	size_t size;
	snprintf(path, sizeof(path), "%s/" SCRIPT_FILE, game_dir);
	unsigned char *source = read_file(path, &size);
	if (source == NULL) {
		fail_with("Could not read " SCRIPT_FILE);
		return;
	}
	script_hash = 2166136261u;
	hash_bytes(source, size);
	char error[GS_TEXT_LEN];
	program = gs_compile_ex((const char *)source, load_include, NULL, error, sizeof(error));
	free(source);
	if (program == NULL) {
		fail_with(error);
		return;
	}
	load_game_extras();
	load_display_options();
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	probe_art_density();
#endif
	read_load();
	globals_load();
	playtime_load();
	last_activity = now_ms();
	endings_load();
	guide_find();
	gs_state_init(program, &state);
	memset(&backlog, 0, sizeof(backlog));
	memset(log_layout, 0, sizeof(log_layout));
	memset(log_voice, 0, sizeof(log_voice));
	memset(&event, 0, sizeof(event));
	panel = PANEL_NONE;
	panel_return = PANEL_NONE;
	ui_hidden = 0;
	last_slot = 0;
	waiting = PLAY_NONE;
	build_title_items();
	refresh_slots();
	mode = MODE_TITLE;
}

void build_title_items(void)
{
	title_count = 0;
	if (onscripter_game) {
		title_items[title_count++] = TITLE_ONSCRIPTER;
		if (ending_count > 0) title_items[title_count++] = TITLE_ENDINGS;
		if (guide_file[0] != '\0') title_items[title_count++] = TITLE_GUIDE;
		title_items[title_count++] = TITLE_SYNC;
#ifdef VN_ONSCRIPTER
		if (onscripter_import(0, NULL, 0, NULL) > 0) title_items[title_count++] = TITLE_ONSCRIPTER_IMPORT;
#endif
		title_cursor = 0;
		return;
	}
	if (kirikiri_game) {
		title_items[title_count++] = TITLE_KIRIKIRI;
		if (ending_count > 0) title_items[title_count++] = TITLE_ENDINGS;
		if (guide_file[0] != '\0') title_items[title_count++] = TITLE_GUIDE;
		title_items[title_count++] = TITLE_SYNC;
		if (kirikiri_import_sources(NULL, 0) > 0) title_items[title_count++] = TITLE_KIRIKIRI_IMPORT;
		title_cursor = 0;
		return;
	}
	/* Continue: a resume here, or one perhaps on the server */
	if (resume_exists() || sync_server_set()) title_items[title_count++] = TITLE_CONTINUE;
	title_items[title_count++] = TITLE_START;
	title_items[title_count++] = TITLE_LOAD;
	title_items[title_count++] = TITLE_OPTIONS;
	if (extras_available) {
		title_items[title_count++] = TITLE_EXTRAS;
	}
	if (ending_count > 0) title_items[title_count++] = TITLE_ENDINGS;
	if (guide_file[0] != '\0') title_items[title_count++] = TITLE_GUIDE;   /* before starting too */
	title_items[title_count++] = TITLE_SYNC;
	title_cursor = 0;
}

void begin_game(void)
{
	say_held = 0;
	gs_state_init(program, &state);
	globals_apply();
	gloss_watch_ready = 0;   /* what is visible now is not new */
	memset(&backlog, 0, sizeof(backlog));
	memset(log_layout, 0, sizeof(log_layout));
	memset(log_voice, 0, sizeof(log_voice));
	memset(&event, 0, sizeof(event));
	panel = PANEL_NONE;
	panel_return = PANEL_NONE;
	ui_hidden = 0;
	waiting = PLAY_NONE;
	mode = MODE_PLAY;
}

void start_extras(void)
{
	char path[320], error[GS_TEXT_LEN];
	size_t size;
	snprintf(path, sizeof(path), "%s/" EXTRAS_FILE, game_dir);
	unsigned char *source = read_file(path, &size);
	if (source == NULL) {
		snprintf(notice, sizeof(notice), "Could not read " EXTRAS_FILE);
		return;
	}
	unsigned main_hash = script_hash;
	script_hash = 2166136261u;
	hash_bytes(source, size);
	GsProgram *extras_program = gs_compile_ex((const char *)source, load_include, NULL,
		error, sizeof(error));
	free(source);
	if (extras_program == NULL) {
		script_hash = main_hash;
		snprintf(notice, sizeof(notice), "Extras script: %.70s", error);
		return;
	}
	gs_free(program);
	program = extras_program;
	extras_mode = 1;
	memset(&scene, 0, sizeof(scene));
	bg_view_reset();
	rule_end();
	leaving_count = hidden_now_count = 0;
	clear_bgloop();
	audio_stop_music(0.0f);
	audio_stop_sfx();
	nvl_page_clear(&nvl_page);
	begin_game();
}

void return_to_title(void)
{
	resume_checkpoint(1);
	char name[sizeof(game_name)];
	snprintf(name, sizeof(name), "%s", game_name);
	stop_video();
	start_game(name);
}
