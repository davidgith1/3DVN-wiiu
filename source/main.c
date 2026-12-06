/* 3DVN: the shared state, start-up and the main loop, each frame's top and bottom screens and
   the panels' input. The other parts are in the files app.h lists. */

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP   /* the library's scene thumbnails as older versions wrote them */
#define STBI_NO_STDIO
#include "stb_image.h"

#include "app.h"

#ifndef VN_SDL   /* 3DS: no boot.log (the SDL platform layer's) */
#define vn_debug(...) ((void)0)
#endif

/* The default 32 KB stack is too small for the script VM state. */
u32 __stacksize__ = 256 * 1024;

/* The top screen is 400x240 (3DS). On a Wii U TV it can be 427 wide (16:9): the interface
   uses the extra width, the scene (backgrounds, sprites) stays 400 wide in the middle. */
float top_w = 400.0f;
#ifdef __PSP__
#define MAX_TEXTURES 12   /* 24 MB of memory: a scene shows about five images */
#else
#define MAX_TEXTURES 32
#endif
#define MAX_GALLERY_ITEMS 512
#define GALLERY_PAGE_SIZE 6
#define FF_SPEED 8.0f
#define FF_STEP 0.07f
#define AUTO_DELAY_VOICED 0.5f    /* seconds after a voice clip ends */
#define AUTO_DELAY_BASE 1.0f      /* unvoiced lines: base reading time ... */
#define AUTO_DELAY_PER_CHAR 0.04f /* ... plus this per character */
#define AUTO_DELAY_MAX 6.0f
#define GLOSSARY_VISIBLE_LINES 10
#define Z_BG_LOOP1 0.11f
#define Z_BG_LOOP2 0.12f
#define EXTRAS_FILE "extras.3vs"
#define TEXT_CHARS_PER_SEC 45.0f

typedef struct {
	char key[GS_STR_LEN];
	Picture *picture;
	unsigned last_used;
} CacheEntry;

/* Transient screen effects; not saved. */
static float shake_left, shake_total, shake_amp, flash_left, flash_total, flash_shade;
float fx_x, fx_y;
float cam_pan_x, cam_pan_y, cam_zoom = 1.0f;
static float cam_from[3], cam_to[3] = {0.0f, 0.0f, 1.0f}, cam_t = 1.0f, cam_dur;
static float hop_t[16]; /* seconds left, indexed by sprite slot */
float cur_hop;
typedef enum {
	PLAY_NONE, PLAY_TEXT, PLAY_MENU, PLAY_TIMER, PLAY_END, PLAY_VIDEO, PLAY_WAITBG, PLAY_GALLERY
} Wait;

/* The layout 3DVN's own screens are drawn for (ui_layout):
   UI_TWO_SCREENS  two screens, the lower one 240 tall: 3DS, Wii U, the PC's two windows, and
                   a phone upright while it reads in ADV or NVL
   UI_PHONE_TALL   a tall lower screen: a phone upright showing a list, a menu or the Reader page
   UI_ONE_PICTURE  one picture: a TV, the PC's window, PSP, a phone held sideways */
typedef enum { UI_TWO_SCREENS, UI_PHONE_TALL, UI_ONE_PICTURE } UiLayout;
static UiLayout ui_layout(void);
/* Android: a TV remote has only the D-pad, A and Back, and START never quits there, so the
   D-pad also stops on every list's bottom button (VN_DPAD_EXTRA_BUTTON, as on the PSP): the
   game list's Exit was out of reach otherwise. Exit asks for a second press, and Back on the
   game list selects Exit. VN_LIST_EXIT_TEST builds the same on PC, to test it. */
#if defined(__ANDROID__) || defined(VN_LIST_EXIT_TEST)
#define VN_ANDROID_LISTS 1
#endif
static int start_requested;    /* acts like START on the next frame */
char game_names[MAX_GAMES][64];
char game_titles[MAX_GAMES][64];   /* "title" from each game's game.3vc, or empty */
/* The library: each game's resume save (when it was left, its last line) and a thumbnail of
   its scene then (SAVES_DIR/<game>_resume.jpg, written with the resume save: source/thumb.c). */
long long game_played_at[MAX_GAMES];   /* 0: never played (no resume save) */
char game_last_line[MAX_GAMES][72];
signed char game_thumb_state[MAX_GAMES];   /* 0 not looked for, 1 loaded, -1 none */
Picture *game_thumb[MAX_GAMES];
/* Its cover art, if there is one: games/<game>.cover.jpg (or .png) next to the game, e.g. from
   tools/fetch_covers.py. */
signed char game_cover_state[MAX_GAMES];
Picture *game_cover[MAX_GAMES];
/* KiriKiri games (PC): a folder with a KiriKiri game, played in the KiriKiri engine (a
   separate program, see kirikiri.h). 3DVN shows its menu for it: play, endings, guide.
   games/<name>.kirikiri.txt (optional) has lines "title ...", "args ..." (engine options,
   e.g. -realfontscale=1.17) and "guide <name>" (games/<name>.txt is the guide); for saves
   (KiriKiri save sync, below): "converted <name>", "savename <prefix>", "saves <folder>". */
unsigned char game_is_kirikiri[MAX_GAMES];
int kirikiri_game;      /* the chosen game is a KiriKiri game */
static int kirikiri_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
static char *kirikiri_system_save;   /* its system save (the "sf" flags) as text, or NULL */
/* NScripter / ONScripter games (PC, Android): a folder with an NScripter script (nscript.dat, 0.txt,
   ...), played in the ONScripter engine (a separate program, see onscripter.h), with 3DVN's
   menu as for KiriKiri games. games/<name>.onscripter.txt (optional): "title ...", "args ..."
   (engine options), "guide <name>", "converted <name>" (its 3DVN conversion: the guide and
   endings list are taken from it when the game has none of its own), "saves <folder>" (where
   Import saves copies from; default the game folder, where NScripter keeps them), "font smooth"
   (the engine's smooth font instead of the game's default.ttf; or "font <file>", "font game"). */
unsigned char game_is_onscripter[MAX_GAMES];
int onscripter_game;      /* the chosen game is an ONScripter game */
static int onscripter_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
static int onscripter_globals[ONSCRIPTER_GLOBALS];   /* gloval.sav, for the endings */
/* The folder each listed game is in: GAMES_DIR, or one of the extra folders in VN_GAMES_DIRS
   ("dir1;dir2": Android's USB drives and SD cards). Saves and settings stay under ROOT_DIR. */
char game_bases[MAX_GAMES][200];
char games_dir[200] = GAMES_DIR;   /* the folder of the game being played */
int game_count;
char game_dir[160];
char game_name[64];
GsProgram *program;
static char current_script[GS_STR_LEN]; /* script switched to by `script`; empty while main.3vs runs */
static GsState state;
static GsEvent event;
/* The last line of dialogue, kept on screen during a wait that directly follows it
   (sound may play in between): the original games keep their text window up. */
static GsEvent held_say;
static int say_held;
Scene scene;
static GsBgLoop bgloop;
static NvlPage nvl_page;
/* speaker of the current paragraph of an accumulating game (for its ADV display) */
static char paragraph_speaker[GS_NAME_LEN];
static u32 paragraph_color;
static Picture *loop_pictures[3];
Mode mode = MODE_SELECT;
static Wait waiting = PLAY_NONE;
char message[GS_TEXT_LEN];
char notice[96];

#ifdef AUTOTEST
/* Emulator test build only: log warnings, errors, chapter loads and text fitting. */
#include <stdarg.h>
void test_log(const char *format, ...)
{
	static FILE *file;
	if (file == NULL) {
#ifdef VN_SDL
		file = fopen(ROOT_DIR "/3dvn-test.log", "a");
#else
		file = fopen("sdmc:/3dvn-test.log", "a");
#endif
		if (file == NULL) return;
	}
	va_list args;
	va_start(args, format);
	vfprintf(file, format, args);
	va_end(args);
	fputc('\n', file);
	fflush(file);
}
#endif
static float timer_left;
static float chars_shown;
static u32 advance_started;
static int advance_visible;
static int advance_available;
static int menu_cursor;
int select_cursor;
int title_items[9], title_count, title_cursor;
static int extras_available, extras_mode;
Panel panel;
int panel_cursor;
static int last_slot;
int backlog_view;
static unsigned script_hash;
Backlog backlog;
WrapLayout log_layout[BACKLOG_MAX];
/* The voice clip that played with each backlog line (kept outside saves: after loading,
   earlier lines have none). */
char log_voice[BACKLOG_MAX][GS_STR_LEN];
char pending_voice[GS_STR_LEN];   /* last voice started since the previous line */
SlotInfo slots[SAVE_SLOTS];
C2D_TextBuf measure_buf;
GameConfig config;
DisplayOptions display_options;

/* Text-on-bottom-screen layout: the option applies to ADV text only (NVL stays on top). */
int off_tv;   /* Wii U: everything on the GamePad (see OFF_TV) */

/* A phone upright: the part of the top screen shown when the picture is narrower than it (0, 0:
   all of it); the text box and the choices keep inside it. */
static float top_clip0, top_clip1;

/* The Reader display style (phones held upright): the scene across the top, the text below
   as a page that fills up like NVL, a strip of buttons at the bottom. */
int reader_possible(void)
{
#if defined(__ANDROID__)
	return 1;
#elif defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	return vn_phone_portrait();   /* a PC trying the layout (VN_PORTRAIT) */
#else
	return 0;
#endif
}

static int reader_active(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	return display_options.reader && vn_phone_portrait();
#else
	return 0;
#endif
}

/* Lines gather on a page (NVL, Reader) instead of one at a time. */
static int text_accumulates(void)
{
	return display_options.nvl || reader_active();
}

static int bottom_text_active(void)
{
	if (reader_active()) return 1;
#if defined(VN_SDL) && !defined(__WIIU__)
	if (vn_single_screen()) return 0;   /* no lower screen to put it on */
#endif
	return display_options.bottom_text && !display_options.nvl && !off_tv;
}

/* "Top, choices below": text stays on the top screen; the bottom screen holds the
   control strip and the choices as touch buttons. */
static int choices_below_active(void)
{
#ifdef VN_NO_TOUCH
	return 0;   /* nothing to tap: choices stay with the scene */
#endif
	return !bottom_text_active() && display_options.touch_choices && !off_tv;
}

/* Button hints. The 3DS names (A, B, X, Y) everywhere but the PSP, which shows its own
   symbols (the confirm / back buttons follow the system's setting) and has no touch screen,
   so touch wording goes. Only UI hints go through this, never story text. */
#ifdef __PSP__
const char *psp_hint(const char *text)
{
	static const char *const reworded[][2] = {
		{"Tap a choice, or D-pad + A", "D-pad choose   A confirm"},
		{"Tap a choice", "D-pad choose   A confirm"},
		{"Tap the top screen: next line", "A next line"},
		{"Tap here or press A: next line", "A next line"},
		{"Text hidden - tap or press A", "Text hidden - press A"},
		{"Text hidden - tap to show it", "Text hidden - press A"},
		{"Tap or press A to close", "A close"},
		{"Swipe to scroll   Tap a line: voice   B close", "Up/Down scroll   B close"},
		{"Swipe or D-pad to scroll   B back", "Up/Down scroll   B back"},
		{"%d-%d of %d   D-pad / swipe to scroll", "%d-%d of %d   Up/Down to scroll"},
		{"D-pad + A or touch   Y delete   B back", "D-pad + A   Y delete   B back"},
		{"Options  (tap to change)", "Options"},
		{"START exit app", "HOME exit app"},
		{"Guide open on the touch screen", "Guide"},
	};
	for (size_t i = 0; i < sizeof(reworded) / sizeof(reworded[0]); ++i) {
		if (!strcmp(text, reworded[i][0])) {
			text = reworded[i][1];
			break;
		}
	}
	static char out[8][200];
	static int next;
	char *result = out[next];
	next = (next + 1) % 8;
	const char *names[4] = {vn_psp_confirm_button(), vn_psp_back_button(), "\xE2\x96\xB3", "\xE2\x96\xA1"};
	size_t used = 0;
	for (const char *c = text; *c && used + 4 < sizeof(out[0]); ++c) {
		const char *letter = strchr("ABXY", *c);
		int word_start = c == text || c[-1] == ' ' || c[-1] == '(' || c[-1] == '/';
		int word_end = c[1] == '\0' || c[1] == ' ' || c[1] == ')' || c[1] == ':' || c[1] == ',';
		if (*c != '\0' && letter != NULL && word_start && word_end) {
			const char *name = names[letter - "ABXY"];
			size_t n = strlen(name);
			if (used + n + 1 >= sizeof(out[0])) break;
			memcpy(result + used, name, n);
			used += n;
		} else {
			result[used++] = *c;
		}
	}
	result[used] = '\0';
	return result;
}
#endif

/* Either touch layout: strip buttons, tappable choices, tap to advance. */
static int touch_layout_active(void)
{
	return bottom_text_active() || choices_below_active();
}

/* Text speed and auto-mode pacing from Options. */
static float text_chars_per_sec(void)
{
	static const float speeds[] = {25.0f, 45.0f, 90.0f, 100000.0f};
	int index = display_options.text_speed;
	return speeds[index >= 0 && index <= 3 ? index : 1];
}

static float auto_delay_factor(void)
{
	static const float factors[] = {0.5f, 1.0f, 1.7f};
	int index = display_options.auto_speed;
	return factors[index >= 0 && index <= 2 ? index : 1];
}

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
static int read_map_count, read_dirty;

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

static int line_read(const char *script, int pc)
{
	ReadMap *map = read_map(script, 0);
	return map != NULL && pc >= 0 && pc / 8 < map->bytes && (map->bits[pc / 8] >> (pc % 8) & 1);
}

static void mark_read(const char *script, int pc)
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
static void globals_sync(void)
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
static double playtime;
static float playtime_unsaved;
static u32 last_activity;
#define IDLE_LIMIT_MS 90000u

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

static void endings_parse(const char *text)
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

static void endings_load(void)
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
static void record_story_end(void)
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

static int nvl_break_pending;   /* see nvl_next_fits */
static int nvl_next_fits(const char *prefix, const char *text);
/* The lower screen's height: 240, or taller in the Reader layout on a phone. */
float lower_h(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	return (float)vn_bottom_height();
#else
	return 240.0f;
#endif
}

static UiLayout ui_layout(void)
{
	if (lower_h() > 240.0f) return UI_PHONE_TALL;
#if defined(VN_SDL) && !defined(__WIIU__)
	if (vn_single_screen()) return UI_ONE_PICTURE;
#endif
	return UI_TWO_SCREENS;
}
int ui_two_screens(void) { return ui_layout() == UI_TWO_SCREENS; }
int ui_tall(void) { return ui_layout() == UI_PHONE_TALL; }
int ui_one_picture(void) { return ui_layout() == UI_ONE_PICTURE; }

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
static int custom_textbox_available, custom_nvl_available;
static Glossary glossary;
static int gloss_indices[CFG_MAX_TERMS], gloss_visible_count;
static unsigned short gloss_starts[CFG_TEXT_LEN], gloss_ends[CFG_TEXT_LEN];
static int gloss_line_count, gloss_scroll, gloss_detail;
static int gloss_layout_for = -1;
int menu_items[LABEL_COUNT];
int menu_count;
int menu_cursor_item;
Panel panel_return;
static int ui_hidden;
static int fast_forward;
static float ff_wait;
/* Auto mode: advance by itself once the line is shown and its voice has finished. */
int auto_mode;
float auto_wait;
static int line_voiced;
static int text_pc;      /* script position of the line on screen (read tracking) */
static int ff_blocked;   /* R held, but the line is unread and Fast-forward is "Read only" */
static char gallery_items[MAX_GALLERY_ITEMS][GS_STR_LEN];
static int gallery_count, gallery_cursor, gallery_detail;

static CacheEntry cache[MAX_TEXTURES];
static unsigned cache_clock;
C2D_Font font;         /* in use: the game's font if it has one */
static C2D_Font system_font;
static C2D_Font game_font;

typedef struct {
	FILE *file;
	VidHeader header;
	unsigned *offsets;
	unsigned char *buffer;
	Picture *picture;
	float elapsed;
	unsigned shown;
	int skippable, has_audio;
} Video;
static Video video;
C2D_TextBuf text_buf;

u32 now_ms(void) { return (u32)osGetTime(); }
static void fail_with(const char *text);
static int switch_script(const char *name);
static void stop_video(void);

/* ---------- images ---------- */

static unsigned next_pow2(unsigned value)
{
	unsigned result = 8;
	while (result < value) {
		result <<= 1;
	}
	return result;
}

static unsigned morton(unsigned x, unsigned y)
{
	return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2)
		| ((x & 4) << 2) | ((y & 4) << 3);
}

unsigned char *read_file(const char *path, size_t *size)
{
	int handled;
	unsigned char *whole = vn_read_whole(path, size, &handled);
	if (handled) return whole;
	FILE *file = vn_fopen(path, "rb");
	if (file == NULL) {
		return NULL;
	}
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	unsigned char *data = length > 0 ? malloc((size_t)length + 1) : NULL;
	if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
		free(data);
		data = NULL;
	}
	fclose(file);
	if (data != NULL) {
		data[length] = '\0';
		*size = (size_t)length;
	}
	return data;
}

/* Allocates an empty texture of the given size; fill_picture uploads pixels into it. */
static Picture *create_picture(int width, int height)
{
	unsigned tex_w = next_pow2((unsigned)width);
	unsigned tex_h = next_pow2((unsigned)height);
	Picture *picture = calloc(1, sizeof(Picture));
	if (picture == NULL || !C3D_TexInit(&picture->tex, (u16)tex_w, (u16)tex_h, GPU_RGBA8)) {
		free(picture);
		return NULL;
	}
	memset(picture->tex.data, 0, (size_t)tex_w * tex_h * 4);
	C3D_TexSetFilter(&picture->tex, GPU_LINEAR, GPU_LINEAR);
	picture->width = width;
	picture->height = height;
	picture->sub.width = (u16)width;
	picture->sub.height = (u16)height;
	picture->sub.left = 0.0f;
	picture->sub.right = (float)width / tex_w;
	picture->sub.top = 1.0f;
	picture->sub.bottom = 1.0f - (float)height / tex_h;
	picture->image.tex = &picture->tex;
	picture->image.subtex = &picture->sub;
	return picture;
}

/* RGBA pixels of exactly picture->width x picture->height, swizzled into the GPU's tiled layout. */
static void fill_picture(Picture *picture, const unsigned char *pixels)
{
#ifdef VN_SDL
	/* SDL builds keep textures linear; the platform layer uploads them. */
	C3D_TexUploadRGBA(&picture->tex, pixels, picture->width, picture->height);
	return;
#endif
	static unsigned char lut[8][8];
	static int lut_ready;
	if (!lut_ready) {
		for (unsigned y = 0; y < 8; ++y) {
			for (unsigned x = 0; x < 8; ++x) {
				lut[y][x] = (unsigned char)morton(x, y);
			}
		}
		lut_ready = 1;
	}
	unsigned tex_w = picture->tex.width, tex_h = picture->tex.height;
	u32 *out = picture->tex.data;
	for (int y = 0; y < picture->height; ++y) {
		unsigned row = (unsigned)y;
		const unsigned char *src = &pixels[(size_t)y * picture->width * 4];
		u32 *tile_row = &out[(row / 8) * (tex_w / 8) * 64];
		const unsigned char *lut_row = lut[row & 7];
		for (int x = 0; x < picture->width; ++x, src += 4) {
			tile_row[((unsigned)x / 8) * 64 + lut_row[(unsigned)x & 7]] =
				((u32)src[0] << 24) | ((u32)src[1] << 16) | ((u32)src[2] << 8) | src[3];
		}
	}
	GSPGPU_FlushDataCache(picture->tex.data, (size_t)tex_w * tex_h * 4);
}

static Picture *load_picture_timed(const char *path);

Picture *load_picture(const char *path)
{
#if defined(VN_SDL) && defined(VN_DEBUG)   /* slow loads in boot.log */
	u32 started = now_ms();
	Picture *picture = load_picture_timed(path);
	u32 took = now_ms() - started;
	if (took > 30) {
		size_t root = strlen(game_dir);
		vn_debug("load %u ms: %s", (unsigned)took, strncmp(path, game_dir, root) ? path : path + root);
	}
	return picture;
#else
	return load_picture_timed(path);
#endif
}

static Picture *load_picture_timed(const char *path)
{
	size_t size;
	unsigned char *file_data = read_file(path, &size);
	if (file_data == NULL) {
		return NULL;
	}
	int width, height, channels;
#ifdef VN_SDL
	/* HD images (PC, Wii U): <game>/hd/<folder>/<file> is drawn in place of <folder>/<file>,
	   at the normal image's size, so layouts are unchanged and only detail improves. */
	size_t root_length = strlen(game_dir);
	if (game_dir[0] != '\0' && !strncmp(path, game_dir, root_length) && path[root_length] == '/'
		&& stbi_info_from_memory(file_data, (int)size, &width, &height, &channels)) {
		char hd_path[600];
		snprintf(hd_path, sizeof(hd_path), "%s/hd%s", game_dir, path + root_length);
		/* the HD file may use the other format (e.g. lossless .png for a small .jpg) */
		char *dot = strrchr(hd_path, '.');
		if (!vn_exists(hd_path) && dot != NULL && strlen(dot) == 4) {
			const char *other = !strcasecmp(dot, ".jpg") ? ".png" : !strcasecmp(dot, ".png") ? ".jpg" : NULL;
			if (other != NULL) memcpy(dot, other, 4);
		}
		size_t hd_size;
		unsigned char *hd_data = vn_exists(hd_path) ? read_file(hd_path, &hd_size) : NULL;
		int hd_w, hd_h, hd_channels;
		unsigned char *hd_pixels = hd_data != NULL
			? stbi_load_from_memory(hd_data, (int)hd_size, &hd_w, &hd_h, &hd_channels, 4) : NULL;
		free(hd_data);
		Picture *picture = hd_pixels != NULL && width <= 1024 && height <= 1024 ? create_picture(width, height) : NULL;
		if (picture != NULL) {
			C3D_TexUploadHD(&picture->tex, hd_pixels, hd_w, hd_h, width, height);
			stbi_image_free(hd_pixels);
			free(file_data);
			return picture;
		}
		stbi_image_free(hd_pixels);
	}
#endif
	unsigned char *pixels = stbi_load_from_memory(file_data, (int)size, &width, &height, &channels, 4);
	free(file_data);
	if (pixels == NULL) {
		return NULL;
	}
	Picture *picture = width <= 1024 && height <= 1024 ? create_picture(width, height) : NULL;
	if (picture != NULL) {
		fill_picture(picture, pixels);
	}
	stbi_image_free(pixels);
	return picture;
}

void free_picture(Picture *picture)
{
	if (picture != NULL) {
		C3D_TexDelete(&picture->tex);
		free(picture);
	}
}

static void clear_cache(void)
{
	for (int index = 0; index < MAX_TEXTURES; ++index) {
		free_picture(cache[index].picture);
		memset(&cache[index], 0, sizeof(cache[index]));
	}
}

static void clear_bgloop(void)
{
	if (bgloop.active) {
		/* A cache miss may have been caused by memory held by the loop. */
		for (int i = 0; i < MAX_TEXTURES; ++i) {
			if (cache[i].key[0] && !cache[i].picture) memset(&cache[i], 0, sizeof(cache[i]));
		}
	}
	for (int i = 0; i < 3; ++i) {
		free_picture(loop_pictures[i]);
		loop_pictures[i] = NULL;
	}
	memset(&bgloop, 0, sizeof(bgloop));
}

/* Loop textures are owned separately, so cache churn never evicts a displayed layer. */
static Picture *load_loop_picture(const char *name)
{
	static const char *extensions[] = {".png", ".jpg", ""};
	for (int i = 0; i < 3; ++i) {
		char path[512];
		snprintf(path, sizeof(path), "%s/bg/%s%s", game_dir, name, extensions[i]);
		Picture *picture = load_picture(path);
		if (picture) return picture;
	}
	return NULL;
}

static int prepare_bgloop(const char *base, const GsBgLoop *next)
{
	const char *names[] = {base, next->overlays[0], next->overlays[1]};
	clear_bgloop();
	clear_cache();
	for (int i = 0; i < 3; ++i) {
		if (names[i][0]) loop_pictures[i] = load_loop_picture(names[i]);
		if (!loop_pictures[i] && !(i == 0 && (!strcmp(names[i], "black") || !strcmp(names[i], "white")))) {
			char error[GS_TEXT_LEN];
			snprintf(error, sizeof(error), "bgloop: cannot load bg/%.255s (missing, invalid or out of memory)", names[i]);
			clear_bgloop();
			fail_with(error);
			return 0;
		}
	}
	bgloop = *next;
	return 1;
}

#ifdef VN_SDL
static unsigned frame_mark;   /* cache_clock when this frame began */

/* vn_texture_memory_hook: when a texture cannot be made, frees the cached images not used in
   this frame. Images on screen ask for themselves every frame while it is drawn, so none of
   this frame's are freed. */
static int free_unused_pictures(void)
{
	int freed = 0;
	for (int i = 0; i < MAX_TEXTURES; ++i) {
		if (cache[i].picture != NULL && cache[i].last_used <= frame_mark) {
			free_picture(cache[i].picture);
			memset(&cache[i], 0, sizeof(cache[i]));
			++freed;
		}
	}
	vn_debug("low on texture memory: freed %d images", freed);
	return freed;
}
#endif

/* Looks for GAME/folder/name.png, .jpg, then the exact file name; NULL if missing. */
Picture *get_picture(const char *folder, const char *name)
{
	char key[GS_STR_LEN];
	snprintf(key, sizeof(key), "%s/%s", folder, name);
	int victim = 0;
	for (int index = 0; index < MAX_TEXTURES; ++index) {
		if (cache[index].key[0] != '\0' && strcmp(cache[index].key, key) == 0) {
			cache[index].last_used = ++cache_clock;
			return cache[index].picture;
		}
		if (cache[index].last_used < cache[victim].last_used) {
			victim = index;
		}
	}

	free_picture(cache[victim].picture);
	memset(&cache[victim], 0, sizeof(cache[victim]));
	static const char *extensions[] = {".png", ".jpg", ""};
	Picture *picture = NULL;
	for (int index = 0; index < 3 && picture == NULL; ++index) {
		char path[320];
		snprintf(path, sizeof(path), "%s/%s/%s%s", game_dir, folder, name, extensions[index]);
		picture = load_picture(path);
	}
	snprintf(cache[victim].key, sizeof(cache[victim].key), "%s", key);
	cache[victim].picture = picture;
	cache[victim].last_used = ++cache_clock;
	return picture;
}

/* ---------- scene ---------- */

static Sprite *find_sprite(const char *name)
{
	for (int index = 0; index < MAX_SPRITES; ++index) {
		if (scene.sprites[index].active && strcmp(scene.sprites[index].name, name) == 0) {
			return &scene.sprites[index];
		}
	}
	return NULL;
}

/* Sprites leaving with the old scene: ones hidden at once in the same script step as a
   background fade go out with the old background, as one picture, instead of vanishing
   before it fades (as G-Senjou's bg / black, which redraw the whole screen). */
static Sprite leaving[MAX_SPRITES];   /* drawn with bg_prev while it fades out */
static int leaving_count;
static Sprite hidden_now[MAX_SPRITES];   /* hidden at once since the step began */
static int hidden_now_count;

static void remember_hidden(const Sprite *sprite)
{
	/* the speaker portrait belongs to the text box, not the scene */
	if (sprite->alpha <= 0.0f || !strcmp(sprite->pos, "face") || hidden_now_count >= MAX_SPRITES) return;
	hidden_now[hidden_now_count++] = *sprite;
}

static void apply_event_to_scene(const GsEvent *e)
{
	if (e->type == GS_EV_BG) {
		leaving_count = 0;
		if (e->seconds > 0.0f && scene.bg[0] != '\0') {
			memcpy(leaving, hidden_now, sizeof(leaving[0]) * (size_t)hidden_now_count);
			leaving_count = hidden_now_count;
		}
		hidden_now_count = 0;
		clear_bgloop();
		snprintf(scene.bg_prev, sizeof(scene.bg_prev), "%s", scene.bg);
		snprintf(scene.bg, sizeof(scene.bg), "%s", e->asset);
		scene.bg_duration = e->seconds;
		scene.bg_elapsed = 0.0f;
		if (e->seconds <= 0.0f) {
			scene.bg_prev[0] = '\0';
		}
		Picture *picture = get_picture("bg", e->asset);
		if (picture == NULL && strcmp(e->asset, "black") != 0 && strcmp(e->asset, "white") != 0) {
			snprintf(notice, sizeof(notice), "missing bg/%s", e->asset);
		}
	} else if (e->type == GS_EV_BGLOOP) {
		GsBgLoop next = {0};
		next.active = 1;
		next.hold = e->seconds;
		next.fade = strtof(e->pos, NULL);
		snprintf(next.overlays[0], GS_STR_LEN, "%s", e->choices[0]);
		snprintf(next.overlays[1], GS_STR_LEN, "%s", e->choices[1]);
		float transition = strtof(e->text, NULL);
		if (!prepare_bgloop(e->asset, &next)) return;
		snprintf(scene.bg_prev, sizeof(scene.bg_prev), "%s", scene.bg);
		snprintf(scene.bg, sizeof(scene.bg), "%s", e->asset);
		scene.bg_elapsed = 0.0f;
		scene.bg_duration = transition;
		if (transition <= 0.0f) scene.bg_prev[0] = '\0';
	} else if (e->type == GS_EV_SHOW) {
		Sprite *sprite = find_sprite(e->name);
		if (sprite == NULL) {
			for (int index = 0; index < MAX_SPRITES && sprite == NULL; ++index) {
				if (!scene.sprites[index].active) {
					sprite = &scene.sprites[index];
				}
			}
		}
		if (sprite == NULL) {
			snprintf(notice, sizeof(notice), "too many sprites shown");
			return;
		}
		int was_active = sprite->active;
		sprite->active = 1;
		snprintf(sprite->name, sizeof(sprite->name), "%s", e->name);
		snprintf(sprite->asset, sizeof(sprite->asset), "%s", e->asset);
		snprintf(sprite->pos, sizeof(sprite->pos), "%s", e->pos);
		sprite->from = was_active ? sprite->alpha : 0.0f;
		sprite->to = 1.0f;
		sprite->duration = e->seconds;
		sprite->elapsed = 0.0f;
		if (e->seconds <= 0.0f) {
			sprite->alpha = 1.0f;
		}
		if (get_picture("sprites", e->asset) == NULL) {
			snprintf(notice, sizeof(notice), "missing sprites/%s", e->asset);
		}
	} else if (e->type == GS_EV_HIDE && strcmp(e->name, "*") == 0) {
		/* hide *: every sprite (VNDS clears them all with a new background) */
		for (int i = 0; i < MAX_SPRITES; ++i) {
			Sprite *sprite = &scene.sprites[i];
			if (!sprite->active) continue;
			sprite->from = sprite->alpha;
			sprite->to = 0.0f;
			sprite->duration = e->seconds;
			sprite->elapsed = 0.0f;
			if (e->seconds <= 0.0f) {
				remember_hidden(sprite);
				sprite->active = 0;
			}
		}
	} else if (e->type == GS_EV_HIDE) {
		Sprite *sprite = find_sprite(e->name);
		if (sprite != NULL) {
			sprite->from = sprite->alpha;
			sprite->to = 0.0f;
			sprite->duration = e->seconds;
			sprite->elapsed = 0.0f;
			if (e->seconds <= 0.0f) {
				remember_hidden(sprite);
				sprite->active = 0;
			}
		}
	}
}

static void update_scene(float dt)
{
	fx_x = fx_y = 0.0f;
	if (cam_t < 1.0f) {
		cam_t += cam_dur > 0.0f ? dt / cam_dur : 1.0f;
		if (cam_t > 1.0f) cam_t = 1.0f;
		float e = cam_t * cam_t * (3.0f - 2.0f * cam_t);
		cam_pan_x = cam_from[0] + (cam_to[0] - cam_from[0]) * e;
		cam_pan_y = cam_from[1] + (cam_to[1] - cam_from[1]) * e;
		cam_zoom = cam_from[2] + (cam_to[2] - cam_from[2]) * e;
	}
	for (int i = 0; i < MAX_SPRITES && i < 16; ++i) {
		if (hop_t[i] > 0.0f) hop_t[i] = hop_t[i] > dt ? hop_t[i] - dt : 0.0f;
	}
	if (shake_left > 0.0f) {
		shake_left -= dt;
		if (shake_left < 0.0f) shake_left = 0.0f;
		float fade = shake_total > 0.0f ? shake_left / shake_total : 0.0f;
		float phase = (shake_total - shake_left) * 55.0f;
		fx_x = shake_amp * fade * sinf(phase);
		fx_y = shake_amp * fade * 0.6f * cosf(phase * 1.3f);
	}
	if (flash_left > 0.0f) {
		flash_left -= dt;
		if (flash_left < 0.0f) flash_left = 0.0f;
	}
	float loop_dt = dt;
	if (scene.bg_prev[0] != '\0') {
		loop_dt = gs_bg_fade_advance(&scene.bg_elapsed, scene.bg_duration, dt);
		if (scene.bg_elapsed >= scene.bg_duration) {
			scene.bg_prev[0] = '\0';
			leaving_count = 0;
		}
	}
	gs_bgloop_update(&bgloop, loop_dt);
	for (int index = 0; index < MAX_SPRITES; ++index) {
		Sprite *sprite = &scene.sprites[index];
		if (!sprite->active || sprite->alpha == sprite->to) {
			continue;
		}
		sprite->elapsed += dt;
		float t = sprite->duration > 0.0f ? sprite->elapsed / sprite->duration : 1.0f;
		if (t >= 1.0f) {
			sprite->alpha = sprite->to;
			if (sprite->to == 0.0f) {
				sprite->active = 0;
			}
		} else {
			sprite->alpha = sprite->from + (sprite->to - sprite->from) * t;
		}
	}
}

/* ---------- games, saving ---------- */

void play_audio_event(const GsEvent *e, int is_music)
{
	char err[64];
	if (is_music && e->asset[0] == '\0') {
		scene.music[0] = '\0';
		audio_stop_music(e->seconds);
		return;
	}
	if (!is_music && e->asset[0] == '\0') {
		audio_stop_sfx();
		return;
	}
	if (!is_music && !strncmp(e->asset, "v/", 2)) {
		snprintf(pending_voice, sizeof(pending_voice), "%s", e->asset);   /* for the backlog */
	}
	if (!is_music && fast_forward && !strncmp(e->asset, "v/", 2)) {
		/* Voices are cut by the next line anyway while fast-forwarding; loading each
		   one made fast-forward stutter on Wii U. Other sounds (ambience) still play. */
		return;
	}
#ifdef VN_FLAC
	static const char *extensions[] = {".flac", ".ogg", ".wav", ""};   /* the best one there */
#else
	static const char *extensions[] = {".ogg", ".wav", ""};
#endif
	const int extension_count = (int)(sizeof(extensions) / sizeof(extensions[0]));
	char path[400];
	for (int index = 0; index < extension_count; ++index) {
		snprintf(path, sizeof(path), "%s/audio/%s%s", game_dir, e->asset, extensions[index]);
		if (vn_exists(path)) {
			break;
		}
	}
#ifdef VN_SDL
	u32 started = now_ms();
#endif
	int ok;
	if (is_music || !strcmp(e->pos, "loop")) {
		/* optional loop points (music, and sounds played with "loop"): audio/NAME.loop holds
		   "start end" in seconds (end 0 = end of file); without it the whole file repeats */
		double loop_start = 0.0, loop_end = 0.0;
		char loop_path[420];
		size_t loop_size;
		snprintf(loop_path, sizeof(loop_path), "%s/audio/%s.loop", game_dir, e->asset);
		char *loop_text = vn_exists(loop_path) ? (char *)read_file(loop_path, &loop_size) : NULL;
		if (loop_text != NULL) {
			if (sscanf(loop_text, "%lf %lf", &loop_start, &loop_end) < 1) loop_start = loop_end = 0.0;
			free(loop_text);
		}
		ok = is_music ? audio_play_music_loop(path, e->seconds, loop_start, loop_end, err, sizeof(err))
			: audio_play_sfx_loop(path, 1, (float)loop_start, (float)loop_end, err, sizeof(err));
	} else {
		ok = audio_play_sfx(path, err, sizeof(err));
	}
#ifdef VN_SDL
	u32 took = now_ms() - started;
	if (took > 30) vn_debug("audio %u ms: %s", (unsigned)took, e->asset);
#endif
	if (ok) {
		if (is_music) {
			snprintf(scene.music, sizeof(scene.music), "%s", e->asset);
		}
	} else {
		snprintf(notice, sizeof(notice), "audio %.40s: %.40s", e->asset, err);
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
static float game_art_density = 1.0f;

static float picture_density(const Picture *picture)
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
static void apply_italics(char *text)
{
	if (strstr(text, "[i]") == NULL && strstr(text, "[/i]") == NULL) return;
	char *out = text;
	for (const char *in = text; *in; ) {
		if (!strncmp(in, "[i]", 3)) {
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

static void show_event(void)
{
	switch (event.type) {
	case GS_EV_SAY:
		waiting = PLAY_TEXT;
		chars_shown = 0.0f;
		last_activity = now_ms();   /* a new line (also in auto mode) counts as playing */
		advance_visible = 0;
		auto_wait = 0.0f;
		line_voiced = audio_sfx_playing();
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
	scene = data->scene;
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
static int resume_due;   /* a chapter began: write at the next steady moment */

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
static void apt_hook(APT_HookType hook, void *param)
{
	(void)param;
	if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP) resume_checkpoint(0);
}
#endif
#ifdef VN_SDL
static void background_hook(void)
{
	resume_checkpoint(0);
}
#endif

static void resume_forget(void)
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

static void fail_with(const char *text)
{
	snprintf(message, sizeof(message), "%s", text);
	mode = MODE_ERROR;
}

static void set_game_font(const char *name)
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
static int switch_script(const char *name)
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

/* ---------- KiriKiri games ---------- */

/* Where a game played in its own engine keeps its saves: <saves>/<engine>/<name>/ (KiriKiri,
   ONScripter: one place per game, synced; see "Engine saves" below). The game's own folder
   is only read (Import saves, and the import on the first Play). Absolute, ending with '/'. */
void engine_save_dir(const char *engine, char *out, size_t size)
{
	char path[400];
	mkdir(ROOT_DIR, 0777);
	mkdir(SAVES_DIR, 0777);
	snprintf(path, sizeof(path), SAVES_DIR "/%s", engine);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), SAVES_DIR "/%s/%s", engine, game_name);
	mkdir(path, 0777);
	char here[300] = "";
	if (path[0] != '/' && getcwd(here, sizeof(here)) != NULL) {
		snprintf(out, size, "%s/%s/", here, path[0] == '.' && path[1] == '/' ? path + 2 : path);
	} else {
		snprintf(out, size, "%s/", path);
	}
}

/* The KiriKiri game's: <saves>/kirikiri/<name>/ (a Windows install's own savedata/ folder is
   not used in place: Import saves copies from it). */
void kirikiri_datapath(char *out, size_t size)
{
	engine_save_dir("kirikiri", out, size);
}

/* Reads the game's system save (<dataName>su.ksd: KAG's sflags) for the endings checklist.
   Its file name prefix is the game's own: the newest *su.ksd in the save folder. */
void kirikiri_load_system_save(void)
{
	free(kirikiri_system_save);
	kirikiri_system_save = NULL;
	char folder[400], best[700] = "";
	kirikiri_datapath(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	if (dir == NULL) return;
	struct dirent *entry;
	time_t newest = 0;
	while ((entry = readdir(dir)) != NULL) {
		size_t length = strlen(entry->d_name);
		if (length < 6 || strcasecmp(entry->d_name + length - 6, "su.ksd") != 0) continue;
		char path[700];
		struct stat info;
		snprintf(path, sizeof(path), "%s%s", folder, entry->d_name);
		if (stat(path, &info) == 0 && (best[0] == '\0' || info.st_mtime > newest)) {
			newest = info.st_mtime;
			snprintf(best, sizeof(best), "%s", path);
		}
	}
	closedir(dir);
	if (best[0] != '\0') kirikiri_system_save = kirikiri_read_save(best);
}

/* The KiriKiri game's menu in 3DVN (the title screen's place): play, endings, guide. */
static void start_kirikiri_menu(void)
{
	config_defaults(&config);
	set_game_font("");
	char title[48];
	if (kirikiri_setting(games_dir, game_name, "title", title, sizeof(title))) {
		snprintf(config.title, sizeof(config.title), "%s", title);
	}
	extras_available = 0;
	endings_load();
	kirikiri_load_system_save();
	guide_find();
	char guide[64];
	if (guide_file[0] == '\0' && kirikiri_setting(games_dir, game_name, "guide", guide, sizeof(guide))) {
		snprintf(guide_file, sizeof(guide_file), "%s/%s.txt", games_dir, guide);
		FILE *file = vn_open_file(guide_file, "rb");
		if (file != NULL) fclose(file);
		else guide_file[0] = '\0';
	}
	panel = panel_return = PANEL_NONE;
	ui_hidden = 0;
	waiting = PLAY_NONE;
	build_title_items();
	mode = MODE_TITLE;
}

/* Play (play_engine): the KiriKiri engine on the game, in its own window; 3DVN waits,
   hidden. */
void launch_kirikiri(void)
{
#ifdef VN_KIRIKIRI
	char target[400], datapath[400], args[256] = "", error[160];
	if (!kirikiri_game_target(game_dir, target, sizeof(target))) {
		snprintf(notice, sizeof(notice), "No KiriKiri game in %.60s", game_dir);
		return;
	}
	kirikiri_datapath(datapath, sizeof(datapath));
	kirikiri_setting(games_dir, game_name, "args", args, sizeof(args));
	if (!kirikiri_launch(target, datapath, args, error, sizeof(error))) {
		snprintf(notice, sizeof(notice), "%.90s", error);
		return;
	}
	audio_stop_music(0.0f);
	audio_stop_sfx();
	kirikiri_playing = 1;
#ifndef __ANDROID__   /* Android: the game's activity covers 3DVN's */
	vn_hide_windows(1);
#endif
#else
	snprintf(notice, sizeof(notice), "KiriKiri games play on PC and Android");
#endif
}

/* Each frame while the engine runs: 1 (nothing else to do). Once it exits: back to the menu. */
static int kirikiri_wait(void)
{
	if (!kirikiri_playing) return 0;
	int status = 0;
	if (kirikiri_running(&status)) {
		svcSleepThread(100 * 1000000LL);
		return 1;
	}
	kirikiri_playing = 0;
#if defined(VN_KIRIKIRI) && !defined(__ANDROID__)
	vn_hide_windows(0);
#endif
	kirikiri_load_system_save();   /* endings seen meanwhile */
	kirikiri_start_request_done();
	if (status != 0) snprintf(notice, sizeof(notice), "The KiriKiri engine stopped (%d)", status);
	esync_exited();   /* the saves made meanwhile */
	return 0;
}

/* ---------- ONScripter games ---------- */

/* The ONScripter game's saves: <saves>/onscripter/<name> (engine_save_dir), without the
   final '/'. */
void onscripter_savedir(char *out, size_t size)
{
	engine_save_dir("onscripter", out, size);
	size_t length = strlen(out);
	if (length > 1 && out[length - 1] == '/') out[length - 1] = '\0';
}

/* gloval.sav (NScripter's global variables, 200 and up) for the endings checklist. */
void onscripter_load_globals(void)
{
	char folder[400], path[460];
	onscripter_savedir(folder, sizeof(folder));
	snprintf(path, sizeof(path), "%s/gloval.sav", folder);
	if (onscripter_read_globals(path, ONSCRIPTER_GLOBAL_BORDER, onscripter_globals, ONSCRIPTER_GLOBALS) < 0) {
		memset(onscripter_globals, 0, sizeof(onscripter_globals));
	}
}

/* The endings list: games/<name>.endings.txt, else the 3DVN conversion's ("converted <name>":
   games/<converted>.endings.txt, its folder's or its pack's endings.txt). Its names are the
   conversion's globals (g_v216), the same variables in gloval.sav. */
static void onscripter_endings_load(void)
{
	endings_load();
	char converted[64];
	if (ending_count > 0 || !onscripter_setting(games_dir, game_name, "converted", converted, sizeof(converted))) return;
	static char text[16384];
	char path[400];
	int length = -1;
	snprintf(path, sizeof(path), "%s/%s.endings.txt", games_dir, converted);
	FILE *file = vn_open_file(path, "rb");
	if (file == NULL) {
		snprintf(path, sizeof(path), "%s/%s/endings.txt", games_dir, converted);
		file = vn_open_file(path, "rb");
	}
	if (file != NULL) {
		length = (int)fread(text, 1, sizeof(text) - 1, file);
		fclose(file);
	} else {
		snprintf(path, sizeof(path), "%s/%s" PACK_SUFFIX, games_dir, converted);
		length = pack_peek_member(path, "endings.txt", text, sizeof(text));
	}
	if (length <= 0) return;
	text[length < (int)sizeof(text) ? length : (int)sizeof(text) - 1] = '\0';
	endings_parse(text);
}

/* Import saves: the files an NScripter game keeps (saveN.dat, gloval.sav, envdata,
   kidoku.dat, NScrflog.dat) in the game folder (Windows NScripter, ONScripter run there)
   or the folder named by "saves" in <name>.onscripter.txt, that are not here or older here.
   The source is only read; a replaced file is kept as NAME.bak; dates are kept (the
   engine's save list shows them, and the sync compares them). Returns how many there are
   (copy = 1: copies them; *slots: how many of them are saveN.dat). */
static int onscripter_import_from(char *from, size_t from_size)
{
	if (!onscripter_setting(games_dir, game_name, "saves", from, from_size)) {
		snprintf(from, from_size, "%s", game_dir);
		return 0;
	}
	return 1;
}

int onscripter_import(int copy, char *message, size_t message_size, int *slots)
{
	char from[400], to[400];
	onscripter_import_from(from, sizeof(from));
	onscripter_savedir(to, sizeof(to));
	if (slots != NULL) *slots = 0;
	DIR *dir = opendir(from);
	if (dir == NULL) return 0;
	int count = 0, failed = 0;
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL) {
		if (!nscripter_is_save_file(entry->d_name)) continue;
		char source[700], target[700];
		struct stat theirs, ours;
		snprintf(source, sizeof(source), "%s/%s", from, entry->d_name);
		snprintf(target, sizeof(target), "%s/%s", to, entry->d_name);
		if (stat(source, &theirs) != 0 || !S_ISREG(theirs.st_mode)) continue;
		if (stat(target, &ours) == 0 && ours.st_mtime >= theirs.st_mtime) continue;
		++count;
		if (!copy) continue;
		size_t size = 0;
		unsigned char *data = kirikiri_read_file(source, &size);
		if (data == NULL || kirikiri_write_file(target, data, size) != 0) {
			++failed;
		} else {
			engine_set_file_time(target, (long long)theirs.st_mtime);
			if (slots != NULL && nscripter_slot_number(entry->d_name) >= 0) ++*slots;
		}
		free(data);
	}
	closedir(dir);
	if (copy && message != NULL) {
		if (failed > 0) snprintf(message, message_size, "Import saves: %d of %d files failed", failed, count);
		else snprintf(message, message_size, "Imported %d save files from %.60s", count, from);
	}
	return count;
}

/* Play with an empty save folder (never played here, or the saves only in the game's
   folder): its saves imported first, as Import saves does. How many saves (slots). */
int onscripter_auto_import(char *message, size_t size)
{
	char folder[400], from[400];
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	int any = 0;
	while (dir != NULL && !any && (entry = readdir(dir)) != NULL) any = nscripter_is_save_file(entry->d_name);
	if (dir != NULL) closedir(dir);
	if (any) return 0;
	int named = onscripter_import_from(from, sizeof(from)), slots = 0;
	char why[160];
	int files = onscripter_import(1, why, sizeof(why), &slots);
	if (files <= 0) return 0;
	if (strstr(why, "failed")) snprintf(message, size, "%s", why);
	else if (slots > 0) snprintf(message, size, "Imported %d save%s from %.80s", slots, slots == 1 ? "" : "s", named ? from : "the game folder");
	else snprintf(message, size, "Imported the game's progress from %.80s", named ? from : "the game folder");
	vn_log("onscripter: %s (%d files)", message, files);
	return files;
}

/* The ONScripter game's menu in 3DVN (the title screen's place): play, endings, guide. */
static void start_onscripter_menu(void)
{
	config_defaults(&config);
	set_game_font("");
	char title[48], converted[64] = "";
	if (onscripter_setting(games_dir, game_name, "title", title, sizeof(title))) {
		snprintf(config.title, sizeof(config.title), "%s", title);
	}
	extras_available = 0;
	onscripter_endings_load();
	onscripter_load_globals();
	guide_find();
	char guide[64];
	onscripter_setting(games_dir, game_name, "converted", converted, sizeof(converted));
	if (guide_file[0] == '\0' && (onscripter_setting(games_dir, game_name, "guide", guide, sizeof(guide))
		|| (converted[0] != '\0' && snprintf(guide, sizeof(guide), "%s", converted) > 0))) {
		snprintf(guide_file, sizeof(guide_file), "%s/%s.txt", games_dir, guide);
		FILE *file = vn_open_file(guide_file, "rb");
		if (file != NULL) fclose(file);
		else guide_file[0] = '\0';
	}
	panel = panel_return = PANEL_NONE;
	ui_hidden = 0;
	waiting = PLAY_NONE;
	build_title_items();
	mode = MODE_TITLE;
}

/* Play (play_engine): the ONScripter engine on the game, in its own window; 3DVN waits,
   hidden. The endings seen in the 3DVN conversion are put into gloval.sav first. */
void launch_onscripter(void)
{
#ifdef VN_ONSCRIPTER
	char savedir[400], args[256] = "", font[400] = "", error[160];
	int failed = 0;
	onscripter_share_progress(NULL, &failed);
	if (!onscripter_game_target(game_dir)) {
		snprintf(notice, sizeof(notice), "No NScripter game in %.60s", game_dir);
		return;
	}
	onscripter_savedir(savedir, sizeof(savedir));
	onscripter_setting(games_dir, game_name, "args", args, sizeof(args));
	char choice[300] = "";
	if (onscripter_setting(games_dir, game_name, "font", choice, sizeof(choice))) {
		if (choice[0] == '/' || strcmp(choice, "smooth") == 0 || strcmp(choice, "game") == 0)
			snprintf(font, sizeof(font), "%s", choice);
		else   /* a font file, relative to the games folder */
			snprintf(font, sizeof(font), "%s/%s", games_dir, choice);
	}
	if (!onscripter_launch(game_dir, savedir, args, font, error, sizeof(error))) {
		fprintf(stderr, "ONScripter: %s\n", error);
		snprintf(notice, sizeof(notice), "%.90s", error);
		return;
	}
	audio_stop_music(0.0f);
	audio_stop_sfx();
	onscripter_playing = 1;
#ifndef __ANDROID__   /* Android: the game's activity covers 3DVN's */
	vn_hide_windows(1);
#endif
#else
	snprintf(notice, sizeof(notice), "ONScripter games play on PC and Android");
#endif
}

/* Each frame while the engine runs: 1 (nothing else to do). Once it exits: back to the menu. */
static int onscripter_wait(void)
{
	if (!onscripter_playing) return 0;
	int status = 0;
	if (onscripter_running(&status)) {
		svcSleepThread(100 * 1000000LL);
		return 1;
	}
	onscripter_playing = 0;
#if defined(VN_ONSCRIPTER) && !defined(__ANDROID__)
	vn_hide_windows(0);
#endif
	int failed = 0;
	onscripter_share_progress(NULL, &failed);   /* endings seen meanwhile: to the conversion too */
	onscripter_load_globals();   /* endings seen meanwhile */
	build_title_items();         /* Import saves may be gone */
	if (status != 0) snprintf(notice, sizeof(notice), "The ONScripter engine stopped (%d)", status);
	esync_exited();   /* the saves made meanwhile */
	return 0;
}

static void start_game(const char *name)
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
	/* Continue: a resume here, or one perhaps on the server (auto sync) */
	if (resume_exists() || sync_configured()) title_items[title_count++] = TITLE_CONTINUE;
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
	leaving_count = hidden_now_count = 0;
	clear_bgloop();
	audio_stop_music(0.0f);
	audio_stop_sfx();
	nvl_page_clear(&nvl_page);
	begin_game();
}

static void return_to_title(void)
{
	resume_checkpoint(1);
	char name[sizeof(game_name)];
	snprintf(name, sizeof(name), "%s", game_name);
	stop_video();
	start_game(name);
}

/* ---------- video ---------- */

static int video_decode(unsigned frame)
{
	unsigned length = video.offsets[frame + 1] - video.offsets[frame];
	if (fseek(video.file, (long)video.offsets[frame], SEEK_SET) != 0
		|| fread(video.buffer, 1, length, video.file) != length) {
		return 0;
	}
	int width, height, channels;
	unsigned char *pixels = stbi_load_from_memory(video.buffer, (int)length, &width, &height, &channels, 4);
	if (pixels == NULL) {
		return 0;
	}
	int ok = (unsigned)width == video.header.width && (unsigned)height == video.header.height;
	if (ok) {
		fill_picture(video.picture, pixels);
	}
	stbi_image_free(pixels);
	return ok;
}

static void stop_video(void)
{
	if (video.file != NULL) {
		fclose(video.file);
	}
	free(video.offsets);
	free(video.buffer);
	free_picture(video.picture);
	if (video.has_audio) {
		audio_stop_music(0.0f);
		if (scene.music[0] != '\0') {
			GsEvent resume = {0};
			snprintf(resume.asset, sizeof(resume.asset), "%s", scene.music);
			play_audio_event(&resume, 1);
		}
	}
	memset(&video, 0, sizeof(video));
	if (waiting == PLAY_VIDEO) {
		waiting = PLAY_NONE;
	}
}

/* Plays video/NAME.3vv (frames) with video/NAME.wav (sound, optional). On any problem it
   shows a notice and the script carries on. */
static void start_video(const GsEvent *e)
{
	char path[400], problem[64] = "";
	unsigned char head[VID_HEADER_SIZE];
	unsigned char *raw = NULL;
	memset(&video, 0, sizeof(video));
	snprintf(path, sizeof(path), "%s/video/%s.3vv", game_dir, e->asset);
	video.skippable = e->seconds == 0.0f;
	video.file = vn_fopen(path, "rb");

	if (video.file == NULL) {
		snprintf(problem, sizeof(problem), "file not found");
	} else if (fread(head, 1, sizeof(head), video.file) != sizeof(head)
		|| !vid_parse_header(head, sizeof(head), &video.header)) {
		snprintf(problem, sizeof(problem), "not a valid .3vv file");
	} else {
		size_t index_bytes = ((size_t)video.header.frames + 1) * 4;
		fseek(video.file, 0, SEEK_END);
		long file_size = ftell(video.file);
		fseek(video.file, VID_HEADER_SIZE, SEEK_SET);
		raw = malloc(index_bytes);
		video.offsets = malloc(index_bytes);
		video.buffer = malloc(VID_MAX_FRAME_BYTES);
		if (raw == NULL || video.offsets == NULL || video.buffer == NULL) {
			snprintf(problem, sizeof(problem), "out of memory");
		} else if (fread(raw, 1, index_bytes, video.file) != index_bytes
			|| file_size < 0
			|| !vid_read_index(raw, index_bytes, &video.header, (size_t)file_size, video.offsets)) {
			snprintf(problem, sizeof(problem), "damaged .3vv file");
		} else {
			video.picture = create_picture((int)video.header.width, (int)video.header.height);
			if (video.picture == NULL || !video_decode(0)) {
				snprintf(problem, sizeof(problem), "cannot decode frames");
			}
		}
	}
	free(raw);
	if (problem[0] != '\0') {
		stop_video();
		snprintf(notice, sizeof(notice), "video %.30s: %s", e->asset, problem);
		return;
	}

	char audio_path[400], err[64];
	snprintf(audio_path, sizeof(audio_path), "%s/video/%s.wav", game_dir, e->asset);
	video.has_audio = audio_play_music(audio_path, 0.0f, err, sizeof(err));
	video.elapsed = 0.0f;
	video.shown = 0;
	ui_hidden = 0;
	waiting = PLAY_VIDEO;
}

/* Shows whichever frame is due now; slow decoding just skips frames, so sound stays in step. */
static void update_video(float dt, u32 down)
{
	video.elapsed += dt;
	if (vid_finished(&video.header, video.elapsed)
		|| (video.skippable && (down & (KEY_A | KEY_TOUCH)))) {
		stop_video();
		return;
	}
	unsigned frame = vid_frame_at(&video.header, video.elapsed);
	if (frame != video.shown) {
		video_decode(frame);
		video.shown = frame;
	}
}

static int gallery_name_compare(const void *left, const void *right)
{
	return strcmp((const char *)left, (const char *)right);
}

static void gallery_found(const char *name, void *ctx)
{
	(void)ctx;
	const char *extension = strrchr(name, '.');
	if (gallery_count >= MAX_GALLERY_ITEMS || extension == NULL
		|| (strcmp(extension, ".png") && strcmp(extension, ".jpg"))) {
		return;
	}
	size_t length = (size_t)(extension - name);
	if (length == 0 || length >= GS_STR_LEN) {
		return;
	}
	for (int i = 0; i < gallery_count; ++i) {
		if (strlen(gallery_items[i]) == length && strncmp(gallery_items[i], name, length) == 0) {
			return;
		}
	}
	memcpy(gallery_items[gallery_count], name, length);
	gallery_items[gallery_count][length] = '\0';
	++gallery_count;
}

static int start_gallery(void)
{
	char directory[320];
	snprintf(directory, sizeof(directory), "%s/gallery/thumbs", game_dir);
	gallery_count = 0;
	if (vn_list(directory, gallery_found, NULL) < 0) {
		snprintf(message, sizeof(message), "Gallery: cannot open gallery/thumbs");
		mode = MODE_ERROR;
		return 0;
	}
	if (gallery_count == 0) {
		snprintf(message, sizeof(message), "Gallery: no thumbnails in gallery/thumbs");
		mode = MODE_ERROR;
		return 0;
	}
	qsort(gallery_items, (size_t)gallery_count, sizeof(gallery_items[0]), gallery_name_compare);
	gallery_cursor = 0;
	gallery_detail = 0;
	return 1;
}

static void start_effect(const GsEvent *e)
{
	if (!strcmp(e->asset, "camera")) {
		int small = !strcmp(e->text, "small");
		float zoom = small ? 1.05f : 1.12f, reach = small ? 10.0f : 24.0f;
		float target[3] = {0.0f, 0.0f, 1.0f};
		if (e->pos[0] == 'l') { target[0] = reach; target[2] = zoom; }
		else if (e->pos[0] == 'r') { target[0] = -reach; target[2] = zoom; }
		else if (e->pos[0] == 'd') { target[1] = -reach / 2.0f; target[2] = zoom; }
		cam_from[0] = cam_pan_x; cam_from[1] = cam_pan_y; cam_from[2] = cam_zoom;
		memcpy(cam_to, target, sizeof(target));
		cam_dur = e->seconds;
		cam_t = cam_dur > 0.0f ? 0.0f : 1.0f;
		if (cam_t >= 1.0f) { cam_pan_x = target[0]; cam_pan_y = target[1]; cam_zoom = target[2]; }
	} else if (!strcmp(e->asset, "hop")) {
		for (int i = 0; i < MAX_SPRITES && i < 16; ++i) {
			if (scene.sprites[i].active && !strcmp(scene.sprites[i].name, e->pos)) hop_t[i] = e->seconds;
		}
	} else if (!strcmp(e->asset, "shake")) {
		shake_total = shake_left = e->seconds;
		shake_amp = strtof(e->pos, NULL);
	} else {
		flash_total = flash_left = e->seconds;
		flash_shade = !strcmp(e->pos, "black") ? 0.0f : 255.0f;
	}
}

/* Runs the script until something needs the player's attention. */
static void advance(void)
{
	hidden_now_count = 0;   /* a new step: earlier hides were shown on their own */
	for (;;) {
		gs_next(program, &state, &event);
		if (event.type != GS_EV_HIDE && event.type != GS_EV_BG) hidden_now_count = 0;
		if (!extras_mode) globals_sync();
		if (event.type == GS_EV_SAY) {
			apply_italics(event.text);
			held_say = event;
			say_held = 1;
		} else if (event.type != GS_EV_SFX && event.type != GS_EV_MUSIC && event.type != GS_EV_WAIT) {
			say_held = 0;
		}
		switch (event.type) {
		case GS_EV_PAGE:
			if (text_accumulates() && nvl_page.length > 0 && config.default_nvl != 1) {
				/* NVL, Reader: cleared only if the next line does not fit (the page breaks of
				   a game written for ADV would leave one paragraph a page). A game written for
				   NVL (default_display nvl) has real page ends: those clear at once. */
				nvl_break_pending = 1;
				continue;
			}
			nvl_page_clear(&nvl_page);
			nvl_break_pending = 0;
			continue;
		case GS_EV_SCRIPT:
			if (!switch_script(event.asset)) {
				fail_with(notice);
				return;
			}
			resume_due = 1;   /* a new chapter: keep the resume current */
			continue;
		case GS_EV_GALLERY:
			if (start_gallery()) {
				waiting = PLAY_GALLERY;
				ui_hidden = 0;
			}
			return;
		case GS_EV_BG:
		case GS_EV_BGLOOP:
		case GS_EV_SHOW:
		case GS_EV_HIDE:
			apply_event_to_scene(&event);
			if (mode == MODE_ERROR) return;
			continue;
		case GS_EV_EFFECT:
			start_effect(&event);
			continue;
		case GS_EV_MUSIC:
		case GS_EV_SFX:
			play_audio_event(&event, event.type == GS_EV_MUSIC);
			continue;
		case GS_EV_VIDEO:
			start_video(&event);
			if (waiting == PLAY_VIDEO) {
				return;
			}
			continue;
		case GS_EV_SAY:
			/* the page: always in NVL display; in ADV only for games built from pieces */
			if (config.num[NUM_NVL_ACCUMULATE] || text_accumulates()) {
				/* a game without its own paragraphs (nvl_accumulate 0): each line on a line of
				   its own, a new page when the next one does not fit */
				if (!config.num[NUM_NVL_ACCUMULATE] && nvl_page.length > 0) nvl_break_pending = 1;
				/* a line built from several pieces keeps the name of its first piece (ADV) */
				if (event.text[0] == '\n' || nvl_page.length == 0 || event.speaker[0]) {
					snprintf(paragraph_speaker, sizeof(paragraph_speaker), "%s", event.speaker);
					paragraph_color = event.color;
				}
				char prefix[GS_NAME_LEN + 3] = "";
				/* names on the page, unless the game shows them only in ADV (nvl_names 0) */
				if (event.speaker[0] && config.num[NUM_NVL_NAMES])
					snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
				if (nvl_break_pending) {   /* the script's page break, deferred: room for more? */
					nvl_break_pending = 0;
					const char *text = event.text[0] == '\n' ? event.text + 1 : event.text;
					if (text_accumulates() && nvl_next_fits(prefix, text)) {
						if (event.text[0] != '\n') nvl_page_append_dialogue(&nvl_page, NULL, 0, "\n", 1);
					} else {
						nvl_page_clear(&nvl_page);
					}
				}
				NvlPageResult result = nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix),
					event.text, strlen(event.text));
				if (result == NVL_PAGE_TRIMMED) {
					snprintf(notice, sizeof(notice), "NVL page limit reached; older text removed");
				} else if (result != NVL_PAGE_OK) {
					fail_with("Could not retain NVL page text");
					return;
				}
			}
			backlog_push(event.speaker, event.color, event.text);
			show_event();
			ui_hidden = 0;
			return;
		case GS_EV_MENU:
			show_event();
			ui_hidden = 0;
			return;
		case GS_EV_WAIT:
			timer_left = event.seconds;
			waiting = PLAY_TIMER;
			return;
		case GS_EV_WAITBG:
			if (scene.bg_prev[0] != '\0') {
				waiting = PLAY_WAITBG;
				return;
			}
			continue;
		case GS_EV_END:
			if (extras_mode) {
				return_to_title();
				return;
			}
			record_story_end();
			resume_forget();   /* nothing left to continue */
			waiting = PLAY_END;
			return;
		case GS_EV_ERROR: {
			char text[GS_TEXT_LEN + 32];
			snprintf(text, sizeof(text), "line %d: %s", event.line, event.text);
			fail_with(text);
			return;
		}
		}
	}
}

#define REWRAP_SLACK 1.2f

static void draw_dialogue_with_advance(const char *text, float x, float y, float width,
	float scale, u32 color, Picture *picture, int complete)
{
	unsigned short starts[GS_TEXT_LEN], ends[GS_TEXT_LEN];
	float previous_scale = measure_scale;
	measure_scale = scale;
	int count = wrap_text_lines(text, width, measure_text, NULL, starts, ends, GS_TEXT_LEN);
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	for (int index = 0; index < count; ++index) {
		char line[GS_TEXT_LEN];
		size_t length = ends[index] - starts[index];
		memcpy(line, text + starts[index], length);
		line[length] = '\0';
		draw_line(line, x, y + index * line_height, scale, color, Z_TEXT, 0.0f);
	}
	if (complete && count > 0) {
		int frames = config.num[NUM_ADVANCE_FRAMES];
		int frame_width = picture->width / frames;
		float image_scale = (float)config.num[NUM_ADVANCE_SCALE] / 100.0f;
		float icon_width = frame_width * image_scale;
		float icon_x;
		int icon_line;
		wrap_indicator_position(text, width, icon_width, 2.0f, measure_text, NULL,
			starts, ends, count, &icon_x, &icon_line);
		float px = x + icon_x;
		float py = y + icon_line * line_height;
		if (!advance_visible) {
			advance_visible = 1;
			advance_started = now_ms();
		}
		unsigned frame = ((now_ms() - advance_started) / (u32)config.num[NUM_ADVANCE_FRAME_MS]) % (unsigned)frames;
		Tex3DS_SubTexture sub = picture->sub;
		float units = picture->sub.right / picture->width;
		sub.width = (u16)frame_width;
		sub.left = frame * frame_width * units;
		sub.right = (frame + 1) * frame_width * units;
		C2D_Image image = { picture->image.tex, &sub };
		C2D_DrawImageAt(image, px, py, Z_TEXT + 0.01f, NULL, image_scale, image_scale);
	}
	measure_scale = previous_scale;
}

/* NVL display: the script's page breaks (written for one paragraph per box in ADV) only
   take effect when the next line would not fit; until then paragraphs go on downwards.
   The box's last drawn size decides (nvl_next_fits). */
static float nvl_box_width, nvl_box_height, nvl_box_scale;
static int nvl_break_pending;

/* Whether the page, a new line and `prefix` + `text` fit the NVL box. */
static int nvl_next_fits(const char *prefix, const char *text)
{
	if (nvl_box_width <= 0.0f || nvl_box_scale <= 0.0f) return 0;
	static char candidate[NVL_PAGE_MAX_BYTES + 1];
	static unsigned short starts[NVL_PAGE_MAX_BYTES + 1], ends[NVL_PAGE_MAX_BYTES + 1];
	int used = snprintf(candidate, sizeof(candidate), "%.*s\n%s%s", (int)nvl_page.length, nvl_page.text, prefix, text);
	if (used < 0 || used >= (int)sizeof(candidate)) return 0;
	float previous_scale = measure_scale;
	measure_scale = nvl_box_scale;
	int count = wrap_text_lines(candidate, nvl_box_width, measure_text, NULL, starts, ends, NVL_PAGE_MAX_BYTES + 1);
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, nvl_box_scale, nvl_box_scale, NULL, &line_height);
	measure_scale = previous_scale;
	return line_height > 0.0f && (float)count * line_height <= nvl_box_height;
}

static void draw_nvl_page(float x, float y, float width, float height, float scale, u32 color)
{
	nvl_box_width = width;
	nvl_box_height = height;
	nvl_box_scale = scale;
	char shown[NVL_PAGE_MAX_BYTES + 1];
	size_t length = nvl_page.length;
	int complete = 0;
	if (waiting == PLAY_TEXT) {
		/* "Name: " is on the page only when the game shows names there (nvl_names) */
		size_t prefix = event.speaker[0] && config.num[NUM_NVL_NAMES] ? strlen(event.speaker) + 2 : 0;
		size_t visible = utf8_prefix(event.text, (size_t)chars_shown);
		size_t end = nvl_page.current_event_offset + prefix + visible;
		if (end <= length) length = end;
		complete = event.text[visible] == '\0';
	}
	/* Wrap the whole page (with the current line complete) and show only the revealed part,
	   so a word being typed out does not start on one line and jump to the next. */
	memcpy(shown, nvl_page.text, nvl_page.length);
	shown[nvl_page.length] = '\0';
	unsigned short starts[NVL_PAGE_MAX_BYTES + 1], ends[NVL_PAGE_MAX_BYTES + 1];
	float previous_scale = measure_scale;
	measure_scale = scale;
	int count = wrap_text_lines(shown, width, measure_text, NULL, starts, ends, NVL_PAGE_MAX_BYTES + 1);
	/* only the lines (or parts) revealed so far; nothing at all at the very start of a page */
	while (count > 0 && starts[count - 1] >= length) --count;
	for (int i = 0; i < count; ++i) {
		if (ends[i] > length) ends[i] = (unsigned short)length;
		if (ends[i] < starts[i]) ends[i] = starts[i];
	}
	shown[length] = '\0';
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	if (line_height <= 0.0f) {
		measure_scale = previous_scale;
		return;
	}
	Picture *picture = complete && advance_available ? ui_image(IMG_ADVANCE) : NULL;
	float icon_x = 0.0f;
	int icon_line = count > 0 ? count - 1 : 0;
	int frame_width = picture ? picture->width / config.num[NUM_ADVANCE_FRAMES] : 0;
	float image_scale = (float)config.num[NUM_ADVANCE_SCALE] / 100.0f;
	if (picture && count) {
		wrap_indicator_position(shown, width, frame_width * image_scale, 2.0f,
			measure_text, NULL, starts, ends, count, &icon_x, &icon_line);
	}
	int visible_lines = (int)(height / line_height);
	if (visible_lines < 1) visible_lines = 1;
	int last = picture && count && icon_line >= count ? icon_line + 1 : count;
	int first = last > visible_lines ? last - visible_lines : 0;
	for (int i = first; i < count; ++i) {
		char line[NVL_PAGE_MAX_BYTES + 1];
		size_t line_length = ends[i] - starts[i];
		memcpy(line, shown + starts[i], line_length);
		line[line_length] = '\0';
		draw_line(line, x, y + (i - first) * line_height, scale, color, Z_TEXT, 0.0f);
	}
	if (picture && count) {
		if (!advance_visible) {
			advance_visible = 1;
			advance_started = now_ms();
		}
		unsigned frames = (unsigned)config.num[NUM_ADVANCE_FRAMES];
		unsigned frame = ((now_ms() - advance_started) / (u32)config.num[NUM_ADVANCE_FRAME_MS]) % frames;
		Tex3DS_SubTexture sub = picture->sub;
		float units = picture->sub.right / picture->width;
		sub.width = (u16)frame_width;
		sub.left = frame * frame_width * units;
		sub.right = (frame + 1) * frame_width * units;
		C2D_Image image = { picture->image.tex, &sub };
		C2D_DrawImageAt(image, x + icon_x, y + (icon_line - first) * line_height,
			Z_TEXT + 0.01f, NULL, image_scale, image_scale);
	}
	measure_scale = previous_scale;
}

/* Top-left corner of a sprite: "X,Y" is exact pixels on the 400x240 screen, otherwise a named
   position with the sprite centered on it and its bottom on the screen edge. */
static void sprite_origin(const char *pos, float width, float height, float *x, float *y)
{
	if (strchr(pos, ',') != NULL) {
		*x = SCENE_X + (float)atoi(pos);
		*y = (float)atoi(strchr(pos, ',') + 1);
		return;
	}
	*y = TOP_H - height;
	float center = strcmp(pos, "left") == 0 ? 90.0f
		: strcmp(pos, "right") == 0 ? 310.0f
		: strcmp(pos, "farleft") == 0 ? 40.0f
		: strcmp(pos, "farright") == 0 ? 360.0f : 200.0f;
	*x = SCENE_X + center - width / 2.0f;
}

size_t utf8_prefix(const char *text, size_t chars)
{
	size_t index = 0;
	while (text[index] != '\0' && chars > 0) {
		++index;
		while (((unsigned char)text[index] & 0xC0) == 0x80) {
			++index;
		}
		--chars;
	}
	return index;
}

u32 speaker_color(unsigned rgb)
{
	return rgb != 0 ? C2D_Color32((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, 255) : theme_accent();
}

static void draw_scene(void)
{
	if (scene.bg_prev[0] != '\0') {
		draw_bg_layer(scene.bg_prev, 1.0f, Z_BG);
		float alpha = gs_bg_fade_alpha(scene.bg_elapsed, scene.bg_duration);
		if (bgloop.active && loop_pictures[0] != NULL) {
			Picture *picture = loop_pictures[0];
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, alpha);
			C2D_DrawImageAt(picture->image, (TOP_W - picture->width) / 2.0f,
				(TOP_H - picture->height) / 2.0f, Z_BG_LOOP1, &tint, 1.0f, 1.0f);
		} else {
			draw_bg_layer(scene.bg, alpha, Z_BG_LOOP1);
		}
		/* sprites leaving with the old background: between it and the new one */
		for (int pass = 0; pass < 2; ++pass)
		for (int i = 0; i < leaving_count; ++i) {
			const Sprite *sprite = &leaving[i];
			size_t asset_len = strlen(sprite->asset);
			int close_up = asset_len > 2 && !strcmp(sprite->asset + asset_len - 2, "_b");
			if (close_up != pass) continue;
			Picture *picture = get_picture("sprites", sprite->asset);
			if (picture == NULL) continue;
			float x, y;
			sprite_origin(sprite->pos, (float)picture->width, (float)picture->height, &x, &y);
			draw_picture_z(picture, x, y, sprite->alpha, (Z_BG + Z_BG_LOOP1) / 2.0f + 0.001f * (float)pass);
		}
	} else if (bgloop.active) {
		float alpha1, alpha2;
		gs_bgloop_alpha(&bgloop, &alpha1, &alpha2);
		for (int i = 0; i < 3; ++i) {
			float alpha = i == 0 ? 1.0f : i == 1 ? alpha1 : alpha2;
			Picture *picture = loop_pictures[i];
			if (picture && alpha > 0.0f) {
				C2D_ImageTint tint;
				C2D_AlphaImageTint(&tint, alpha);
				C2D_DrawImageAt(picture->image, (TOP_W - picture->width) / 2.0f,
					(TOP_H - picture->height) / 2.0f,
					i == 0 ? Z_BG : i == 1 ? Z_BG_LOOP1 : Z_BG_LOOP2, &tint, 1.0f, 1.0f);
			} else if (i == 0 && !picture) {
				u8 shade = !strcmp(scene.bg, "white") ? 255 : 0;
				rect(0, 0, TOP_W, TOP_H, C2D_Color32(shade, shade, shade, 255), Z_BG);
			}
		}
	} else {
		draw_bg_layer(scene.bg, 1.0f, Z_BG);
	}

	/* Two passes: close-up sprites (asset name ending in "_b") are drawn after the
	   others so they stay in front, as in the original game (index 5000 vs 3000). */
	for (int pass = 0; pass < 2; ++pass)
	for (int index = 0; index < MAX_SPRITES; ++index) {
		const Sprite *sprite = &scene.sprites[index];
		size_t asset_len = strlen(sprite->asset);
		int close_up = asset_len > 2 && !strcmp(sprite->asset + asset_len - 2, "_b");
		if (close_up != pass) continue;
		Picture *picture = sprite->active ? get_picture("sprites", sprite->asset) : NULL;
		if (picture != NULL && !strcmp(sprite->pos, "face")) {
			/* Speaker portrait: fixed above the text box's left corner, unaffected by camera effects. */
			/* face_box puts portraits inside the text box, the default box included */
			int face_in_box = config.num[NUM_FACE_BOX];
			if (!display_options.nvl && !face_in_box && !bottom_text_active()) {
				C2D_ImageTint tint;
				C2D_AlphaImageTint(&tint, sprite->alpha);
				C2D_DrawImageAt(picture->image, (float)config.num[NUM_TEXTBOX_X],
					(float)config.num[NUM_TEXTBOX_Y] - (float)picture->height - 2.0f, Z_BOX - 0.01f,
					&tint, 1.0f, 1.0f);
			}
		} else if (picture != NULL) {
			float x, y;
			sprite_origin(sprite->pos, (float)picture->width, (float)picture->height, &x, &y);
			cur_hop = index < 16 && hop_t[index] > 0.0f
				? -fabsf(sinf(hop_t[index] / 0.35f * 6.2831853f * 1.0f)) * 14.0f : 0.0f;
			draw_picture(picture, x, y, sprite->alpha);
			cur_hop = 0.0f;
		}
	}
	if (flash_left > 0.0f && flash_total > 0.0f) {
		u8 shade = (u8)flash_shade;
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(shade, shade, shade, (u8)(255.0f * flash_left / flash_total)),
			Z_SPRITE + 0.05f);
	}
}

/* Where the text box was drawn this frame (for the Auto indicator); w = 0 if not drawn. */
static float shown_box_x, shown_box_y, shown_box_w;
static u32 shown_box_frame, frame_counter;

/* Auto mode: a small play mark inside the text box's top right corner (the screen's top
   right when no box is shown), gently pulsing. */
/* ADV display of an accumulating (NVL) game: the earlier pieces of the current paragraph,
   from the page, so a line spoken in several parts is shown whole (and under its name). */
static size_t paragraph_before(const char **start)
{
	size_t end = nvl_page.current_event_offset;
	if (end > nvl_page.length || event.text[0] == '\n') return 0;
	size_t begin = end;
	while (begin > 0 && nvl_page.text[begin - 1] != '\n') --begin;
	*start = nvl_page.text + begin;
	return end - begin;
}

/* Where the text box's page starts within the paragraph's earlier pieces (`before`, from
   paragraph_before): pieces are packed into pages from the paragraph's start, and a piece
   that would not fit at full size with the page's earlier ones starts a new page (the box
   clears), so a long paragraph is read as pages instead of shrinking ever smaller. The same
   pieces always give the same pages. Returns the bytes of `before` to leave out. */
static size_t paragraph_page_start(const char *before, size_t before_length, const char *current,
	float width, float height, float scale)
{
	static size_t cached_begin = (size_t)-1, cached_length, cached_current_length, cached_result;
	static float cached_width, cached_height, cached_scale;
	size_t begin = (size_t)(before - nvl_page.text), current_length = strlen(current);
	if (begin == cached_begin && before_length == cached_length && current_length == cached_current_length
		&& width == cached_width && height == cached_height && scale == cached_scale) {
		return cached_result;
	}
	static char piece_text[2 * GS_TEXT_LEN];
	size_t page = 0;
	for (size_t at = 1; at <= before_length; ++at) {
		size_t o = begin + at;
		int starts = at == before_length || (nvl_page.event_starts[o / 8u] & (1u << (o % 8u)));
		if (!starts) continue;
		/* the page so far plus the piece starting at `at` (the current one at the end) */
		size_t end = at;
		if (at < before_length) {
			while (end < before_length) {
				size_t e = begin + ++end;
				if (end == before_length || (nvl_page.event_starts[e / 8u] & (1u << (e % 8u)))) break;
			}
		}
		size_t length = end - page;
		if (length > GS_TEXT_LEN) length = GS_TEXT_LEN;
		snprintf(piece_text, sizeof(piece_text), "%.*s%s", (int)length, before + page,
			at == before_length ? current : "");
		if (fit_text_scale(piece_text, width, height, scale) < scale) {
			page = at;
			while (page < before_length && before[page] == ' ') ++page;
		}
	}
	cached_begin = begin;
	cached_length = before_length;
	cached_current_length = current_length;
	cached_width = width;
	cached_height = height;
	cached_scale = scale;
	cached_result = page;
	return page;
}

static void draw_auto_indicator(void)
{
	float x = TOP_W - 16.0f, y = 6.0f;
	if (shown_box_frame == frame_counter && shown_box_w > 0.0f) {
		x = shown_box_x + shown_box_w - 15.0f;
		y = shown_box_y + 6.0f;
	}
	float pulse = 0.6f + 0.4f * sinf((float)(now_ms() % 1600u) / 1600.0f * 6.2831853f);
	u32 color = (COLOR_ACCENT & 0x00FFFFFFu) | ((u32)(255.0f * pulse) << 24);
	C2D_DrawTriangle(x, y, color, x, y + 9.0f, color, x + 7.5f, y + 4.5f, color, Z_HEADER_TEXT);
}

static void draw_textbox_contents(void);

static void draw_textbox(void)
{
	text_shadow = config.num[NUM_TEXT_SHADOW]
		&& display_options_use_custom(&display_options, current_textbox_available());
	draw_textbox_contents();
	text_shadow = 0;
}

static void draw_textbox_contents(void)
{
	GameConfig defaults;
	config_defaults(&defaults);
	int custom = display_options_use_custom(&display_options, current_textbox_available());
	const int *n = custom ? config.num : defaults.num;
	float bx = display_options.nvl ? 8.0f : (float)n[NUM_TEXTBOX_X];
	const float by = display_options.nvl ? 8.0f : (float)n[NUM_TEXTBOX_Y];
	float bw = display_options.nvl ? TOP_W - 16.0f : (float)n[NUM_TEXTBOX_W];
	if (!display_options.nvl && TOP_W > 400.0f) {
		/* widescreen: a box spanning the screen widens with it; others move with the scene */
		if (bx <= 16.0f && bx + bw >= 384.0f) bw += TOP_W - 400.0f;
		else bx += SCENE_X;
	}
	const float bh = display_options.nvl ? 224.0f : (float)n[NUM_TEXTBOX_H];
	if (top_clip1 > top_clip0 && (bx < top_clip0 - 0.5f || bx + bw > top_clip1 + 0.5f)) {
		bx = top_clip0 + 6.0f;   /* a phone upright: the picture is all that shows */
		bw = top_clip1 - top_clip0 - 12.0f;
	}
	shown_box_x = bx;
	shown_box_y = by;
	shown_box_w = bw;
	shown_box_frame = frame_counter;
	int accumulating = display_options.nvl;   /* NVL display: the page, for every game */
	int paragraphs = !display_options.nvl && config.num[NUM_NVL_ACCUMULATE];
	const char *before = NULL;
	size_t before_length = paragraphs ? paragraph_before(&before) : 0;
	const char *speaker = event.speaker;
	u32 speaker_color_value = event.color;
	if (paragraphs && !speaker[0] && before_length > 0) {   /* a later piece of a line */
		speaker = paragraph_speaker;
		speaker_color_value = paragraph_color;
	}
	int named = !accumulating && speaker[0] != '\0';
	Picture *textbox = custom ? ui_image(display_options.nvl && custom_nvl_available
		? IMG_NVL_TEXTBOX : IMG_TEXTBOX) : NULL;
	u32 fill = custom && config.has_panel ? rgb_color(config.panel, (u8)n[NUM_TEXTBOX_ALPHA])
		: C2D_Color32(8, 14, 20, (u8)n[NUM_TEXTBOX_ALPHA]);
	if (display_options.nvl) {
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)n[NUM_NVL_DIM]), Z_BOX);
		if (textbox != NULL) {
			C2D_DrawImageAt(textbox->image, bx, by, Z_BOX + 0.01f, NULL,
				bw / (float)textbox->width, bh / (float)textbox->height);
		}
		if (n[NUM_NVL_BORDER]) {
			u32 border = custom ? game_accent() : COLOR_ACCENT;
			rect(bx, by, bw, 2, border, Z_BOX + 0.02f);
			rect(bx, by + bh - 2, bw, 2, border, Z_BOX + 0.02f);
			rect(bx, by, 2, bh, border, Z_BOX + 0.02f);
			rect(bx + bw - 2, by, 2, bh, border, Z_BOX + 0.02f);
		}
	} else if (textbox != NULL) {
		C2D_DrawImageAt(textbox->image, bx, by, Z_BOX, NULL,
			bw / (float)textbox->width, bh / (float)textbox->height);
	} else {
		rect(bx, by, bw, bh, fill, Z_BOX);
		rect(bx, by, bw, 2, custom ? game_accent() : COLOR_ACCENT, Z_BOX);
	}
	float face_inset = 0.0f;
	if (!display_options.nvl && config.num[NUM_FACE_BOX]) {
		for (int index = 0; index < MAX_SPRITES; ++index) {
			const Sprite *sprite = &scene.sprites[index];
			if (!sprite->active || strcmp(sprite->pos, "face") != 0 || sprite->alpha <= 0.0f) continue;
			Picture *picture = get_picture("sprites", sprite->asset);
			if (picture == NULL) continue;
			float max_width = fmaxf(1.0f, fminf(80.0f, bw - 28.0f));
			float scale = fminf(1.0f, fminf(max_width / (float)picture->width,
				(bh + 8.0f) / (float)picture->height));
			float face_width = (float)picture->width * scale;
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, sprite->alpha);
			C2D_DrawImageAt(picture->image, bx + 4.0f, by + bh - (float)picture->height * scale,
				Z_BOX + 0.03f, &tint, scale, scale);
			face_inset = fmaxf(face_inset, face_width + 12.0f);
		}
		/* a game with portraits keeps the text in the portrait's column for every line, so it
		   does not jump sideways between speakers with and without one (portraits are at
		   most 80 wide, see max_width above) */
		face_inset = fmaxf(face_inset, fmaxf(1.0f, fminf(80.0f, bw - 28.0f)) + 12.0f);
	}
	if (named) {
		Picture *plate = custom && !display_options.nvl ? ui_image(IMG_NAMEBOX) : NULL;
		if (plate != NULL) {
			C2D_DrawImageAt(plate->image, bx + (float)n[NUM_NAMEBOX_X], by + (float)n[NUM_NAMEBOX_Y],
				Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
		}
		draw_line(speaker, bx + (display_options.nvl ? (float)n[NUM_NVL_MARGIN_X]
			: fmaxf((float)n[NUM_NAME_X], face_inset)),
			by + (display_options.nvl ? (float)n[NUM_NVL_MARGIN_Y] - 2.0f : (float)n[NUM_NAME_Y]),
			(float)n[NUM_NAME_SIZE] / 100.0f,
			speaker_color_value != 0 || custom ? speaker_color(speaker_color_value) : COLOR_ACCENT, Z_TEXT, 0.0f);
	}
	float text_x = display_options.nvl ? (float)n[NUM_NVL_MARGIN_X] : (float)n[NUM_TEXT_X];
	float right_margin = text_x;
	text_x = fmaxf(text_x, face_inset);
	float text_y = display_options.nvl ? (float)n[NUM_NVL_MARGIN_Y] + (named ? 22.0f : 0.0f)
		: (float)(named ? n[NUM_TEXT_Y] : n[NUM_NARRATION_Y]);
	float width = bw - text_x - right_margin;
	float scale = (float)n[NUM_TEXT_SIZE] / 100.0f;
	u32 color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
	if (accumulating && nvl_page.length == 0 && waiting == PLAY_TEXT && event.type == GS_EV_SAY) {
		/* just switched to NVL in a game whose page is kept only for NVL: start it here */
		char prefix[GS_NAME_LEN + 3] = "";
		if (event.speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
		nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix), event.text, strlen(event.text));
	}
	if (accumulating) {
		draw_nvl_page(bx + text_x, by + text_y, width, bh - text_y - n[NUM_NVL_MARGIN_Y], scale, color);
		return;
	}
	char shown[2 * GS_TEXT_LEN + 64];
	size_t length = utf8_prefix(event.text, (size_t)chars_shown);
	const char *full = event.text;
	size_t visible = length;
	float skipped = 0.0f;
	if (config.num[NUM_NVL_ACCUMULATE] && !display_options.nvl) {
		while (*full == '\n' || *full == '\r') {
			++full;
			skipped += 1.0f;
			if (visible > 0) --visible;
		}
	}
	char whole[2 * GS_TEXT_LEN];
	if (before_length > 0 && !display_options.nvl) {   /* a long paragraph: only this page's pieces */
		size_t skip = paragraph_page_start(before, before_length, full, width, bh - text_y - 4.0f, scale);
		before += skip;
		before_length -= skip;
	}
	if (before_length > 0) {   /* earlier pieces (shown) + this one (typing) */
		if (before_length > GS_TEXT_LEN) {   /* keep the end of a very long paragraph */
			before += before_length - GS_TEXT_LEN;
			before_length = GS_TEXT_LEN;
		}
		snprintf(whole, sizeof(whole), "%.*s%s", (int)before_length, before, full);
		for (size_t i = 0; i < before_length; ++i)   /* the reveal counts characters */
			if (((unsigned char)before[i] & 0xC0) != 0x80) skipped -= 1.0f;
		visible += before_length;
		full = whole;
	}
	if (!display_options.nvl) {
		scale = fit_text_scale(full, width, bh - text_y - 4.0f, scale);
	}
#ifdef VN_SDL
	/* lay out the whole line once; draw_text_reveal shows the typed part smoothly */
	reveal_with_breaks(full, strlen(full), width, scale, shown, sizeof(shown));
	float reveal = chars_shown - skipped;
	(void)visible;
#else
	reveal_with_breaks(full, visible, width, scale, shown, sizeof(shown));
#endif
	const char *visible_text = shown;
	Picture *advance = advance_available ? ui_image(IMG_ADVANCE) : NULL;
	/* The lines are already broken (reveal_with_breaks); give the renderer room so it never
	   wraps again: fonts render slightly wider at some sizes (Wii U), which pushed an extra
	   line out of the bottom of the box. */
	float draw_width = width * REWRAP_SLACK;
#ifdef VN_SDL
	if (advance != NULL && event.text[length] == '\0') {
		draw_dialogue_with_advance(visible_text, bx + text_x, by + text_y, draw_width, scale, color, advance, 1);
	} else {
		draw_text_reveal(visible_text, bx + text_x, by + text_y, scale, color, reveal);
	}
#else
	if (advance != NULL) {
		draw_dialogue_with_advance(visible_text, bx + text_x, by + text_y, draw_width, scale, color,
			advance, event.text[length] == '\0');
	} else {
		draw_wrapped(visible_text, bx + text_x, by + text_y, draw_width, scale, color, Z_TEXT);
	}
#endif
}

static void draw_choices(void)
{
	const int *n = config.num;
	float width = (float)n[NUM_CHOICE_W];
	const float height = (float)n[NUM_CHOICE_H];
	if (top_clip1 > top_clip0 && width > top_clip1 - top_clip0 - 12.0f) width = top_clip1 - top_clip0 - 12.0f;
	const float row = height + (float)n[NUM_CHOICE_GAP];
	const float scale = (float)n[NUM_CHOICE_SIZE] / 100.0f;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)n[NUM_CHOICE_DIM]), Z_BOX);
	float y = (TOP_H - ((float)event.choice_count * row - (float)n[NUM_CHOICE_GAP])) / 2.0f;
	float x = (TOP_W - width) / 2.0f;
	for (int index = 0; index < event.choice_count; ++index, y += row) {
		int selected = index == menu_cursor;
		int skinned = ui_image(selected ? IMG_CHOICE_SEL : IMG_CHOICE) != NULL;
		draw_panel(selected ? IMG_CHOICE_SEL : IMG_CHOICE, x, y, width, height,
			selected ? game_accent() : game_panel(235), Z_OVERLAY);
		hot_add(x, y, width, height, &menu_cursor, index);
		draw_line(event.choices[index], x + (float)n[NUM_CHOICE_TEXT_X], y + (height - 30.0f * scale) / 2.0f,
			scale, selected && !skinned ? theme_dark_text() : game_text(), Z_OVERLAY_TEXT,
			width - 2.0f * (float)n[NUM_CHOICE_TEXT_X]);
	}
}

static void draw_glossary(void)
{
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line(config.labels[LABEL_GLOSSARY], 14, 8, 0.5f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 28);
	if (gloss_visible_count == 0) {
		draw_line("No terms unlocked yet.", 40, 50, 0.5f, theme_text(), Z_OVERLAY_TEXT, TOP_W - 80);
		draw_line(HINT("B back"), 40, 224, 0.4f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		return;
	}
	if (!gloss_detail) {
		int first = list_first(panel_cursor, gloss_visible_count);
		for (int index = first; index < gloss_visible_count && index < first + LIST_ROWS; ++index) {
			draw_list_row(30.0f + (float)(index - first) * 23.0f,
				glossary.terms[gloss_indices[index]].name, index == panel_cursor);
		}
		char footer[64];
		snprintf(footer, sizeof(footer), HINT("A open   B back   %d/%d"), panel_cursor + 1, gloss_visible_count);
		draw_line(footer, 40, 224, 0.4f, C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
		return;
	}
	if (gloss_layout_for != panel_cursor) {
		measure_scale = 0.5f;
		gloss_line_count = wrap_text_lines(glossary.terms[gloss_indices[panel_cursor]].text, 372.0f,
			measure_text, NULL, gloss_starts, gloss_ends, CFG_TEXT_LEN);
		measure_scale = LOG_SCALE;
		gloss_layout_for = panel_cursor;
	}
	const GlossaryTerm *term = &glossary.terms[gloss_indices[panel_cursor]];
	draw_line(term->name, 14, 22, 0.7f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 28);
	rect(14, 46, TOP_W - 28, 1, theme_accent(), Z_OVERLAY);
	for (int line = gloss_scroll; line < gloss_line_count && line < gloss_scroll + GLOSSARY_VISIBLE_LINES; ++line) {
		char text[CFG_TEXT_LEN + 1];
		size_t length = (size_t)(gloss_ends[line] - gloss_starts[line]);
		memcpy(text, term->text + gloss_starts[line], length);
		text[length] = '\0';
		draw_line(text, 14, 52.0f + (float)(line - gloss_scroll) * 15.0f, 0.5f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
	}
	draw_line(HINT("Up/Down scroll   B back"), 14, 224, 0.4f,
		C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

static void draw_gallery(void)
{
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, 255), Z_BG);
	if (gallery_detail) {
		Picture *picture = get_picture("bg", gallery_items[gallery_cursor]);
		if (picture != NULL) {
			float scale = TOP_W / (float)picture->width;
			if (TOP_H / (float)picture->height < scale) {
				scale = TOP_H / (float)picture->height;
			}
			float width = picture->width * scale;
			float height = picture->height * scale;
			C2D_DrawImageAt(picture->image, (TOP_W - width) / 2.0f, (TOP_H - height) / 2.0f,
				Z_BG + 0.01f, NULL, scale, scale);
		} else {
			draw_line("CG image is missing from bg/", 18, 110, 0.5f,
				C2D_Color32(255, 150, 140, 255), Z_OVERLAY_TEXT, TOP_W - 36);
		}
		rect(0, TOP_H - 19, TOP_W, 19, C2D_Color32(0, 0, 0, 190), Z_OVERLAY);
		draw_line(gallery_items[gallery_cursor], 8, TOP_H - 17, 0.38f,
			C2D_Color32(235, 235, 235, 255), Z_OVERLAY_TEXT, TOP_W - 16);
		return;
	}

	draw_line("CG Gallery", 10, 5, 0.55f, theme_accent(), Z_OVERLAY_TEXT, 250);
	char page[32];
	snprintf(page, sizeof(page), "%d / %d",
		gallery_cursor / GALLERY_PAGE_SIZE + 1,
		(gallery_count + GALLERY_PAGE_SIZE - 1) / GALLERY_PAGE_SIZE);
	draw_line(page, 330, 7, 0.4f, C2D_Color32(200, 210, 205, 255), Z_OVERLAY_TEXT, 60);
	for (int cell = 0; cell < GALLERY_PAGE_SIZE; ++cell) {
		int index = gallery_cursor / GALLERY_PAGE_SIZE * GALLERY_PAGE_SIZE + cell;
		if (index >= gallery_count) break;
		int column = cell % 3, row = cell / 3;
		float x = 8.0f + (float)column * 128.0f;
		float y = 30.0f + (float)row * 93.0f;
		u32 border = index == gallery_cursor ? theme_accent() : C2D_Color32(50, 65, 68, 255);
		rect(x, y, 120, 87, border, Z_OVERLAY);
		rect(x + 2, y + 2, 116, 83, C2D_Color32(16, 24, 27, 255), Z_OVERLAY + 0.01f);

		Picture *thumb = get_picture("gallery/thumbs", gallery_items[index]);
		if (thumb != NULL) {
			float scale = 112.0f / (float)thumb->width;
			if (66.0f / (float)thumb->height < scale) {
				scale = 66.0f / (float)thumb->height;
			}
			float width = (float)thumb->width * scale;
			float height = (float)thumb->height * scale;
			C2D_DrawImageAt(thumb->image, x + (120.0f - width) / 2.0f,
				y + 4.0f + (66.0f - height) / 2.0f, Z_OVERLAY + 0.02f, NULL, scale, scale);
		} else {
			draw_line("Missing thumb", x + 5.0f, y + 28.0f, 0.35f,
				C2D_Color32(255, 150, 140, 255), Z_OVERLAY_TEXT, 110);
		}
		draw_line(gallery_items[index], x + 5.0f, y + 71.0f, 0.33f,
			C2D_Color32(230, 235, 232, 255), Z_OVERLAY_TEXT, 110);
	}
	draw_line(HINT("A preview   B exit"), 118, 220, 0.38f,
		C2D_Color32(165, 185, 180, 255), Z_OVERLAY_TEXT, 170);
}

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
#define START_HINT "START exit menu   \xe2\x88\x92 GamePad only"
/* Off-TV play (Wii U): Minus shows everything on the GamePad. The GamePad's screen has
   the same logical size as the wide TV picture (427 x 240), so the TV's picture is drawn
   into the GamePad's target as it is; the TV shows a note. Touches there count as A
   while playing (the touch buttons are not on screen), except in the Guide, which is
   shown on the GamePad as usual. */
#define OFF_TV 1
#elif defined(__ANDROID__)
#define START_HINT "Back: menu"
#else
#define START_HINT "START exit app"
#endif
#ifdef VN_ANDROID_LISTS
static u32 exit_armed_at;   /* the game list's Exit was chosen once (ms); a second time quits */
#endif

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
#ifdef VN_EXIT_MENU_TEST
int vn_wiiu_can_exit_to_hbl(void) { return getenv("VN_NO_HBL") == NULL; }
static int vn_wiiu_exit_to_hbl(void) { TEST_LOG("EXIT hbl"); fprintf(stderr, "EXIT hbl\n"); return 2; }
static void vn_wiiu_exit_to_menu(void) { fprintf(stderr, "EXIT menu\n"); }
#endif
static int exit_open, exit_cursor, exit_count, exit_items[2], exiting;
static const char *const exit_labels[] = {"Homebrew Launcher", "Wii U Menu"};

static void open_exit_menu(void)
{
	exit_count = 0;
	if (vn_wiiu_can_exit_to_hbl()) exit_items[exit_count++] = EXIT_HBL;
	exit_items[exit_count++] = EXIT_WIIU_MENU;
	exit_cursor = 0;
	exit_open = 1;
}

static int exit_menu_labels(const char **labels)
{
	for (int i = 0; i < exit_count; ++i) labels[i] = exit_labels[exit_items[i]];
	return exit_count;
}

/* Returns 1 when the app should end now (a plain exit goes back to the launcher). */
int choose_exit(int item)
{
	exit_open = 0;
	if (item == EXIT_WIIU_MENU) {
		vn_wiiu_exit_to_menu();
		exiting = 1;   /* the system closes the app shortly */
		return 0;
	}
	int result = vn_wiiu_exit_to_hbl();
	if (result == 2) return 1;
	if (result == 1) {
		exiting = 1;
	} else {
		snprintf(notice, sizeof(notice), "Homebrew Launcher not found");
	}
	return 0;
}

static int handle_exit_menu(u32 down, u32 repeat)
{
	if (down & (KEY_B | KEY_START)) {
		exit_open = 0;
		return 0;
	}
	if (repeat & KEY_DDOWN) exit_cursor = (exit_cursor + 1) % exit_count;
	if (repeat & KEY_DUP) exit_cursor = (exit_cursor + exit_count - 1) % exit_count;
	if (down & KEY_A) return choose_exit(exit_items[exit_cursor]);
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		const char *labels[2];
		Button buttons[3];
		int count = exit_menu_labels(labels);
		int hit = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Cancel"), &touch);
		if (hit >= 0 && hit < count) return choose_exit(exit_items[hit]);
		if (hit == count) exit_open = 0;
	}
	return 0;
}

static void draw_exit_top(void)
{
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, 150), Z_OVERLAY);
	draw_panel(IMG_ITEM, 90, 60, 220, 40 + 28.0f * (exiting ? 1 : exit_count), theme_panel(235), Z_OVERLAY);
	draw_line(exiting ? "Exiting..." : "Exit to", 104, 68, 0.6f, theme_accent(), Z_OVERLAY_TEXT, 190);
	for (int i = 0; !exiting && i < exit_count; ++i) {
		float y = 96.0f + 28.0f * i;
		int selected = i == exit_cursor;
		if (selected) draw_panel(IMG_ITEM_SEL, 100, y - 2, 200, 24, theme_accent(), Z_OVERLAY + 0.001f);
		draw_line(exit_labels[exit_items[i]], 112, y + 2, 0.5f,
			selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_OVERLAY_TEXT, 180);
	}
}

static void draw_exit_bottom(C3D_RenderTarget *target)
{
	C2D_TargetClear(target, C2D_Color32(17, 29, 34, 255));
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);
	if (exiting) {
		draw_line("Exiting...", 20, 100, 0.6f, theme_accent(), Z_TEXT, BOTTOM_W - 40);
		return;
	}
	const char *labels[2];
	int count = exit_menu_labels(labels);
	draw_touch_list("Exit to", labels, count, exit_cursor, "Cancel");
	draw_line("B / START cancel", 20, 186, 0.4f, C2D_Color32(150, 170, 165, 255), Z_TEXT, 0.0f);
}
#endif

#ifdef __ANDROID__
static void draw_drawer(void);
#endif

static void draw_top(C3D_RenderTarget *target)
{
	++frame_counter;
	hot_count = 0;
	C2D_TargetClear(target, C2D_Color32(0, 0, 0, 255));
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);

	if (mode == MODE_SELECT) {
		draw_library_top();
		return;
	}
	if (mode == MODE_ERROR && ui_one_picture()) {   /* one picture: a Clay card, Back to the list */
		static int error_cursor;
		const char *back[1] = {extras_mode ? "Back to the title" : "Back to the game list"};
		error_cursor = 0;
		rect(0, 0, TOP_W, TOP_H, LIB_BG, Z_BG);
		clay_choice_panel("This game could not go on", message, back, 1, &error_cursor, NULL);
		return;
	}
	if (mode == MODE_ERROR) {
		draw_line("3DVN", 20, 20, 0.7f, COLOR_ACCENT, Z_TEXT, 0.0f);
		{
			draw_wrapped(message, 20, 70, TOP_W - 40, 0.5f, C2D_Color32(255, 140, 120, 255), Z_TEXT);
		}
		return;
	}
	if (mode == MODE_TITLE) {
		if (panel == PANEL_LOAD) {
			draw_slot_list();
		} else if (panel == PANEL_OPTIONS) {
			draw_options();
		} else if (panel == PANEL_ENDINGS) {
			draw_endings_top();
		} else if (panel == PANEL_SYNC) {
			draw_sync_top();
		} else if (panel == PANEL_GUIDE) {
			draw_guide_top();
		} else {
			draw_title_menu();
		}
		return;
	}

	if (waiting == PLAY_VIDEO && video.picture != NULL) {
		float scale = TOP_W / (float)video.picture->width;
		if (TOP_H / (float)video.picture->height < scale) {
			scale = TOP_H / (float)video.picture->height;
		}
		C2D_DrawImageAt(video.picture->image, (TOP_W - (float)video.picture->width * scale) / 2.0f,
			(TOP_H - (float)video.picture->height * scale) / 2.0f, Z_BG, NULL, scale, scale);
		return;
	}
	if (waiting == PLAY_GALLERY) {
		draw_gallery();
		return;
	}
	draw_scene();
#ifdef __ANDROID__
	draw_drawer();   /* sideways: the side panel, after a swipe in from the right edge */
#endif
	if (reader_active() && (panel == PANEL_MENU || panel == PANEL_QUIT || panel == PANEL_OPTIONS)) {
		return;   /* Reader: these are the buttons below the scene; the scene stays as it is */
	}
	if (panel == PANEL_BACKLOG) {
		draw_backlog();
	} else if (panel == PANEL_QUIT) {
		draw_quit_confirm();
	} else if (panel == PANEL_SAVE || panel == PANEL_LOAD) {
		draw_slot_list();
	} else if (panel == PANEL_MENU) {
		if (ui_one_picture()) draw_quick_menu_wide();   /* one picture: a panel at the right */
		else if (!ui_tall()) draw_game_menu();   /* a phone upright: the menu is the sheet below */
	} else if (panel == PANEL_GLOSSARY) {
		draw_glossary();
	} else if (panel == PANEL_OPTIONS) {
		draw_options();
	} else if (panel == PANEL_ENDINGS) {
		draw_endings_top();
	} else if (panel == PANEL_SYNC) {
		draw_sync_top();
	} else if (panel == PANEL_GUIDE) {
		draw_guide_top();
	} else if (ui_hidden) {
		return;
	} else if (waiting == PLAY_MENU) {
		if (!touch_layout_active()) {
			draw_choices();
		}
	} else if (waiting == PLAY_TEXT) {
		if (!bottom_text_active()) {
			draw_textbox();
		}
	} else if (display_options.nvl && nvl_page.length
		&& (waiting == PLAY_TIMER || waiting == PLAY_WAITBG)) {
		draw_textbox();
	} else if (waiting == PLAY_TIMER && say_held) {
		if (!bottom_text_active()) {
			GsEvent current = event;
			event = held_say;
			draw_textbox();
			event = current;
		}
	} else if (waiting == PLAY_END && (scene.bg[0] == '\0' || !strcmp(scene.bg, "black"))) {
		/* Only over an empty screen: games that show their own end card keep it clean. */
		draw_line("THE END", 150, 100, 0.8f, C2D_Color32(255, 255, 255, 255), Z_TEXT, 0.0f);
	}
	if (ff_blocked && panel == PANEL_NONE && waiting == PLAY_TEXT) {
		draw_line(HINT("UNREAD - press A"), TOP_W - 128, 4, 0.45f, COLOR_ACCENT, Z_HEADER_TEXT, 0.0f);
	} else if (fast_forward && panel == PANEL_NONE && waiting != PLAY_MENU && waiting != PLAY_END) {
		draw_line(">> FAST FORWARD", TOP_W - 110, 4, 0.45f, COLOR_ACCENT, Z_HEADER_TEXT, 0.0f);
	} else if (auto_mode && panel == PANEL_NONE && waiting != PLAY_END) {
		draw_auto_indicator();
	}
	if (bottom_text_active() && panel == PANEL_NONE && notice[0] != '\0') {
		/* The bottom screen is full of dialogue in this layout, so notices go here. */
		draw_line(notice, 6, 226, 0.4f, C2D_Color32(255, 200, 120, 255), Z_HEADER_TEXT, TOP_W - 12);
	}
}

/* Touch buttons of the play screen, in two columns (142 px wide each on the 3DS):
       Menu       Backlog
       Save       Load
       Hide text  Auto
       Guide      Quit        (Guide only when the game has one; Quit stays bottom right)
   Each button's action uses the strip_buttons numbering below (0-4), plus these: */
enum { ACT_GUIDE = 5, ACT_SAVE = 6, ACT_LOAD = 7 };
#define PLAY_COL_W ((BOTTOM_W - 36) / 2)
#define PLAY_COL_R (22 + PLAY_COL_W)
#define PLAY_ROW(n) (34 + (n) * 36)
static const Button play_buttons[] = {
	{14, PLAY_ROW(0), PLAY_COL_W, 32, "Menu  (X)"},
	{PLAY_COL_R, PLAY_ROW(0), PLAY_COL_W, 32, "Backlog  (L)"},
	{14, PLAY_ROW(1), PLAY_COL_W, 32, "Save"},
	{PLAY_COL_R, PLAY_ROW(1), PLAY_COL_W, 32, "Load"},
	{14, PLAY_ROW(2), PLAY_COL_W, 32, "Hide text  (B)"},
	{PLAY_COL_R, PLAY_ROW(2), PLAY_COL_W, 32, "Auto  (Y)"},
#ifdef OFF_TV
	{PLAY_COL_R, PLAY_ROW(3), PLAY_COL_W, 32, "Quit"},
#else
	{PLAY_COL_R, PLAY_ROW(3), PLAY_COL_W, 32, "Quit  (SELECT)"},
#endif
	{14, PLAY_ROW(3), PLAY_COL_W, 32, "Guide"},
};
static const int play_actions[] = {0, 1, ACT_SAVE, ACT_LOAD, 2, 4, 3, ACT_GUIDE};
#define AUTO_BUTTON 4        /* in strip_buttons */
#define PLAY_AUTO_BUTTON 5   /* in play_buttons */
#define COUNT_OF(array) (int)(sizeof(array) / sizeof((array)[0]))

static const Button *play_button_set(int *count)
{
	*count = COUNT_OF(play_buttons) - (guide_file[0] == '\0');   /* Guide is the last one */
	return play_buttons;
}
/* Slim strip along the bottom edge when the dialogue is shown on the bottom screen (Reader:
   the bottom of its taller page). */
static float strip_y(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	if (reader_active()) return (float)vn_bottom_height() - 40.0f;
#endif
	return 208.0f;
}
#define STRIP_Y strip_y()
/* Bottom-screen choice buttons in the bottom-text layout: stacked in the area above
   the strip, as tall as fits (at most 40 px each) and centred vertically. */
static int choice_buttons(Button *out)
{
	int count = event.choice_count;
	if (count <= 0) return 0;
	const float top = 8.0f, bottom = STRIP_Y - 8.0f, gap = 4.0f;
	float h = fminf(40.0f, (bottom - top - gap * (float)(count - 1)) / (float)count);
	float y = top + ((bottom - top) - (h * (float)count + gap * (float)(count - 1))) / 2.0f;
	for (int index = 0; index < count; ++index, y += h + gap) {
		out[index] = (Button){8.0f, y, BOTTOM_W - 16.0f, h, event.choices[index]};
	}
	return count;
}

static const Button strip_buttons[] = {
	/* five equal buttons across the bottom screen (64 px apart on the 3DS) */
	{4, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Menu"},
	{4 + (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Log"},
	{4 + 2 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Hide"},
	{4 + 3 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Quit"},
	{4 + 4 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Auto"},
};

/* The strip's buttons and what each does (0 Menu, 1 Log, 2 Hide, 3 Quit, 4 Auto, 5 Skip). */
#define SKIP_ACTION 8   /* 5 is Guide: an index into the panels a strip button opens */
int reader_skip;   /* Reader: fast-forward on until a choice or this is tapped again */
static int strip_set(Button *out, int *actions)
{
	if (!reader_active()) {
		for (int i = 0; i < COUNT_OF(strip_buttons); ++i) {
			out[i] = strip_buttons[i];
			actions[i] = i;
		}
		return COUNT_OF(strip_buttons);
	}
	static const char *labels[] = {">> Skip", "Auto", "Log", "Guide", "Menu"};
	static const int does[] = {SKIP_ACTION, AUTO_BUTTON, 1, 5, 0};
	int count = 0;
	for (int i = 0; i < 5; ++i) {
		if (does[i] == 5 && guide_file[0] == '\0') continue;   /* a game without a guide */
		out[count] = (Button){0, 0, 0, 0, labels[i]};
		actions[count++] = does[i];
	}
	const float y = strip_y() + 4.0f, w = (BOTTOM_W - 4.0f) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = 4.0f + (float)i * w;
		out[i].y = y;
		out[i].w = w - 4.0f;
		out[i].h = 32.0f;
	}
	return count;
}

#ifdef __ANDROID__
/* Sideways on a phone: a side panel with the Reader strip's buttons and Save / Load, opened by
   a swipe in from the right edge (sdl_compat), closed by a tap outside it or Back. */
static int drawer_open;
static float drawer_shown;   /* 0 hidden .. 1 out: it slides */
#define DRAWER_W 100.0f

static int drawer_buttons(Button *out, int *actions)
{
	static const char *labels[] = {">> Skip", "Auto", "Log", "Guide", "Save", "Load", "Menu"};
	static const int does[] = {SKIP_ACTION, AUTO_BUTTON, 1, 5, 6, 7, 0};
	int count = 0;
	for (int i = 0; i < 7; ++i) {
		if (does[i] == 5 && guide_file[0] == '\0') continue;
		out[count] = (Button){0, 0, 0, 0, labels[i]};
		actions[count++] = does[i];
	}
	const float x = TOP_W - DRAWER_W * drawer_shown + 8.0f, gap = 5.0f;
	const float h = (TOP_H - 16.0f - gap * (float)(count - 1)) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = x;
		out[i].y = 8.0f + (float)i * (h + gap);
		out[i].w = DRAWER_W - 16.0f;
		out[i].h = h;
	}
	return count;
}

static void draw_drawer(void)
{
	float target = drawer_open ? 1.0f : 0.0f;
	drawer_shown += (target - drawer_shown) * 0.35f;
	if (fabsf(target - drawer_shown) < 0.01f) drawer_shown = target;
	if (drawer_shown <= 0.0f) return;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)(90.0f * drawer_shown)), Z_HEADER - 0.02f);
	rect(TOP_W - DRAWER_W * drawer_shown, 0, DRAWER_W, TOP_H, theme_panel(240), Z_HEADER - 0.01f);
	rect(TOP_W - DRAWER_W * drawer_shown, 0, 2.0f, TOP_H, theme_accent(), Z_HEADER);
	Button buttons[8];
	int actions[8];
	int count = drawer_buttons(buttons, actions);
	for (int i = 0; i < count; ++i) {
		int on = (actions[i] == AUTO_BUTTON && auto_mode) || (actions[i] == SKIP_ACTION && reader_skip);
		draw_panel(on ? IMG_ITEM_SEL : IMG_ITEM, buttons[i].x, buttons[i].y, buttons[i].w, buttons[i].h,
			on ? theme_accent() : theme_item(), Z_HEADER);
		draw_line(buttons[i].label, buttons[i].x + 10.0f, buttons[i].y + buttons[i].h / 2.0f - 8.0f, 0.46f,
			on ? theme_dark_text() : theme_text(), Z_HEADER_TEXT, buttons[i].w - 14.0f);
	}
}

/* Drawer open: a tap on a button does it, elsewhere (or Back) closes the panel. */
static void drawer_input(u32 down)
{
	if (down & (KEY_B | KEY_X)) {
		drawer_open = 0;
		return;
	}
	float mx, my;
	int moved, clicked;
	int over = vn_mouse_top(&mx, &my, &moved, &clicked);
	if (!clicked) return;
	Button buttons[8];
	int actions[8];
	int count = drawer_buttons(buttons, actions);
	drawer_open = 0;
	for (int i = 0; over && i < count; ++i) {
		const Button *b = &buttons[i];
		if (mx < b->x || my < b->y || mx >= b->x + b->w || my >= b->y + b->h) continue;
		static const Panel opens[] = {PANEL_MENU, PANEL_BACKLOG, PANEL_NONE, PANEL_QUIT, PANEL_NONE,
			PANEL_GUIDE, PANEL_SAVE, PANEL_LOAD};
		if (actions[i] == SKIP_ACTION) {
			reader_skip = !reader_skip;
		} else if (actions[i] == AUTO_BUTTON) {
			auto_mode = !auto_mode;
			auto_wait = 0.0f;
		} else {
			open_panel(opens[actions[i]]);
		}
		break;
	}
}
#endif

void draw_button_box(const Button *button, int selected)
{
	int skinned = ui_image(selected ? IMG_ITEM_SEL : IMG_ITEM) != NULL;
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, button->x, button->y, button->w, button->h,
		selected ? theme_accent() : theme_item(), Z_BOX);
	draw_centered(button->label, button->x, button->y, button->w, button->h, 0.55f,
		selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT);
}

static void draw_strip_button(const Button *button, int selected)
{
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, button->x, button->y, button->w, button->h,
		selected ? theme_accent() : theme_item(), Z_BOX);
	float previous_scale = measure_scale;
	measure_scale = 0.45f;
	float width = measure_text(button->label, strlen(button->label), NULL);
	measure_scale = previous_scale;
	draw_line(button->label, button->x + (button->w - width) / 2.0f, button->y + 6.0f, 0.45f,
		selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_TEXT, 0.0f);
}

/* Choices as touch buttons on the bottom screen (both touch layouts). */
static void draw_choice_buttons(void)
{
	Button buttons[GS_MAX_CHOICES];
	int count = choice_buttons(buttons);
	for (int index = 0; index < count; ++index) {
		const Button *b = &buttons[index];
		int selected = index == menu_cursor;
		int skinned = ui_image(selected ? IMG_CHOICE_SEL : IMG_CHOICE) != NULL;
		draw_panel(selected ? IMG_CHOICE_SEL : IMG_CHOICE, b->x, b->y, b->w, b->h,
			selected ? theme_accent() : skinned ? theme_item() : lighten(theme_item(), 18), Z_BOX + 0.01f);
		float scale = fminf(0.5f, b->h / 44.0f);
		draw_centered(b->label, b->x, b->y, b->w, b->h, scale,
			selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT);
	}
}

/* Bottom screen in the "Top, choices below" layout: a control panel above the strip. */
static void draw_bottom_controls(void)
{
	const float bh = STRIP_Y - 4.0f;
	rect(0, 0, BOTTOM_W, bh, theme_panel(235), Z_BOX);
	rect(0, bh - 2.0f, BOTTOM_W, 2.0f, theme_accent(), Z_BOX);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (waiting == PLAY_MENU && !ui_hidden) {
		draw_choice_buttons();
		return;
	}
	draw_line(config.title[0] != '\0' ? config.title : game_name, 12, 10, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 24);
	{
		char status[48];
		status_text(status, sizeof(status));
		draw_line(status, 12, 106, 0.42f, theme_text(), Z_TEXT, 0.0f);
	}
	draw_line(ui_hidden ? HINT("Text hidden - tap or press A") : HINT("Tap here or press A: next line"),
		12, 44, 0.45f, theme_text(), Z_TEXT, BOTTOM_W - 24);
	draw_line(HINT("Hold R: fast-forward      Y: auto"), 12, 66, 0.42f, dim, Z_TEXT, BOTTOM_W - 24);
	draw_line("Choices appear here as buttons", 12, 86, 0.42f, dim, Z_TEXT, BOTTOM_W - 24);
	if (notice[0] != '\0') {
		draw_line(notice, 12, bh - 24.0f, 0.42f, C2D_Color32(255, 200, 120, 255), Z_TEXT, BOTTOM_W - 24);
	}
}

/* Reader just came on (the phone turned upright): the page still holds what it gathered the
   last time. Start it again from the recent lines in the backlog, as many as fit, ending with
   the current one. */
static int page_rebuild_pending;

static void reader_page_line(const char *speaker, const char *text)
{
	char prefix[GS_NAME_LEN + 3] = "";
	if (speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", speaker);
	if (nvl_page.length > 0 && text[0] != '\n') nvl_page_append_dialogue(&nvl_page, NULL, 0, "\n", 1);
	nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix), text, strlen(text));
}

static void rebuild_reader_page(float width, float height, float scale)
{
	page_rebuild_pending = 0;
	nvl_page_clear(&nvl_page);
	nvl_break_pending = 0;
	if (waiting != PLAY_TEXT || backlog.count <= 0) return;
	nvl_box_width = width;   /* the page's box, for nvl_next_fits */
	nvl_box_height = height;
	nvl_box_scale = scale;
	char prefix[GS_NAME_LEN + 3] = "";
	if (event.speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
	int older = backlog.count - 1;   /* the backlog's newest entry is the current line */
	if (older > 24) older = 24;
	for (int k = older; k >= 0; --k) {
		nvl_page_clear(&nvl_page);
		for (int age = k; age >= 1; --age) {
			const BacklogEntry *entry = &backlog.entries[backlog_slot(age)];
			reader_page_line(entry->speaker, entry->text);
		}
		if (k == 0 || nvl_next_fits(prefix, event.text)) break;
	}
	reader_page_line(event.speaker, event.text);
}

/* Dialogue panel filling the bottom screen above the button strip (bottom-text layout). */
static void draw_bottom_dialogue(void)
{
	GameConfig defaults;
	config_defaults(&defaults);
	int custom = display_options_use_custom(&display_options, current_textbox_available());
	const int *n = custom ? config.num : defaults.num;
	const float bw = BOTTOM_W, bh = STRIP_Y - 4.0f;
	u32 fill = custom && config.has_panel ? rgb_color(config.panel, 235) : C2D_Color32(8, 14, 20, 235);
	rect(0, 0, bw, bh, fill, Z_BOX);
	rect(0, bh - 2.0f, bw, 2.0f, custom ? theme_accent() : COLOR_ACCENT, Z_BOX);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (ui_hidden) {
		draw_line(HINT("Text hidden - press B or A"), 12, 12, 0.45f, dim, Z_TEXT, 0.0f);
		return;
	}
	if (waiting == PLAY_MENU) {
		draw_choice_buttons();
		(void)dim;
		return;
	}
	if (reader_active()) {   /* the page: lines gather downwards, as in NVL, in large type */
		float page_scale = (float)n[NUM_TEXT_SIZE] / 100.0f * 1.22f;   /* about as large as a reading app */
		if (page_rebuild_pending) rebuild_reader_page(bw - 28.0f, bh - 20.0f, page_scale);
		if (waiting == PLAY_TEXT || (nvl_page.length && (waiting == PLAY_TIMER || waiting == PLAY_WAITBG))) {
			u32 page_color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
			draw_nvl_page(14.0f, 12.0f, bw - 28.0f, bh - 20.0f, page_scale, page_color);
		}
		return;
	}
	if (waiting != PLAY_TEXT) {
		return;
	}
	float face_inset = 0.0f;
	for (int index = 0; index < MAX_SPRITES; ++index) {
		const Sprite *sprite = &scene.sprites[index];
		if (!sprite->active || strcmp(sprite->pos, "face") != 0 || sprite->alpha <= 0.0f) continue;
		Picture *picture = get_picture("sprites", sprite->asset);
		if (picture == NULL) continue;
		float scale = fminf(1.0f, fminf(76.0f / (float)picture->width, 96.0f / (float)picture->height));
		C2D_ImageTint tint;
		C2D_AlphaImageTint(&tint, sprite->alpha);
		C2D_DrawImageAt(picture->image, 8.0f, 8.0f, Z_BOX + 0.03f, &tint, scale, scale);
		face_inset = fmaxf(face_inset, (float)picture->width * scale + 16.0f);
	}
	int named = event.speaker[0] != '\0';
	float text_x = fmaxf(12.0f, face_inset);
	if (named) {
		draw_line(event.speaker, text_x, 8.0f, (float)n[NUM_NAME_SIZE] / 100.0f * 1.1f,
			event.color != 0 || custom ? speaker_color(event.color) : COLOR_ACCENT, Z_TEXT, 0.0f);
	}
	float text_y = named ? 34.0f : 12.0f;
	float width = bw - text_x - 12.0f;
	float scale = (float)n[NUM_TEXT_SIZE] / 100.0f * 1.15f;
	u32 color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
	char shown[GS_TEXT_LEN + 64];
	size_t length = utf8_prefix(event.text, (size_t)chars_shown);
	const char *full = event.text;
	size_t visible = length;
	while (*full == '\n' || *full == '\r') {
		++full;
		if (visible > 0) --visible;
	}
	scale = fit_text_scale(event.text, width, bh - text_y - 6.0f, scale);
#ifdef VN_SDL
	/* lay out the whole line once; draw_text_reveal shows the typed part smoothly */
	reveal_with_breaks(full, strlen(full), width, scale, shown, sizeof(shown));
	float reveal = chars_shown - (float)(full - event.text);
	(void)visible;
#else
	reveal_with_breaks(full, visible, width, scale, shown, sizeof(shown));
#endif
	const char *visible_text = shown;
	Picture *advance = advance_available ? ui_image(IMG_ADVANCE) : NULL;
	float draw_width = width * REWRAP_SLACK;   /* see draw_textbox */
#ifdef VN_SDL
	if (advance != NULL && event.text[length] == '\0') {
		draw_dialogue_with_advance(visible_text, text_x, text_y, draw_width, scale, color, advance, 1);
	} else {
		draw_text_reveal(visible_text, text_x, text_y, scale, color, reveal);
	}
#else
	if (advance != NULL) {
		draw_dialogue_with_advance(visible_text, text_x, text_y, draw_width, scale, color,
			advance, event.text[length] == '\0');
	} else {
		draw_wrapped(visible_text, text_x, text_y, draw_width, scale, color, Z_TEXT);
	}
#endif
}

static void draw_bottom(C3D_RenderTarget *target)
{
	C2D_TargetClear(target, C2D_Color32(15, 26, 34, 255));   /* Ocean slate (3DVN's own screens) */
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	const u32 white = C2D_Color32(235, 235, 235, 255);

	if (mode == MODE_SELECT && ui_tall()) {
		draw_library_bottom();
		return;
	}
	if (mode == MODE_SELECT) {
		const float pitch = select_pitch(), top = select_top();
		const float row_scale = pitch > 28.0f ? 0.6f : 0.45f;
		/* a notice ("Press Exit again to quit 3DVN") takes the heading's place */
		draw_line(notice[0] != '\0' ? notice : "Choose a game", 14, game_count > 0 ? menu_header_y(top) : 6.0f,
			pitch > 28.0f ? 0.65f : 0.55f,
			COLOR_ACCENT, Z_TEXT, BOTTOM_W - 28);
		if (game_count == 0) {
			draw_wrapped("No games found. Put each game in sd:/3ds/3dvn/games/NAME/ with a main.3vs script.",
				14, 40, BOTTOM_W - 28, 0.45f, dim, Z_TEXT);
		}
		int first = select_cursor >= SELECT_ROWS ? select_cursor - SELECT_ROWS + 1 : 0;
		for (int index = first; index < game_count && index < first + SELECT_ROWS; ++index) {
			int selected = index == select_cursor && !list_extra_focus;
			float y = top + (float)(index - first) * pitch;
			round_rect(14, y, BOTTOM_W - 28, pitch - 4.0f, 8.0f,
				selected ? COLOR_ACCENT : C2D_Color32(30, 47, 58, 255), Z_BOX);
			draw_line(game_titles[index][0] ? game_titles[index] : game_names[index], 22,
				y + (pitch - 4.0f) / 2.0f - 30.0f * row_scale / 2.0f, row_scale,
				selected ? C2D_Color32(10, 16, 18, 255) : C2D_Color32(220, 230, 225, 255),
				Z_TEXT, BOTTOM_W - 44);
		}
		/* A tappable Exit button (the same as START) */
		draw_panel(IMG_ITEM, 14, SELECT_EXIT_Y, BOTTOM_W - 28, 30,
			list_extra_focus ? COLOR_ACCENT : C2D_Color32(40, 62, 66, 255), Z_BOX);
		draw_line("Exit", 26, SELECT_EXIT_Y + 6, 0.5f,
			list_extra_focus ? C2D_Color32(10, 16, 18, 255) : C2D_Color32(220, 230, 225, 255), Z_TEXT, 0.0f);
		return;
	}
	if (mode == MODE_ERROR) {
		draw_line("Script error", 14, 6, 0.55f, C2D_Color32(255, 140, 120, 255), Z_TEXT, 0.0f);
		draw_wrapped(message, 14, 34, BOTTOM_W - 28, 0.45f, white, Z_TEXT);
		draw_line(extras_mode ? HINT("B return to title") : HINT("B back to list"),
			14, 224, 0.4f, dim, Z_TEXT, 0.0f);
		return;
	}
	if (panel == PANEL_ENDINGS && (mode == MODE_TITLE || mode == MODE_PLAY)) {
		if (ui_tall()) draw_endings_clay(0);   /* a phone upright: the Clay checklist */
		else draw_endings_list(0.0f, BOTTOM_W, 1);
		return;
	}
	if (panel == PANEL_SYNC && (mode == MODE_TITLE || mode == MODE_PLAY)) {
		draw_sync_bottom();
		return;
	}
	if (panel == PANEL_GUIDE && (mode == MODE_TITLE || mode == MODE_PLAY)) {
		draw_guide();
		return;
	}
	if (panel == PANEL_OPTIONS && (mode == MODE_TITLE || mode == MODE_PLAY) && ui_tall()) {
		draw_options_clay(BOTTOM_W, lower_h(), 0);
		return;
	}
	if (panel == PANEL_OPTIONS && (mode == MODE_TITLE || mode == MODE_PLAY)) {
		const char *labels[OPTION_ROWS];
		int count = option_touch_labels(labels);
		/* The header doubles as the place for "Options saved" etc., so nothing overlaps the rows. */
		draw_touch_list(notice[0] != '\0' ? notice : HINT("Options  (tap to change)"), labels, count,
			panel_cursor - option_first(), "Back");
		draw_touch_scrollbar(option_first(), OPTION_VISIBLE, option_rows());
		return;
	}
	if (panel == PANEL_QUIT && mode == MODE_PLAY) {
		const char *labels[4];
		int actions[4];
		int count = quit_choices(labels, actions);
		if (ui_tall()) {   /* a phone upright: the card, as on one picture */
			labels[count] = "No, keep playing";
			clay_choice_card(1, "Quit?", "Unsaved progress will be lost.", labels, count + 1,
				list_extra_focus ? count : panel_cursor, NULL, NULL);
			return;
		}
		draw_touch_list("Quit? Unsaved progress is lost.", labels, count, panel_cursor, "No, keep playing");
		return;
	}
	if (mode == MODE_TITLE && panel == PANEL_LOAD) {
		draw_slot_panel();
		return;
	}
	if (mode == MODE_TITLE && panel == PANEL_NONE) {
		const char *labels[8];
		int count = title_touch_labels(labels);
		/* a notice takes the heading's place (a long title list leaves no room below it) */
		draw_touch_list(notice[0] != '\0' ? notice : config.title[0] != '\0' ? config.title : game_name,
			labels, count, title_cursor, "Game list");
		return;
	}
	if (mode == MODE_TITLE) {
		draw_line(config.title[0] != '\0' ? config.title : game_name,
			14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		draw_line(panel == PANEL_NONE ? HINT("A select   D-pad choose   B game list")
			: "Title menu panel on the top screen",
			14, 40, 0.45f, dim, Z_TEXT, BOTTOM_W - 28);
		if (notice[0] != '\0') {
			draw_line(notice, 14, 212, 0.45f, C2D_Color32(255, 200, 120, 255), Z_TEXT, BOTTOM_W - 28);
		}
		return;
	}

	Picture *backdrop = ui_image(IMG_BOTTOM_BG);
	if (backdrop != NULL) {
		C2D_DrawImageAt(backdrop->image, 0, 0, Z_BG, NULL, BOTTOM_W / (float)backdrop->width,
			TOP_H / (float)backdrop->height);
	}
	if (waiting == PLAY_VIDEO) {
		draw_line("Playing video", 14, 6, 0.55f, theme_accent(), Z_TEXT, 0.0f);
		draw_line(video.skippable ? "A or touch: skip" : "Please wait", 14, 40, 0.45f, dim, Z_TEXT, 0.0f);
		return;
	}
	if (waiting == PLAY_GALLERY) {
		draw_line("CG Gallery", 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		draw_line(gallery_detail ? HINT("Left/Right browse  A grid") : HINT("D-pad choose  A preview"),
			14, 40, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
		draw_line(HINT("B back / exit"), 14, 58, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
		return;
	}

	if (panel == PANEL_MENU && ui_tall()) {
		draw_quick_menu(menu_cursor_item);
		return;
	}
	if (panel == PANEL_MENU) {
		const char *labels[LABEL_COUNT];
		int count = menu_touch_labels(labels);
		draw_touch_list(config.menu_title[0] != '\0' ? config.menu_title : "Menu", labels, count,
			menu_cursor_item, "Close");
		return;
	}
	if (panel == PANEL_BACKLOG) {
		draw_backlog_touch();
		return;
	}
	if (panel == PANEL_SAVE || panel == PANEL_LOAD) {
		draw_slot_panel();
		return;
	}
	if (panel != PANEL_NONE) {
		draw_line(config.title[0] != '\0' ? config.title : game_name, 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		draw_line("Menu is on the top screen", 14, 40, 0.45f, dim, Z_TEXT, 0.0f);
		if (notice[0] != '\0') {
			draw_line(notice, 14, 212, 0.45f, C2D_Color32(255, 200, 120, 255), Z_TEXT, BOTTOM_W - 28);
		}
		return;
	}

	if (touch_layout_active()) {
		if (bottom_text_active()) {
			GsEvent current = event;
			if (waiting == PLAY_TIMER && say_held) event = held_say;
			draw_bottom_dialogue();
			event = current;
		} else {
			draw_bottom_controls();
		}
		Button strip[8];
		int strip_actions[8];
		int strip_count = strip_set(strip, strip_actions);
		if (reader_active()) {   /* the reading bar: icon and label, an accent pill for what is on */
			float top = strip_y();
			rect(0, top, BOTTOM_W, lower_h() - top, UI_SHEET, Z_BOX - 0.01f);
			rect(0, top, BOTTOM_W, 1.0f, UI_HAIRLINE, Z_BOX - 0.005f);
		}
		for (int index = 0; index < strip_count; ++index) {
			int on = (strip_actions[index] == AUTO_BUTTON && auto_mode)
				|| (strip_actions[index] == SKIP_ACTION && reader_skip);
			if (!reader_active()) {
				draw_strip_button(&strip[index], on);
				continue;
			}
			const Button *b = &strip[index];
			int action = strip_actions[index];
			int icon = action == SKIP_ACTION ? ICON_SKIP : action == AUTO_BUTTON ? ICON_AUTO
				: action == 1 ? LABEL_BACKLOG : action == 5 ? LABEL_GUIDE : ICON_MENU;
			const char *label = action == SKIP_ACTION ? "Skip" : b->label;
			if (on) round_rect(b->x + 2.0f, b->y + 2.0f, b->w - 4.0f, b->h - 4.0f, (b->h - 4.0f) / 2.0f, LIB_ACCENT, Z_BOX);
			u32 ink = on ? LIB_ON_ACCENT : LIB_TEXT;
			float previous = measure_scale;
			measure_scale = 0.42f;
			float lw = measure_text(label, strlen(label), NULL);
			measure_scale = previous;
			float group = 20.0f + 5.0f + lw, gx = b->x + (b->w - group) / 2.0f;
			draw_menu_icon(icon, gx + 10.0f, b->y + b->h / 2.0f, ink, Z_TEXT);
			draw_line(label, gx + 25.0f, b->y + b->h / 2.0f - 7.5f, 0.42f, ink, Z_TEXT, 0.0f);
		}
		return;
	}
	if (waiting == PLAY_MENU && !ui_hidden && event.choice_count > 0) {
		/* Choices (story choices, chapter select) also as touch buttons here, in sync
		   with the list on the top screen. */
		draw_choice_buttons();
		draw_line(HINT("Tap a choice, or D-pad + A"), 14, 216, 0.42f, dim, Z_TEXT, 0.0f);
		return;
	}
	draw_line(config.title[0] != '\0' ? config.title : game_name, 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
	{
		char status[48];
		status_text(status, sizeof(status));
		draw_line(status, 14, 208, 0.42f, theme_text(), Z_TEXT, 0.0f);
	}
	int button_count;
	const Button *buttons = play_button_set(&button_count);
	for (int index = 0; index < button_count; ++index) {
		draw_button_box(&buttons[index], index == PLAY_AUTO_BUTTON && auto_mode);
	}
#ifdef __ANDROID__
	draw_line(waiting == PLAY_MENU ? HINT("Tap a choice") : HINT("Tap the top screen: next line"),
#else
	draw_line(waiting == PLAY_MENU ? HINT("D-pad choose   A confirm") : HINT("A next   Y auto   Hold R fast-forward"),
#endif
		14, 180, 0.42f, dim, Z_TEXT, 0.0f);
#ifdef __ANDROID__
	draw_line(ui_hidden ? HINT("Text hidden - tap to show it") : HINT(START_HINT), 14, 194, 0.42f, dim, Z_TEXT, 0.0f);
#else
	draw_line(ui_hidden ? "Text hidden - press B or A" : START_HINT, 14, 194, 0.42f, dim, Z_TEXT, 0.0f);
#endif
	if (notice[0] != '\0') {   /* over the playtime line */
		rect(0, 206, BOTTOM_W, 18, config.has_bg ? rgb_color(config.bg, 255) : C2D_Color32(17, 29, 34, 255), Z_TEXT + 0.01f);
		draw_line(notice, 14, 208, 0.42f, C2D_Color32(255, 200, 120, 255), Z_TEXT + 0.02f, BOTTOM_W - 28);
	}
}

/* ---------- input ---------- */

void leave_game(void)
{
	esync_launch_at = 0;   /* a Play that has not started the engine yet */
	if (onscripter_game) {
		onscripter_game = 0;
		ending_count = 0;
		config_defaults(&config);
		scan_games();
		panel = PANEL_NONE;
		mode = MODE_SELECT;
		return;
	}
	if (kirikiri_game) {
		kirikiri_game = 0;
		free(kirikiri_system_save);
		kirikiri_system_save = NULL;
		ending_count = 0;
		config_defaults(&config);
		scan_games();
		panel = PANEL_NONE;
		mode = MODE_SELECT;
		return;
	}
	resume_checkpoint(1);
	autosync_finish();
	read_save();
	playtime_save();
	extras_mode = 0;
	extras_available = 0;
	auto_mode = 0;
	audio_stop_music(0.0f);
	audio_stop_sfx();
	scene.music[0] = '\0';
	gs_free(program);
	program = NULL;
	clear_cache();
	clear_bgloop();
	config_defaults(&config);
	set_game_font("");
	scan_games();
	panel = PANEL_NONE;
	mode = MODE_SELECT;
}

void open_panel(Panel which)
{
	slot_delete_mode = 0;
	slot_deleting = -1;
	panel_return = panel == PANEL_MENU ? PANEL_MENU : PANEL_NONE;
	panel = which;
	ui_hidden = 0;
	if (which == PANEL_MENU) {
		quick_focus = 2;   /* the quick menu: its first tile */
		menu_count = 0;
		static const int order[] = {LABEL_SAVE, LABEL_LOAD, LABEL_BACKLOG, LABEL_GLOSSARY,
			LABEL_ENDINGS, LABEL_GUIDE, LABEL_SYNC, LABEL_OPTIONS, LABEL_QUIT};
		for (int i = 0; i < LABEL_COUNT; ++i) {
			int item = order[i];
			if ((item == LABEL_GLOSSARY && glossary.count == 0) || (item == LABEL_ENDINGS && ending_count == 0)
				|| (item == LABEL_GUIDE && guide_file[0] == '\0')) {
				continue;
			}
			menu_items[menu_count++] = item;
		}
		menu_cursor_item = 0;
	} else if (which == PANEL_BACKLOG) {
		backlog_view = 0;
	} else if (which == PANEL_QUIT) {
#ifdef __PSP__
		if (mode == MODE_PLAY && psp_ask_quit()) return;
#endif
		panel_cursor = 0;
	} else if (which == PANEL_ENDINGS) {
		ending_top = 0;
	} else if (which == PANEL_SYNC) {
		sync_open();
	} else if (which == PANEL_GUIDE) {
		guide_drag = 0;
		if (!guide_load()) {
			panel = panel_return;
			panel_return = PANEL_NONE;
		}
	} else if (which == PANEL_SAVE || which == PANEL_LOAD) {
		refresh_slots();
		panel_cursor = last_slot;
		saves_place = 1;   /* Saves with Clay: its row second */
	} else if (which == PANEL_GLOSSARY) {
		panel_cursor = 0;
		gloss_visible_count = glossary_visible_indices(&glossary, &state, gloss_indices);
		gloss_layout_for = -1;
		gloss_detail = 0;
		gloss_scroll = 0;
	} else if (which == PANEL_OPTIONS) {
		panel_cursor = 0;
		opt_focus = 0;
		opt_scroll = 0.0f;
	}
}

/* Goes back to the menu if the panel was opened from it, otherwise back to the game. */
void close_panel(void)
{
	int play = panel == PANEL_SYNC && esync_then_play;   /* the sync before Play (an engine) is over */
	slot_delete_mode = 0;
	slot_deleting = -1;
	panel = panel_return;
	panel_return = PANEL_NONE;
	if (play) {
		esync_then_play = 0;
		if (sync_step == SYNC_DONE) snprintf(notice, sizeof(notice), "%.90s", sync_message);
		esync_launch();
	}
}

void choose_menu_item(int index)
{
	switch (menu_items[index]) {
	case LABEL_SAVE: open_panel(PANEL_SAVE); break;
	case LABEL_LOAD: open_panel(PANEL_LOAD); break;
	case LABEL_BACKLOG: open_panel(PANEL_BACKLOG); break;
	case LABEL_GLOSSARY: open_panel(PANEL_GLOSSARY); break;
	case LABEL_OPTIONS: open_panel(PANEL_OPTIONS); break;
	case LABEL_ENDINGS: open_panel(PANEL_ENDINGS); break;
	case LABEL_GUIDE: open_panel(PANEL_GUIDE); break;
	case LABEL_SYNC: open_panel(PANEL_SYNC); break;
	default: open_panel(PANEL_QUIT); break;
	}
}

static void handle_panel_input(u32 down, u32 repeat)
{
	switch (panel) {
	case PANEL_MENU: {
		if (!ui_two_screens()) {
			quick_menu_input(down, repeat);
			break;
		}
		if (list_extra_chosen(down)) {
			close_panel();
			break;
		}
		list_nav_grid(&menu_cursor_item, menu_count, repeat);
		if (down & KEY_A) {
			choose_menu_item(menu_cursor_item);
		} else if (down & (KEY_B | KEY_X)) {
			close_panel();
		} else if (down & KEY_TOUCH) {
			touchPosition touch;
			hidTouchRead(&touch);
			const char *labels[LABEL_COUNT];
			Button buttons[LABEL_COUNT + 2];
			int count = menu_touch_labels(labels);
			int hit = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Close"), &touch);
			if (hit >= 0 && hit < count) {
				menu_cursor_item = hit;
				choose_menu_item(hit);
			} else if (hit == count) {
				close_panel();
			}
		}
		break;
	}
	case PANEL_ENDINGS:
		endings_input(down, repeat);
		break;
	case PANEL_SYNC:
		sync_input(down, repeat);
		break;
	case PANEL_GUIDE:
		guide_input(down, repeat);
		break;
	case PANEL_GLOSSARY: {
		if (down & (KEY_B | KEY_X)) {
			if (gloss_detail) {
				gloss_detail = 0;
			} else {
				close_panel();
			}
			break;
		}
		if (gloss_detail) {
			if ((repeat & KEY_DUP) && gloss_scroll > 0) {
				--gloss_scroll;
			}
			if ((repeat & KEY_DDOWN) && gloss_scroll + GLOSSARY_VISIBLE_LINES < gloss_line_count) {
				++gloss_scroll;
			}
			break;
		}
		if (gloss_visible_count == 0) {
			break;
		}
		if (repeat & KEY_DDOWN) {
			panel_cursor = (panel_cursor + 1) % gloss_visible_count;
		}
		if (repeat & KEY_DUP) {
			panel_cursor = (panel_cursor + gloss_visible_count - 1) % gloss_visible_count;
		}
		if (down & KEY_A) {
			gloss_detail = 1;
			gloss_scroll = 0;
		}
		break;
	}
	case PANEL_OPTIONS: {
		if (!ui_two_screens()) {
			options_clay_input(down, repeat);
			break;
		}
		if (down & (KEY_B | KEY_X)) {
			close_panel();
			break;
		}
		if (list_extra_chosen(down)) {
			close_panel();
			break;
		}
		list_nav(&panel_cursor, option_rows(), repeat);
		int is_volume = volume_field(&display_options, option_id(panel_cursor)) != NULL;
		u32 sideways = is_volume ? repeat : down;   /* hold Left/Right to slide a volume */
		if (list_extra_focus) {
			sideways &= ~(u32)(KEY_DLEFT | KEY_DRIGHT);   /* on the Back button */
		}
		if (down & KEY_A) {
			toggle_display_option(1);
		} else if (sideways & KEY_DRIGHT) {
			toggle_display_option_ex(1, !is_volume);
		} else if (sideways & KEY_DLEFT) {
			toggle_display_option_ex(-1, !is_volume);
		} else {
			const char *labels[OPTION_ROWS];
			Button buttons[OPTION_ROWS + 1];
			int count = option_touch_labels(labels);
			if (ui_tall()) touch_list_top = 80.0f;   /* below a heading */
			int total = touch_list_buttons(buttons, labels, count, "Back");
			touch_list_top = 34.0f;
			int rows;
			touchPosition touch;
			int tapped = list_touch(down, button_pitch(buttons, count), &rows, &touch);
			if (rows != 0) {
				option_first();
				scroll_list_window(&option_top, &panel_cursor, OPTION_VISIBLE, option_rows(), rows);
			}
			int hit = tapped ? hit_button(buttons, total, &touch) : -1;
			if (hit >= 0 && hit < count) {
				panel_cursor = option_first() + hit;
				if (volume_field(&display_options, option_id(panel_cursor)) != NULL) {
					/* left half turns down, right half turns up */
					toggle_display_option_ex(touch.px < buttons[hit].x + buttons[hit].w / 2.0f ? -1 : 1, 0);
				} else {
					toggle_display_option(1);
				}
			} else if (hit == count) {
				close_panel();
			}
		}
		break;
	}
	case PANEL_BACKLOG: {
		if (repeat & KEY_DUP) {
			scroll_backlog(1);
		}
		if (repeat & KEY_DDOWN) {
			scroll_backlog(-1);
		}
		if (repeat & KEY_DRIGHT) {
			scroll_backlog(-5);
		}
		if (repeat & KEY_DLEFT) {
			scroll_backlog(5);
		}
		if (!ui_two_screens()) backlog_clay_input(down, hidKeysHeld());
		else backlog_touch_input(down, hidKeysHeld());
		if (down & (KEY_B | KEY_L)) {
			close_panel();
		}
		break;
	}
	case PANEL_SAVE:
	case PANEL_LOAD: {
		if (!ui_two_screens()) {   /* a phone upright, one picture: the Clay layout */
			saves_clay_input(down, repeat);
			break;
		}
		if (slot_deleting >= 0) {   /* "Delete save N?" waits: A / Delete yes, B / Cancel no */
			int yes = (down & KEY_A) != 0, no = (down & (KEY_B | KEY_Y)) != 0;
			if (down & KEY_TOUCH) {
				touchPosition touch;
				hidTouchRead(&touch);
				const char *labels[SAVE_SLOTS];
				Button buttons[SAVE_SLOTS + 2];
				int slot_count;
				int hit = hit_button(buttons, slot_panel_buttons(buttons, labels, &slot_count), &touch);
				yes = hit == 0;
				no = hit == 1;
			}
			if (yes) delete_slot(slot_deleting);
			if (yes || no) slot_deleting = -1;
			break;
		}
		if (down & KEY_B) {
			if (slot_delete_mode) {
				slot_delete_mode = 0;
				break;
			}
			close_panel();
			break;
		}
		if ((down & KEY_Y) && slots[panel_cursor].used) {
			slot_deleting = panel_cursor;
			break;
		}
		if (list_extra_chosen(down)) {
			close_panel();
			break;
		}
		list_nav(&panel_cursor, SAVE_SLOTS, repeat);
		if (down & KEY_A) {
			confirm_slot();
		} else {
			const char *labels[SAVE_SLOTS];
			Button buttons[SAVE_SLOTS + 2];
			int count;
			int total = slot_panel_buttons(buttons, labels, &count);
			int rows;
			touchPosition touch;
			int tapped = list_touch(down, button_pitch(buttons, count), &rows, &touch);
			if (rows != 0) {
				slot_first();
				scroll_list_window(&slot_top, &panel_cursor, SLOT_VISIBLE, SAVE_SLOTS, rows);
			}
			int hit = tapped ? hit_button(buttons, total, &touch) : -1;
			if (hit >= 0 && hit < count) {
				panel_cursor = slot_first() + hit;
				if (!slot_delete_mode) {
					confirm_slot();
				} else if (slots[panel_cursor].used) {
					slot_delete_mode = 0;
					slot_deleting = panel_cursor;
				} else {
					snprintf(notice, sizeof(notice), "Save %d is empty", panel_cursor + 1);
				}
			} else if (hit == count) {
				slot_delete_mode = !slot_delete_mode;
			} else if (hit == count + 1) {
				close_panel();
			}
		}
		break;
	}
	case PANEL_QUIT: {
		const char *labels[4];
		int actions[4];
		int count = quit_choices(labels, actions);
		if (panel_cursor < 0 || panel_cursor >= count) panel_cursor = 0;
		if (list_extra_chosen(down)) {
			close_panel();   /* No, keep playing */
			break;
		}
		list_nav(&panel_cursor, count, repeat);
		if (down & KEY_A) {
			choose_quit(actions[panel_cursor]);
		} else if (down & KEY_B) {
			close_panel();
		} else if (down & KEY_TOUCH) {
			touchPosition touch;
			hidTouchRead(&touch);
			Button buttons[6];
			int hit = ui_tall() ? choice_hit(&touch)   /* the card (a phone upright) */
				: hit_button(buttons, touch_list_buttons(buttons, labels, count, "No, keep playing"), &touch);
			if (hit >= 0 && hit < count) {
				panel_cursor = hit;
				choose_quit(actions[hit]);
			} else if (hit == count) {
				close_panel();
			}
		}
		break;
	}
	case PANEL_NONE:
		break;
	}
}

static void handle_play_input(u32 down, u32 held, float dt)
{
	if (waiting == PLAY_GALLERY) {
		if (gallery_detail) {
			if (down & KEY_B) {
				gallery_detail = 0;
			} else if (down & KEY_A) {
				gallery_detail = 0;
			} else if (down & KEY_DLEFT) {
				gallery_cursor = (gallery_cursor + gallery_count - 1) % gallery_count;
			} else if (down & KEY_DRIGHT) {
				gallery_cursor = (gallery_cursor + 1) % gallery_count;
			}
		} else if (down & KEY_B) {
			waiting = PLAY_NONE;
			gallery_count = 0;
		} else if (down & KEY_A) {
			gallery_detail = 1;
		} else if (down & KEY_DLEFT) {
			if (gallery_cursor > 0) --gallery_cursor;
		} else if (down & KEY_DRIGHT) {
			if (gallery_cursor + 1 < gallery_count) ++gallery_cursor;
		} else if (down & KEY_DUP) {
			if (gallery_cursor >= 3) gallery_cursor -= 3;
		} else if (down & KEY_DDOWN) {
			if (gallery_cursor + 3 < gallery_count) gallery_cursor += 3;
		} else if ((down & KEY_L) && gallery_cursor >= GALLERY_PAGE_SIZE) {
			gallery_cursor -= GALLERY_PAGE_SIZE;
		} else if ((down & KEY_R) && gallery_cursor + GALLERY_PAGE_SIZE < gallery_count) {
			gallery_cursor += GALLERY_PAGE_SIZE;
		}
		fast_forward = 0;
		return;
	}
	if (extras_mode && (down & (KEY_B | KEY_X | KEY_SELECT))) {
		return_to_title();
		return;
	}
	if (waiting == PLAY_VIDEO) {
		fast_forward = 0;
		update_video(dt, down);
		return;
	}
	if (down & KEY_L) {
		open_panel(PANEL_BACKLOG);
		return;
	}
	if (down & KEY_X) {
		open_panel(PANEL_MENU);
		return;
	}
	if (down & KEY_B) {
		ui_hidden = !ui_hidden;
		return;
	}
#ifndef OFF_TV   /* on the Wii U, Minus switches off-TV play instead */
	if (down & KEY_SELECT) {
		open_panel(PANEL_QUIT);
		return;
	}
#endif
	if (down & KEY_Y) {
		auto_mode = !auto_mode;
		auto_wait = 0.0f;
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		static const Panel targets[] = {PANEL_MENU, PANEL_BACKLOG, PANEL_NONE, PANEL_QUIT, PANEL_NONE,
			PANEL_GUIDE, PANEL_SAVE, PANEL_LOAD};
		int button_count;
		const Button *buttons = play_button_set(&button_count);
		int button;
		if (touch_layout_active()) {
			Button strip[8];
			int strip_actions[8];
			int strip_count = strip_set(strip, strip_actions);
			button = hit_button(strip, strip_count, &touch);
			if (button >= 0) button = strip_actions[button];
		} else if (waiting == PLAY_MENU && !ui_hidden && event.choice_count > 0) {
			button = -1;   /* choices own the screen */
		} else {
			button = hit_button(buttons, button_count, &touch);
			if (button >= 0) button = play_actions[button];
		}
		if (button == 2) {
			ui_hidden = !ui_hidden;
			return;
		}
		if (button == AUTO_BUTTON) {
			auto_mode = !auto_mode;
			auto_wait = 0.0f;
			return;
		}
		if (button == SKIP_ACTION) {
			reader_skip = !reader_skip;
			return;
		}
		if (button >= 0) {
			open_panel(targets[button]);
			return;
		}
	}
	/* Bottom-text layout: tapping the dialogue area works like A. */
	int tap_text = 0;
	if (touch_layout_active() && (down & KEY_TOUCH) && waiting != PLAY_MENU) {
		touchPosition touch;
		hidTouchRead(&touch);
		tap_text = touch.py < STRIP_Y;
	}
	if (ui_hidden) {
		fast_forward = 0;
		if ((down & KEY_A) || tap_text) {
			ui_hidden = 0;
		}
		return;
	}
	if (waiting == PLAY_MENU) reader_skip = 0;   /* Skip (Reader strip, side panel) stops at a choice */
	fast_forward = (held & KEY_R) != 0 || reader_skip;
	if (!fast_forward) {
		ff_wait = 0.0f;
	}
	ff_blocked = 0;
	if (read_dirty >= 64) {
		read_save();   /* keep progress if the console is switched off mid-chapter */
	}

	switch (waiting) {
	case PLAY_TEXT: {
		size_t total = 0;
		for (const char *c = event.text; *c != '\0'; ++c) {
			total += ((unsigned char)*c & 0xC0) != 0x80;
		}
		chars_shown += text_chars_per_sec() * dt;
		if (auto_mode && !line_voiced && audio_sfx_playing()) {
			line_voiced = 1;
		}
		int skipping = fast_forward;
		if (skipping && display_options.skip_read && !line_read(current_script, text_pc)) {
			skipping = 0;     /* unread: stop here until the player reads it */
			ff_blocked = 1;
		}
		if (skipping) {
			chars_shown = (float)total;
			ff_wait += dt;
			if (ff_wait >= FF_STEP) {
				ff_wait = 0.0f;
				audio_stop_sfx();
				mark_read(current_script, text_pc);
				waiting = PLAY_NONE;
			}
		} else if ((down & KEY_A) || tap_text) {
			if (chars_shown < (float)total) {
				chars_shown = (float)total;
			} else {
				audio_stop_sfx();
				mark_read(current_script, text_pc);
				waiting = PLAY_NONE;
			}
		} else if (auto_mode && chars_shown >= (float)total) {
			if (audio_sfx_playing()) {
				line_voiced = 1;
				auto_wait = 0.0f;
			} else {
				/* Voiced lines go on shortly after the voice ends; others get reading time. */
				float delay = line_voiced ? AUTO_DELAY_VOICED
					: AUTO_DELAY_BASE + AUTO_DELAY_PER_CHAR * (float)total;
				if (delay > AUTO_DELAY_MAX) {
					delay = AUTO_DELAY_MAX;
				}
				delay *= auto_delay_factor();
				auto_wait += dt;
				if (auto_wait >= delay) {
					mark_read(current_script, text_pc);
					waiting = PLAY_NONE;
				}
			}
		}
		break;
	}
	case PLAY_MENU:
		if (event.choice_count > 0) {
			if (down & KEY_DDOWN) {
				menu_cursor = (menu_cursor + 1) % event.choice_count;
			}
			if (down & KEY_DUP) {
				menu_cursor = (menu_cursor + event.choice_count - 1) % event.choice_count;
			}
		}
		int touched = 0;
		if (down & KEY_TOUCH) {
			touchPosition touch;
			hidTouchRead(&touch);
			Button buttons[GS_MAX_CHOICES];
			int hit = hit_button(buttons, choice_buttons(buttons), &touch);
			if (hit >= 0) {
				menu_cursor = hit;
				touched = 1;
			}
		}
		if (((down & KEY_A) || touched) && menu_cursor < event.choice_count) {
			char entry[GS_STR_LEN + 4];
			snprintf(entry, sizeof(entry), "> %s", event.choices[menu_cursor]);
			if (gs_choose(program, &state, menu_cursor)) {
				backlog_push("", 0, entry);
				waiting = PLAY_NONE;
			}
		}
		break;
	case PLAY_TIMER:
		timer_left -= dt;
		if (timer_left <= 0.0f || (down & KEY_A) || fast_forward) {
			waiting = PLAY_NONE;
		}
		break;
	case PLAY_WAITBG:
		if (scene.bg_prev[0] == '\0') {
			waiting = PLAY_NONE;
		} else if (event.seconds > 0.0f && ((down & KEY_A) || fast_forward)) {
			scene.bg_prev[0] = '\0';
			scene.bg_elapsed = scene.bg_duration;
			waiting = PLAY_NONE;
		}
		break;
	case PLAY_NONE:
	case PLAY_END:
	case PLAY_VIDEO:
	case PLAY_GALLERY:
		break;
	}
}

/* ---------- main ---------- */

int main(int argc, char **argv)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	/* PC: --fullscreen, --dual (the classic two-screen window), --desktop */
	for (int i = 1; i < argc; ++i) {
		if (!strcmp(argv[i], "--fullscreen")) setenv("VN_FULLSCREEN", "1", 1);
		else if (!strcmp(argv[i], "--dual")) setenv("VN_DUAL", "1", 1);
		else if (!strcmp(argv[i], "--desktop")) setenv("VN_DESKTOP", "1", 1);
	}
#else
	(void)argc;
	(void)argv;
#endif
	gfxInitDefault();
#ifdef VN_SDL
	vn_texture_memory_hook = free_unused_pictures;
#endif
	cfguInit();
	C3D_Init(C3D_DEFAULT_CMDBUF_SIZE);
	C2D_Init(C2D_DEFAULT_MAX_OBJECTS);
	C2D_Prepare();
#if defined(VN_SDL) && !defined(__WIIU__)
	/* the main screen's width from the start (the game list too, before a game's options set it) */
#ifdef __ANDROID__
	top_w = 427.0f;
#else
	top_w = getenv("VN_WIDE") != NULL || vn_desktop_mode() ? 427.0f : 400.0f;
#endif
#endif
	osSetSpeedupEnable(true);  /* faster CPU on New 3DS; ignored on the original */
	system_font = font = C2D_FontLoadSystem(CFG_REGION_USA);
	text_buf = C2D_TextBufNew(8192);
	measure_buf = C2D_TextBufNew(NVL_PAGE_MAX_BYTES + 64);
	audio_init();
	hidSetRepeatParameters(18, 4);
	C3D_RenderTarget *top = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
	C3D_RenderTarget *bottom = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);

	mkdir(ROOT_DIR, 0777);
	mkdir(GAMES_DIR, 0777);
	scan_games();
#ifdef __3DS__
	static aptHookCookie apt_cookie;
	aptHook(&apt_cookie, apt_hook, NULL);
#endif
#ifdef VN_SDL
	vn_background_hook = background_hook;
#endif

	char last_notice[sizeof(notice)] = "";
	float notice_age = 0.0f;
	u32 last = now_ms();
	while (aptMainLoop()) {
		esync_launch_poll();
		if (kirikiri_wait()) continue;   /* a KiriKiri game is being played */
		if (onscripter_wait()) continue;   /* an ONScripter game is being played */
		hidScanInput();
		u32 down = hidKeysDown();
		u32 repeat = hidKeysDownRepeat();
#ifdef __ANDROID__
		if (mode == MODE_PLAY && panel == PANEL_NONE && vn_desktop_mode() && waiting != PLAY_VIDEO) {
			if (vn_take_edge_swipe()) drawer_open = 1;
			if (drawer_open) {   /* the side panel has the touches and Back */
				drawer_input(down);
				down = repeat = 0;
			}
		} else {
			drawer_open = 0;
			vn_take_edge_swipe();
		}
#endif
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
#ifdef __ANDROID__
		if (!drawer_open)   /* (the side panel reads its own taps) */
#endif
		{   /* PC, Android TV: the mouse (a tap) over a menu row on the main screen selects it;
			   a click chooses it */
			float mx, my;
			int moved, clicked;
			if (vn_mouse_top(&mx, &my, &moved, &clicked)) {
				for (int i = 0; i < hot_count; ++i) {
					const HotRow *row = &hot_rows[i];
					if (mx < row->x || my < row->y || mx >= row->x + row->w || my >= row->y + row->h) continue;
					if (moved || clicked) *row->cursor = row->index;
					if (clicked) down |= KEY_A;
					break;
				}
			}
		}
#endif
#ifdef OFF_TV
		if (down & KEY_SELECT) {
			off_tv = !off_tv;
			snprintf(notice, sizeof(notice), off_tv ? "GamePad only (press \xe2\x88\x92 for the TV)" : "TV and GamePad");
			down &= ~KEY_SELECT;
			repeat &= ~KEY_SELECT;
		}
		if (off_tv && panel != PANEL_GUIDE && (down & KEY_TOUCH)) {
			down &= ~KEY_TOUCH;
			repeat &= ~KEY_TOUCH;
			if (mode == MODE_PLAY && panel == PANEL_NONE) down |= KEY_A;   /* tap: next line */
		}
#endif
#if defined(START_OPENS_MENU) || defined(__ANDROID__)
		/* PSP, Android: HOME leaves the app (the system's own), so START never quits: it opens
		   the game menu while reading and backs out of an open panel. Quitting is the game
		   list's Exit button (start_requested, below) or Quit in the game menu, which asks. */
		if (down & KEY_START) {
			down &= ~KEY_START;
			repeat &= ~KEY_START;
			if (mode == MODE_PLAY && panel == PANEL_NONE) down |= KEY_X;
			else if (panel != PANEL_NONE) down |= KEY_B;
		}
#endif
#ifdef __ANDROID__
		/* Android TV: the remote's Back arrives as a controller's B, and Android's Back means
		   "menu": while reading, B opens the game menu (it still brings hidden text back) */
		if (mode == MODE_PLAY && panel == PANEL_NONE && !ui_hidden && (down & KEY_B)
			&& vn_desktop_mode()) {
			down = (down & ~(u32)KEY_B) | KEY_X;
			repeat &= ~(u32)KEY_B;
		}
#endif
		if (start_requested) {   /* e.g. the game list's Exit button */
			start_requested = 0;
#ifdef __PSP__
			if (mode == MODE_SELECT && vn_psp_ask("Exit 3DVN?") == 0) {
				/* stay */
			} else
#endif
#ifdef VN_ANDROID_LISTS
			/* a TV remote's A lands on Exit easily: quit only when it is chosen twice */
			if (now_ms() - exit_armed_at > 4000) {
				exit_armed_at = now_ms();
				snprintf(notice, sizeof(notice), "Press Exit again to quit 3DVN");
			} else
#endif
			down |= KEY_START;
		}
		u32 now = now_ms();
		float dt = (float)(now - last) / 1000.0f;
		last = now;

#ifdef EXIT_MENU
		if (exiting) {
			down = repeat = 0;   /* wait for the system to close the app */
		} else if (exit_open || (down & KEY_START)) {
			if (!exit_open) {
				open_exit_menu();
			} else if (handle_exit_menu(down, repeat)) {
				break;
			}
			down = repeat = 0;
		}
#else
		if (down & KEY_START) {
			break;
		}
#endif

		if (quit_app) break;
		sync_connect_poll();
		autosync_poll();
		continue_poll();
		audio_update(dt);
		if (down || hidKeysHeld()) last_activity = now;
		if (mode == MODE_PLAY && panel == PANEL_NONE && !extras_mode && now - last_activity < IDLE_LIMIT_MS
#ifdef EXIT_MENU
			&& !exit_open
#endif
			) {
			playtime += dt;
			playtime_unsaved += dt;
			if (playtime_unsaved > 30.0f) playtime_save();
		}
#ifdef AUTOTEST
		{
			static char logged_notice[sizeof(notice)], logged_message[sizeof(message)];
			if (strcmp(notice, logged_notice)) {
				if (notice[0]) TEST_LOG("NOTICE %s", notice);
				snprintf(logged_notice, sizeof(logged_notice), "%s", notice);
			}
			if (mode == MODE_ERROR && strcmp(message, logged_message)) {
				TEST_LOG("ERROR %s", message);
				snprintf(logged_message, sizeof(logged_message), "%s", message);
			}
		}
#endif

		{   /* the D-pad's stop on a bottom button belongs to one screen */
			static int focus_mode = -1, focus_panel = -1;
			if ((int)mode != focus_mode || (int)panel != focus_panel || (down & KEY_TOUCH)) list_extra_focus = 0;
			focus_mode = (int)mode;
			focus_panel = (int)panel;
		}
		if (mode == MODE_SELECT) {
			down = library_wide_pointer(down);
			if (list_extra_chosen(down)) {
				start_requested = 1;   /* the Exit button */
				down &= ~(u32)KEY_A;
#ifdef VN_ANDROID_LISTS
				list_extra_focus = 1;   /* it stays selected for the second press */
#endif
			}
			if (down & KEY_TOUCH) {
				touchPosition touch;
				hidTouchRead(&touch);
				if (!ui_two_screens() ? lib_in(lib_exit_box, (float)touch.px, (float)touch.py)
					: touch.py >= SELECT_EXIT_Y && touch.py < SELECT_EXIT_Y + 34.0f) {
					start_requested = 1;   /* the Exit button */
					down &= ~(u32)KEY_TOUCH;
				}
			}
#ifdef VN_ANDROID_LISTS
			/* Back (a remote's, or a controller's B) has nothing to go back to here: it moves
			   the selection to Exit, which then asks for a second press as always */
			if (down & KEY_B) list_extra_focus = 1;
			if (game_count == 0 && (down & (KEY_DUP | KEY_DDOWN))) list_extra_focus = 1;   /* Exit alone */
#endif
			if (game_count > 0 && !ui_two_screens()) {
				down = library_input(down);
				if (list_extra_focus && (down & KEY_DUP)) {   /* from Exit back to the game it came from */
					list_extra_focus = 0;
					down &= ~(u32)KEY_DUP;
				}
				if (down & KEY_A) {
					int i = select_cursor;
					int resume = game_played_at[i] > 0 && !game_is_kirikiri[i] && !game_is_onscripter[i];
					start_game(game_names[i]);
					if (resume && mode == MODE_TITLE && resume_exists()) continue_start();   /* straight back in */
				}
			} else if (game_count > 0) {
				list_nav(&select_cursor, game_count, down);
				if (down & KEY_TOUCH) {
					touchPosition touch;
					hidTouchRead(&touch);
					int first = select_cursor >= SELECT_ROWS ? select_cursor - SELECT_ROWS + 1 : 0;
					float top = select_top(), pitch = select_pitch();
					int index = first + (int)(((float)touch.py - top) / pitch);
					if (touch.py >= top && touch.py < top + (float)SELECT_ROWS * pitch && index < game_count) {
						select_cursor = index;
						down |= KEY_A;
					}
				}
				if (down & KEY_A) {
					start_game(game_names[select_cursor]);
				}
			}
		} else if (mode == MODE_ERROR) {
			if (down & (ui_one_picture() ? KEY_B | KEY_A : KEY_B)) {   /* one picture: its one button is A */
				if (extras_mode) {
					return_to_title();
				} else {
					leave_game();
				}
			}
		} else if (mode == MODE_TITLE) {
			if (panel != PANEL_NONE) {
				handle_panel_input(down, repeat);
			} else {
				handle_title_input(down, repeat);
			}
		} else {
			fast_forward = fast_forward && panel == PANEL_NONE;
			update_scene(fast_forward ? dt * FF_SPEED : dt);
			if (panel == PANEL_NONE && waiting == PLAY_NONE) {
				advance();
			}
			if (resume_due && panel == PANEL_NONE && (waiting == PLAY_TEXT || waiting == PLAY_MENU)) {
				resume_checkpoint(1);
			}
			if (mode == MODE_PLAY) {
				if (panel != PANEL_NONE) {
					handle_panel_input(down, repeat);
				} else {
					handle_play_input(down, hidKeysHeld(), dt);
				}
			}
			/* A line just finished (A pressed): fetch the next one now, so this frame is not
			   drawn without a text box (on Wii U the next frame can take a while, loading the
			   next voice and faces, which made the box flash off between lines). */
			if (mode == MODE_PLAY && panel == PANEL_NONE && waiting == PLAY_NONE) {
				advance();
			}
		}

		if (strcmp(notice, last_notice) != 0) {
			snprintf(last_notice, sizeof(last_notice), "%s", notice);
			notice_age = 0.0f;
		} else if (notice[0] != '\0' && (notice_age += dt) > 4.0f) {
			notice[0] = '\0';
			last_notice[0] = '\0';
		}

#ifdef VN_SDL
		{
			char frame_note[64];
			snprintf(frame_note, sizeof(frame_note), "%s%s%s%s",
				mode == MODE_PLAY ? "play" : mode == MODE_TITLE ? "title" : mode == MODE_SELECT ? "list" : "error",
				fast_forward ? " ff" : "", auto_mode ? " auto" : "", panel != PANEL_NONE ? " panel" : "");
			vn_frame_note(frame_note);
		}
#endif
#if defined(VN_SDL) && !defined(__WIIU__)
		/* PC desktop mode: the bottom (touch) screen shows as an overlay only when needed */
		lower_screen_shown = mode != MODE_PLAY || panel != PANEL_NONE
			|| (waiting == PLAY_MENU && event.choice_count > 0 && !ui_hidden);
#ifdef VN_NO_TOUCH
		/* no touch screen or mouse (PSP): the menus, slots, options, choices... drawn on the
		   scene are enough; the overlay only where its controls exist nowhere else */
		if (!(mode == MODE_PLAY && touch_layout_active())) {
			lower_screen_shown = mode == MODE_SELECT || panel == PANEL_GUIDE   /* the guide's text is there */
				|| (panel == PANEL_SYNC && sync_step == SYNC_ADDRESS && !ui_one_picture());   /* the keypad (Clay: on the main screen) */
		}
#endif
		int menu_on_main = 0;
#if !defined(VN_NO_TOUCH)
#ifdef __ANDROID__
		if (!vn_phone_portrait())   /* a TV, a phone held sideways: one picture, as on the PC */
#endif
		/* PC: the menus, slots, options, choices, backlog... are on the main screen and answer
		   the mouse (hot_rows); the overlay only where its controls exist nowhere else (the
		   game list, Sync Saves, the gallery) */
		if (lower_screen_shown && !(mode == MODE_SELECT || (mode == MODE_ERROR && !ui_one_picture()) || (panel == PANEL_SYNC && !ui_one_picture())
			|| waiting == PLAY_GALLERY || (mode == MODE_PLAY && touch_layout_active()))) {
			lower_screen_shown = 0;
			menu_on_main = 1;
		}
#endif
		if (panel == PANEL_GUIDE && guide_on_main) lower_screen_shown = menu_on_main = 0;
#ifdef __ANDROID__
		if (drawer_open) {   /* the side panel: taps are the engine's (vn_mouse_top), Back closes it */
			lower_screen_shown = 0;
			menu_on_main = 1;
		}
#endif
		if (mode == MODE_SELECT && ui_one_picture()) {   /* the whole library is on the main screen */
			lower_screen_shown = 0;
			menu_on_main = 1;
		}
		vn_desktop_overlay(panel == PANEL_GUIDE && guide_on_main ? 2 : lower_screen_shown ? 1 : menu_on_main ? 3 : 0);
#endif
#ifdef __ANDROID__
		if (vn_layout_changed()) apply_screen_options();   /* the phone was turned */
#endif
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
		{   /* a phone upright: lists and menus take the whole height (any display style); while
			   reading, Reader puts the scene above its page, ADV / NVL keep the two screens */
			int layout = 0;
			if (vn_phone_portrait()) {
				int listing = mode == MODE_SELECT || (mode == MODE_TITLE && panel != PANEL_SYNC)
					|| (mode == MODE_PLAY && panel != PANEL_NONE && panel != PANEL_SYNC && panel != PANEL_GLOSSARY);
				if (mode == MODE_PLAY && panel == PANEL_MENU && waiting != PLAY_GALLERY) layout = 1;   /* the quick menu: the scene stays above */
				else if (listing && waiting != PLAY_GALLERY) layout = 2;
				else if (reader_active() && mode == MODE_PLAY) layout = 1;
			}
			vn_set_reader_layout(layout);
			/* a phone upright: a picture narrower than the screen (4:3) fills the phone's width; the
			   text box and choices keep to it (top_clip) */
			float crop0 = 0.0f, crop1 = 0.0f;
			if (vn_phone_portrait() && mode == MODE_PLAY && layout != 2 && scene.bg[0]
				&& strcmp(scene.bg, "black") && strcmp(scene.bg, "white")) {
				Picture *bg = get_picture("bg", scene.bg);
				if (bg != NULL && (float)bg->width < TOP_W - 1.0f) {
					crop0 = (TOP_W - (float)bg->width) / 2.0f;
					crop1 = crop0 + (float)bg->width;
				}
			}
			if (vn_phone_portrait() && mode == MODE_PLAY && (crop1 > crop0 || scene.bg[0] == '\0'
				|| !strcmp(scene.bg, "black") || !strcmp(scene.bg, "white"))) {
				/* black / white screens keep the last crop, so the layout does not jump */
				if (crop1 <= crop0) crop0 = top_clip0, crop1 = top_clip1;
			}
			top_clip0 = crop0;
			top_clip1 = crop1;
			vn_set_top_crop(crop0, crop1);
			/* Pixel perfect: the scene at whole multiples of the game's art (its backgrounds) */
			if (mode == MODE_PLAY && scene.bg[0] && strcmp(scene.bg, "black") && strcmp(scene.bg, "white")) {
				Picture *bg = get_picture("bg", scene.bg);
				if (bg != NULL && bg->height >= 200) game_art_density = picture_density(bg);
			}
			vn_set_art_density(mode == MODE_SELECT || mode == MODE_ERROR ? 0.0f : game_art_density);
			static int reading_before;
			int reading = reader_active() && mode == MODE_PLAY;
			if (reading && !reading_before) page_rebuild_pending = 1;
			reading_before = reading;
		}
#endif
#ifdef VN_SDL
		frame_mark = cache_clock;   /* see free_unused_pictures */
#endif
		C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
#ifdef OFF_TV
		if (off_tv) {
			C2D_TargetClear(top, C2D_Color32(0, 0, 0, 255));
			C2D_SceneBegin(top);
			draw_line("Playing on the GamePad   (press \xe2\x88\x92 to show the TV again)", 12, 222, 0.4f,
				C2D_Color32(110, 120, 120, 255), Z_TEXT, 0.0f);
			if (panel == PANEL_GUIDE && !exit_open && !exiting) {
				draw_bottom(bottom);
			} else {
				float tv_width = top_w;
				top_w = BOTTOM_W;   /* the wide layout fills the GamePad */
				draw_top(bottom);
				if (exit_open || exiting) draw_exit_top();
				top_w = tv_width;
			}
			C3D_FrameEnd(0);
			continue;
		}
#endif
		draw_top(top);
#ifdef EXIT_MENU
		if (exit_open || exiting) {
			draw_exit_top();
			draw_exit_bottom(bottom);
		} else {
			draw_bottom(bottom);
		}
#else
		draw_bottom(bottom);
#endif
		C3D_FrameEnd(0);
	}

	stop_video();
	resume_checkpoint(1);   /* closing the app: remember where the player is */
	autosync_finish();
	playtime_save();   /* the app is closing (START / exit menu): keep the last minutes */
	read_save();
	gs_free(program);
	program = NULL;
	clear_cache();
	audio_exit();
	C2D_TextBufDelete(measure_buf);
	C2D_TextBufDelete(text_buf);
	set_game_font("");
	C2D_FontFree(system_font);
	C2D_Fini();
	C3D_Fini();
	cfguExit();
	gfxExit();
#ifdef __ANDROID__
	/* Android keeps the process after the activity closes and would run main() again with
	   this run's globals still set: end it, so the next start is a fresh one. */
	exit(0);
#endif
	return 0;
}
