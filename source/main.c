#include <math.h>
#include <3ds.h>
#include <citro2d.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <ctype.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP   /* the library's scene thumbnails as older versions wrote them */
#define STBI_NO_STDIO
#include "stb_image.h"

#include "audio.h"
#include "gamecfg.h"
#include "display_options.h"
#include "vid.h"
#include "gs.h"
#include "wrap.h"
#include "nvl_page.h"
#include "pack.h"
#include "ftp.h"
#include "savefile.h"
#include "kirikiri.h"
#include "kirikiri_bridge.h"
#include "xp3.h"
#include "onscripter.h"
#include "engine_saves.h"
#include "ui_style.h"   /* colours, spacing, radii of 3DVN's own screens */
#include "onscripter_bridge.h"
#include "thumb.h"
#ifdef VN_ONSCRIPTER
#include <sys/time.h>
#endif
#ifndef VN_SDL   /* 3DS: no boot.log (the SDL platform layer's) */
#define vn_log(...) ((void)0)
#define vn_debug(...) ((void)0)
#endif

/* The default 32 KB stack is too small for the script VM state. */
u32 __stacksize__ = 256 * 1024;

/* The top screen is 400x240 (3DS). On a Wii U TV it can be 427 wide (16:9): the interface
   uses the extra width, the scene (backgrounds, sprites) stays 400 wide in the middle. */
static float top_w = 400.0f;
#define TOP_W top_w
#define SCENE_X ((TOP_W - 400.0f) / 2.0f)   /* left edge of the 400-wide scene area */
#define TOP_H 240.0f
/* The 3DS bottom screen is 320 wide; the Wii U GamePad (854x480, drawn at 2x) uses its
   whole 16:9 width instead of a 4:3 area with bars. */
#ifdef VN_BOTTOM_W
#define BOTTOM_W ((float)VN_BOTTOM_W)
#elif defined(__WIIU__)
#define BOTTOM_W 427.0f
#else
#define BOTTOM_W 320.0f
#endif
#ifndef ROOT_DIR   /* SDL builds (PC, Wii U) pass their own */
#define ROOT_DIR "sdmc:/3ds/3dvn"
#endif
#define GAMES_DIR ROOT_DIR "/games"
#define SAVES_DIR ROOT_DIR "/saves"
#define SETTINGS_DIR ROOT_DIR "/settings"
#define PACK_SUFFIX ".3vp"   /* a game packed into one archive: games/<name>.3vp */
#define MAX_GAMES 32
#ifdef __PSP__
#define MAX_TEXTURES 12   /* 24 MB of memory: a scene shows about five images */
#else
#define MAX_TEXTURES 32
#endif
#define MAX_GALLERY_ITEMS 512
#define GALLERY_PAGE_SIZE 6
#define SAVE_SLOTS 15
#define LIST_ROWS 8
#define FF_SPEED 8.0f
#define FF_STEP 0.07f
#define AUTO_DELAY_VOICED 0.5f    /* seconds after a voice clip ends */
#define AUTO_DELAY_BASE 1.0f      /* unvoiced lines: base reading time ... */
#define AUTO_DELAY_PER_CHAR 0.04f /* ... plus this per character */
#define AUTO_DELAY_MAX 6.0f
#define LOG_SCALE 0.45f
#define LOG_WIDTH 372.0f
#define LOG_LINE_H 14.0f
#define LOG_SPEAKER_H 14.0f
#define LOG_GAP 7.0f
#define GLOSSARY_VISIBLE_LINES 10

/* Draw depth: citro2d draws higher z on top, so layers must be explicit. */
#define Z_BG 0.10f
#define Z_BG_LOOP1 0.11f
#define Z_BG_LOOP2 0.12f
#define Z_SPRITE 0.20f
#define Z_BOX 0.30f
#define Z_TEXT 0.40f
#define Z_OVERLAY 0.50f
#define Z_OVERLAY_TEXT 0.60f
#define Z_HEADER 0.70f
#define Z_HEADER_TEXT 0.80f
#define SCRIPT_FILE "main.3vs"
#define EXTRAS_FILE "extras.3vs"
#define SAVE_EXT ".3vsav"
#define TEXT_CHARS_PER_SEC 45.0f

typedef struct {
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	C2D_Image image;
	int width, height;
} Picture;

typedef struct {
	char key[GS_STR_LEN];
	Picture *picture;
	unsigned last_used;
} CacheEntry;



/* Transient screen effects; not saved. */
static float shake_left, shake_total, shake_amp, flash_left, flash_total, flash_shade;
static float fx_x, fx_y;
static float cam_pan_x, cam_pan_y, cam_zoom = 1.0f;
static float cam_from[3], cam_to[3] = {0.0f, 0.0f, 1.0f}, cam_t = 1.0f, cam_dur;
static float hop_t[16]; /* seconds left, indexed by sprite slot */
static float cur_hop;





typedef struct {
	int used;
	long long saved_at;
	char preview[72];
	char bg[128];   /* the scene's background then (its picture on the slot's card) */
} SlotInfo;

typedef struct {
	float x, y, w, h;
	const char *label;
} Button;

typedef enum {
	PANEL_NONE, PANEL_MENU, PANEL_BACKLOG, PANEL_SAVE, PANEL_LOAD, PANEL_GLOSSARY, PANEL_QUIT, PANEL_OPTIONS,
	PANEL_ENDINGS, PANEL_GUIDE, PANEL_SYNC
} Panel;

typedef enum { MODE_SELECT, MODE_TITLE, MODE_PLAY, MODE_ERROR } Mode;
typedef enum { TITLE_START, TITLE_LOAD, TITLE_OPTIONS, TITLE_EXTRAS, TITLE_ENDINGS, TITLE_GUIDE, TITLE_SYNC,
	TITLE_CONTINUE, TITLE_WAIT, TITLE_HERE, TITLE_SERVER, TITLE_KIRIKIRI, TITLE_KIRIKIRI_IMPORT,
	TITLE_ONSCRIPTER, TITLE_ONSCRIPTER_IMPORT } TitleItem;
typedef enum {
	PLAY_NONE, PLAY_TEXT, PLAY_MENU, PLAY_TIMER, PLAY_END, PLAY_VIDEO, PLAY_WAITBG, PLAY_GALLERY
} Wait;

static float lower_h(void);
/* A phone upright: the bottom buttons (Exit, Game list, Close, Back) lifted off the screen's
   bottom edge, nearer the thumb and the choices above them */
#define TALL_LIFT (lower_h() > 240.0f ? lower_h() * 0.07f : 0.0f)
#define SELECT_EXIT_Y (lower_h() - 40.0f - TALL_LIFT)   /* the game list's Exit button */
/* Android: a TV remote has only the D-pad, A and Back, and START never quits there, so the
   D-pad also stops on every list's bottom button (VN_DPAD_EXTRA_BUTTON, as on the PSP): the
   game list's Exit was out of reach otherwise. Exit asks for a second press, and Back on the
   game list selects Exit. VN_LIST_EXIT_TEST builds the same on PC, to test it. */
#if defined(__ANDROID__) || defined(VN_LIST_EXIT_TEST)
#define VN_ANDROID_LISTS 1
#ifndef VN_DPAD_EXTRA_BUTTON
#define VN_DPAD_EXTRA_BUTTON 1
#endif
#endif
/* The game list on the bottom screen: 6 rows from the top; on a phone upright, taller rows
   (larger type) stacked from the Exit button up, where a thumb reaches. */
static int select_rows(void);
static float select_top(void), select_pitch(void);
#define SELECT_ROWS select_rows()
static int start_requested;    /* acts like START on the next frame */
static char game_names[MAX_GAMES][64];
static char game_titles[MAX_GAMES][64];   /* "title" from each game's game.3vc, or empty */
/* The library: each game's resume save (when it was left, its last line) and a thumbnail of
   its scene then (SAVES_DIR/<game>_resume.jpg, written with the resume save: source/thumb.c). */
static long long game_played_at[MAX_GAMES];   /* 0: never played (no resume save) */
static char game_last_line[MAX_GAMES][72];
static signed char game_thumb_state[MAX_GAMES];   /* 0 not looked for, 1 loaded, -1 none */
static Picture *game_thumb[MAX_GAMES];
/* Its cover art, if there is one: games/<game>.cover.jpg (or .png) next to the game, e.g. from
   tools/fetch_covers.py. */
static signed char game_cover_state[MAX_GAMES];
static Picture *game_cover[MAX_GAMES];
/* KiriKiri games (PC): a folder with a KiriKiri game, played in the KiriKiri engine (a
   separate program, see kirikiri.h). 3DVN shows its menu for it: play, endings, guide.
   games/<name>.kirikiri.txt (optional) has lines "title ...", "args ..." (engine options,
   e.g. -realfontscale=1.17) and "guide <name>" (games/<name>.txt is the guide); for saves
   (KiriKiri save sync, below): "converted <name>", "savename <prefix>", "saves <folder>". */
static unsigned char game_is_kirikiri[MAX_GAMES];
static int kirikiri_game;      /* the chosen game is a KiriKiri game */
static int kirikiri_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
static char *kirikiri_system_save;   /* its system save (the "sf" flags) as text, or NULL */
/* NScripter / ONScripter games (PC, Android): a folder with an NScripter script (nscript.dat, 0.txt,
   ...), played in the ONScripter engine (a separate program, see onscripter.h), with 3DVN's
   menu as for KiriKiri games. games/<name>.onscripter.txt (optional): "title ...", "args ..."
   (engine options), "guide <name>", "converted <name>" (its 3DVN conversion: the guide and
   endings list are taken from it when the game has none of its own), "saves <folder>" (where
   Import saves copies from; default the game folder, where NScripter keeps them), "font smooth"
   (the engine's smooth font instead of the game's default.ttf; or "font <file>", "font game"). */
static unsigned char game_is_onscripter[MAX_GAMES];
static int onscripter_game;      /* the chosen game is an ONScripter game */
static int onscripter_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
#define ONSCRIPTER_GLOBAL_BORDER 200   /* NScripter's globalon: variables 200 and up */
#define ONSCRIPTER_GLOBALS 3896        /* 200 .. 4095 */
static int onscripter_globals[ONSCRIPTER_GLOBALS];   /* gloval.sav, for the endings */
/* The folder each listed game is in: GAMES_DIR, or one of the extra folders in VN_GAMES_DIRS
   ("dir1;dir2": Android's USB drives and SD cards). Saves and settings stay under ROOT_DIR. */
static char game_bases[MAX_GAMES][200];
static char games_dir[200] = GAMES_DIR;   /* the folder of the game being played */
static int game_count;
static char game_dir[160];
static char game_name[64];
static GsProgram *program;
static char current_script[GS_STR_LEN]; /* script switched to by `script`; empty while main.3vs runs */
static GsState state;
static GsEvent event;
/* The last line of dialogue, kept on screen during a wait that directly follows it
   (sound may play in between): the original games keep their text window up. */
static GsEvent held_say;
static int say_held;
static Scene scene;
static GsBgLoop bgloop;
static NvlPage nvl_page;
/* speaker of the current paragraph of an accumulating game (for its ADV display) */
static char paragraph_speaker[GS_NAME_LEN];
static u32 paragraph_color;
static Picture *loop_pictures[3];
static Mode mode = MODE_SELECT;
static Wait waiting = PLAY_NONE;
static char message[GS_TEXT_LEN];
static char notice[96];

#ifdef AUTOTEST
/* Emulator test build only: log warnings, errors, chapter loads and text fitting. */
#include <stdarg.h>
static void test_log(const char *format, ...)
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
#define TEST_LOG(...) test_log(__VA_ARGS__)
#else
#define TEST_LOG(...) ((void)0)
#endif
static float timer_left;
static float chars_shown;
static u32 advance_started;
static int advance_visible;
static int advance_available;
static int menu_cursor;
static int select_cursor;
static int title_items[9], title_count, title_cursor;
static int extras_available, extras_mode;
static Panel panel;
static int panel_cursor;
static int last_slot;
static int backlog_view;
static unsigned script_hash;
static Backlog backlog;
static WrapLayout log_layout[BACKLOG_MAX];
/* The voice clip that played with each backlog line (kept outside saves: after loading,
   earlier lines have none). */
static char log_voice[BACKLOG_MAX][GS_STR_LEN];
static char pending_voice[GS_STR_LEN];   /* last voice started since the previous line */
static SlotInfo slots[SAVE_SLOTS];
static C2D_TextBuf measure_buf;
static GameConfig config;
static DisplayOptions display_options;

/* Text-on-bottom-screen layout: the option applies to ADV text only (NVL stays on top). */
static int off_tv;   /* Wii U: everything on the GamePad (see OFF_TV) */

/* A phone upright: the part of the top screen shown when the picture is narrower than it (0, 0:
   all of it); the text box and the choices keep inside it. */
static float top_clip0, top_clip1;

/* The Reader display style (phones held upright): the scene across the top, the text below
   as a page that fills up like NVL, a strip of buttons at the bottom. */
static int reader_possible(void)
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

/* The wall clock (PSP: its real-time clock, see vn_psp_time). */
#ifdef __PSP__
#define VN_NOW() vn_psp_time()
#else
#define VN_NOW() time(NULL)
#endif

/* Button hints. The 3DS names (A, B, X, Y) everywhere but the PSP, which shows its own
   symbols (the confirm / back buttons follow the system's setting) and has no touch screen,
   so touch wording goes. Only UI hints go through this, never story text. */
#ifdef __PSP__
#define HINT(text) psp_hint(text)
static const char *psp_hint(const char *text)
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
#else
#define HINT(text) (text)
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

static void draw_endings_top(void);
static void autosync_request(void);
static void autosync_finish(void);
static int sync_configured(void);
static void sync_load_config(void);
static void build_title_items(void);
static int autosync_resume_written;   /* the next auto sync uploads the resume whatever the clocks say */
static int autosync_resume_ended;     /* the story ended: the next auto sync retires the server's resume */
static void draw_sync_top(void);
static void sync_open(void);
static int kirikiri_import_sources(char folders[][400], int max);
static void kirikiri_import_open(int source);
static void draw_guide_top(void);
static void close_panel(void);

static int is_global_name(const char *name)
{
	return name[0] == 'g' && name[1] == '_';
}

static void globals_path(char *path, size_t size)
{
	snprintf(path, size, SAVES_DIR "/%s.3vglobal", game_name);
}

static void globals_load(void)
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
static void globals_apply(void)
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

static void playtime_save(void)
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
static void status_text(char *out, size_t size)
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
static void clock_battery_text(char *out, size_t size)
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
#define MAX_ENDINGS 40
#define ENDING_VARS 6
typedef struct {
	char name[64];
	char vars[ENDING_VARS][GS_NAME_LEN];
	int var_count;
} Ending;
static Ending endings[MAX_ENDINGS];
static int ending_count, ending_top;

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

static unsigned char *read_file(const char *path, size_t *size);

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

static int ending_seen(const Ending *ending)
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

/* ---- Guide: games/<game>.txt, read on the bottom screen ---- */
static float measure_text(const char *text, size_t length, void *user);
static int nvl_break_pending;   /* see nvl_next_fits */
static int nvl_next_fits(const char *prefix, const char *text);
static float swap_measure_scale(float scale);   /* returns the previous one */
static char guide_file[256];
static char *guide_text;          /* the file as UTF-8 */
static int *guide_starts, *guide_ends, guide_lines, guide_capacity;
static float guide_scroll, guide_velocity;   /* pixels from the top; swipe momentum */
static float guide_glide;   /* PC mouse wheel: distance still to scroll, eased over a few frames */
static int guide_drag, guide_drag_moved;
static float guide_drag_y;
/* The guide's text: on the lower screen (320 wide), or on PC on the whole main screen, at
   its full width and the window's resolution, in smaller type (guide_on_main) */
static float guide_scale = 0.42f, guide_width = BOTTOM_W;
static int guide_on_main;
#define GUIDE_SCALE guide_scale
/* The lower screen's height: 240, or taller in the Reader layout on a phone. */
static float lower_h(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	return (float)vn_bottom_height();
#else
	return 240.0f;
#endif
}
#define GUIDE_TOP (guide_on_main ? 30.0f : 48.0f)   /* below the heading */
#define GUIDE_BOTTOM (guide_on_main ? TOP_H - 28.0f : lower_h() - 56.0f)   /* above the hint and Back */
#define GUIDE_LINE_H (LINE_UNITS_MAIN * GUIDE_SCALE)
#define LINE_UNITS_MAIN 30.0f

static void guide_find(void)
{
	guide_file[0] = '\0';
	const char *names[2] = {game_name, config.title};
	for (int i = 0; i < 2; ++i) {
		if (names[i][0] == '\0') continue;
		char path[256];
		snprintf(path, sizeof(path), "%s/%s.txt", games_dir, names[i]);
		FILE *file = vn_open_file(path, "rb");
		if (file != NULL) {
			fclose(file);
			snprintf(guide_file, sizeof(guide_file), "%s", path);
			return;
		}
	}
}

static void guide_free(void)
{
	free(guide_text);
	free(guide_starts);
	free(guide_ends);
	guide_text = NULL;
	guide_starts = guide_ends = NULL;
	guide_lines = guide_capacity = 0;
}

static void guide_position_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vguide", game_name);
}

static void guide_add_line(int start, int end)
{
	if (guide_lines == guide_capacity) {
		int capacity = guide_capacity ? guide_capacity * 2 : 1024;
		int *starts = realloc(guide_starts, sizeof(int) * (size_t)capacity);
		if (starts == NULL) return;
		guide_starts = starts;
		int *ends = realloc(guide_ends, sizeof(int) * (size_t)capacity);
		if (ends == NULL) return;
		guide_ends = ends;
		guide_capacity = capacity;
	}
	guide_starts[guide_lines] = start;
	guide_ends[guide_lines++] = end;
}

static int valid_utf8(const unsigned char *data, size_t size)
{
	for (size_t i = 0; i < size;) {
		unsigned char c = data[i];
		int extra = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
		if (extra < 0 || i + (size_t)extra >= size + (extra == 0)) return 0;
		for (int k = 1; k <= extra; ++k) if ((data[i + k] & 0xC0) != 0x80) return 0;
		i += (size_t)extra + 1;
	}
	return 1;
}

/* Reads the guide and breaks it into lines that fit the bottom screen. */
static int guide_load(void)
{
	guide_free();
	guide_on_main = 0;
#if defined(VN_SDL) && !defined(__PSP__) && !defined(__WIIU__) && !defined(__ANDROID__)
	guide_on_main = vn_desktop_mode();
#endif
	guide_scale = guide_on_main ? 0.32f : 0.42f;
	guide_width = guide_on_main ? TOP_W : BOTTOM_W;
	FILE *file = vn_open_file(guide_file, "rb");
	if (file == NULL) return 0;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	if (length < 0 || length > 8 * 1024 * 1024) { fclose(file); return 0; }
	unsigned char *raw = malloc((size_t)length + 1);
	if (raw == NULL) { fclose(file); return 0; }
	size_t got = fread(raw, 1, (size_t)length, file);
	fclose(file);
	size_t start = got >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF ? 3 : 0;
	int utf8 = valid_utf8(raw + start, got - start);
	guide_text = malloc((got - start) * 4 + 1);   /* tabs become 4 spaces; Latin-1 bytes 2 */
	if (guide_text == NULL) { free(raw); return 0; }
	size_t used = 0;
	for (size_t i = start; i < got; ++i) {
		unsigned char c = raw[i];
		if (c == '\r') continue;
		if (c == '\t') { memcpy(guide_text + used, "    ", 4); used += 4; continue; }
		if (c >= 0x80 && !utf8) {   /* not UTF-8: read as Latin-1 */
			guide_text[used++] = (char)(0xC0 | c >> 6);
			guide_text[used++] = (char)(0x80 | (c & 0x3F));
			continue;
		}
		guide_text[used++] = (char)c;
	}
	guide_text[used] = '\0';
	free(raw);
	/* Text files are often wrapped at ~72 columns, wider than the screen: a sentence broken
	   there would show as a long line plus a stub. Rejoin a long line with the next one
	   when that continues the sentence (starts with a letter, not indented or a list). */
	for (char *line = guide_text; *line;) {
		char *newline = strchr(line, '\n');
		if (newline == NULL) break;
		char *next = newline + 1;
		size_t length = (size_t)(newline - line);
		char last = length > 0 ? newline[-1] : '\0';
		int continues = length >= 50 && line[0] != ' ' && last != ':' && last != ' '
			&& ((*next >= 'a' && *next <= 'z') || (*next >= 'A' && *next <= 'Z') || *next == '(' || *next == '"')
			&& !(next[1] == '.' || next[1] == ')');
		if (continues) *newline = ' ';
		line = next;
	}

	float previous = swap_measure_scale(GUIDE_SCALE);
	const float width = guide_width - 34.0f;
	for (int at = 0; guide_text[at] != '\0' || at == 0;) {
		const char *newline = strchr(guide_text + at, '\n');
		int end = newline != NULL ? (int)(newline - guide_text) : (int)used;
		/* greedy wrap of [at, end) at spaces; very long words are cut */
		int line = at;
		while (line < end) {
			int fit = line, last_space = -1, i = line;
			while (i < end) {
				int next = i + 1;
				while (next < end && ((unsigned char)guide_text[next] & 0xC0) == 0x80) ++next;
				if (measure_text(guide_text + line, (size_t)(next - line), NULL) > width && fit > line) break;
				if (guide_text[i] == ' ') last_space = i;
				fit = next;
				i = next;
			}
			if (fit < end && last_space > line) fit = last_space + 1;
			int shown_end = fit;
			while (shown_end > line && guide_text[shown_end - 1] == ' ') --shown_end;
			guide_add_line(line, shown_end);
			line = fit;
			/* a divider (one symbol repeated, like ~~~~ or ----) is cut to fit, not wrapped */
			int divider = end - at >= 8 && !isalnum((unsigned char)guide_text[at]) && guide_text[at] != ' ';
			for (int k = at; divider && k < end; ++k) divider = guide_text[k] == guide_text[at];
			if (divider) line = end;
		}
		if (line == at) guide_add_line(at, at);   /* empty line */
		if (newline == NULL) break;
		at = end + 1;
	}
	swap_measure_scale(previous);

	/* back to where reading stopped (a byte offset, so it survives other line widths) */
	guide_scroll = 0.0f;
	guide_velocity = guide_glide = 0.0f;
	char path[220];
	guide_position_path(path, sizeof(path));
	FILE *saved = fopen(path, "r");
	long offset = 0;
	if (saved != NULL) {
		if (fscanf(saved, "%ld", &offset) != 1) offset = 0;
		fclose(saved);
	}
	for (int index = 0; index < guide_lines; ++index) {
		if (guide_starts[index] > offset) break;
		guide_scroll = (float)index * GUIDE_LINE_H;
	}
	return 1;
}

static float guide_max_scroll(void)
{
	float total = (float)guide_lines * GUIDE_LINE_H - (GUIDE_BOTTOM - GUIDE_TOP);
	return total > 0.0f ? total : 0.0f;
}

static void guide_save_position(void)
{
	if (guide_lines == 0) return;
	if ((mkdir(ROOT_DIR, 0777) != 0 && errno != EEXIST) || (mkdir(SETTINGS_DIR, 0777) != 0 && errno != EEXIST)) return;
	int top = (int)(guide_scroll / GUIDE_LINE_H + 0.5f);
	if (top >= guide_lines) top = guide_lines - 1;
	char path[220];
	guide_position_path(path, sizeof(path));
	FILE *file = fopen(path, "w");
	if (file == NULL) return;
	fprintf(file, "%d\n", guide_starts[top]);
	fclose(file);
}

static void read_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vread", game_name);
}

static void read_clear(void)
{
	for (int index = 0; index < read_map_count; ++index) free(read_maps[index].bits);
	read_map_count = 0;
	read_dirty = 0;
}

static void read_load(void)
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

static void read_save(void)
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
static int menu_items[LABEL_COUNT];
static int menu_count;
static int menu_cursor_item;
static Panel panel_return;
static int ui_hidden;
static int fast_forward;
static float ff_wait;
/* Auto mode: advance by itself once the line is shown and its voice has finished. */
static int auto_mode;
static float auto_wait;
static int line_voiced;
static int text_pc;      /* script position of the line on screen (read tracking) */
static int ff_blocked;   /* R held, but the line is unread and Fast-forward is "Read only" */
static char gallery_items[MAX_GALLERY_ITEMS][GS_STR_LEN];
static int gallery_count, gallery_cursor, gallery_detail;

static CacheEntry cache[MAX_TEXTURES];
static unsigned cache_clock;
static C2D_Font font;         /* in use: the game's font if it has one */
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
static C2D_TextBuf text_buf;

static u32 now_ms(void) { return (u32)osGetTime(); }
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

static unsigned char *read_file(const char *path, size_t *size)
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

static Picture *load_picture(const char *path)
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

static void free_picture(Picture *picture)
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
static Picture *get_picture(const char *folder, const char *name)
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

static void play_audio_event(const GsEvent *e, int is_music)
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

static void scan_games_in(const char *base);

/* A line "<key> <value>" of games/<name><suffix> (next to the game's folder). */
static int engine_setting(const char *base, const char *name, const char *suffix, const char *key, char *out, size_t size)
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
static int kirikiri_setting(const char *base, const char *name, const char *key, char *out, size_t size)
{
	return engine_setting(base, name, ".kirikiri.txt", key, out, size);
}

/* games/<name>.onscripter.txt (next to the ONScripter game's folder). */
static int onscripter_setting(const char *base, const char *name, const char *key, char *out, size_t size)
{
	return engine_setting(base, name, ".onscripter.txt", key, out, size);
}

/* ---------- the library: resume info and scene thumbnails ---------- */
#define THUMBS_KEPT 12   /* thumbnails held as textures at once (the 3DS has little memory) */

/* Each game's resume save header: when it was left and its last line (for the library). */
static void library_scan(void)
{
	for (int i = 0; i < MAX_GAMES; ++i) {
		if (game_thumb[i] != NULL) free_picture(game_thumb[i]);
		game_thumb[i] = NULL;
		game_thumb_state[i] = 0;
		if (game_cover[i] != NULL) free_picture(game_cover[i]);
		game_cover[i] = NULL;
		game_cover_state[i] = 0;
		game_played_at[i] = 0;
		game_last_line[i][0] = '\0';
	}
	for (int i = 0; i < game_count; ++i) {
		char path[200];
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, game_names[i]);
		FILE *file = fopen(path, "rb");
		if (file == NULL) continue;
		unsigned char header[SAVE_HEADER_SIZE];
		if (fread(header, 1, sizeof(header), file) == sizeof(header)) {
			unsigned magic = header[0] | header[1] << 8 | header[2] << 16 | (unsigned)header[3] << 24;
			if (magic == SAVE_MAGIC) {
				long long at = 0;
				for (int b = 7; b >= 0; --b) at = at << 8 | header[8 + b];
				game_played_at[i] = at > 0 ? at : 1;
				memcpy(game_last_line[i], header + 16, sizeof(game_last_line[0]) - 1);
				game_last_line[i][sizeof(game_last_line[0]) - 1] = '\0';
			}
		}
		fclose(file);
	}
	int latest = -1;   /* the list opens on the game played last */
	for (int i = 0; i < game_count; ++i) {
		if (game_played_at[i] > 0 && (latest < 0 || game_played_at[i] > game_played_at[latest])) latest = i;
	}
	if (latest >= 0) select_cursor = latest;
}

/* Too many library pictures held as textures: let all but game i's load again when shown. */
static void library_make_room(int i)
{
	int kept = 0;
	for (int k = 0; k < game_count; ++k) kept += (game_thumb_state[k] == 1) + (game_cover_state[k] == 1);
	if (kept < THUMBS_KEPT) return;
	for (int k = 0; k < game_count; ++k) {
		if (k == i) continue;
		if (game_thumb_state[k] == 1) { free_picture(game_thumb[k]); game_thumb[k] = NULL; game_thumb_state[k] = 0; }
		if (game_cover_state[k] == 1) { free_picture(game_cover[k]); game_cover[k] = NULL; game_cover_state[k] = 0; }
	}
}

/* Game i's cover art (games/<game>.cover.jpg or .png), loaded when first asked for; NULL if none. */
static Picture *library_cover(int i)
{
	if (i < 0 || i >= game_count) return NULL;
	if (game_cover_state[i] == 0) {
		library_make_room(i);
		static const char *extensions[] = {".cover.jpg", ".cover.png"};
		game_cover[i] = NULL;
		for (int e = 0; e < 2 && game_cover[i] == NULL; ++e) {
			char path[320];
			snprintf(path, sizeof(path), "%s/%s%s", game_bases[i], game_names[i], extensions[e]);
			if (vn_exists(path)) game_cover[i] = load_picture(path);
		}
		game_cover_state[i] = game_cover[i] != NULL ? 1 : -1;
	}
	return game_cover[i];
}

/* Game i's scene thumbnail, loaded the first time it is asked for; NULL if it has none. */
static Picture *library_thumb(int i)
{
	if (i < 0 || i >= game_count) return NULL;
	if (game_thumb_state[i] == 0) {
		library_make_room(i);
		static const char *extensions[] = {".jpg", ".bmp"};   /* .bmp: written by older versions */
		game_thumb[i] = NULL;
		for (int e = 0; e < 2 && game_thumb[i] == NULL; ++e) {
			char path[200];
			snprintf(path, sizeof(path), SAVES_DIR "/%s_resume%s", game_names[i], extensions[e]);
			if (vn_exists(path)) game_thumb[i] = load_picture(path);
		}
		game_thumb_state[i] = game_thumb[i] != NULL ? 1 : -1;
	}
	return game_thumb[i];
}

/* With the resume save: a THUMB_W x THUMB_H picture of the scene's background (its middle
   16:9) as a JPEG next to the saves (source/thumb.c), so the library can show every game's
   last scene without opening its files (packs included). */
static void write_resume_thumb(void)
{
#ifndef __PSP__
	if (scene.bg[0] == '\0' || !strcmp(scene.bg, "black") || !strcmp(scene.bg, "white")) return;
	static const char *extensions[] = {".png", ".jpg", ""};
	unsigned char *data = NULL;
	size_t size = 0;
	for (int e = 0; e < 3 && data == NULL; ++e) {
		char path[400];
		snprintf(path, sizeof(path), "%s/bg/%s%s", game_dir, scene.bg, extensions[e]);
		data = read_file(path, &size);
	}
	if (data == NULL) return;
	int w, h, channels;
	unsigned char *pixels = stbi_load_from_memory(data, (int)size, &w, &h, &channels, 3);
	free(data);
	if (pixels == NULL) return;
	char path[200];
	snprintf(path, sizeof(path), SAVES_DIR "/%s_resume.jpg", game_name);
	if (thumb_write(path, pixels, w, h)) {
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume.bmp", game_name);   /* the older versions' */
		remove(path);
	}
	stbi_image_free(pixels);
#endif
}

static void scan_games(void)
{
	game_count = 0;
	scan_games_in(GAMES_DIR);
	const char *extra = getenv("VN_GAMES_DIRS");
	while (extra != NULL && *extra) {
		const char *end = strchr(extra, ';');
		size_t length = end != NULL ? (size_t)(end - extra) : strlen(extra);
		char base[200];
		if (length > 0 && length < sizeof(base)) {
			memcpy(base, extra, length);
			base[length] = '\0';
			scan_games_in(base);
		}
		extra = end != NULL ? end + 1 : NULL;
	}
	/* Titles for the list: game.3vc in the folder, else in the archive. */
	for (int i = 0; i < game_count; ++i) {
		char config_text[2048], path[320];
		int length = -1;
		if (game_is_kirikiri[i]) {   /* its title (or folder name), marked as played in KiriKiri */
			char title[48];
			if (!kirikiri_setting(game_bases[i], game_names[i], "title", title, sizeof(title))) {
				snprintf(title, sizeof(title), "%s", game_names[i]);
			}
			snprintf(game_titles[i], sizeof(game_titles[0]), "%s (KiriKiri)", title);
			continue;
		}
		if (game_is_onscripter[i]) {   /* the same, played in ONScripter */
			char title[48];
			if (!onscripter_setting(game_bases[i], game_names[i], "title", title, sizeof(title))) {
				snprintf(title, sizeof(title), "%s", game_names[i]);
			}
			snprintf(game_titles[i], sizeof(game_titles[0]), "%s (ONScripter)", title);
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/game.3vc", game_bases[i], game_names[i]);
		FILE *file = fopen(path, "rb");
		if (file != NULL) {
			length = (int)fread(config_text, 1, sizeof(config_text) - 1, file);
			config_text[length > 0 ? length : 0] = '\0';
			fclose(file);
		} else {
			snprintf(path, sizeof(path), "%s/%s" PACK_SUFFIX, game_bases[i], game_names[i]);
			length = pack_peek_member(path, "game.3vc", config_text, sizeof(config_text));
		}
		game_titles[i][0] = '\0';
		for (char *line = length > 0 ? config_text : NULL; line != NULL && *line; ) {
			char *next = strchr(line, '\n');
			if (next != NULL) *next++ = '\0';
			if (!strncmp(line, "title", 5) && (line[5] == ' ' || line[5] == '\t')) {
				char *value = line + 6;
				while (*value == ' ' || *value == '\t') ++value;
				size_t end = strlen(value);
				while (end > 0 && (value[end - 1] == '\r' || value[end - 1] == ' ')) value[--end] = '\0';
				snprintf(game_titles[i], sizeof(game_titles[0]), "%s", value);
				break;
			}
			line = next;
		}
	}
	library_scan();
}

/* Adds the games in one folder; a name already listed (from an earlier folder) is skipped. */
static void scan_games_in(const char *base)
{
	DIR *dir = opendir(base);
	if (dir == NULL) {
		return;
	}
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL && game_count < MAX_GAMES) {
		if (entry->d_name[0] == '.') {
			continue;
		}
		char path[320];
		struct stat info;
		size_t length = strlen(entry->d_name);
		if (length > 4 && !strcasecmp(entry->d_name + length - 4, PACK_SUFFIX)) {
			/* <name>.3vp game archive (skip it if a folder of the same name is also listed) */
			char name[sizeof(game_names[0])];
			snprintf(name, sizeof(name), "%.*s", (int)(length - 4), entry->d_name);
			/* a short FAT name can be listed in capitals ("EVER17.3VP"): the game's name is
			   in its save files' names, which must match the other consoles' (sync) */
			int lower = 0;
			for (const char *c = name; *c; ++c) lower |= *c >= 'a' && *c <= 'z';
			for (char *c = name; !lower && *c; ++c) *c = (char)tolower((unsigned char)*c);
			int listed = 0;
			for (int i = 0; i < game_count; ++i) listed |= !strcmp(game_names[i], name);
			if (!listed) {
				game_is_kirikiri[game_count] = 0;
				game_is_onscripter[game_count] = 0;
				snprintf(game_bases[game_count], sizeof(game_bases[0]), "%s", base);
				snprintf(game_names[game_count++], sizeof(game_names[0]), "%s", name);
			}
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/" SCRIPT_FILE, base, entry->d_name);
		int kirikiri = 0, onscripter = 0;
		if (stat(path, &info) != 0) {
#ifdef VN_KIRIKIRI
			char target[400];
			snprintf(path, sizeof(path), "%s/%s", base, entry->d_name);
			kirikiri = kirikiri_game_target(path, target, sizeof(target));
#endif
#ifdef VN_ONSCRIPTER
			snprintf(path, sizeof(path), "%s/%s", base, entry->d_name);
			if (!kirikiri) onscripter = onscripter_game_target(path);
#endif
			if (!kirikiri && !onscripter) continue;
		}
		{
			int listed = 0;
			for (int i = 0; i < game_count; ++i) listed |= !strcmp(game_names[i], entry->d_name);
			if (!listed) {
				game_is_kirikiri[game_count] = (unsigned char)kirikiri;
				game_is_onscripter[game_count] = (unsigned char)onscripter;
				snprintf(game_bases[game_count], sizeof(game_bases[0]), "%s", base);
				snprintf(game_names[game_count++], sizeof(game_names[0]), "%s", entry->d_name);
			}
		}
	}
	closedir(dir);
}

/* ---------- backlog ---------- */

static float measure_scale = LOG_SCALE;

static float swap_measure_scale(float scale)
{
	float previous = measure_scale;
	measure_scale = scale;
	return previous;
}

static float measure_text(const char *text, size_t length, void *user)
{
	(void)user;
	if (length == 0) {
		return 0.0f;
	}
	char copy[NVL_PAGE_MAX_BYTES + 1];
	if (length >= sizeof(copy)) {
		length = sizeof(copy) - 1;
	}
	memcpy(copy, text, length);
	copy[length] = '\0';
	C2D_Text parsed;
	float width, height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&parsed, font, measure_buf, copy);
	C2D_TextGetDimensions(&parsed, measure_scale, measure_scale, &width, &height);
	return width;
}

static int backlog_slot(int age)
{
	return (backlog.start + backlog.count - 1 - age) % BACKLOG_MAX;
}

static void backlog_push(const char *speaker, unsigned color, const char *text)
{
	int slot;
	if (backlog.count < BACKLOG_MAX) {
		slot = (backlog.start + backlog.count++) % BACKLOG_MAX;
	} else {
		slot = backlog.start;
		backlog.start = (backlog.start + 1) % BACKLOG_MAX;
	}
	BacklogEntry *entry = &backlog.entries[slot];
	snprintf(entry->speaker, sizeof(entry->speaker), "%s", speaker);
	snprintf(entry->text, sizeof(entry->text), "%s", text);
	entry->color = color;
	log_layout[slot].count = 0;
	snprintf(log_voice[slot], sizeof(log_voice[slot]), "%s", pending_voice);
	pending_voice[0] = '\0';
}

static const WrapLayout *backlog_layout(int slot)
{
	WrapLayout *layout = &log_layout[slot];
	if (layout->count == 0) {
		wrap_text(backlog.entries[slot].text, LOG_WIDTH, measure_text, NULL, layout);
	}
	return layout;
}

static float backlog_height(int slot)
{
	const BacklogEntry *entry = &backlog.entries[slot];
	return (entry->speaker[0] != '\0' ? LOG_SPEAKER_H : 0.0f)
		+ (float)backlog_layout(slot)->count * LOG_LINE_H + LOG_GAP;
}

/* ---------- saving ---------- */

#define RESUME_SLOT (-1)   /* <game>_resume.3vsav: where the player left off */

static void save_path(int slot, char *path, size_t size)
{
	if (slot == RESUME_SLOT) snprintf(path, size, SAVES_DIR "/%s_resume" SAVE_EXT, game_name);
	else snprintf(path, size, SAVES_DIR "/%s_%d" SAVE_EXT, game_name, slot + 1);
}

static void options_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/%s.3vopt", game_name);
}

static int current_textbox_available(void)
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

static void apply_screen_options(void)
{
#ifdef __WIIU__
	top_w = (float)vn_wiiu_set_tv_wide(display_options.tv_wide);
#elif defined(VN_SDL)
#ifdef __ANDROID__
	top_w = 427.0f;   /* phones: the wide top screen in both layouts */
#else
	top_w = getenv("VN_WIDE") != NULL || vn_desktop_mode() ? 427.0f : 400.0f;   /* wide layout */
#endif
	off_tv = vn_desktop_mode();   /* one screen: dialogue and choices stay on the main screen */
#endif
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	vn_set_picture_scaling(display_options.picture_scale);
#endif
}

static void apply_volumes(void)
{
	audio_set_volumes(display_options.master_volume / 10.0f, display_options.music_volume / 10.0f,
		display_options.voice_volume / 10.0f);
}

static void load_display_options(void)
{
	char path[200];
	display_options_defaults(&display_options);
	options_path(path, sizeof(path));
	DisplayOptionsResult result = display_options_load(path, &display_options);
	display_options_apply_game_default(&display_options, result, config.default_nvl);
	apply_volumes();
	apply_screen_options();
	if (result != DISPLAY_OPTIONS_OK && result != DISPLAY_OPTIONS_MISSING) {
		const char *problem = result == DISPLAY_OPTIONS_RECOVERED
			? "Options recovered from backup; check settings files"
			: result == DISPLAY_OPTIONS_MALFORMED ? "Invalid options file" : "Cannot read options";
		if (notice[0] != '\0') {
			size_t used = strlen(notice);
			snprintf(notice + used, sizeof(notice) - used, "; %s", problem);
		} else {
			snprintf(notice, sizeof(notice), "%s%s", problem,
				result == DISPLAY_OPTIONS_RECOVERED ? "" : "; using defaults");
		}
	}
}

/* Options rows 6-8 are the volumes. A steps up and wraps; Left/Right stop at 0 and 10. */
static int *volume_field(DisplayOptions *options, int row)
{
	return row == 6 ? &options->master_volume : row == 7 ? &options->music_volume
		: row == 8 ? &options->voice_volume : NULL;
}

static int option_id(int row);
static void toggle_display_option_ex(int step, int wrap)
{
	int id = option_id(panel_cursor);   /* the row's option (single-screen layouts skip one) */
	DisplayOptions next = display_options;
	char path[200];
	int *volume = volume_field(&next, id);
	if (volume != NULL) {
		int value = *volume + step;
		*volume = wrap ? (value + 11) % 11 : value < 0 ? 0 : value > 10 ? 10 : value;
		if (*volume == *volume_field(&display_options, id)) return;
	} else if (id == 0) {
		if (!current_textbox_available()) {
			snprintf(notice, sizeof(notice), "This game has no custom textbox");
			return;
		}
		next.custom_textbox = !next.custom_textbox;
	} else if (id == 1) {   /* ADV, NVL, and Reader where a phone can be held upright */
		int style = next.reader ? 2 : next.nvl ? 1 : 0;
		int styles = reader_possible() ? 3 : 2;
		style = (style % styles + styles + (step < 0 ? -1 : 1)) % styles;
		next.nvl = style == 1;
		next.reader = style == 2;
	} else if (id == 2) {
		/* Top -> Top, choices below -> Bottom (and back with Left). */
		int mode = next.bottom_text ? 2 : next.touch_choices ? 1 : 0;
		mode = (mode + 3 + step) % 3;
		next.bottom_text = mode == 2;
		next.touch_choices = mode == 1;
	} else if (id == 3) {
		next.text_speed = (next.text_speed + 4 + step) % 4;
	} else if (id == 4) {
		next.auto_speed = (next.auto_speed + 3 + step) % 3;
	} else if (id == 5) {
		next.skip_read = !next.skip_read;
	} else if (id == 9) {
#ifdef __WIIU__
		next.tv_wide = !next.tv_wide;
#else   /* PC, Android: Smooth -> Sharp pixels -> Pixel perfect */
		next.picture_scale = (next.picture_scale + 3 + (step < 0 ? -1 : 1)) % 3;
#endif
	}
	if ((mkdir(ROOT_DIR, 0777) != 0 && errno != EEXIST)
		|| (mkdir(SETTINGS_DIR, 0777) != 0 && errno != EEXIST)) {
		snprintf(notice, sizeof(notice), "Options not saved: cannot create settings directory");
		return;
	}
	options_path(path, sizeof(path));
	DisplayOptionsResult result = display_options_save(path, &next);
	if (result != DISPLAY_OPTIONS_OK && result != DISPLAY_OPTIONS_SAVED_BACKUP_REMAINS) {
		snprintf(notice, sizeof(notice), "Options not saved: check settings file and storage");
		return;
	}
	display_options = next;
	apply_volumes();
	apply_screen_options();
	snprintf(notice, sizeof(notice), "%s", result == DISPLAY_OPTIONS_SAVED_BACKUP_REMAINS
		? "Options saved; remove old settings backup" : "Options saved");
}

static int option_rows(void);
/* Change option `id` by step (the quick menu's sliders): as Options does for its row. */
static void quick_set_option(int id, int step)
{
	int saved = panel_cursor;
	for (int row = 0; row < option_rows(); ++row) {
		if (option_id(row) == id) {
			panel_cursor = row;
			if (id == 3) {   /* text speed: no wrapping past Instant / Slow */
				int want = display_options.text_speed + step;
				if (want >= 0 && want <= 3) {
					for (int k = 0; k < (step < 0 ? -step : step); ++k) toggle_display_option_ex(step < 0 ? -1 : 1, 0);
				}
			} else {
				toggle_display_option_ex(step, 0);
			}
			break;
		}
	}
	panel_cursor = saved;
}

static void toggle_display_option(int step)
{
	toggle_display_option_ex(step, 1);
}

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

static SlotInfo resume_info;   /* the autosave (RESUME_SLOT), for the Saves screen */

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

static void refresh_slots(void)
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

static int save_slot(int slot)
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

static int load_slot(int slot)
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

static int resume_exists(void)
{
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	FILE *file = fopen(path, "rb");
	if (file == NULL) return 0;
	fclose(file);
	return 1;
}

static void resume_checkpoint(int sync)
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
static void engine_save_dir(const char *engine, char *out, size_t size)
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
static void kirikiri_datapath(char *out, size_t size)
{
	engine_save_dir("kirikiri", out, size);
}

/* Reads the game's system save (<dataName>su.ksd: KAG's sflags) for the endings checklist.
   Its file name prefix is the game's own: the newest *su.ksd in the save folder. */
static void kirikiri_load_system_save(void)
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

static void esync_begin(int then_play);
static void esync_exited(void);
static void play_engine(void);
static void kirikiri_start_request_done(void);

/* Play (play_engine): the KiriKiri engine on the game, in its own window; 3DVN waits,
   hidden. */
static void launch_kirikiri(void)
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
static void onscripter_savedir(char *out, size_t size)
{
	engine_save_dir("onscripter", out, size);
	size_t length = strlen(out);
	if (length > 1 && out[length - 1] == '/') out[length - 1] = '\0';
}

/* gloval.sav (NScripter's global variables, 200 and up) for the endings checklist. */
static void onscripter_load_globals(void)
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

static int onscripter_import(int copy, char *message, size_t message_size, int *slots)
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
static int onscripter_auto_import(char *message, size_t size)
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
static int onscripter_share_progress(FtpConn *ftp, int *failed);
static void launch_onscripter(void)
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

static void build_title_items(void)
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

static void begin_game(void)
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

static void start_extras(void)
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

/* ---------- drawing ---------- */

static const u32 COLOR_ACCENT = UI_ACCENT;  /* Ocean slate cyan (ui_style.h, as LIB_* there) */

static u32 rgb_color(unsigned rgb, u8 alpha)
{
	return C2D_Color32((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, alpha);
}

/* The game's own colours (game.3vc): its text box, choices and backdrops keep them. */
static u32 game_accent(void)
{
	return config.has_accent ? rgb_color(config.accent, 255) : COLOR_ACCENT;
}

static u32 game_panel(u8 alpha)
{
	return config.has_panel ? rgb_color(config.panel, alpha) : UI_BG_A(alpha);
}

static u32 game_text(void)
{
	return config.has_text ? rgb_color(config.text, 255) : UI_TEXT;
}

/* 3DVN's own screens (menus, saves, options, backlog, guide, sync...): Ocean slate in every
   game, so they look and read the same everywhere. */
static u32 theme_accent(void)
{
	return COLOR_ACCENT;
}

static u32 theme_panel(u8 alpha)
{
	return UI_BG_A(alpha);
}

/* Buttons and list rows on the bottom screen. */
static u32 theme_item(void)
{
	return UI_ITEM;
}

static u32 theme_text(void)
{
	return UI_TEXT;
}

static u32 theme_dark_text(void)
{
	return UI_ON_ACCENT;
}

static void rect(float x, float y, float w, float h, u32 color, float z)
{
	C2D_DrawRectangle(x, y, z, w, h, color, color, color, color);
}

/* An opaque colour lightened towards white by amount / 255 (a tint without layering). */
static u32 lighten(u32 color, int amount)
{
	u32 out = color & 0xFF000000u;
	for (int shift = 0; shift < 24; shift += 8) {
		int c = (int)((color >> shift) & 0xFF);
		out |= (u32)(c + (255 - c) * amount / 255) << shift;
	}
	return out;
}

/* A rectangle with rounded corners (radius r; quarter circles of 4 triangles each). */
static void round_rect(float x, float y, float w, float h, float r, u32 color, float z)
{
	if (r > w / 2.0f) r = w / 2.0f;
	if (r > h / 2.0f) r = h / 2.0f;
	if (r < 1.0f) {
		rect(x, y, w, h, color, z);
		return;
	}
	/* opaque: overlapping a little hides seams; see-through: an overlap would show darker */
	float overlap = (color >> 24) == 0xFF ? 1.0f : 0.0f;
	rect(x + r - overlap, y, w - 2.0f * r + 2.0f * overlap, h, color, z);
	if (h > 2.0f * r) {
		rect(x, y + r - overlap, r, h - 2.0f * r + 2.0f * overlap, color, z);
		rect(x + w - r, y + r - overlap, r, h - 2.0f * r + 2.0f * overlap, color, z);
	}
	static const float cs[5] = {1.0f, 0.92388f, 0.70711f, 0.38268f, 0.0f};
	const float cx[4] = {x + r, x + w - r, x + w - r, x + r}, cy[4] = {y + r, y + r, y + h - r, y + h - r};
	const float sx[4] = {-1, 1, 1, -1}, sy[4] = {-1, -1, 1, 1};
	for (int c = 0; c < 4; ++c) {
		for (int k = 0; k < 4; ++k) {
			C2D_DrawTriangle(cx[c], cy[c], color,
				cx[c] + sx[c] * r * cs[k], cy[c] + sy[c] * r * cs[4 - k], color,
				cx[c] + sx[c] * r * cs[k + 1], cy[c] + sy[c] * r * cs[3 - k], color, z);
		}
	}
}

static void cam_apply(float *x, float *y, float width, float height, float *scale)
{
	*scale = cam_zoom;
	*x = 200.0f + (*x - 200.0f) * cam_zoom + cam_pan_x;
	*y = 120.0f + (*y - 120.0f) * cam_zoom + cam_pan_y;
	(void)width; (void)height;
}

static void draw_picture_z(const Picture *picture, float x, float y, float alpha, float z)
{
	float scale;
	y += cur_hop;
	cam_apply(&x, &y, (float)picture->width, (float)picture->height, &scale);
	C2D_ImageTint camtint;
	C2D_AlphaImageTint(&camtint, alpha);
	C2D_DrawImageAt(picture->image, x + fx_x, y + fx_y, z, &camtint, scale, scale);
}

static void draw_picture(const Picture *picture, float x, float y, float alpha)
{
	draw_picture_z(picture, x, y, alpha, Z_SPRITE);
}

static void draw_bg_layer(const char *name, float alpha, float z)
{
	if (name[0] == '\0') {
		return;
	}
	Picture *picture = get_picture("bg", name);
	if (picture != NULL) {
		float x = (TOP_W - (float)picture->width) / 2.0f;
		float y = (TOP_H - (float)picture->height) / 2.0f;
		C2D_ImageTint tint;
		C2D_AlphaImageTint(&tint, alpha);
		float scale;
		cam_apply(&x, &y, (float)picture->width, (float)picture->height, &scale);
		C2D_DrawImageAt(picture->image, x + fx_x, y + fx_y, z, &tint, scale, scale);
		return;
	}
	u32 shade = strcmp(name, "white") == 0 ? 255 : strcmp(name, "black") == 0 ? 0 : 70;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32((u8)shade, (u8)shade, (u8)shade, (u8)(alpha * 255)), z);
}

static Picture *ui_image(int which)
{
	/* 3DVN's own buttons and rows look the same in every game (rounded, in the game's colours):
	   a game's button images are not used for them */
	if (which == IMG_ITEM || which == IMG_ITEM_SEL) return NULL;
	return config.images[which][0] != '\0' ? get_picture("ui", config.images[which]) : NULL;
}

/* The game's image stretched over the rectangle, or the flat color if it has none. */
static void draw_panel(int image, float x, float y, float w, float h, u32 color, float z)
{
	Picture *picture = ui_image(image);
	if (picture != NULL) {
		C2D_DrawImageAt(picture->image, x, y, z, NULL, w / (float)picture->width, h / (float)picture->height);
	} else if (w < TOP_W - 1.0f || h < 200.0f) {   /* buttons, rows, boxes: rounded */
		round_rect(x, y, w, h, h < 40.0f ? UI_RADIUS_SMALL : UI_RADIUS, color, z);
	} else {   /* a whole screen's backdrop */
		rect(x, y, w, h, color, z);
	}
}

static void draw_line(const char *text, float x, float y, float scale, u32 color, float z, float max_width);

/* A heading: the line drawn twice, a little apart (the font has one weight: a bold look). */
static void draw_heading(const char *text, float x, float y, float scale, u32 color, float z, float max_width)
{
	draw_line(text, x, y, scale, color, z, max_width);
	draw_line(text, x + 0.45f + 0.35f * scale, y, scale, color, z + 0.0001f, max_width);
}

/* A label centred in a box (buttons): across, and down on the line's height. */
static void draw_centered(const char *text, float x, float y, float w, float h, float scale, u32 color, float z)
{
	if (text[0] == '\0') return;
	C2D_Text parsed;
	float width, height;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextGetDimensions(&parsed, scale, scale, &width, &height);
	float room = w - 16.0f;
	if (width > room && room > 0.0f) {
		scale *= room / width;
		width = room;
	}
	draw_line(text, x + (w - width) / 2.0f, y + (h - 30.0f * scale) / 2.0f, scale, color, z, room);
}

/* The first `visible` bytes of `full`, with a line break wherever the whole text wraps, so a
   word being typed out does not start at the end of one line and jump to the next once it no
   longer fits. Lines are measured with 2 px to spare so the renderer keeps these breaks. */
#define REWRAP_SLACK 1.2f

/* For draw_text_reveal: how many characters of the text each line break of the last
   reveal_with_breaks replaced (a space or a '\n'; none between Japanese characters). */
static unsigned char reveal_break_chars[64];

static void reveal_with_breaks(const char *full, size_t visible, float width, float scale,
	char *out, size_t size)
{
	/* The layout of a line does not change while it is typed out: measure it once
	   (measuring is slow on Wii U, and this runs every frame). */
	static unsigned short starts[64], ends[64];
	static char cached_text[GS_TEXT_LEN];
	static float cached_width = -1.0f, cached_scale;
	static int count;
	if (cached_width != width || cached_scale != scale || strncmp(cached_text, full, sizeof(cached_text))) {
		float previous_scale = measure_scale;
		measure_scale = scale;
		count = wrap_text_lines(full, width - 2.0f, measure_text, NULL, starts, ends, 64);
		measure_scale = previous_scale;
		snprintf(cached_text, sizeof(cached_text), "%s", full);
		cached_width = width;
		cached_scale = scale;
	}
	size_t used = 0;
	if (count <= 0 || count >= 64) {   /* fall back to the plain prefix */
		memset(reveal_break_chars, 1, sizeof(reveal_break_chars));   /* its own '\n's */
		used = visible < size - 1 ? visible : size - 1;
		memcpy(out, full, used);
		out[used] = '\0';
		return;
	}
	for (int i = 0; i < count && starts[i] < visible; ++i) {
		if (i > 0) {
			unsigned replaced = 0;
			for (size_t b = ends[i - 1]; b < starts[i]; ++b) replaced += ((unsigned char)full[b] & 0xC0) != 0x80;
			reveal_break_chars[i - 1] = (unsigned char)(replaced < 255 ? replaced : 255);
		}
		if (i > 0 && used + 1 < size) out[used++] = '\n';
		size_t end = ends[i] < visible ? ends[i] : visible;
		size_t n = end > starts[i] ? end - starts[i] : 0;
		if (used + n >= size) n = size - 1 - used;
		memcpy(out + used, full + starts[i], n);
		used += n;
	}
	out[used] = '\0';
}

/* game.3vc text_shadow: dialogue and names in the box get a soft dark shadow (as the KID
   engine's), drawn first, about one original 800x600 pixel down and right. */
static int text_shadow;
static float pending_clip;   /* draw_text_reveal: the clip for the next draw_line (both copies) */
#define SHADOW_OFFSET 0.5f

static u32 shadow_color(u32 color)
{
	return C2D_Color32(0, 0, 0, (u8)((float)(color >> 24) * 0.7f));
}

static void draw_wrapped(const char *text, float x, float y, float width, float scale, u32 color, float z)
{
	if (text[0] == '\0') {
		return;
	}
	C2D_Text parsed;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextOptimize(&parsed);
	if (text_shadow) {
		C2D_DrawText(&parsed, C2D_WithColor | C2D_WordWrap, x + SHADOW_OFFSET, y + SHADOW_OFFSET, z - 0.001f,
			scale, scale, shadow_color(color), width);
	}
	C2D_DrawText(&parsed, C2D_WithColor | C2D_WordWrap, x, y, z, scale, scale, color, width);
}

/* Shrinks the text if needed so it fits on one line. */
static void draw_line(const char *text, float x, float y, float scale, u32 color, float z, float max_width)
{
	if (text[0] == '\0') {
		return;
	}
	C2D_Text parsed;
	float width, height;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextOptimize(&parsed);
	C2D_TextGetDimensions(&parsed, scale, scale, &width, &height);
	if (max_width > 0.0f && width > max_width) {
		scale *= max_width / width;
	}
	float clip = pending_clip;
	pending_clip = 0.0f;
	if (text_shadow) {
#ifdef VN_SDL
		if (clip > 0.0f) vn_clip_next_text(clip);
#endif
		C2D_DrawText(&parsed, C2D_WithColor, x + SHADOW_OFFSET, y + SHADOW_OFFSET, z - 0.001f, scale, scale,
			shadow_color(color));
	}
#ifdef VN_SDL
	if (clip > 0.0f) vn_clip_next_text(clip);
#else
	(void)clip;
#endif
	C2D_DrawText(&parsed, C2D_WithColor, x, y, z, scale, scale, color);
}

/* Largest scale (at most `scale`, at least 60% of it) at which the whole text wraps
   into `height` pixels, so long lines never run off the bottom of the text box. */
static float fit_text_scale(const char *text, float width, float height, float scale)
{
	static unsigned short starts[GS_TEXT_LEN], ends[GS_TEXT_LEN];
	static char cached_text[GS_TEXT_LEN];
	static float cached_width, cached_height, cached_scale, cached_result;
	if (cached_width == width && cached_height == height && cached_scale == scale
		&& !strncmp(cached_text, text, sizeof(cached_text))) {
		return cached_result;
	}
	float previous_scale = measure_scale;
	float fitted = scale;
	int fits = 0;
	for (int step = 0; step < 10; ++step) {
		measure_scale = fitted;
		int count = wrap_text_lines(text, width, measure_text, NULL, starts, ends, GS_TEXT_LEN);
		C2D_Text metric;
		float line_height;
		C2D_TextBufClear(measure_buf);
		C2D_TextFontParse(&metric, font, measure_buf, "Ag");
		C2D_TextGetDimensions(&metric, fitted, fitted, NULL, &line_height);
		fits = count * line_height <= height;
		if (fits || fitted <= scale * 0.6f) {
			break;
		}
		fitted = fmaxf(scale * 0.6f, fitted * 0.94f);
	}
	measure_scale = previous_scale;
	if (fitted < scale || !fits) {
		TEST_LOG("%s %.0f%% %.70s", fits ? "FIT" : "OVERFLOW", fitted / scale * 100.0f, text);
	}
	snprintf(cached_text, sizeof(cached_text), "%s", text);
	cached_width = width;
	cached_height = height;
	cached_scale = scale;
	cached_result = fitted;
	return fitted;
}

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

static size_t utf8_prefix(const char *text, size_t chars);

#ifdef VN_SDL
/* Draws dialogue whose lines are already broken ('\n'), line by line, revealing `reveal`
   characters: whole lines as they are, the line being typed clipped at a width that grows
   smoothly through each character (the renderer fades its edge). Each line's text stays
   the same while it types, so it is rendered once instead of every frame. */
static void draw_text_reveal(const char *text, float x, float y, float scale, u32 color, float reveal)
{
	float previous_scale = measure_scale;
	measure_scale = scale;
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	int row = 0;
	for (const char *start = text; *start != '\0' && reveal > 0.0f; ++row) {
		const char *end = strchr(start, '\n');
		size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
		if (length >= GS_TEXT_LEN) length = GS_TEXT_LEN - 1;
		size_t chars = 0;
		for (size_t b = 0; b < length; ++b) chars += ((unsigned char)start[b] & 0xC0) != 0x80;
		char line[GS_TEXT_LEN];
		memcpy(line, start, length);
		line[length] = '\0';
		if (reveal < (float)chars) {
			size_t whole = (size_t)reveal;
			size_t at = utf8_prefix(line, whole), next = utf8_prefix(line, whole + 1);
			float left = measure_text(line, at, NULL), right = measure_text(line, next, NULL);
			float clip = left + (right - left) * (reveal - (float)whole);
			if (clip > 0.0f) {
				pending_clip = clip;   /* draw_line clips the text and its shadow */
				draw_line(line, x, y + (float)row * line_height, scale, color, Z_TEXT, 0.0f);
			}
			break;
		}
		draw_line(line, x, y + (float)row * line_height, scale, color, Z_TEXT, 0.0f);
		/* the line break stands for what it replaced: a space, a '\n', or nothing (CJK) */
		reveal -= (float)chars + (row < 64 ? (float)reveal_break_chars[row] : 1.0f);
		if (end == NULL) break;
		start = end + 1;
	}
	measure_scale = previous_scale;
}
#endif

static size_t utf8_prefix(const char *text, size_t chars);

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

static size_t utf8_prefix(const char *text, size_t chars)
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

static u32 speaker_color(unsigned rgb)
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

/* PC: the menus on the main screen answer the mouse. Each frame their rows note where they
   were drawn and which cursor they belong to; the mouse over a row moves that cursor there,
   a click also chooses it (A). */
typedef struct {
	float x, y, w, h;
	int *cursor, index;
} HotRow;
static HotRow hot_rows[40];
static int hot_count;

static void hot_add(float x, float y, float w, float h, int *cursor, int index)
{
	if (hot_count < (int)(sizeof(hot_rows) / sizeof(hot_rows[0])))
		hot_rows[hot_count++] = (HotRow){x, y, w, h, cursor, index};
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

/* The game's full-screen image if it has one, otherwise a dark tint over the scene. */
static void draw_backdrop(int image, u8 tint_alpha)
{
	Picture *picture = ui_image(image);
	if (picture != NULL) {
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, 255), Z_BOX);
		C2D_DrawImageAt(picture->image, (TOP_W - (float)picture->width) / 2.0f,
			(TOP_H - (float)picture->height) / 2.0f, Z_BOX + 0.01f, NULL, 1.0f, 1.0f);
	} else {
		rect(0, 0, TOP_W, TOP_H, config.has_panel ? theme_panel(tint_alpha)
			: C2D_Color32(6, 10, 14, tint_alpha), Z_BOX);
	}
}

static int options_clay_wide(void);
static void draw_backlog_clay(void);

static void draw_backlog(void)
{
	if (options_clay_wide()) {   /* one picture (TV, the PC's window): the Clay layout */
		draw_backlog_clay();
		return;
	}
	draw_backdrop(IMG_BACKLOG_BG, 244);

	float bottom = TOP_H - 4.0f;
	for (int age = backlog_view; age < backlog.count; ++age) {
		int slot = backlog_slot(age);
		const BacklogEntry *entry = &backlog.entries[slot];
		const WrapLayout *layout = backlog_layout(slot);
		float y = bottom - backlog_height(slot);
		float cursor = y;
		if (entry->speaker[0] != '\0') {
			draw_line(entry->speaker, 14, cursor, LOG_SCALE, speaker_color(entry->color),
				Z_OVERLAY_TEXT, 0.0f);
			cursor += LOG_SPEAKER_H;
		}
		for (int line = 0; line < layout->count; ++line, cursor += LOG_LINE_H) {
			char text[GS_TEXT_LEN];
			size_t length = (size_t)(layout->end[line] - layout->start[line]);
			memcpy(text, entry->text + layout->start[line], length);
			text[length] = '\0';
			draw_line(text, 14, cursor, LOG_SCALE, theme_text(),
				Z_OVERLAY_TEXT, 0.0f);
		}
		bottom = y;
		if (bottom < 0.0f) {
			break;
		}
	}

	rect(0, 0, TOP_W, 17, theme_panel(255), Z_HEADER);
	char header[64];
	snprintf(header, sizeof(header), "BACKLOG   %d / %d", backlog.count - backlog_view, backlog.count);
	draw_line(header, 8, 1, 0.45f, theme_accent(), Z_HEADER_TEXT, 0.0f);
	draw_line(HINT("Up/Down scroll   B close"), 232, 2, 0.4f, C2D_Color32(150, 170, 165, 255),
		Z_HEADER_TEXT, 0.0f);
}

/* Backlog on the bottom screen: newest line at the bottom, swipe to scroll, tap a line to
   hear its voice again. Rows show the speaker and the start of the line. */
#define LOG_ROWS log_rows()
#define LOG_ROW_H log_row_h()
#define LOG_TOP log_top()
static float log_row_h(void) { return lower_h() > 240.0f ? 62.0f : 36.0f; }   /* a phone upright: two lines */
static float log_top(void) { return lower_h() > 240.0f ? 70.0f : 24.0f; }
static int log_drag, log_drag_moved;   /* touch drag state */
static float log_drag_y, log_drag_x, log_drag_start;

static int log_rows(void)   /* 5 on a 240-tall screen, more on a taller one (Reader) */
{
	float bottom = lower_h() > 240.0f ? lower_h() - 64.0f : lower_h() - 36.0f;
	int fit = (int)((bottom - LOG_TOP) / LOG_ROW_H);
	return fit < 5 ? 5 : fit;
}
static int hit_button(const Button *buttons, int count, const touchPosition *touch);
/* The Close button beside the hint along the bottom edge. */
static Button log_close_button(void)
{
	if (lower_h() > 240.0f) return (Button){LIB_PAD, lower_h() - 54.0f, BOTTOM_W - 2.0f * LIB_PAD, 40.0f, "Back to the story"};
	return (Button){BOTTOM_W - 86.0f, lower_h() - 32.0f, 72.0f, 28.0f, "Close"};
}

static int backlog_row_age(int row)   /* row 0 is the top one */
{
	return backlog_view + (LOG_ROWS - 1 - row);
}

static void scroll_backlog(int direction);

/* A round-cornered button with a play triangle (voice replay in the backlog). */
static void draw_play_icon(float x, float y, float size)
{
	const u32 face = theme_accent();
	const float r = size * 0.22f;
	rect(x + r, y, size - 2 * r, size, face, Z_BOX + 0.01f);
	rect(x, y + r, size, size - 2 * r, face, Z_BOX + 0.01f);
	rect(x + r * 0.3f, y + r * 0.3f, size - r * 0.6f, size - r * 0.6f, face, Z_BOX + 0.01f);
	const u32 mark = theme_dark_text();
	float cx = x + size * 0.54f, cy = y + size * 0.5f, h = size * 0.24f;
	C2D_DrawTriangle(cx - h * 0.8f, cy - h, mark, cx - h * 0.8f, cy + h, mark, cx + h * 1.0f, cy, mark, Z_BOX + 0.02f);
}



static void draw_backlog_touch(void)
{
	if (lower_h() > 240.0f) {   /* a phone upright: the Clay layout */
		draw_backlog_clay();
		return;
	}
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	draw_line("Backlog", 14, 4, 0.5f, theme_accent(), Z_TEXT, 0.0f);
	char where[32];
	snprintf(where, sizeof(where), "%d / %d", backlog.count - backlog_view, backlog.count);
	draw_line(where, BOTTOM_W - 70, 6, 0.4f, dim, Z_TEXT, 0.0f);
	for (int row = 0; row < LOG_ROWS; ++row) {
		int age = backlog_row_age(row);
		if (age < 0 || age >= backlog.count) continue;
		int slot = backlog_slot(age);
		const BacklogEntry *entry = &backlog.entries[slot];
		float y = LOG_TOP + row * LOG_ROW_H;
		int voiced = log_voice[slot][0] != '\0';
		rect(8, y, BOTTOM_W - 16, LOG_ROW_H - 4, theme_item(), Z_BOX);
		float text_w = BOTTOM_W - (voiced ? 64.0f : 32.0f);
		if (entry->speaker[0]) {
			draw_line(entry->speaker, 14, y + 1, 0.36f, speaker_color(entry->color), Z_TEXT, text_w);
		}
		/* the start of the line, cut to fit */
		char shown[GS_TEXT_LEN];
		const char *text = entry->text;
		while (*text == '\n' || *text == ' ') ++text;
		snprintf(shown, sizeof(shown), "%s", text);
		for (char *c = shown; *c; ++c) if (*c == '\n') *c = ' ';
		float previous = measure_scale;
		measure_scale = 0.4f;
		size_t length = strlen(shown);
		while (length > 0 && measure_text(shown, length, NULL) > text_w) {
			do --length; while (length > 0 && ((unsigned char)shown[length] & 0xC0) == 0x80);
		}
		measure_scale = previous;
		if (length < strlen(shown) && length > 3) strcpy(shown + length - 3, "...");
		draw_line(shown, 14, y + (entry->speaker[0] ? 15.0f : 8.0f), 0.4f, theme_text(), Z_TEXT, 0.0f);
		if (voiced) {
			draw_play_icon(BOTTOM_W - 46, y + 4, LOG_ROW_H - 12);
		}
	}
	draw_line(HINT("Swipe to scroll   Tap a line: voice"), 14, lower_h() - 26.0f, 0.38f, dim, Z_TEXT, BOTTOM_W - 110);
	Button close = log_close_button();
	draw_panel(IMG_ITEM, close.x, close.y, close.w, close.h, theme_item(), Z_BOX);
	draw_centered(close.label, close.x, close.y, close.w, close.h, 0.45f, theme_text(), Z_TEXT);
}

static void backlog_touch_input(u32 down, u32 held)
{
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		Button close = log_close_button();
		if (hit_button(&close, 1, &touch) == 0) {
			close_panel();
			return;
		}
		log_drag = 1;
		log_drag_moved = 0;
		log_drag_y = touch.py;
		return;
	}
	if (log_drag && (held & KEY_TOUCH)) {
		hidTouchRead(&touch);
		float delta = (float)touch.py - log_drag_y;
		/* dragging down shows older lines, like scrolling a list */
		while (delta >= LOG_ROW_H * 0.6f) {
			scroll_backlog(1);
			log_drag_y += LOG_ROW_H * 0.6f;
			delta -= LOG_ROW_H * 0.6f;
			log_drag_moved = 1;
		}
		while (delta <= -LOG_ROW_H * 0.6f) {
			scroll_backlog(-1);
			log_drag_y -= LOG_ROW_H * 0.6f;
			delta += LOG_ROW_H * 0.6f;
			log_drag_moved = 1;
		}
		if (delta > 6.0f || delta < -6.0f) log_drag_moved = 1;
		return;
	}
	if (log_drag && !(held & KEY_TOUCH)) {   /* released */
		log_drag = 0;
		if (!log_drag_moved && log_drag_y >= LOG_TOP) {
			int row = (int)((log_drag_y - LOG_TOP) / LOG_ROW_H);
			int age = backlog_row_age(row);
			if (row >= 0 && row < LOG_ROWS && age >= 0 && age < backlog.count) {
				const char *voice = log_voice[backlog_slot(age)];
				if (voice[0]) {
					GsEvent replay;
					memset(&replay, 0, sizeof(replay));
					snprintf(replay.asset, sizeof(replay.asset), "%s", voice);
					audio_stop_sfx();
					play_audio_event(&replay, 0);
				}
			}
		}
	}
}

static void draw_game_menu(void)
{
	draw_backdrop(IMG_MENU_BG, 225);
	const float row = menu_count > 6 ? 22.0f : menu_count > 5 ? 29.0f : 34.0f;
	const float height = menu_count > 6 ? 20.0f : menu_count > 5 ? 25.0f : 28.0f;
	draw_line(config.menu_title[0] != '\0' ? config.menu_title : "Menu", 60, 14, 0.8f,
		theme_accent(), Z_OVERLAY_TEXT, TOP_W - 120);
	float y = menu_count > 6 ? 42.0f : menu_count > 5 ? 48.0f : 62.0f;
	for (int index = 0; index < menu_count; ++index, y += row) {
		int selected = index == menu_cursor_item;
		draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, 70, y, TOP_W - 140, height,
			selected ? theme_accent() : theme_panel(215), Z_OVERLAY);
		hot_add(70, y, TOP_W - 140, height, &menu_cursor_item, index);
		draw_line(config.labels[menu_items[index]], 82, y + (menu_count > 6 ? 2.0f : 5.0f), menu_count > 6 ? 0.5f : 0.55f,
			selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_OVERLAY_TEXT, TOP_W - 164);
	}
	draw_line(HINT("D-pad choose   A confirm   B back"), 70, 224, 0.4f, C2D_Color32(150, 170, 165, 255),
		Z_OVERLAY_TEXT, 0.0f);
	char status[32];   /* bottom right: the time and the battery */
	clock_battery_text(status, sizeof(status));
	float previous = swap_measure_scale(0.4f);
	float width = measure_text(status, strlen(status), NULL);
	swap_measure_scale(previous);
	draw_line(status, TOP_W - 14.0f - width, 224, 0.4f, C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

#if defined(__WIIU__) || (defined(VN_SDL) && !defined(__PSP__))
#define OPTION_ROWS 10   /* + TV screen (Wii U) / Pictures (PC, Android) */
#else
#define OPTION_ROWS 9
#endif
/* Options rows in view: 6, or all that fit a taller lower screen (a phone upright) */
#define OPTION_VISIBLE option_visible()
static int option_rows(void);
static int option_visible(void)
{
	int fit = (int)((lower_h() - 36.0f - TALL_LIFT - 8.0f - (lower_h() > 240.0f ? 80.0f : 34.0f) + 5.0f) / 35.0f);   /* as LIST_EXTRA_Y */
	if (fit > option_rows()) fit = option_rows();
	return fit < 6 ? 6 : fit;
}
static int option_top;   /* first Options row shown; follows the cursor */

/* Single-screen layouts (PSP, the PC's desktop window, Android) have no lower screen to put
   the text on, so their Options skip "Text screen" (row 2). Rows are what is listed; ids are
   the options as numbered everywhere else. */
static int single_screen_options(void)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	return vn_single_screen();
#else
	return 0;
#endif
}

static int option_rows(void)
{
	return OPTION_ROWS - (single_screen_options() ? 1 : 0);
}

static int option_id(int row)
{
	return single_screen_options() && row >= 2 ? row + 1 : row;
}

static int option_first(void)
{
	if (panel_cursor < option_top) option_top = panel_cursor;
	if (panel_cursor >= option_top + OPTION_VISIBLE) option_top = panel_cursor - OPTION_VISIBLE + 1;
	if (option_top > option_rows() - OPTION_VISIBLE) option_top = option_rows() - OPTION_VISIBLE;
	if (option_top < 0) option_top = 0;
	return option_top;
}

/* Labels and current values of the Options rows. */
static void option_texts(const char **labels, const char **values)
{
	static const char *speeds[] = {"Slow", "Normal", "Fast", "Instant"};
	static const char *waits[] = {"Short", "Normal", "Long"};
	static const char *names[OPTION_ROWS] = {"Textbox", "Display style", "Text screen", "Text speed",
		"Auto speed", "Fast-forward", "Master volume", "Music volume", "Voice volume"
#ifdef __WIIU__
		, "TV screen"
#elif defined(VN_SDL) && !defined(__PSP__)
		, "Pictures"
#endif
	};
	static char volumes[3][8];
	for (int i = 0; i < 3; ++i) {
		snprintf(volumes[i], sizeof(volumes[i]), "%d", *volume_field(&display_options, 6 + i));
		values[6 + i] = volumes[i];
	}
	for (int i = 0; i < OPTION_ROWS; ++i) labels[i] = names[i];
	values[0] = display_options_use_custom(&display_options, current_textbox_available()) ? "Custom" : "Default";
	values[1] = display_options.reader && reader_possible() ? "Reader (upright)" : display_options.nvl ? "NVL" : "ADV";
	values[2] = display_options.bottom_text ? "Bottom" : display_options.touch_choices ? "Top, choices below" : "Top";
	values[3] = speeds[display_options.text_speed & 3];
	values[4] = waits[display_options.auto_speed % 3];
	values[5] = display_options.skip_read ? "Read only" : "All";
#ifdef __WIIU__
	values[9] = display_options.tv_wide ? "Wide" : "Normal";
#elif defined(VN_SDL) && !defined(__PSP__)
	static const char *scalings[] = {"Smooth", "Sharp pixels", "Pixel perfect"};
	values[9] = scalings[display_options.picture_scale % 3];
#endif
	for (int row = 0; row < option_rows(); ++row) {   /* listed rows, in order */
		labels[row] = labels[option_id(row)];
		values[row] = values[option_id(row)];
	}
}

static int options_clay_wide(void);
static void draw_options_clay(float width, float height, int wide);

static void draw_options(void)
{
	if (options_clay_wide()) {   /* one picture (TV, the PC's window): the Clay layout, two columns */
		draw_options_clay(TOP_W, TOP_H, 1);
		return;
	}
	const float ox = SCENE_X;   /* centred on a wide TV screen */
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line(config.labels[LABEL_OPTIONS], ox + 40, 14, 0.7f, theme_accent(), Z_OVERLAY_TEXT, 320);
	const char *labels[OPTION_ROWS], *values[OPTION_ROWS];
	option_texts(labels, values);
	int first = option_first();
	for (int i = first; i < first + OPTION_VISIBLE; ++i) {
		float y = 46.0f + (float)(i - first) * 27.0f;
		int selected = i == panel_cursor;
		draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, ox + 40, y, 320, 24,
			selected ? theme_accent() : theme_panel(215), Z_OVERLAY);
		hot_add(ox + 40, y, 320, 24, &panel_cursor, i);
		u32 color = selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text();
		draw_line(labels[i], ox + 52, y + 4, 0.46f, color, Z_OVERLAY_TEXT, 155);
		const int *volume = volume_field(&display_options, option_id(i));
		if (volume != NULL) {   /* slider: track, filled part, value */
			rect(ox + 216, y + 10, 100, 4, C2D_Color32(255, 255, 255, 60), Z_OVERLAY_TEXT);
			rect(ox + 216, y + 10, 10.0f * (float)*volume, 4, color, Z_OVERLAY_TEXT + 0.001f);
			rect(ox + 214 + 10.0f * (float)*volume, y + 6, 4, 12, color, Z_OVERLAY_TEXT + 0.002f);
			draw_line(values[i], ox + 326, y + 4, 0.46f, color, Z_OVERLAY_TEXT, 30);
		} else {
			draw_line(values[i], ox + 216, y + 4, 0.46f, color, Z_OVERLAY_TEXT, 130);
		}
	}
	/* scrollbar: the list is longer than the box */
	float track = OPTION_VISIBLE * 27.0f - 3.0f;
	rect(ox + 364, 46, 3, track, C2D_Color32(255, 255, 255, 40), Z_OVERLAY);
	rect(ox + 364, 46 + track * (float)first / option_rows(), 3, track * OPTION_VISIBLE / option_rows(),
		theme_accent(), Z_OVERLAY + 0.001f);
	draw_line(first + OPTION_VISIBLE < option_rows() ? HINT("A / Left / Right change   B back   Down: more")
		: HINT("A / Left / Right change   B back"), ox + 40, 213, 0.4f,
		C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

static int list_first(int cursor, int total);
static void draw_list_row(float y, const char *label, int selected);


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

static void draw_slot_list(void);
static void draw_quit_confirm(void);

static char continue_here_label[64], continue_server_label[64];

static const char *title_item_label(int item)
{
	switch (item) {
	case TITLE_START: return config.title_start;
	case TITLE_LOAD: return config.title_load;
	case TITLE_OPTIONS: return config.title_options;
	case TITLE_EXTRAS: return config.title_extras;
	case TITLE_ENDINGS: return config.labels[LABEL_ENDINGS];
	case TITLE_GUIDE: return config.labels[LABEL_GUIDE];
	case TITLE_SYNC: return config.labels[LABEL_SYNC];
	case TITLE_CONTINUE: return "Continue";
	case TITLE_KIRIKIRI: return "Play (KiriKiri)";
	case TITLE_KIRIKIRI_IMPORT: return "Import saves";
	case TITLE_ONSCRIPTER: return "Play (ONScripter)";
	case TITLE_ONSCRIPTER_IMPORT: return "Import saves";
	case TITLE_WAIT: return "Checking the server...";
	case TITLE_HERE: return continue_here_label;
	case TITLE_SERVER: return continue_server_label;
	default: return "";
	}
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

static void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint);
static int options_clay_wide(void);

static void draw_title_menu(void)
{
	if (options_clay_wide()) {   /* one picture: the game's menu picture, a Clay card over it */
		draw_backdrop(IMG_MENU_BG, 255);
		const char *labels[9];
		for (int index = 0; index < title_count; ++index) labels[index] = title_item_label(title_items[index]);
		clay_choice_panel(config.title[0] != '\0' ? config.title : game_name, NULL, labels, title_count, &title_cursor,
			notice[0] != '\0' ? notice : HINT("Up / Down choose   A confirm   B game list"));
		return;
	}
	draw_backdrop(IMG_MENU_BG, 255);
	const char *title = config.title[0] != '\0' ? config.title : game_name;
	draw_line(title, 24, 25, 0.8f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 48);
	rect(40, 58, TOP_W - 80, 1, theme_accent(), Z_OVERLAY);
	/* up to 4 rows at the usual spacing; more (Endings, Guide) closer together */
	float spacing = title_count > 4 ? 146.0f / (float)title_count : 34.0f;
	float first = title_count > 4 ? 68.0f : 76.0f;
	for (int index = 0; index < title_count; ++index) {
		draw_list_row(first + (float)index * spacing,
			title_item_label(title_items[index]), index == title_cursor);
		hot_add(40, first + (float)index * spacing, TOP_W - 80, 22, &title_cursor, index);
	}
#ifdef VN_SDL
	int one_screen = vn_desktop_mode();
#else
	int one_screen = 0;   /* 3DS: the notice is on the bottom screen */
#endif
	if (notice[0] != '\0' && one_screen) {   /* one screen: the notice where the hint was */
		draw_line(notice, 40, 224, 0.4f, C2D_Color32(255, 200, 120, 255), Z_OVERLAY_TEXT, TOP_W - 80);
	} else {
		draw_line(HINT("D-pad choose   A confirm   B game list"), 40, 224, 0.4f,
			C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
	}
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
static int hit_button(const Button *buttons, int count, const touchPosition *touch);
#ifdef VN_ANDROID_LISTS
static u32 exit_armed_at;   /* the game list's Exit was chosen once (ms); a second time quits */
#endif
static int touch_list_buttons(Button *out, const char *const *labels, int count, const char *extra);
static void draw_touch_list(const char *header, const char *const *labels, int count, int cursor,
	const char *extra);

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
/* Wii U: START asks where to go (Homebrew Launcher, Wii U Menu) instead of quitting.
   VN_EXIT_MENU_TEST builds the same menu on PC, with stand-ins, to test it. */
#define EXIT_MENU 1
#ifdef VN_EXIT_MENU_TEST
static int vn_wiiu_can_exit_to_hbl(void) { return getenv("VN_NO_HBL") == NULL; }
static int vn_wiiu_exit_to_hbl(void) { TEST_LOG("EXIT hbl"); fprintf(stderr, "EXIT hbl\n"); return 2; }
static void vn_wiiu_exit_to_menu(void) { fprintf(stderr, "EXIT menu\n"); }
#endif
enum { EXIT_HBL, EXIT_WIIU_MENU };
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
static int choose_exit(int item)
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

/* ---------- Clay (third_party/clay): the layout of 3DVN's own screens ----------
   Screens are described as nested boxes; Clay places them for the screen they are on, and
   clay_draw draws its list of rectangles and texts with round_rect and draw_line (pictures,
   icons and knobs are drawn afterwards into boxes it left room for). A layout's commands
   live only until the next Clay_BeginLayout. */
#include "../third_party/clay/clay.h"

static int clay_ready;
static void clay_error(Clay_ErrorData error)
{
	if (getenv("VN_CLAY_DEBUG")) fprintf(stderr, "clay error %d: %.*s\n", (int)error.errorType, (int)error.errorText.length, error.errorText.chars);
}

static Clay_Dimensions clay_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *user)
{
	(void)user;
	char buffer[256];
	size_t length = text.length < (int32_t)sizeof(buffer) - 1 ? (size_t)text.length : sizeof(buffer) - 1;
	memcpy(buffer, text.chars, length);
	buffer[length] = '\0';
	float previous = measure_scale;
	measure_scale = (float)config->fontSize / 30.0f;
	float width = measure_text(buffer, length, NULL);
	measure_scale = previous;
	return (Clay_Dimensions){width + (config->fontId == 1 ? 1.0f : 0.0f), (float)config->fontSize};
}

static void clay_setup(float width, float height)
{
	if (!clay_ready) {
		Clay_SetMaxElementCount(1024);
		Clay_SetMaxMeasureTextCacheWordCount(2048);
		uint32_t size = Clay_MinMemorySize();
		void *memory = malloc(size);
		if (memory == NULL) return;
		Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(size, memory), (Clay_Dimensions){width, height},
			(Clay_ErrorHandler){clay_error, 0});
		Clay_SetMeasureTextFunction(clay_measure, NULL);
		clay_ready = 1;
	}
	Clay_SetLayoutDimensions((Clay_Dimensions){width, height});
}

static u32 clay_color(Clay_Color c)
{
	return C2D_Color32((u8)c.r, (u8)c.g, (u8)c.b, (u8)c.a);
}

/* Draws Clay's commands: rectangles as (rounded) boxes, texts as lines; z from z_box / z_text
   in drawing order. */
static void clay_draw(Clay_RenderCommandArray commands, float z_box, float z_text)
{
	for (int32_t i = 0; i < commands.length; ++i) {
		Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
		Clay_BoundingBox b = c->boundingBox;
		float order = (float)i * 0.00002f;
		if (c->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE) {
			Clay_RectangleRenderData *r = &c->renderData.rectangle;
			if (r->backgroundColor.a <= 0.0f) continue;
			round_rect(b.x, b.y, b.width, b.height, r->cornerRadius.topLeft, clay_color(r->backgroundColor), z_box + order);
			if (r->cornerRadius.topLeft > 0.0f && r->cornerRadius.bottomLeft <= 0.0f && b.height > 2.0f * r->cornerRadius.topLeft)
				rect(b.x, b.y + b.height / 2.0f, b.width, b.height / 2.0f, clay_color(r->backgroundColor), z_box + order);   /* top corners only (a sheet) */
		} else if (c->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
			Clay_TextRenderData *t = &c->renderData.text;
			char buffer[256];
			size_t length = t->stringContents.length < (int32_t)sizeof(buffer) - 1 ? (size_t)t->stringContents.length : sizeof(buffer) - 1;
			memcpy(buffer, t->stringContents.chars, length);
			buffer[length] = '\0';
			float scale = (float)t->fontSize / 30.0f, y = b.y + (b.height - 30.0f * scale) / 2.0f;
			if (t->fontId == 1) draw_heading(buffer, b.x, y, scale, clay_color(t->textColor), z_text + order, 0.0f);
			else draw_line(buffer, b.x, y, scale, clay_color(t->textColor), z_text + order, 0.0f);
		}
	}
}

static Clay_String clay_str(const char *text)
{
	return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(text), .chars = text};
}

#define CC(c) ((Clay_Color){(float)(((c) >> 0) & 0xFF), (float)(((c) >> 8) & 0xFF), (float)(((c) >> 16) & 0xFF), (float)(((c) >> 24) & 0xFF)})

/* A question or a short menu on one picture (TV, the PC's window), laid out with Clay: a card
   over the dimmed scene with a heading, a line of text, the choices as buttons (the cursor's
   in the accent colour; the mouse answers them, hot_rows) and a hint. */
static Clay_BoundingBox choice_box[12];   /* the card's buttons as last drawn (taps) */
static int choice_box_count;

/* The card itself: on one picture's main screen (lower 0: over the dimmed scene, the mouse
   moves *cursor) or a phone's tall lower page (lower 1: wider, bigger buttons for fingers).
   shown: the highlighted choice. */
static void clay_choice_card(int lower, const char *title, const char *text, const char *const *labels, int count,
	int shown, int *cursor, const char *hint)
{
	const float W = lower ? BOTTOM_W : TOP_W, H = lower ? lower_h() : TOP_H;
	const Clay_Color card = CC(UI_SHEET), item = CC(LIB_CARD), fg = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	const int compact = !lower && count > 4;   /* many choices on 240 lines: smaller and closer */
	const float button_h = lower ? 46.0f : compact ? 20.0f : 26.0f;
	const float zb = lower ? Z_BOX : Z_OVERLAY, zt = lower ? Z_TEXT : Z_OVERLAY_TEXT;
	if (lower) rect(0, 0, W, H, LIB_BG, Z_BG + 0.02f);
	else rect(0, 0, W, H, UI_BG_A(200), Z_OVERLAY - 0.02f);
	choice_box_count = 0;
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = {LIB_PAD, LIB_PAD, 0, 0},
		.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
		CLAY({.layout = {.sizing = {lower ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(W * 0.62f), CLAY_SIZING_FIT(0)},
			.padding = {16, 16, compact ? 10 : 16, compact ? 8 : 14}, .childGap = lower ? 10 : compact ? 4 : 7,
			.layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_SHEET)}) {
			if (title != NULL && title[0]) CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = lower ? 22 : 18, .fontId = 1}));
			if (text != NULL && text[0]) CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = lower ? 14 : 12}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(lower ? 4 : 2)}}}) {}
			for (int i = 0; i < count; ++i) {
				int on = i == shown;
				CLAY({.id = CLAY_IDI("dchoice", i), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(button_h)},
					.padding = {14, 14, 0, 0}, .childAlignment = {lower ? CLAY_ALIGN_X_CENTER : CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
					.backgroundColor = on ? accent : item, .cornerRadius = CLAY_CORNER_RADIUS(button_h / 2.0f)}) {
					CLAY_TEXT(clay_str(labels[i]), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : fg, .fontSize = lower ? 16 : compact ? 11 : 13,
						.wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			}
			if (hint != NULL && hint[0]) CLAY_TEXT(clay_str(hint), CLAY_TEXT_CONFIG({.textColor = notice[0] ? accent : dim, .fontSize = 10}));
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	clay_draw(commands, zb, zt);
	for (int i = 0; i < count && i < (int)(sizeof(choice_box) / sizeof(choice_box[0])); ++i) {
		Clay_ElementData data = Clay_GetElementData(CLAY_IDI("dchoice", i));
		choice_box[i] = data.found ? data.boundingBox : (Clay_BoundingBox){0};
		choice_box_count = i + 1;
		if (!lower && cursor != NULL && data.found) hot_add(data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height, cursor, i);
	}
}

/* The card on one picture's main screen. */
static void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint)
{
	clay_choice_card(0, title, text, labels, count, *cursor, cursor, hint);
}

/* Which of the card's buttons a tap is on, or -1. */
static int choice_hit(const touchPosition *touch)
{
	for (int i = 0; i < choice_box_count; ++i) {
		Clay_BoundingBox b = choice_box[i];
		if (touch->px >= b.x && touch->py >= b.y && touch->px < b.x + b.width && touch->py < b.y + b.height) return i;
	}
	return -1;
}

static int list_extra_focus;
/* ---------- the library (game list) ----------
   Tall lower screen (Android portrait, VN_PORTRAIT on PC): a Continue / Play button and a grid
   of games; the main screen shows the chosen game's last scene, title and last line. Shorter
   lower screens keep the plain list; the main screen shows the chosen game there too. */
#define LIB_COLUMNS 3

static int library_tall(void)
{
	return lower_h() > 240.0f;
}

/* One screen in landscape (TV, PC desktop mode, PSP, Android landscape): the whole library
   on the main screen, a row of covers under the chosen game, no lower-screen overlay. */
static int library_wide(void)
{
#ifdef VN_SDL
	return vn_single_screen() && !library_tall();
#else
	return 0;
#endif
}

static int wide_pick = -1;   /* the mouse / a tap: the tile (or -2 Exit, -3 Play) under it */

/* The game's name for the library: its title without the engine note. */
static void library_title(int i, char *out, size_t size)
{
	snprintf(out, size, "%s", game_titles[i][0] ? game_titles[i] : game_names[i]);
	char *note = strstr(out, " (KiriKiri)");
	if (note == NULL) note = strstr(out, " (ONScripter)");
	if (note != NULL) *note = '\0';
}

/* "today", "yesterday", "3 days ago" ... */
static void library_when(long long at, char *out, size_t size)
{
	long long days = ((long long)VN_NOW() - at) / 86400;
	if (days <= 0) snprintf(out, size, "today");
	else if (days == 1) snprintf(out, size, "yesterday");
	else if (days < 60) snprintf(out, size, "%lld days ago", days);
	else snprintf(out, size, "%lld months ago", days / 30);
}

/* A picture scaled to cover the box, its middle kept (the rest cropped). */
static void draw_picture_cover(Picture *thumb, float x, float y, float w, float h, float z)
{
	float scale = w / (float)thumb->width;
	if ((float)thumb->height * scale < h) scale = h / (float)thumb->height;
	Tex3DS_SubTexture sub = thumb->sub;   /* crop to the box (texture coordinates: top > bottom) */
	float shown_w = w / scale / (float)thumb->width, shown_h = h / scale / (float)thumb->height;
	float u0 = thumb->sub.left, u1 = thumb->sub.right, v0 = thumb->sub.top, v1 = thumb->sub.bottom;
	float du = (u1 - u0) * (1.0f - shown_w) / 2.0f, dv = (v1 - v0) * (1.0f - shown_h) / 2.0f;
	sub.left = u0 + du; sub.right = u1 - du; sub.top = v0 + dv; sub.bottom = v1 - dv;
	sub.width = (u16)(w / scale); sub.height = (u16)(h / scale);
	C2D_Image image = { thumb->image.tex, &sub };
	C2D_DrawImageAt(image, x, y, z, NULL, scale, scale);
}

/* A picture fitted to cover the box (its middle kept), or a colour tile with the initials.
   cover_first: the game's cover art before its last scene (the grid); else the scene first
   (the big card, where a cover is shown whole beside the title instead of cropped). */
static void library_picture(int i, float x, float y, float w, float h, float z, int cover_first)
{
	Picture *cover = library_cover(i), *scene_pic = library_thumb(i);
	Picture *thumb = cover_first ? (cover != NULL ? cover : scene_pic) : scene_pic;
	if (!cover_first && thumb == NULL && cover != NULL) {   /* a cover in a wide box: whole, at the left */
		float scale = h / (float)cover->height;
		rect(x, y, w, h, UI_CARD, z);
		C2D_DrawImageAt(cover->image, x, y, z + 0.001f, NULL, scale, scale);
		return;
	}
	if (thumb != NULL) {
		draw_picture_cover(thumb, x, y, w, h, z);
		return;
	}
	if (0) {
		float scale = w / (float)thumb->width;
		if ((float)thumb->height * scale < h) scale = h / (float)thumb->height;
		Tex3DS_SubTexture sub = thumb->sub;   /* crop to the box (texture coordinates: top > bottom) */
		float shown_w = w / scale / (float)thumb->width, shown_h = h / scale / (float)thumb->height;
		float u0 = thumb->sub.left, u1 = thumb->sub.right, v0 = thumb->sub.top, v1 = thumb->sub.bottom;
		float du = (u1 - u0) * (1.0f - shown_w) / 2.0f, dv = (v1 - v0) * (1.0f - shown_h) / 2.0f;
		sub.left = u0 + du; sub.right = u1 - du; sub.top = v0 + dv; sub.bottom = v1 - dv;
		sub.width = (u16)(w / scale); sub.height = (u16)(h / scale);
		C2D_Image image = { thumb->image.tex, &sub };
		C2D_DrawImageAt(image, x, y, z, NULL, scale, scale);
		return;
	}
	const u32 tones[] = {
		C2D_Color32(31, 53, 66, 255), C2D_Color32(36, 64, 77, 255), C2D_Color32(29, 47, 61, 255),
		C2D_Color32(41, 64, 74, 255), C2D_Color32(32, 56, 69, 255), C2D_Color32(39, 58, 68, 255) };
	unsigned hash = 0;
	for (const char *c = game_names[i]; *c; ++c) hash = hash * 31u + (unsigned char)*c;
	rect(x, y, w, h, tones[hash % 6], z);
	if (!cover_first) return;   /* the big card: its title is written on it already */
	char title[64], initials[4] = "";
	library_title(i, title, sizeof(title));
	int n = 0;
	for (const char *c = title; *c && n < 2; ++c) {
		if ((c == title || c[-1] == ' ' || c[-1] == '-') && ((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')))
			initials[n++] = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
	}
	initials[n] = '\0';
	float scale = h > 60.0f ? 0.9f : 0.55f, previous = measure_scale;
	measure_scale = scale;
	float text_w = measure_text(initials, strlen(initials), NULL);
	measure_scale = previous;
	draw_line(initials, x + (w - text_w) / 2.0f, y + h / 2.0f - 15.0f * scale, scale,
		C2D_Color32(236, 237, 239, 200), z + 0.001f, w);
}

/* The chosen game in a box: its last scene, and over the bottom its title, when it was
   played and the last line read (the main screen; the top of the tall lower screen). */
static void draw_library_hero(float x, float y, float w, float h, float text_scale)
{
	int i = select_cursor < game_count ? select_cursor : 0;
	library_picture(i, x, y, w, h, Z_BG + 0.01f, 0);
	float band = 86.0f * text_scale, pad = 16.0f * text_scale;
	Picture *cover = library_thumb(i) == NULL ? library_cover(i) : NULL;
	if (cover != NULL) {   /* only a cover (whole, at the left): the text beside it, no band over it */
		float beside = h * (float)cover->width / (float)cover->height;
		if (beside > w / 2.0f) beside = w / 2.0f;
		x += beside;
		w -= beside;
	} else {
		rect(x, y + h - band, w, band, C2D_Color32(8, 16, 22, 200), Z_BOX);
	}
	char title[64], line[96], when[32];
	library_title(i, title, sizeof(title));
	draw_heading(title, x + pad, y + h - band + 6.0f * text_scale, 0.8f * text_scale, LIB_TEXT, Z_TEXT, w - 2 * pad);
	if (game_played_at[i] > 0) {
		library_when(game_played_at[i], when, sizeof(when));
		snprintf(line, sizeof(line), "Played %s", when);
		draw_line(line, x + pad, y + h - band + 40.0f * text_scale, 0.45f * text_scale, LIB_ACCENT, Z_TEXT, w - 2 * pad);
		draw_line(game_last_line[i], x + pad, y + h - band + 60.0f * text_scale, 0.4f * text_scale, LIB_DIM, Z_TEXT, w - 2 * pad);
	} else {
		draw_line(game_is_kirikiri[i] ? "Not started \xc2\xb7 runs in KiriKiri"
			: game_is_onscripter[i] ? "Not started \xc2\xb7 runs in ONScripter" : "Not started yet",
			x + pad, y + h - band + 40.0f * text_scale, 0.45f * text_scale, LIB_DIM, Z_TEXT, w - 2 * pad);
	}
}

static void draw_library_wide(void);
static int quick_menu_active(void);
static int quick_menu_wide(void);
static void draw_quick_menu_wide(void);

/* The main screen while choosing: the chosen game, large. */
static void draw_library_top(void)
{
	if (library_wide()) {
		draw_library_wide();
		return;
	}
	rect(0, 0, TOP_W, TOP_H, LIB_BG, Z_BG);
	if (game_count == 0) {
		draw_line("3DVN", 20, 20, 0.7f, LIB_ACCENT, Z_TEXT, 0.0f);
		return;
	}
	draw_library_hero(0, 0, TOP_W, TOP_H, 1.0f);
	draw_line("3DVN", 16, 10, 0.45f, C2D_Color32(236, 237, 239, 170), Z_TEXT, 0.0f);
}

static void library_frame(float x, float y, float w, float h, float t, float z);

/* The library laid out with Clay: on a tall lower screen (a phone upright) the heading, the
   chosen game large, its Continue / Play button, the grid of games and Exit; on one picture
   (TV, the PC's window) the chosen game across the top, a row of covers and Exit. Pictures,
   engine chips, progress bars and the frame round the chosen game are drawn into the boxes
   Clay leaves for them; taps and clicks use the same boxes. */
static Clay_BoundingBox lib_hero_box, lib_play_box, lib_exit_box, lib_tile_box[MAX_GAMES];
static int lib_tile_shown[MAX_GAMES];
static float lib_scroll;   /* the grid (down) or the row (across), in pixels */

static int lib_in(Clay_BoundingBox b, float x, float y)
{
	return b.width > 0.0f && x >= b.x && y >= b.y && x < b.x + b.width && y < b.y + b.height;
}

static Clay_BoundingBox lib_box(Clay_ElementId id)
{
	Clay_ElementData data = Clay_GetElementData(id);
	return data.found ? data.boundingBox : (Clay_BoundingBox){0};
}

static void lib_layout_chrome(float W, float H, int wide)
{
	const Clay_Color text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), card = CC(LIB_CARD);
	static char count[32], label[96];
	snprintf(count, sizeof(count), game_count == 1 ? "1 game" : "%d games", game_count);
	int i = select_cursor < game_count ? select_cursor : 0;
	if (game_count > 0) {
		char title[64];
		library_title(i, title, sizeof(title));
		int resume = game_played_at[i] > 0 && !game_is_kirikiri[i] && !game_is_onscripter[i];
		snprintf(label, sizeof(label), "%s  %s", resume ? "Continue" : "Play", title);
	}
	const char *heading = notice[0] != '\0' ? notice : "Library";
	const char *empty = "No games yet. Add a folder with games from the menu, or put each game in 3dvn/games/NAME/.";
	if (!wide) {
		CLAY({.id = CLAY_ID("libroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = {LIB_PAD, LIB_PAD, 10, 10},
			.childGap = 10, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				CLAY_TEXT(clay_str(heading), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 21, .fontId = 1, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 12}));
			}
			if (game_count > 0) {
				CLAY({.id = CLAY_ID("lhero"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED((W - 2.0f * LIB_PAD) * 9.0f / 16.0f)}}}) {}
				int on = !list_extra_focus;
				CLAY({.id = CLAY_ID("lplay"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(44)},
					.padding = {12, 12, 0, 0}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
					.backgroundColor = on ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_CARD)}) {
					CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : text, .fontSize = 16, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			} else {
				CLAY_TEXT(clay_str(empty), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 13}));
			}
			CLAY({.id = CLAY_ID("lmid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
			CLAY({.id = CLAY_ID("lexit"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = list_extra_focus ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS)}) {
				CLAY_TEXT(CLAY_STRING("Exit"), CLAY_TEXT_CONFIG({.textColor = list_extra_focus ? on_accent : text, .fontSize = 15}));
			}
		}
		return;
	}
	CLAY({.id = CLAY_ID("libroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		if (game_count > 0) {
			CLAY({.id = CLAY_ID("lhero"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(132)}}}) {}
		} else {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 40, 0}}}) {
				CLAY_TEXT(clay_str(empty), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 13}));
			}
		}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 6, 4},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
			CLAY_TEXT(clay_str(heading), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 15, .fontId = 1, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11}));
		}
		CLAY({.id = CLAY_ID("lmid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 2, 4},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
			if (game_count > 0) CLAY_TEXT(CLAY_STRING("Left / Right  choose      Down  Exit"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY({.id = CLAY_ID("lexit"), .layout = {.sizing = {CLAY_SIZING_FIXED(52), CLAY_SIZING_FIXED(16)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = list_extra_focus ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
				CLAY_TEXT(CLAY_STRING("Exit"), CLAY_TEXT_CONFIG({.textColor = list_extra_focus ? on_accent : text, .fontSize = 11}));
			}
		}
	}
}

static void draw_library_clay(int wide)
{
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	rect(0, 0, W, H, LIB_BG, Z_BG);
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	lib_layout_chrome(W, H, wide);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	lib_hero_box = lib_box(CLAY_ID("lhero"));
	lib_play_box = lib_box(CLAY_ID("lplay"));
	lib_exit_box = lib_box(CLAY_ID("lexit"));
	Clay_BoundingBox band = lib_box(CLAY_ID("lmid"));
	clay_draw(chrome, Z_BOX, Z_TEXT);
	if (wide) hot_add(lib_exit_box.x, lib_exit_box.y, lib_exit_box.width, lib_exit_box.height, &wide_pick, -2);
	memset(lib_tile_shown, 0, sizeof(lib_tile_shown));
	if (game_count == 0) return;
	int i = select_cursor < game_count ? select_cursor : 0;
	draw_library_hero(lib_hero_box.x, lib_hero_box.y, lib_hero_box.width, lib_hero_box.height, wide ? 0.8f : 0.72f);
	if (wide) {   /* the Play / Continue pill on the card, at the right */
		int resume = game_played_at[i] > 0 && !game_is_kirikiri[i] && !game_is_onscripter[i];
		float pill_w = resume ? 92.0f : 64.0f, px = lib_hero_box.x + lib_hero_box.width - LIB_PAD - pill_w;
		float py = lib_hero_box.y + lib_hero_box.height - 34.0f;
		round_rect(px, py, pill_w, 24.0f, 12.0f, list_extra_focus ? lighten(LIB_CARD, 22) : LIB_ACCENT, Z_TEXT - 0.01f);
		draw_centered(resume ? "A  Continue" : "A  Play", px, py, pill_w, 24.0f, 0.45f, list_extra_focus ? LIB_TEXT : LIB_ON_ACCENT, Z_TEXT);
		lib_play_box = (Clay_BoundingBox){px, py, pill_w, 24.0f};
		hot_add(px, py, pill_w, 24.0f, &wide_pick, -3);
	}
	/* the games: a grid of three (down) or one row (across) */
	const float gap = wide ? 8.0f : LIB_GAP;
	const float tile_w = wide ? 46.5f : (W - 2.0f * LIB_PAD - 2.0f * LIB_GAP) / 3.0f, tile_h = tile_w * 4.0f / 3.0f;
	const float title_h = wide ? 0.0f : 22.0f;
	Clay_BeginLayout();
	CLAY({.id = CLAY_ID("ltiles"), .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap,
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
		if (wide) {
			for (int g = 0; g < game_count; ++g)
				CLAY({.id = CLAY_IDI("ltile", g), .layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h)}}}) {}
		} else {
			for (int row = 0; row * LIB_COLUMNS < game_count; ++row) {
				CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap}}) {
					for (int g = row * LIB_COLUMNS; g < game_count && g < (row + 1) * LIB_COLUMNS; ++g) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h + title_h)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
							CLAY({.id = CLAY_IDI("ltile", g), .layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h)}}}) {}
						}
					}
				}
			}
		}
	}
	Clay_EndLayout();
	Clay_BoundingBox all = lib_box(CLAY_ID("ltiles")), chosen = lib_box(CLAY_IDI("ltile", i));
	/* scrolled so the chosen game is in view */
	float room = wide ? band.width - 2.0f * LIB_PAD : band.height, full = wide ? all.width : all.height;
	float at = wide ? chosen.x : chosen.y, size = wide ? tile_w : tile_h + title_h;
	if (at - lib_scroll < 0.0f) lib_scroll = at;
	if (at + size - lib_scroll > room) lib_scroll = at + size - room;
	if (lib_scroll > full - room) lib_scroll = full - room;
	if (lib_scroll < 0.0f) lib_scroll = 0.0f;
	float ox = wide ? band.x + LIB_PAD - lib_scroll : LIB_PAD, oy = wide ? band.y + 2.0f : band.y - lib_scroll;
	for (int g = 0; g < game_count; ++g) {
		Clay_BoundingBox b = lib_box(CLAY_IDI("ltile", g));
		b.x += ox;
		b.y += oy;
		if (wide ? (b.x < band.x + LIB_PAD - 0.5f || b.x + b.width > band.x + band.width - LIB_PAD + 0.5f)
			: (b.y < band.y - 0.5f || b.y + b.height + title_h > band.y + band.height + 0.5f)) continue;
		lib_tile_box[g] = b;
		lib_tile_shown[g] = 1;
		library_picture(g, b.x, b.y, b.width, b.height, Z_BOX, 1);
		if (!wide && (game_is_kirikiri[g] || game_is_onscripter[g])) {
			rect(b.x + 3, b.y + 3, game_is_kirikiri[g] ? 38.0f : 24.0f, 11, C2D_Color32(0, 0, 0, 150), Z_BOX + 0.01f);
			draw_line(game_is_kirikiri[g] ? "KiriKiri" : "ONS", b.x + 5, b.y + 3, 0.3f, LIB_TEXT, Z_TEXT, 0.0f);
		}
		if (game_played_at[g] > 0) rect(b.x, b.y + b.height - 2.5f, b.width, 2.5f, LIB_ACCENT, Z_BOX + 0.01f);
		if (g == select_cursor && !list_extra_focus) library_frame(b.x, b.y, b.width, b.height, wide ? 2.0f : 2.5f, Z_TEXT);
		if (!wide) {
			char name[64];
			library_title(g, name, sizeof(name));
			draw_line(name, b.x, b.y + b.height + 5.0f, 0.38f, g == select_cursor ? LIB_TEXT : LIB_DIM, Z_TEXT, b.width);
		} else {
			hot_add(b.x, b.y, b.width, b.height, &wide_pick, g);
		}
	}
	if (full > room) {   /* more than fits: a thin bar (down) or arrows (across) */
		if (wide) {
			if (lib_scroll > 0.5f) draw_line("<", 3, band.y + tile_h / 2.0f - 8.0f, 0.6f, LIB_DIM, Z_TEXT, 0.0f);
			if (lib_scroll < full - room - 0.5f) draw_line(">", W - 10.0f, band.y + tile_h / 2.0f - 8.0f, 0.6f, LIB_DIM, Z_TEXT, 0.0f);
		} else {
			float bar = room * room / full, pos = room * lib_scroll / full;
			rect(W - 5.0f, band.y + pos, 3.0f, bar, C2D_Color32(90, 96, 106, 255), Z_TEXT);
		}
	}
}

/* The lower screen (tall) and the wide main screen: the Clay library. */
static void draw_library_bottom(void)
{
	draw_library_clay(0);
}

/* A frame in the accent colour around a box. */
static void library_frame(float x, float y, float w, float h, float t, float z)
{
	rect(x - t, y - t, w + 2 * t, t, LIB_ACCENT, z);
	rect(x - t, y + h, w + 2 * t, t, LIB_ACCENT, z);
	rect(x - t, y, t, h, LIB_ACCENT, z);
	rect(x + w, y, t, h, LIB_ACCENT, z);
}

static void draw_library_wide(void)
{
	draw_library_clay(1);
}

/* The wide library's mouse / taps, before the keys are looked at: the tile or Exit under the
   pointer becomes the selection (a click then chooses it, as A). */
static u32 library_wide_pointer(u32 down)
{
	if (!library_wide()) return down;
#ifdef __ANDROID__
	float mx, my;
	int moved, clicked;
	if (vn_mouse_top(&mx, &my, &moved, &clicked) && clicked) {
		for (int i = 0; i < hot_count; ++i) {
			const HotRow *row = &hot_rows[i];
			if (mx < row->x || my < row->y || mx >= row->x + row->w || my >= row->y + row->h) continue;
			*row->cursor = row->index;
			down |= KEY_A;
			break;
		}
	}
#endif
	if (wide_pick != -1) {
		if (wide_pick == -2) list_extra_focus = 1;
		else if (wide_pick == -3) list_extra_focus = 0;   /* the Play pill: the chosen game */
		else { select_cursor = wide_pick; list_extra_focus = 0; }
		wide_pick = -1;
	}
	return down;
}

/* Input on the wide library: left / right through the row, down to Exit. */
static u32 library_wide_input(u32 down)
{
	if (list_extra_focus) return down;
	if ((down & KEY_DRIGHT) && select_cursor + 1 < game_count) ++select_cursor;
	if ((down & KEY_DLEFT) && select_cursor > 0) --select_cursor;
	if (down & KEY_DDOWN) list_extra_focus = 1;
	return down & ~(u32)(KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT);
}

/* Input on the tall library: the grid (D-pad / taps), the big button. Returns the keys left. */
static u32 library_input(u32 down)
{
	if (library_wide()) return library_wide_input(down);
	if (game_count == 0 || list_extra_focus) return down;
	int col = select_cursor % LIB_COLUMNS;
	if ((down & KEY_DRIGHT) && col < LIB_COLUMNS - 1 && select_cursor + 1 < game_count) ++select_cursor;
	if ((down & KEY_DLEFT) && col > 0) --select_cursor;
	if (down & KEY_DUP) {
		if (select_cursor >= LIB_COLUMNS) select_cursor -= LIB_COLUMNS;
	}
	if (down & KEY_DDOWN) {
		if (select_cursor + LIB_COLUMNS < game_count) select_cursor += LIB_COLUMNS;
		else if (select_cursor / LIB_COLUMNS < (game_count - 1) / LIB_COLUMNS) select_cursor = game_count - 1;
		else list_extra_focus = 1;   /* past the last row: Exit */
	}
	down &= ~(u32)(KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT);
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		float tx = (float)touch.px, ty = (float)touch.py;
		if (lib_in(lib_hero_box, tx, ty) || lib_in(lib_play_box, tx, ty)) {
			down |= KEY_A;   /* the big button: the chosen game */
		} else {
			for (int g = 0; g < game_count; ++g) {
				if (!lib_tile_shown[g] || !lib_in(lib_tile_box[g], tx, ty)) continue;
				if (g == select_cursor) down |= KEY_A;   /* a second tap plays it */
				select_cursor = g;
				break;
			}
		}
		down &= ~(u32)KEY_TOUCH;
	}
	return down;
}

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
	if (mode == MODE_ERROR && options_clay_wide()) {   /* one picture: a Clay card, Back to the list */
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
		if (quick_menu_wide()) draw_quick_menu_wide();   /* one picture: a panel at the right */
		else if (!quick_menu_active()) draw_game_menu();   /* a phone upright: the menu is the sheet below */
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
static int reader_skip;   /* Reader: fast-forward on until a choice or this is tapped again */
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

static void open_panel(Panel which);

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

static void draw_button_box(const Button *button, int selected)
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

static int list_first(int cursor, int total)
{
	int first = cursor - LIST_ROWS / 2;
	if (first > total - LIST_ROWS) {
		first = total - LIST_ROWS;
	}
	return first < 0 ? 0 : first;
}

static void draw_list_row(float y, const char *label, int selected)
{
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, 40, y, TOP_W - 80, 22,
		selected ? theme_accent() : theme_panel(215), Z_OVERLAY);
	draw_line(label, 48, y + 3, 0.45f, selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(),
		Z_OVERLAY_TEXT, TOP_W - 96);
}

/* "N   YYYY-MM-DD HH:MM   preview" for a save slot, or "N   - empty -". */
static void slot_label(int slot, char *label, size_t size, size_t preview_chars)
{
	if (slots[slot].used) {
		char when[24] = "";
		time_t saved = (time_t)slots[slot].saved_at;
		struct tm *parts = localtime(&saved);
		if (parts != NULL) {
			strftime(when, sizeof(when), "%Y-%m-%d %H:%M", parts);
		}
		char preview[96];
		size_t length = utf8_prefix(slots[slot].preview, preview_chars);
		if (length >= sizeof(preview)) length = sizeof(preview) - 1;
		memcpy(preview, slots[slot].preview, length);
		preview[length] = '\0';
		snprintf(label, size, "%d   %s   %s", slot + 1, when, preview);
	} else {
		snprintf(label, size, "%d   - empty -", slot + 1);
	}
}

static const char *slot_panel_header(void);

static void draw_saves_clay(float width, float height, int wide);

static void draw_slot_list(void)
{
	if (options_clay_wide()) {   /* one picture (TV, the PC's window): the Clay layout */
		draw_saves_clay(TOP_W, TOP_H, 1);
		return;
	}
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line(slot_panel_header(), 40, 6, 0.55f,
		theme_accent(), Z_OVERLAY_TEXT, TOP_W - 80);
	int first = list_first(panel_cursor, SAVE_SLOTS);
	for (int slot = first; slot < first + LIST_ROWS; ++slot) {
		char label[160];
		slot_label(slot, label, sizeof(label), 30);
		draw_list_row(30.0f + (float)(slot - first) * 25.0f, label, slot == panel_cursor);
		hot_add(40, 30.0f + (float)(slot - first) * 25.0f, TOP_W - 80, 22, &panel_cursor, slot);
	}
	char footer[48];
	snprintf(footer, sizeof(footer), HINT("A select   Y delete   B back   %d/%d"), panel_cursor + 1, SAVE_SLOTS);
	draw_line(footer, 40, 224, 0.4f, C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

static int quit_choices(const char **labels, int *actions);
static void leave_game(void);

static void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint);
static int options_clay_wide(void);

static void draw_quit_confirm(void)
{
	if (options_clay_wide()) {   /* one picture: a Clay card over the scene */
		const char *labels[4];
		int actions[4];
		int count = quit_choices(labels, actions);
		clay_choice_panel("Quit?", "Unsaved progress will be lost.", labels, count, &panel_cursor,
			HINT("Up / Down choose   A confirm   B keep playing"));
		return;
	}
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line("Quit?", 70, 50, 0.6f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 140);
	draw_line("Unsaved progress will be lost.", 70, 76, 0.45f, theme_text(), Z_OVERLAY_TEXT, TOP_W - 140);
	const char *labels[4];
	int actions[4];
	int count = quit_choices(labels, actions);
	for (int index = 0; index < count; ++index) {
		draw_list_row(104.0f + (float)index * 30.0f, labels[index], index == panel_cursor);
		hot_add(40, 104.0f + (float)index * 30.0f, TOP_W - 80, 22, &panel_cursor, index);
	}
	draw_line(HINT("D-pad choose   A confirm   B keep playing"), 40, 224, 0.4f, C2D_Color32(150, 170, 165, 255),
		Z_OVERLAY_TEXT, 0.0f);
}

/* Menus as touch buttons on the bottom screen (title menu, in-game menu): `count` item
   rows under a header, plus one `extra` button (Game list / Close) at the bottom edge. */
#define LIST_EXTRA_Y (lower_h() - 36.0f - TALL_LIFT)

/* With VN_DPAD_EXTRA_BUTTON (PSP: no touch screen) the D-pad also stops on a list's bottom
   button (Back, Close, Game list, Exit) and A presses it. A flag rather than a cursor value,
   so the cursor stays a valid slot / option / item index.
   Android does the same (VN_ANDROID_LISTS, at the top). */
static int list_extra_focus;
static int lower_screen_shown = 1;   /* PC / PSP: whether the lower screen's overlay is up */

static void list_nav(int *cursor, int count, u32 keys)
{
	if (count <= 0) return;
#ifdef VN_DPAD_EXTRA_BUTTON
	if (!lower_screen_shown) {   /* the button is not on screen: plain wrap-around */
		list_extra_focus = 0;
		if (keys & KEY_DDOWN) *cursor = (*cursor + 1) % count;
		if (keys & KEY_DUP) *cursor = (*cursor + count - 1) % count;
		return;
	}
	if (keys & KEY_DDOWN) {
		if (list_extra_focus) {
			list_extra_focus = 0;
			*cursor = 0;
		} else if (*cursor >= count - 1) {
			list_extra_focus = 1;
		} else {
			++*cursor;
		}
	}
	if (keys & KEY_DUP) {
		if (list_extra_focus) {
			list_extra_focus = 0;
			*cursor = count - 1;
		} else if (*cursor <= 0) {
			list_extra_focus = 1;
		} else {
			--*cursor;
		}
	}
#else
	if (keys & KEY_DDOWN) *cursor = (*cursor + 1) % count;
	if (keys & KEY_DUP) *cursor = (*cursor + count - 1) % count;
#endif
}

/* The same for a list the lower screen draws as a grid (touch_list_buttons: two columns
   past 6 items, filled row by row): Left / Right change column, Up / Down change row. */
static void list_nav_columns(int *cursor, int count, u32 keys, int columns);

static void list_nav_grid(int *cursor, int count, u32 keys)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	int columns = lower_screen_shown && count > 6 ? 2 : 1;   /* PC / PSP: the grid is what is seen */
#else
	int columns = 1;   /* 3DS, Wii U: the main screen shows these as a vertical list */
#endif
	list_nav_columns(cursor, count, keys, columns);
}

/* D-pad in a grid of `columns` (1: a list). */
static void list_nav_columns(int *cursor, int count, u32 keys, int columns)
{
	if (columns == 1 || list_extra_focus || count <= 0) {
		list_nav(cursor, count, keys);
		return;
	}
	if ((keys & KEY_DRIGHT) && *cursor % columns < columns - 1 && *cursor + 1 < count) ++*cursor;
	if ((keys & KEY_DLEFT) && *cursor % columns > 0) --*cursor;
	if (keys & KEY_DDOWN) {
		if (*cursor + columns < count) {
			*cursor += columns;
		} else {   /* past the last row: as from the list's end (bottom button, or the top) */
			*cursor = count - 1;
			list_nav(cursor, count, KEY_DDOWN);
		}
	}
	if (keys & KEY_DUP) {
		if (*cursor - columns >= 0) {
			*cursor -= columns;
		} else {
			*cursor = 0;
			list_nav(cursor, count, KEY_DUP);
		}
	}
}

/* A pressed with the bottom button selected (clears the selection). */
static int list_extra_chosen(u32 down)
{
	if (list_extra_focus && (down & KEY_A)) {
		list_extra_focus = 0;
		return 1;
	}
	return 0;
}
/* A phone upright: where a menu's block of choices ends. Not at the screen's bottom edge but about
   two thirds down (still near the thumb), so its heading, drawn right above the choices,
   stays with them; a long menu takes the room down to the bottom button. `needed`: the block's
   height. */
static float tall_block_bottom(float top, float needed, float bottom_limit)
{
	float bottom = lower_h() * 0.68f;
	if (bottom < top + needed) bottom = top + needed;
	return bottom > bottom_limit ? bottom_limit : bottom;
}

/* The heading of a tall menu: right above its first choice (the top on short screens). */
static float menu_header_y(float first_y)
{
	return lower_h() > 240.0f && first_y - 36.0f > 6.0f ? first_y - 36.0f : 6.0f;
}

static float touch_list_top = 34.0f;   /* where a list's first button may start (below a heading) */

static int touch_list_buttons(Button *out, const char *const *labels, int count, const char *extra)
{
	const float top = touch_list_top, gap = 5.0f;
	float bottom = LIST_EXTRA_Y - 8.0f;
	/* long menus in two columns, so the buttons stay big enough to tap; a tall screen (Reader)
	   fits them in one, with room for their text */
	int columns = count > 6 && (bottom - top - gap * (float)(count - 1)) / (float)count < 28.0f ? 2 : 1;
	int rows = (count + columns - 1) / columns;
	int tall = lower_h() > 240.0f;   /* a phone upright: bigger buttons, near the thumb */
	if (tall) bottom = tall_block_bottom(top, (float)rows * 52.0f + gap * (float)(rows - 1), bottom);
	float h = rows > 0 ? fminf(tall ? 52.0f : 34.0f, (bottom - top - gap * (float)(rows - 1)) / (float)rows) : 0.0f;
	float w = (BOTTOM_W - 40.0f - gap * (float)(columns - 1)) / (float)columns;
	float first_y = tall ? bottom - ((float)rows * h + gap * (float)(rows - 1)) : top;
	for (int index = 0; index < count; ++index) {
		int column = index % columns, row = index / columns;
		out[index] = (Button){20.0f + (float)column * (w + gap), first_y + (float)row * (h + gap), w, h, labels[index]};
	}
	out[count] = (Button){20.0f, LIST_EXTRA_Y, BOTTOM_W - 40.0f, 30.0f, extra};
	return count + 1;
}

static void draw_touch_buttons(const char *header, const Button *buttons, int total, int cursor);

static void draw_touch_list(const char *header, const char *const *labels, int count, int cursor,
	const char *extra)
{
	Button buttons[LABEL_COUNT + 2];
	int total = touch_list_buttons(buttons, labels, count, extra);
	if (list_extra_focus) cursor = count;
	draw_touch_buttons(header, buttons, total, cursor);
}

static void draw_touch_buttons(const char *header, const Button *buttons, int total, int cursor)
{
	draw_line(header, 20, menu_header_y(total > 1 ? buttons[0].y : 34.0f), 0.6f, theme_accent(), Z_TEXT, BOTTOM_W - 40);
	for (int index = 0; index < total; ++index) {
		const Button *b = &buttons[index];
		int selected = index == cursor;
		draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, b->x, b->y, b->w, b->h,
			selected ? theme_accent() : lighten(theme_item(), 14), Z_BOX);
		float scale = lower_h() > 240.0f ? fminf(0.66f, b->h / 44.0f) : fminf(0.55f, b->h / 42.0f);
		draw_centered(b->label, b->x, b->y, b->w, b->h, scale,
			selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_TEXT);
	}
}

static const char *title_item_label(int item);

static int title_touch_labels(const char **labels)
{
	for (int index = 0; index < title_count; ++index) labels[index] = title_item_label(title_items[index]);
	return title_count;
}

/* Save slots shown on the lower screen: 6, or as many as fit a taller one (Reader). */
static int slot_visible(void)
{
	int fit = lower_h() > 240.0f ? (int)((LIST_EXTRA_Y - 8.0f - 70.0f + 5.0f) / 62.0f)   /* cards (a phone upright) */
		: (int)((LIST_EXTRA_Y - 8.0f - 34.0f + 5.0f) / 35.0f);   /* rows of 30 px and more */
	int least = lower_h() > 240.0f ? 4 : 6;
	return fit < least ? least : fit > SAVE_SLOTS ? SAVE_SLOTS : fit;
}
#define SLOT_VISIBLE slot_visible()
static int slot_top;   /* first save slot shown on the bottom screen; follows the cursor */

static int slot_first(void)
{
	if (panel_cursor < slot_top) slot_top = panel_cursor;
	if (panel_cursor >= slot_top + SLOT_VISIBLE) slot_top = panel_cursor - SLOT_VISIBLE + 1;
	if (slot_top > SAVE_SLOTS - SLOT_VISIBLE) slot_top = SAVE_SLOTS - SLOT_VISIBLE;
	if (slot_top < 0) slot_top = 0;
	return slot_top;
}

/* Bottom-screen buttons for the save slots in view. */
static int slot_touch_labels(const char **labels)
{
	static char rows[SAVE_SLOTS][160];
	int first = slot_first();
	for (int i = 0; i < SLOT_VISIBLE; ++i) {
		slot_label(first + i, rows[i], sizeof(rows[i]), 18);
		labels[i] = rows[i];
	}
	return SLOT_VISIBLE;
}

static void draw_touch_scrollbar(int first, int visible, int total);

/* Deleting a save: Delete (touch) then the save, or Y on it; then a confirmation. */
static int slot_delete_mode;   /* the next save tapped is the one to delete */
static int slot_deleting = -1; /* this save waits for "Delete" / "Cancel" */

/* The save / load list's buttons: the slots in view, then Delete and Back side by side; while
   a deletion waits: "Delete save N" (0) and "Cancel" (1). Returns how many. */
static int slot_panel_buttons(Button *out, const char **labels, int *slot_count)
{
	if (slot_deleting >= 0) {
		static char ask[48];
		snprintf(ask, sizeof(ask), "Delete save %d", slot_deleting + 1);
		labels[0] = ask;
		*slot_count = 0;
		return touch_list_buttons(out, labels, 1, "Cancel");
	}
	int count = slot_touch_labels(labels);
	touch_list_buttons(out, labels, count, "Back");
	Button back = out[count];
	float half = (back.w - 6.0f) / 2.0f;
	out[count] = (Button){back.x, back.y, half, back.h, slot_delete_mode ? "Delete: tap a save" : "Delete"};
	out[count + 1] = (Button){back.x + half + 6.0f, back.y, half, back.h, "Back"};
	*slot_count = count;
	return count + 2;
}

static const char *slot_panel_header(void)
{
	if (slot_deleting >= 0) return "Delete this save? It can't be undone.";
	if (slot_delete_mode) return "Tap the save to delete";
	if (notice[0] != '\0') return notice;
	return panel == PANEL_SAVE ? "Save to which slot?" : "Load which slot?";
}

/* "Today 14:02", "Yesterday 22:40", "3 Dec 22:40" */
static void slot_when(long long at, char *out, size_t size)
{
	time_t saved = (time_t)at, now = VN_NOW();
	struct tm then_parts, now_parts, *p = localtime(&saved);
	if (p == NULL) { snprintf(out, size, "?"); return; }
	then_parts = *p;
	p = localtime(&now);
	if (p == NULL) { snprintf(out, size, "?"); return; }
	now_parts = *p;
	char clock[8];
	strftime(clock, sizeof(clock), "%H:%M", &then_parts);
	long days = (long)((now - saved) / 86400);
	if (then_parts.tm_yday == now_parts.tm_yday && then_parts.tm_year == now_parts.tm_year) snprintf(out, size, "Today %s", clock);
	else if (days < 2 && (now_parts.tm_yday - then_parts.tm_yday == 1 || (now_parts.tm_yday == 0 && days < 2)))
		snprintf(out, size, "Yesterday %s", clock);
	else {
		char date[16];
		strftime(date, sizeof(date), "%d %b", &then_parts);
		snprintf(out, size, "%s %s", date[0] == '0' ? date + 1 : date, clock);
	}
}


static void draw_slot_panel(void)
{
	if (lower_h() > 240.0f) {   /* a phone upright: the Clay layout */
		draw_saves_clay(BOTTOM_W, lower_h(), 0);
		return;
	}
	const char *labels[SAVE_SLOTS];
	Button buttons[SAVE_SLOTS + 2];
	int slot_count;
	int total = slot_panel_buttons(buttons, labels, &slot_count);
	draw_touch_buttons(slot_panel_header(), buttons, total,
		slot_deleting >= 0 ? -1 : list_extra_focus ? slot_count + 1 : panel_cursor - slot_first());
	if (slot_deleting < 0) draw_touch_scrollbar(slot_first(), SLOT_VISIBLE, SAVE_SLOTS);
}

static void delete_slot(int slot)
{
	char path[200], backup[210];
	save_path(slot, path, sizeof(path));
	snprintf(backup, sizeof(backup), "%s.bak", path);
	remove(path);
	remove(backup);
	refresh_slots();
	snprintf(notice, sizeof(notice), "Save %d deleted", slot + 1);
}

/* A thin scrollbar along the right edge of a bottom-screen touch list. */
static void draw_touch_scrollbar(int first, int visible, int total)
{
	if (total <= visible) return;
	const float top = 34.0f, height = LIST_EXTRA_Y - 8.0f - top;
	rect(BOTTOM_W - 12.0f, top, 3.0f, height, C2D_Color32(255, 255, 255, 40), Z_TEXT);
	rect(BOTTOM_W - 12.0f, top + height * (float)first / (float)total, 3.0f,
		height * (float)visible / (float)total, theme_accent(), Z_TEXT + 0.001f);
}

/* ---------- Options, laid out with Clay (third_party/clay) ----------
   One description of the screen: a heading, cards for Reading, Sound and Look, and Back.
   Clay places them for the screen it is on: stacked on a phone held upright (labels above
   their controls), two columns on a TV or the PC's window. Values are buttons side by side
   (segmented), volumes are sliders, the custom text box a switch. Drawn with round_rect and
   draw_line from Clay's list of rectangles and texts; taps and clicks find what they hit
   from the boxes Clay reports. */
enum { OK_SEG, OK_SLIDER, OK_SWITCH, OK_BACK };
typedef struct { int id, kind, count, section; const char *name; const char *values[4]; } OptRow;
typedef struct { Clay_BoundingBox box; int row, value; } OptTarget;   /* value -1: -, -2: +, -3: switch */
static int opt_focus, opt_pick = -1;
static float opt_scroll;
static OptTarget opt_targets[96];
static int opt_target_count;
static int opt_dragging, opt_drag_moved;
static float opt_drag_y, opt_drag_x, opt_drag_start;


/* The rows, in focus order (and which card each is in: 0 Reading, 1 Sound, 2 Look, 3 Back). */
static int opt_rows(OptRow *out)
{
	int n = 0;
	out[n++] = (OptRow){3, OK_SEG, 4, 0, "Text speed", {"Slow", "Normal", "Fast", "Instant"}};
	out[n++] = (OptRow){4, OK_SEG, 3, 0, "Auto speed", {"Short", "Normal", "Long"}};
	out[n++] = (OptRow){5, OK_SEG, 2, 0, "Fast-forward", {"All lines", "Read only"}};
	out[n++] = (OptRow){6, OK_SLIDER, 11, 1, "Master", {0}};
	out[n++] = (OptRow){7, OK_SLIDER, 11, 1, "Music", {0}};
	out[n++] = (OptRow){8, OK_SLIDER, 11, 1, "Voice", {0}};
	out[n] = (OptRow){1, OK_SEG, reader_possible() ? 3 : 2, 2, "Display style", {"ADV", "NVL", "Reader"}};
	++n;
	if (!single_screen_options()) out[n++] = (OptRow){2, OK_SEG, 3, 2, "Text screen", {"Top", "Choices below", "Bottom"}};
	out[n++] = (OptRow){0, OK_SWITCH, 2, 2, "The game's own text box", {0}};
#if defined(VN_SDL) && !defined(__PSP__) && !defined(__WIIU__)
	out[n++] = (OptRow){9, OK_SEG, 3, 2, "Pictures", {"Smooth", "Sharp", "Pixel perfect"}};
#endif
	out[n++] = (OptRow){-1, OK_BACK, 0, 3, "Back", {0}};
	return n;
}

static int opt_value(int id)
{
	const DisplayOptions *o = &display_options;
	switch (id) {
	case 0: return o->custom_textbox;
	case 1: return o->reader ? 2 : o->nvl ? 1 : 0;
	case 2: return o->bottom_text ? 2 : o->touch_choices ? 1 : 0;
	case 3: return o->text_speed;
	case 4: return o->auto_speed;
	case 5: return o->skip_read;
	case 6: return o->master_volume;
	case 7: return o->music_volume;
	case 8: return o->voice_volume;
	case 9: return o->picture_scale;
	default: return 0;
	}
}

static void opt_set(const OptRow *row, int target)
{
	if (row->kind == OK_SLIDER) {
		if (target < 0) target = 0;
		if (target > 10) target = 10;
		if (target != opt_value(row->id)) quick_set_option(row->id, target - opt_value(row->id));
		return;
	}
	if (target < 0 || target >= row->count) return;
	for (int k = 0; k < 4 && opt_value(row->id) != target; ++k) {
		int before = opt_value(row->id);
		quick_set_option(row->id, target > before ? 1 : -1);
		if (opt_value(row->id) == before) break;   /* not changed (e.g. no custom text box) */
	}
}

/* The screen's description. wide: two columns (Reading and Sound | Look). */
static void opt_layout_content(const OptRow *rows, int count, float width, int wide)
{
	const Clay_Color card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT),
		on_accent = CC(LIB_ON_ACCENT), focus_bg = CC(C2D_Color32(31, 58, 70, 255)), chip = CC(C2D_Color32(34, 52, 64, 255)),
		track = CC(C2D_Color32(52, 70, 82, 255));
	const uint16_t label_size = wide ? 12 : 14, chip_size = wide ? 11 : 13, section_size = wide ? 11 : 12;
	static const char *sections[] = {"Reading", "Sound", "Look"};
	CLAY({.id = CLAY_ID("content"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0)},
		.padding = {LIB_PAD, LIB_PAD, 0, 10}, .childGap = 12,
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
		int columns = wide ? 2 : 1;
		const float column_width = (width - 2.0f * LIB_PAD - 12.0f * (float)(columns - 1)) / (float)columns;
		for (int column = 0; column < columns; ++column) {
			CLAY({.id = CLAY_IDI("column", column), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
				.childGap = 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
				for (int section = 0; section < 3; ++section) {
					if (wide && (section == 2) != (column == 1)) continue;
					CLAY_TEXT(clay_str(sections[section]), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = section_size}));
					CLAY({.id = CLAY_IDI("card", section), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
						.padding = CLAY_PADDING_ALL(6), .childGap = 2, .layoutDirection = CLAY_TOP_TO_BOTTOM},
						.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
						for (int r = 0; r < count; ++r) {
							const OptRow *row = &rows[r];
							if (row->section != section) continue;
							int focused = r == opt_focus, value = opt_value(row->id);
							/* narrow screens: the label above its control; wide: side by side */
							int stacked = row->kind == OK_SEG && column_width < 260.0f;
							CLAY({.id = CLAY_IDI("row", r), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
								.padding = {8, 8, 6, 6}, .childGap = stacked ? 6 : 8,
								.childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
								.layoutDirection = stacked ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT},
								.backgroundColor = focused ? focus_bg : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
								CLAY({.layout = {.sizing = {row->kind == OK_SWITCH || stacked ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(wide ? 52 : 64), CLAY_SIZING_FIT(0)}}}) {
									CLAY_TEXT(clay_str(row->name), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = label_size}));
								}
								if (row->kind == OK_SEG) {
									CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4}}) {
										for (int v = 0; v < row->count; ++v) {
											int chosen = v == value;
											CLAY({.id = CLAY_IDI("chip", r * 16 + v), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 20 : 28)},
												.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
												.backgroundColor = chosen ? accent : chip, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 7 : 9)}) {
												CLAY_TEXT(clay_str(row->values[v]), CLAY_TEXT_CONFIG({.textColor = chosen ? on_accent : text,
													.fontSize = chip_size, .wrapMode = CLAY_TEXT_WRAP_NONE}));
											}
										}
									}
								} else if (row->kind == OK_SLIDER) {
									CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 18 : 24)},
										.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
										CLAY({.id = CLAY_IDI("minus", r), .layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_GROW(0)},
											.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
											CLAY_TEXT(CLAY_STRING("-"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 16}));
										}
										CLAY({.id = CLAY_IDI("track", r), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(5)}},
											.backgroundColor = track, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {
											CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT((float)value / 10.0f), CLAY_SIZING_GROW(0)}},
												.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {}
										}
										CLAY({.id = CLAY_IDI("plus", r), .layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_GROW(0)},
											.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
											CLAY_TEXT(CLAY_STRING("+"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 16}));
										}
									}
								} else if (row->kind == OK_SWITCH) {   /* a pill with its knob left (off) or right (on) */
									CLAY({.id = CLAY_IDI("switch", r), .layout = {.sizing = {CLAY_SIZING_FIXED(38), CLAY_SIZING_FIXED(22)},
										.padding = CLAY_PADDING_ALL(3), .childAlignment = {.x = value ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT}},
										.backgroundColor = value ? accent : track, .cornerRadius = CLAY_CORNER_RADIUS(11)}) {
										CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_FIXED(16)}},
											.backgroundColor = text, .cornerRadius = CLAY_CORNER_RADIUS(8)}) {}
									}
								}
							}
						}
					}
				}
			}
		}
	}
}

/* Heading, notice and Back: drawn over the scrolling cards (opaque top and bottom bands). */
static void opt_layout_chrome(const OptRow *rows, int count, float width, float height, int wide)
{
	const Clay_Color bg = CC(LIB_BG), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	int back_row = count - 1, focused = opt_focus == back_row;
	(void)rows;
	CLAY({.id = CLAY_ID("screen"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		CLAY({.id = CLAY_ID("head"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
			.padding = {LIB_PAD, LIB_PAD, wide ? 8 : 12, 8}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(CLAY_STRING("Options"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 18 : 24, .fontId = 1}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(notice[0] ? notice : "This game"), CLAY_TEXT_CONFIG({.textColor = notice[0] ? accent : dim,
				.fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
		}
		CLAY({.id = CLAY_ID("middle"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.id = CLAY_ID("foot"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
			.padding = {LIB_PAD, LIB_PAD, 6, wide ? 6 : 12}}, .backgroundColor = bg}) {
			CLAY({.id = CLAY_ID("backring"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
				.backgroundColor = focused ? text : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 15 : 22)}) {
				CLAY({.id = CLAY_ID("back"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 26 : 40)},
					.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
					.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 13 : 20)}) {
					CLAY_TEXT(CLAY_STRING("Back"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = wide ? 13 : 15}));
				}
			}
		}
	}
}

static void opt_add_target(Clay_ElementId id, int row, int value, float dy)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (!data.found || opt_target_count >= (int)(sizeof(opt_targets) / sizeof(opt_targets[0]))) return;
	data.boundingBox.y += dy;
	opt_targets[opt_target_count++] = (OptTarget){data.boundingBox, row, value};
}

static int options_clay_wide(void)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	return vn_single_screen() && lower_h() <= 240.0f;
#else
	return 0;
#endif
}

/* Options with Clay: on a tall lower screen, or the main screen of a one-picture layout. */
static int options_clay_active(void)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	return lower_h() > 240.0f || vn_single_screen();
#else
	return 0;
#endif
}

static void draw_options_clay(float width, float height, int wide)
{
	OptRow rows[16];
	int count = opt_rows(rows);
	if (opt_focus >= count) opt_focus = count - 1;
	clay_setup(width, height);
	if (!clay_ready) return;
	/* the chrome first, to know the band between heading and Back */
	Clay_BeginLayout();
	opt_layout_chrome(rows, count, width, height, wide);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	Clay_ElementData middle = Clay_GetElementData(CLAY_ID("middle"));
	float top = middle.found ? middle.boundingBox.y : 40.0f, bottom = middle.found ? middle.boundingBox.y + middle.boundingBox.height : height - 50.0f;
	(void)chrome;
	opt_target_count = 0;
	/* the cards, scrolled so the focused row is in view */
	Clay_RenderCommandArray content;
	for (int pass = 0; pass < 2; ++pass) {
		Clay_BeginLayout();
		opt_layout_content(rows, count, width, wide);
		content = Clay_EndLayout();
		Clay_ElementData all = Clay_GetElementData(CLAY_ID("content"));
		float room = bottom - top, full = all.found ? all.boundingBox.height : room;
		float max_scroll = full > room ? full - room : 0.0f;
		Clay_ElementData focus = Clay_GetElementData(CLAY_IDI("row", opt_focus));
		int moved = 0;
		if (focus.found && opt_focus != count - 1 && !opt_dragging) {
			float fy = focus.boundingBox.y - opt_scroll, fh = focus.boundingBox.height;
			if (fy < 4.0f) { opt_scroll += fy - 4.0f; moved = 1; }
			else if (fy + fh > room - 4.0f) { opt_scroll += fy + fh - room + 4.0f; moved = 1; }
		}
		if (opt_scroll > max_scroll) opt_scroll = max_scroll;
		if (opt_scroll < 0.0f) opt_scroll = 0.0f;
		if (!moved) break;
	}
	float dy = top - opt_scroll;
	for (int r = 0; r < count - 1; ++r) {
		if (rows[r].kind == OK_SEG) for (int v = 0; v < rows[r].count; ++v) opt_add_target(CLAY_IDI("chip", r * 16 + v), r, v, dy);
		else if (rows[r].kind == OK_SLIDER) {
			opt_add_target(CLAY_IDI("minus", r), r, -1, dy);
			opt_add_target(CLAY_IDI("plus", r), r, -2, dy);
			opt_add_target(CLAY_IDI("track", r), r, -4, dy);
		} else if (rows[r].kind == OK_SWITCH) opt_add_target(CLAY_IDI("row", r), r, -3, dy);
	}
	/* draw: the cards moved down to the band, then the heading and Back over them (laid out
	   again: a layout's commands live only until the next one) */
	for (int32_t i = 0; i < content.length; ++i) Clay_RenderCommandArray_Get(&content, i)->boundingBox.y += dy;
	rect(0, 0, width, height, LIB_BG, Z_SPRITE + 0.05f);   /* over the scene's pictures (one picture) */
	clay_draw(content, Z_BOX, Z_TEXT);
	Clay_BeginLayout();
	opt_layout_chrome(rows, count, width, height, wide);
	chrome = Clay_EndLayout();
	opt_add_target(CLAY_ID("back"), count - 1, 0, 0.0f);
	clay_draw(chrome, Z_OVERLAY, Z_OVERLAY_TEXT);
	/* sliders' knobs (Clay has no circles): a round knob at the end of each fill */
	for (int t = 0; t < opt_target_count; ++t) {
		if (opt_targets[t].value != -4) continue;
		Clay_BoundingBox b = opt_targets[t].box;
		if (b.y < top - 6.0f || b.y > bottom) continue;
		float x = b.x + b.width * (float)opt_value(rows[opt_targets[t].row].id) / 10.0f, mid = b.y + b.height / 2.0f;
		if (opt_targets[t].row == opt_focus) round_rect(x - 9.0f, mid - 9.0f, 18.0f, 18.0f, 9.0f, C2D_Color32(79, 195, 217, 90), Z_TEXT - 0.002f);
		round_rect(x - 6.0f, mid - 6.0f, 12.0f, 12.0f, 6.0f, LIB_TEXT, Z_TEXT - 0.001f);
	}
	/* the mouse (one-picture layouts): rows answer it as menus do (hot_rows) */
	if (wide) {
		for (int t = 0; t < opt_target_count; ++t) {
			Clay_BoundingBox b = opt_targets[t].box;
			if (opt_targets[t].row != count - 1 && (b.y < top || b.y + b.height > bottom)) continue;
			hot_add(b.x, b.y, b.width, b.height, &opt_pick, t);
		}
	}
}

/* A target chosen (tap, click): what it does. */
static void opt_choose(const OptRow *rows, int count, const OptTarget *t, float x)
{
	const OptRow *row = &rows[t->row];
	opt_focus = t->row;
	if (t->row == count - 1) { close_panel(); return; }
	if (row->kind == OK_SEG) opt_set(row, t->value);
	else if (row->kind == OK_SWITCH) opt_set(row, !opt_value(row->id));
	else if (t->value == -1) opt_set(row, opt_value(row->id) - 1);
	else if (t->value == -2) opt_set(row, opt_value(row->id) + 1);
	else if (t->value == -4) opt_set(row, (int)lroundf((x - t->box.x) / t->box.width * 10.0f));
}

static void options_clay_input(u32 down, u32 repeat)
{
	OptRow rows[16];
	int count = opt_rows(rows);
	if (opt_focus < 0 || opt_focus >= count) opt_focus = 0;
	if (opt_pick >= 0 && opt_pick < opt_target_count) {   /* the mouse over a control (one picture) */
		opt_focus = opt_targets[opt_pick].row;
		if (down & KEY_A) {
			const OptTarget *t = &opt_targets[opt_pick];
			opt_choose(rows, count, t, t->box.x + t->box.width / 2.0f);
			opt_pick = -1;
			return;
		}
		opt_pick = -1;
	}
	if (down & (KEY_B | KEY_X)) { close_panel(); return; }
	if (repeat & KEY_DUP) { if (opt_focus > 0) --opt_focus; notice[0] = '\0'; }
	if (repeat & KEY_DDOWN) { if (opt_focus < count - 1) ++opt_focus; notice[0] = '\0'; }
	const OptRow *row = &rows[opt_focus];
	if (repeat & (KEY_DLEFT | KEY_DRIGHT)) {
		int step = (repeat & KEY_DRIGHT) ? 1 : -1;
		if (row->kind == OK_SWITCH) opt_set(row, step > 0);
		else if (row->kind != OK_BACK) opt_set(row, opt_value(row->id) + step);
	}
	if (down & KEY_A) {
		if (row->kind == OK_BACK) close_panel();
		else if (row->kind == OK_SWITCH) opt_set(row, !opt_value(row->id));
		else if (row->kind == OK_SEG) opt_set(row, (opt_value(row->id) + 1) % row->count);
		else opt_set(row, opt_value(row->id) + 1);
		return;
	}
	/* touch (the lower screen of a phone upright): a drag scrolls, a tap chooses */
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		opt_dragging = 1;
		opt_drag_moved = 0;
		opt_drag_y = opt_drag_start = (float)touch.py;
		opt_drag_x = (float)touch.px;
		return;
	}
	if (opt_dragging && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		float delta = (float)touch.py - opt_drag_y;
		if (fabsf((float)touch.py - opt_drag_start) > 8.0f) opt_drag_moved = 1;
		if (opt_drag_moved) opt_scroll -= delta;
		opt_drag_y = (float)touch.py;
		return;
	}
	if (opt_dragging) {   /* lifted */
		opt_dragging = 0;
		if (opt_drag_moved) return;
		for (int i = 0; i < opt_target_count; ++i) {
			const OptTarget *t = &opt_targets[i];
			if (opt_drag_x >= t->box.x && opt_drag_x < t->box.x + t->box.width
				&& opt_drag_start >= t->box.y - 3.0f && opt_drag_start < t->box.y + t->box.height + 3.0f) {
				opt_choose(rows, count, t, opt_drag_x);
				return;
			}
		}
	}
}


/* ---------- Saves, laid out with Clay ----------
   One description for a phone held upright (the lower screen) and a TV or the PC's window
   (the main screen): "Saves" and the game, Save here | Load tabs (in a game), the autosave,
   the slots as a grid of cards (the scene's picture on top) and the big "Save in slot N" /
   "Load slot N" button with a delete button. On a phone all of it is stacked and the grid
   has two columns; on a wide screen the heading, tabs, autosave and buttons are a column at
   the left and the grid takes as many columns as fit. A slot is chosen first (a tap, a click,
   the D-pad), then the big button acts (or a second tap, or A). Pictures are drawn after the
   layout into the boxes Clay gave them. */
enum { SV_TAB_SAVE = 100, SV_TAB_LOAD, SV_AUTO, SV_ACTION, SV_DELETE, SV_YES, SV_NO };   /* below 100: a slot */
typedef struct { Clay_BoundingBox box; int what; } SvTarget;
static SvTarget sv_targets[32];
static int sv_target_count, sv_pick = -1;
static int sv_columns = 2;          /* the grid's columns, as last laid out (the D-pad follows them) */
static float sv_top, sv_bottom;     /* the band the grid shows in */
static float saves_scroll;          /* pixels of the grid scrolled away */
static int saves_place;             /* just opened: the cursor's row second */
static int saves_follow;            /* the cursor moved: bring it into view */
static int saves_dragging, saves_drag_moved;
static float saves_drag_y, saves_drag_x, saves_drag_start;
enum { SV_FOCUS_GRID, SV_FOCUS_ACTION, SV_FOCUS_DELETE, SV_FOCUS_AUTO };   /* list_extra_focus */
#define SV_SIDE_W 160   /* a wide screen: the column at the left */
#define SV_RED C2D_Color32(214, 84, 84, 255)

static void confirm_slot(void);
static void draw_stroke(float x0, float y0, float x1, float y1, float thickness, u32 color, float z);

static int saves_tabs(void) { return mode == MODE_PLAY; }   /* the title screen only loads */

static int saves_clay_active(void) { return options_clay_active(); }

/* A save's picture in a box: the saved scene's background, or a + for an empty slot. */
static void saves_picture(const SlotInfo *info, float x, float y, float w, float h, float z)
{
	Picture *picture = info->used && info->bg[0] ? get_picture("bg", info->bg) : NULL;
	if (picture != NULL) draw_picture_cover(picture, x, y, w, h, z);
	else {
		rect(x, y, w, h, C2D_Color32(17, 28, 36, 255), z);
		if (!info->used) draw_centered("+", x, y, w, h, 0.7f, C2D_Color32(90, 110, 122, 255), z + 0.002f);
	}
}

/* A line of text in a box: a little too wide, shrunk to fit; much too wide, cut with "...".
   align: 0 left, 1 right, 2 centred. */
static void sv_text_box(Clay_BoundingBox b, const char *text, float size, u32 color, float z, int align)
{
	if (text[0] == '\0' || b.width <= 0.0f) return;
	char line[160];
	snprintf(line, sizeof(line), "%s", text);
	float previous = measure_scale, scale = size / 30.0f;
	measure_scale = scale;
	float width = measure_text(line, strlen(line), NULL);
	if (width > b.width * 1.15f) {   /* cut at a character, "..." after it */
		size_t length = strlen(line);
		while (length > 0) {
			do --length; while (length > 0 && ((unsigned char)line[length] & 0xC0) == 0x80);
			snprintf(line + length, sizeof(line) - length, "...");
			width = measure_text(line, strlen(line), NULL);
			if (width <= b.width) break;
		}
	}
	measure_scale = previous;
	if (width > b.width) { scale *= b.width / width; width = b.width; }
	float x = align == 1 ? b.x + b.width - width : align == 2 ? b.x + (b.width - width) / 2.0f : b.x;
	draw_line(line, x, b.y + (b.height - 30.0f * scale) / 2.0f, scale, color, z, 0.0f);
}

static void sv_text_in(Clay_ElementId id, const char *text, float size, u32 color, float z, int align)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (data.found) sv_text_box(data.boundingBox, text, size, color, z, align);
}

static void sv_add_target(Clay_ElementId id, int what, float dy)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (!data.found || sv_target_count >= (int)(sizeof(sv_targets) / sizeof(sv_targets[0]))) return;
	data.boundingBox.y += dy;
	sv_targets[sv_target_count++] = (SvTarget){data.boundingBox, what};
}

/* A ring around a focused control: a box with 2 px of padding, coloured when focused. */
#define SV_RING(name, focused, color, radius) \
	CLAY({.id = CLAY_ID(name), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)}, \
		.backgroundColor = (focused) ? (color) : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(radius)})

/* Heading, tabs, autosave, "Slots" and the buttons; "middle" is where the grid shows. */
static void saves_layout_chrome(float width, float height, int wide, const char *used_line)
{
	const Clay_Color bg = CC(LIB_BG), card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM),
		accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), none = {0};
	const uint16_t small = wide ? 10 : 11;
	int saving = panel == PANEL_SAVE, focus = list_extra_focus;
	int can = saving || slots[panel_cursor].used;
	const float bar_h = wide ? 28 : 44, tabs_h = wide ? 22 : 34;
	CLAY({.id = CLAY_ID("screen"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
		/* phone: the top band; wide: the column at the left (with the buttons at its foot) */
		CLAY({.id = CLAY_ID("svside"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(SV_SIDE_W) : CLAY_SIZING_GROW(0),
			wide ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0)}, .padding = {wide ? 10 : LIB_PAD, wide ? 0 : LIB_PAD, 8, wide ? 10 : 6},
			.childGap = wide ? 6 : 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = bg}) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = wide ? 0 : 12,
				.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .layoutDirection = wide ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}}) {
				CLAY_TEXT(CLAY_STRING("Saves"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 18 : 24, .fontId = 1}));
				CLAY({.id = CLAY_ID("svgame"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
			}
			if (saves_tabs()) {   /* Save here | Load */
				CLAY({.id = CLAY_ID("svtabs"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tabs_h)}, .padding = CLAY_PADDING_ALL(3)},
					.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(tabs_h / 2.0f)}) {
					for (int t = 0; t < 2; ++t) {
						int on = (t == 0) == saving;
						CLAY({.id = CLAY_IDI("svtab", t), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
							.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
							.backgroundColor = on ? text : none, .cornerRadius = CLAY_CORNER_RADIUS((tabs_h - 6.0f) / 2.0f)}) {
							CLAY_TEXT(t == 0 ? CLAY_STRING("Save here") : CLAY_STRING("Load"), CLAY_TEXT_CONFIG({
								.textColor = on ? on_accent : dim, .fontSize = wide ? 11 : 13, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						}
					}
				}
			}
			if (resume_info.used) {   /* the autosave */
				CLAY_TEXT(CLAY_STRING("Automatic"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = small}));
				CLAY({.id = CLAY_ID("svautoring"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
					.backgroundColor = focus == SV_FOCUS_AUTO ? accent : none, .cornerRadius = CLAY_CORNER_RADIUS(14)}) {
					CLAY({.id = CLAY_ID("svauto"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
						.padding = CLAY_PADDING_ALL(wide ? 5 : 8), .childGap = wide ? 4 : 10,
						.layoutDirection = wide ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = wide ? 6 : 10,
							.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
							CLAY({.id = CLAY_ID("svautopic"), .layout = {.sizing = {CLAY_SIZING_FIXED(wide ? 56 : 82), CLAY_SIZING_FIXED(wide ? 32 : 46)}}}) {}
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
								CLAY({.id = CLAY_ID("svautoline"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 13 : 16)}}}) {}
								CLAY({.id = wide ? CLAY_ID("svautowhen") : CLAY_ID("svautoprev"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
							}
						}
						if (wide) CLAY({.id = CLAY_ID("svautoprev"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
					}
				}
			}
			if (wide) CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
			else CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {0, 0, 6, 0}}}) {
				CLAY_TEXT(CLAY_STRING("Slots"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = small}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(used_line), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = small}));
			}
			if (wide) {   /* the buttons, at the column's foot */
				CLAY({.id = CLAY_ID("svbar"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4,
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
					SV_RING("svactionring", focus == SV_FOCUS_ACTION, text, bar_h / 2.0f + 2.0f) {
						CLAY({.id = CLAY_ID("svaction"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(bar_h)}},
							.backgroundColor = can ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(bar_h / 2.0f)}) {}
					}
					CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)}}) {
						CLAY({.id = CLAY_ID("svdelete"), .layout = {.sizing = {CLAY_SIZING_FIXED(bar_h), CLAY_SIZING_FIXED(bar_h)}},
							.backgroundColor = focus == SV_FOCUS_DELETE ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(bar_h / 2.0f)}) {}
					}
				}
			}
		}
		/* wide: the grid's column ("Slots" over it); phone: the grid's band */
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {wide ? 10 : 0, wide ? 10 : 0, 0, 0},
			.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			if (wide) CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {2, 2, 12, 6},
				.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
				CLAY_TEXT(CLAY_STRING("Slots"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = small}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(used_line), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = small}));
			}
			CLAY({.id = CLAY_ID("middle"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		}
		if (!wide) {   /* phone: the bar at the bottom */
			CLAY({.id = CLAY_ID("svbar"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
				.padding = {LIB_PAD - 2, LIB_PAD - 2, 8, 10}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = bg}) {
				SV_RING("svactionring", focus == SV_FOCUS_ACTION, text, bar_h / 2.0f + 2.0f) {
					CLAY({.id = CLAY_ID("svaction"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(bar_h)}},
						.backgroundColor = can ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(bar_h / 2.0f)}) {}
				}
				CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)}}) {
					CLAY({.id = CLAY_ID("svdelete"), .layout = {.sizing = {CLAY_SIZING_FIXED(bar_h), CLAY_SIZING_FIXED(bar_h)}},
						.backgroundColor = focus == SV_FOCUS_DELETE ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(bar_h / 2.0f)}) {}
				}
			}
		}
	}
}

/* The slots: rows of `columns` cards, `card_w` wide, from x = left. */
static void saves_layout_grid(float width, float left, int columns, float card_w, float gap, int wide)
{
	const Clay_Color card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), none = {0};
	static char lines[SAVE_SLOTS][2][40];
	const float pic_h = (card_w - 4.0f - 8.0f) * 9.0f / 16.0f;
	CLAY({.id = CLAY_ID("svgrid"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0)},
		.padding = {(uint16_t)left, 0, 4, 12}, .childGap = (uint16_t)gap, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		for (int first = 0; first < SAVE_SLOTS; first += columns) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap}}) {
				for (int slot = first; slot < first + columns && slot < SAVE_SLOTS; ++slot) {
					const SlotInfo *info = &slots[slot];
					if (info->used) {
						snprintf(lines[slot][0], sizeof(lines[slot][0]), "Slot %d", slot + 1);
						slot_when(info->saved_at, lines[slot][1], sizeof(lines[slot][1]));
					} else {
						snprintf(lines[slot][0], sizeof(lines[slot][0]), wide ? "Slot %d" : "Slot %d  \xc2\xb7  empty", slot + 1);
						snprintf(lines[slot][1], sizeof(lines[slot][1]), "%s", wide ? "Empty"
							: panel == PANEL_SAVE ? "Tap to choose" : "Nothing saved");
					}
					int chosen = slot == panel_cursor;
					CLAY({.id = CLAY_IDI("svring", slot), .layout = {.sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
						.padding = CLAY_PADDING_ALL(2)}, .backgroundColor = chosen ? accent : none, .cornerRadius = CLAY_CORNER_RADIUS(14)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {4, 4, 4, wide ? 5 : 6},
							.childGap = wide ? 3 : 4, .layoutDirection = CLAY_TOP_TO_BOTTOM},
							.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
							CLAY({.id = CLAY_IDI("svpic", slot), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(pic_h)}}}) {}
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {wide ? 3 : 6, 0, 0, 0},
								.childGap = 1, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
								CLAY_TEXT(clay_str(lines[slot][0]), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 11 : 13,
									.wrapMode = CLAY_TEXT_WRAP_NONE}));
								CLAY_TEXT(clay_str(lines[slot][1]), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = wide ? 10 : 11,
									.wrapMode = CLAY_TEXT_WRAP_NONE}));
							}
						}
					}
				}
			}
		}
	}
}

/* "Delete save N?" over the screen: Delete (red) and Cancel. */
static void saves_layout_dialog(float width, float height, int wide, const char *title)
{
	const Clay_Color text = CC(LIB_TEXT), dim = CC(LIB_DIM);
	float w = width - 2.0f * LIB_PAD;
	if (w > 300.0f) w = 300.0f;
	const float button_h = wide ? 30 : 40;
	CLAY({.id = CLAY_ID("svdim"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}, .backgroundColor = CC(C2D_Color32(4, 10, 14, 190))}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(14),
			.childGap = 6, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = CC(C2D_Color32(24, 38, 48, 255)),
			.cornerRadius = CLAY_CORNER_RADIUS(18)}) {
			CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 16 : 18, .fontId = 1}));
			CLAY_TEXT(CLAY_STRING("It can't be undone."), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = wide ? 12 : 13}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {0, 0, wide ? 8 : 14, 0}, .childGap = 10}}) {
				CLAY({.id = CLAY_ID("svyes"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(button_h)},
					.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}, .backgroundColor = CC(SV_RED),
					.cornerRadius = CLAY_CORNER_RADIUS(button_h / 2.0f)}) {
					CLAY_TEXT(CLAY_STRING("Delete"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 13 : 14}));
				}
				CLAY({.id = CLAY_ID("svno"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(button_h)},
					.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}, .backgroundColor = CC(C2D_Color32(40, 58, 70, 255)),
					.cornerRadius = CLAY_CORNER_RADIUS(button_h / 2.0f)}) {
					CLAY_TEXT(CLAY_STRING("Cancel"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 13 : 14}));
				}
			}
		}
	}
}

/* A bin, centred in a box. */
static void draw_bin(Clay_BoundingBox d, u32 ink, float z)
{
	float cx = d.x + d.width / 2.0f, cy = d.y + d.height / 2.0f, s = d.height < 40.0f ? 0.75f : 1.0f;
#define B(a, b, c, e) draw_stroke(cx + (a) * s, cy + (b) * s, cx + (c) * s, cy + (e) * s, 1.8f, ink, z)
	B(-8, -6, 8, -6); B(-3, -6, -3, -9); B(-3, -9, 3, -9); B(3, -9, 3, -6);
	B(-6, -6, -5, 9); B(-5, 9, 5, 9); B(5, 9, 6, -6);
#undef B
}

static void draw_saves_clay(float width, float height, int wide)
{
	static char auto_line[64], auto_when[32], used_line[32], action[48], title[48];
	clay_setup(width, height);
	if (!clay_ready) return;
	if (panel_cursor < 0 || panel_cursor >= SAVE_SLOTS) panel_cursor = 0;
	if (!saves_tabs() && panel == PANEL_SAVE) panel = PANEL_LOAD;
	int used = 0;
	for (int i = 0; i < SAVE_SLOTS; ++i) used += slots[i].used;
	snprintf(used_line, sizeof(used_line), "%d of %d used", used, SAVE_SLOTS);
	slot_when(resume_info.saved_at, auto_when, sizeof(auto_when));
	snprintf(auto_line, sizeof(auto_line), wide ? "Autosave" : "Autosave  \xc2\xb7  %s", auto_when);
	int can = panel == PANEL_SAVE || slots[panel_cursor].used;
	if (notice[0] != '\0') snprintf(action, sizeof(action), "%s", notice);
	else if (panel == PANEL_SAVE) snprintf(action, sizeof(action), slots[panel_cursor].used ? "Save over slot %d" : "Save in slot %d", panel_cursor + 1);
	else snprintf(action, sizeof(action), can ? "Load slot %d" : "Slot %d is empty", panel_cursor + 1);
	sv_target_count = 0;
	rect(0, 0, width, height, LIB_BG, wide ? Z_SPRITE + 0.05f : Z_BG);   /* over the scene's pictures (one picture) */

	/* heading, autosave, buttons: drawn at once (a layout's commands last until the next) */
	Clay_BeginLayout();
	saves_layout_chrome(width, height, wide, used_line);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	clay_draw(chrome, Z_OVERLAY, Z_OVERLAY_TEXT);
	const float small = wide ? 10.0f : 11.0f;
	sv_text_in(CLAY_ID("svgame"), config.title[0] != '\0' ? config.title : game_name, small, LIB_DIM, Z_OVERLAY_TEXT, wide ? 0 : 1);
	if (resume_info.used) {
		Clay_ElementData pic = Clay_GetElementData(CLAY_ID("svautopic"));
		if (pic.found) saves_picture(&resume_info, pic.boundingBox.x, pic.boundingBox.y, pic.boundingBox.width, pic.boundingBox.height, Z_OVERLAY + 0.05f);
		sv_text_in(CLAY_ID("svautoline"), auto_line, wide ? 12.0f : 13.0f, LIB_TEXT, Z_OVERLAY_TEXT, 0);
		if (wide) sv_text_in(CLAY_ID("svautowhen"), auto_when, small, LIB_DIM, Z_OVERLAY_TEXT, 0);
		sv_text_in(CLAY_ID("svautoprev"), resume_info.preview, small, LIB_DIM, Z_OVERLAY_TEXT, 0);
	}
	Clay_ElementData box = Clay_GetElementData(CLAY_ID("svaction"));
	if (box.found) {   /* the big button's label */
		Clay_BoundingBox b = box.boundingBox;
		b.x += 10.0f;
		b.width -= 20.0f;
		sv_text_box(b, action, wide ? 12.0f : 15.0f, can ? LIB_ON_ACCENT : LIB_DIM, Z_OVERLAY_TEXT, 2);
	}
	box = Clay_GetElementData(CLAY_ID("svdelete"));
	if (box.found) draw_bin(box.boundingBox, !slots[panel_cursor].used ? C2D_Color32(80, 98, 110, 255)
		: list_extra_focus == SV_FOCUS_DELETE ? LIB_ON_ACCENT : LIB_TEXT, Z_OVERLAY_TEXT);
	if (saves_tabs()) {
		sv_add_target(CLAY_IDI("svtab", 0), SV_TAB_SAVE, 0.0f);
		sv_add_target(CLAY_IDI("svtab", 1), SV_TAB_LOAD, 0.0f);
	}
	if (resume_info.used) sv_add_target(CLAY_ID("svauto"), SV_AUTO, 0.0f);
	sv_add_target(CLAY_ID("svaction"), SV_ACTION, 0.0f);
	sv_add_target(CLAY_ID("svdelete"), SV_DELETE, 0.0f);
	Clay_ElementData middle = Clay_GetElementData(CLAY_ID("middle"));
	sv_top = middle.found ? middle.boundingBox.y : 120.0f;
	sv_bottom = middle.found ? middle.boundingBox.y + middle.boundingBox.height : height - 60.0f;
	float left = wide && middle.found ? middle.boundingBox.x : LIB_PAD;
	float grid_w = wide && middle.found ? middle.boundingBox.width : width - 2.0f * LIB_PAD;

	/* the grid: as many columns as fit, scrolled to keep the chosen slot in view */
	const float gap = wide ? 6.0f : 10.0f, min_card = wide ? 76.0f : 120.0f;
	int columns = (int)((grid_w + gap) / (min_card + gap));
	if (columns < 1) columns = 1;
	if (columns > SAVE_SLOTS) columns = SAVE_SLOTS;
	sv_columns = columns;
	float card_w = (grid_w - gap * (float)(columns - 1)) / (float)columns;
	Clay_SetCullingEnabled(false);   /* the grid is taller than the screen: all of it, moved after */
	Clay_BeginLayout();
	saves_layout_grid(width, left, columns, card_w, gap, wide);
	Clay_RenderCommandArray grid = Clay_EndLayout();
	Clay_SetCullingEnabled(true);
	Clay_ElementData all = Clay_GetElementData(CLAY_ID("svgrid")), cursor = Clay_GetElementData(CLAY_IDI("svring", panel_cursor));
	float room = sv_bottom - sv_top, full = all.found ? all.boundingBox.height : room;
	float max_scroll = full > room ? full - room : 0.0f;
	if (cursor.found && (saves_place || saves_follow) && !saves_dragging) {
		float cy = cursor.boundingBox.y, ch = cursor.boundingBox.height;
		if (saves_place) saves_scroll = cy - ch - gap - 4.0f;   /* the row before it shows above */
		else if (cy - saves_scroll < 4.0f) saves_scroll = cy - 4.0f;
		else if (cy + ch - saves_scroll > room - 4.0f) saves_scroll = cy + ch - room + 4.0f;
	}
	saves_place = saves_follow = 0;
	if (saves_scroll > max_scroll) saves_scroll = max_scroll;
	if (saves_scroll < 0.0f) saves_scroll = 0.0f;
	float dy = sv_top - saves_scroll;
	for (int slot = 0; slot < SAVE_SLOTS; ++slot) {
		Clay_ElementData pic = Clay_GetElementData(CLAY_IDI("svpic", slot));
		if (!pic.found) continue;
		Clay_BoundingBox b = pic.boundingBox;
		b.y += dy;
		if (b.y + b.height > sv_top && b.y < sv_bottom)
			saves_picture(&slots[slot], b.x, b.y, b.width, b.height, Z_BOX + 0.05f);
		sv_add_target(CLAY_IDI("svring", slot), slot, dy);
	}
	for (int32_t i = 0; i < grid.length; ++i) Clay_RenderCommandArray_Get(&grid, i)->boundingBox.y += dy;
	clay_draw(grid, Z_BOX, Z_TEXT);
	if (max_scroll > 0.0f) {   /* a thin scrollbar */
		float bar = room * room / full, at = room * saves_scroll / full;
		rect(width - 5.0f, sv_top + at, 3.0f, bar, C2D_Color32(90, 110, 122, 255), Z_TEXT + 0.01f);
	}

	if (slot_deleting >= 0) {   /* the question, over it all; only its buttons answer */
		snprintf(title, sizeof(title), "Delete save %d?", slot_deleting + 1);
		Clay_BeginLayout();
		saves_layout_dialog(width, height, wide, title);
		Clay_RenderCommandArray dialog = Clay_EndLayout();
		clay_draw(dialog, Z_HEADER, Z_HEADER_TEXT);
		sv_target_count = 0;
		sv_add_target(CLAY_ID("svyes"), SV_YES, 0.0f);
		sv_add_target(CLAY_ID("svno"), SV_NO, 0.0f);
	}
	/* the mouse (one-picture layouts): the targets answer it as menus' rows do (hot_rows) */
	if (wide) {
		for (int t = 0; t < sv_target_count; ++t) {
			Clay_BoundingBox b = sv_targets[t].box;
			if (sv_targets[t].what < SV_TAB_SAVE) {   /* a card: only its part in view */
				float y0 = b.y > sv_top ? b.y : sv_top, y1 = b.y + b.height < sv_bottom ? b.y + b.height : sv_bottom;
				if (y1 <= y0) continue;
				b.y = y0;
				b.height = y1 - y0;
			}
			hot_add(b.x, b.y, b.width, b.height, &sv_pick, t);
		}
	}
}

/* A target chosen (a tap, a click). */
static void saves_choose(int what)
{
	notice[0] = '\0';
	if (what == SV_YES) { int slot = slot_deleting; slot_deleting = -1; delete_slot(slot); return; }
	if (what == SV_NO) { slot_deleting = -1; return; }
	if (what == SV_TAB_SAVE || what == SV_TAB_LOAD) {
		panel = what == SV_TAB_SAVE ? PANEL_SAVE : PANEL_LOAD;
		if (panel == PANEL_SAVE && list_extra_focus == SV_FOCUS_AUTO) list_extra_focus = SV_FOCUS_GRID;
		return;
	}
	if (what == SV_AUTO) {
		if (panel == PANEL_LOAD && resume_info.used && load_slot(RESUME_SLOT)) { panel = panel_return = PANEL_NONE; mode = MODE_PLAY; }
		return;
	}
	if (what == SV_ACTION) { list_extra_focus = SV_FOCUS_GRID; confirm_slot(); return; }
	if (what == SV_DELETE) {
		if (slots[panel_cursor].used) slot_deleting = panel_cursor;
		return;
	}
	if (what >= 0 && what < SAVE_SLOTS) {
		int again = what == panel_cursor && list_extra_focus == SV_FOCUS_GRID;
		list_extra_focus = SV_FOCUS_GRID;
		panel_cursor = what;
		saves_follow = 1;
		if (again) confirm_slot();   /* a second tap acts */
	}
}

static void saves_clay_input(u32 down, u32 repeat)
{
	if (sv_pick >= 0 && sv_pick < sv_target_count && (down & KEY_A)) {   /* a click (one picture) */
		int what = sv_targets[sv_pick].what;
		sv_pick = -1;
		saves_choose(what);
		return;
	}
	sv_pick = -1;
	if (slot_deleting >= 0) {   /* "Delete save N?": A yes, B / Y no */
		if (down & KEY_A) { saves_choose(SV_YES); return; }
		if (down & (KEY_B | KEY_Y)) { saves_choose(SV_NO); return; }
	} else {
		if (down & KEY_B) { close_panel(); return; }
		if (saves_tabs() && (down & (KEY_L | KEY_R))) {   /* shoulders: the other tab */
			saves_choose(panel == PANEL_SAVE ? SV_TAB_LOAD : SV_TAB_SAVE);
			return;
		}
		if (down & KEY_Y) { saves_choose(SV_DELETE); return; }
		int columns = sv_columns > 0 ? sv_columns : 2, focus = list_extra_focus;
		if (focus == SV_FOCUS_ACTION || focus == SV_FOCUS_DELETE) {   /* the buttons */
			if (repeat & KEY_DUP) { list_extra_focus = SV_FOCUS_GRID; saves_follow = 1; }
			if (repeat & KEY_DRIGHT) list_extra_focus = SV_FOCUS_DELETE;
			if (repeat & KEY_DLEFT) list_extra_focus = SV_FOCUS_ACTION;
			if (down & KEY_A) saves_choose(focus == SV_FOCUS_DELETE ? SV_DELETE : SV_ACTION);
			return;
		}
		if (focus == SV_FOCUS_AUTO) {
			if (repeat & KEY_DDOWN) { list_extra_focus = SV_FOCUS_GRID; saves_follow = 1; }
			if (down & KEY_A) saves_choose(SV_AUTO);
			return;
		}
		int before = panel_cursor;
		if ((repeat & KEY_DRIGHT) && panel_cursor % columns < columns - 1 && panel_cursor + 1 < SAVE_SLOTS) ++panel_cursor;
		if ((repeat & KEY_DLEFT) && panel_cursor % columns > 0) --panel_cursor;
		if (repeat & KEY_DUP) {
			if (panel_cursor >= columns) panel_cursor -= columns;
			else if (resume_info.used && panel == PANEL_LOAD) list_extra_focus = SV_FOCUS_AUTO;
		}
		if (repeat & KEY_DDOWN) {
			if (panel_cursor + columns < SAVE_SLOTS) panel_cursor += columns;
			else if (panel_cursor / columns < (SAVE_SLOTS - 1) / columns) panel_cursor = SAVE_SLOTS - 1;   /* the last, shorter row */
			else list_extra_focus = SV_FOCUS_ACTION;
		}
		if (panel_cursor != before) { notice[0] = '\0'; saves_follow = 1; }
		if (down & KEY_A) { confirm_slot(); return; }
	}
	/* touch (a phone upright): a drag scrolls the grid, a tap chooses */
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		saves_dragging = 1;
		saves_drag_moved = 0;
		saves_drag_y = saves_drag_start = (float)touch.py;
		saves_drag_x = (float)touch.px;
		return;
	}
	if (saves_dragging && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		if (fabsf((float)touch.py - saves_drag_start) > 8.0f) saves_drag_moved = 1;
		if (saves_drag_moved && slot_deleting < 0) saves_scroll -= (float)touch.py - saves_drag_y;
		saves_drag_y = (float)touch.py;
		return;
	}
	if (saves_dragging) {   /* lifted: a tap where it went down */
		saves_dragging = 0;
		if (saves_drag_moved) return;
		float x = saves_drag_x, y = saves_drag_start;
		for (int i = 0; i < sv_target_count; ++i) {
			const SvTarget *t = &sv_targets[i];
			if (t->what < SV_TAB_SAVE && (y < sv_top || y >= sv_bottom)) continue;   /* a card under the bands */
			if (x >= t->box.x && x < t->box.x + t->box.width && y >= t->box.y && y < t->box.y + t->box.height) {
				saves_choose(t->what);
				return;
			}
		}
	}
}

/* Bottom-screen buttons for the Options rows in view (same window as the top screen). */
static int option_touch_labels(const char **labels)
{
	static char rows[OPTION_ROWS][64];
	const char *names[OPTION_ROWS], *values[OPTION_ROWS];
	option_texts(names, values);
	int first = option_first();
	for (int i = 0; i < OPTION_VISIBLE; ++i) {
		int row = first + i;
		if (volume_field(&display_options, option_id(row)) != NULL) {
			snprintf(rows[i], sizeof(rows[i]), "%s:  -  %s  +", names[row], values[row]);
		} else {
			snprintf(rows[i], sizeof(rows[i]), "%s:  %s", names[row], values[row]);
		}
		labels[i] = rows[i];
	}
	return OPTION_VISIBLE;
}

/* The in-game Quit choices: the game list, and on the Wii U also the Homebrew Launcher and
   the Wii U Menu (as START offers); elsewhere closing the app. */
enum { QUIT_LIST, QUIT_HBL, QUIT_SYSTEM, QUIT_APP };
static int quit_app;   /* set when a Quit choice closes the app; the main loop ends */

static int quit_choices(const char **labels, int *actions)
{
	int count = 0;
	labels[count] = "Quit to the game list"; actions[count++] = QUIT_LIST;
#ifdef EXIT_MENU
	if (vn_wiiu_can_exit_to_hbl()) { labels[count] = "Quit to the Homebrew Launcher"; actions[count++] = QUIT_HBL; }
	labels[count] = "Quit to the Wii U Menu"; actions[count++] = QUIT_SYSTEM;
#else
	labels[count] = "Close 3DVN"; actions[count++] = QUIT_APP;
#endif
	return count;
}

static void choose_quit(int action);
#ifdef __PSP__
/* PSP: quitting is asked in the system's own dialog (Close 3DVN is the game list's Exit). 1 if
   the question was asked (answered either way), 0 to use 3DVN's own list instead. */
static int psp_ask_quit(void)
{
	int answer = vn_psp_ask("Quit to the game list?\nUnsaved progress is lost.");
	if (answer < 0) return 0;
	if (answer == 1) choose_quit(QUIT_LIST);
	return 1;
}
#endif
static void choose_quit(int action)
{
	if (action == QUIT_LIST) {
		leave_game();
		return;
	}
	read_save();
	playtime_save();
#ifdef EXIT_MENU
	if (choose_exit(action == QUIT_HBL ? EXIT_HBL : EXIT_WIIU_MENU)) quit_app = 1;
#else
	quit_app = 1;
#endif
}

/* ---------- the quick menu on a tall lower screen (a phone upright) ----------
   "Paused", the game and playtime; the menu's items as a grid of tiles with icons; a wide
   "Back to the story" button. */

static int quick_menu_active(void)
{
	return lower_h() > 240.0f;
}

static void draw_stroke(float x0, float y0, float x1, float y1, float thickness, u32 color, float z);
static int menu_touch_labels(const char **labels);

enum { ICON_SKIP = -1, ICON_AUTO = -2, ICON_MENU = -3 };   /* icons besides the menu's items */

/* A small line icon for a menu item, centred at (cx, cy), about 20 px. */
static void draw_menu_icon(int item, float cx, float cy, u32 color, float z)
{
	const float t = 1.8f;
#define L(a, b, c, d) draw_stroke(cx + (a), cy + (b), cx + (c), cy + (d), t, color, z)
	switch (item) {
	case LABEL_SAVE:   /* a floppy disk */
		L(-8, -9, 5, -9); L(5, -9, 8, -6); L(8, -6, 8, 9); L(8, 9, -8, 9); L(-8, 9, -8, -9);
		L(-4, -9, -4, -4); L(-4, -4, 4, -4); L(4, -4, 4, -9); L(-4, 9, -4, 3); L(-4, 3, 4, 3); L(4, 3, 4, 9);
		break;
	case LABEL_LOAD:   /* an arrow into a bar */
		L(-9, 0, 4, 0); L(4, 0, -1, -5); L(4, 0, -1, 5); L(8, -9, 8, 9);
		break;
	case LABEL_BACKLOG:   /* lines of text */
		L(-9, -6, 9, -6); L(-9, 0, 9, 0); L(-9, 6, 3, 6);
		break;
	case LABEL_GLOSSARY:   /* a book */
		L(-9, -7, 0, -5); L(0, -5, 9, -7); L(9, -7, 9, 8); L(9, 8, 0, 9); L(0, 9, -9, 8); L(-9, 8, -9, -7); L(0, -5, 0, 9);
		break;
	case LABEL_ENDINGS:   /* a star-ish flag */
		L(-7, -9, -7, 9); L(-7, -9, 8, -5); L(8, -5, -7, 1);
		break;
	case LABEL_GUIDE:   /* a bookmark */
		L(-6, -9, 6, -9); L(6, -9, 6, 9); L(6, 9, 0, 4); L(0, 4, -6, 9); L(-6, 9, -6, -9);
		break;
	case LABEL_SYNC:   /* two arrows */
		L(-8, -3, 6, -3); L(6, -3, 2, -7); L(8, 3, -6, 3); L(-6, 3, -2, 7);
		break;
	case LABEL_OPTIONS:   /* sliders */
		L(-9, -6, 9, -6); L(-9, 0, 9, 0); L(-9, 6, 9, 6);
		L(-3, -9, -3, -3); L(4, -3, 4, 3); L(-5, 3, -5, 9);
		break;
	case LABEL_QUIT:   /* a door with an arrow out */
		L(-2, -9, -9, -9); L(-9, -9, -9, 9); L(-9, 9, -2, 9); L(-4, 0, 9, 0); L(9, 0, 5, -4); L(9, 0, 5, 4);
		break;
	case ICON_SKIP:   /* two triangles */
		L(-9, -7, -1, 0); L(-1, 0, -9, 7); L(-9, 7, -9, -7); L(0, -7, 8, 0); L(8, 0, 0, 7); L(0, 7, 0, -7);
		break;
	case ICON_AUTO:   /* a play triangle */
		L(-5, -8, 7, 0); L(7, 0, -5, 8); L(-5, 8, -5, -8);
		break;
	case ICON_MENU:   /* three bars */
		L(-8, -6, 8, -6); L(-8, 0, 8, 0); L(-8, 6, 8, 6);
		break;
	default:
		L(-6, 0, 6, 0);
		break;
	}
#undef L
}

/* Endings laid out with Clay (a phone upright, one picture): a heading with how many are seen,
   the endings as a checklist in a card, and Back. Up / Down and drags scroll a row at a time. */
static int endings_fit = 8;   /* rows the screen shows (set when drawn) */
static int endings_pick = -1;   /* the mouse over Back */
static Clay_BoundingBox endings_back_box;

static int endings_clay_active(void)
{
	return options_clay_active();
}

static void endings_layout_chrome(float W, float H, int wide, int seen)
{
	const Clay_Color bg = CC(LIB_BG), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	static char count[48];
	snprintf(count, sizeof(count), "%d of %d seen", seen, ending_count);
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, wide ? 8 : 12, 8},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(clay_str(config.labels[LABEL_ENDINGS]), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 18 : 24, .fontId = 1}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
		}
		CLAY({.id = CLAY_ID("emid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 6, wide ? 6 : 12},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			if (wide) {
				CLAY_TEXT(CLAY_STRING("Up / Down scroll   B back"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			}
			CLAY({.id = CLAY_ID("eback"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(90) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 26 : 40)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 13 : 20)}) {
				CLAY_TEXT(CLAY_STRING("Back"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = wide ? 12 : 15}));
			}
		}
	}
}

static void draw_endings_clay(int wide)
{
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	const float row_h = wide ? 22.0f : 30.0f;
	int seen = 0;
	for (int index = 0; index < ending_count; ++index) seen += ending_seen(&endings[index]);
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	endings_layout_chrome(W, H, wide, seen);
	Clay_EndLayout();
	Clay_ElementData mid = Clay_GetElementData(CLAY_ID("emid"));
	float top = mid.found ? mid.boundingBox.y : 40.0f, band = mid.found ? mid.boundingBox.height : H - 90.0f;
	endings_fit = (int)((band - 12.0f) / row_h);
	if (endings_fit < 1) endings_fit = 1;
	int last_top = ending_count > endings_fit ? ending_count - endings_fit : 0;
	if (ending_top > last_top) ending_top = last_top;
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 0, 0}}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(6), .layoutDirection = CLAY_TOP_TO_BOTTOM},
			.backgroundColor = CC(LIB_CARD), .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS)}) {
			for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {
				const Ending *ending = &endings[ending_top + k];
				int done = ending_seen(ending);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(row_h)}, .padding = {8, 8, 0, 0}, .childGap = 10,
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
					CLAY({.id = CLAY_IDI("echeck", k), .layout = {.sizing = {CLAY_SIZING_FIXED(14), CLAY_SIZING_FIXED(14)}}}) {}
					CLAY_TEXT(clay_str(ending->name), CLAY_TEXT_CONFIG({.textColor = done ? CC(LIB_TEXT) : CC(LIB_DIM),
						.fontSize = wide ? 12 : 14, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			}
		}
	}
	Clay_RenderCommandArray list = Clay_EndLayout();
	for (int32_t i = 0; i < list.length; ++i) Clay_RenderCommandArray_Get(&list, i)->boundingBox.y += top + 4.0f;
	if (wide) rect(0, 0, W, H, LIB_BG, Z_SPRITE + 0.05f);
	else rect(0, 0, W, H, LIB_BG, Z_BG + 0.02f);
	const float zb = wide ? Z_OVERLAY : Z_BOX, zt = wide ? Z_OVERLAY_TEXT : Z_TEXT;
	clay_draw(list, zb, zt);
	for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {   /* the check boxes */
		Clay_ElementData box = Clay_GetElementData(CLAY_IDI("echeck", k));
		if (!box.found) continue;
		float x = box.boundingBox.x, y = box.boundingBox.y + top + 4.0f;
		int done = ending_seen(&endings[ending_top + k]);
		round_rect(x, y, 14.0f, 14.0f, 4.0f, done ? LIB_ACCENT : UI_TRACK, zt + 0.001f);
		if (!done) round_rect(x + 2.0f, y + 2.0f, 10.0f, 10.0f, 3.0f, LIB_CARD, zt + 0.002f);
		else {
			draw_stroke(x + 3.0f, y + 7.5f, x + 6.0f, y + 10.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
			draw_stroke(x + 6.0f, y + 10.5f, x + 11.0f, y + 3.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
		}
	}
	Clay_BeginLayout();
	endings_layout_chrome(W, H, wide, seen);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	Clay_ElementData back = Clay_GetElementData(CLAY_ID("eback"));
	endings_back_box = back.found ? back.boundingBox : (Clay_BoundingBox){0};
	clay_draw(chrome, wide ? Z_HEADER : Z_OVERLAY, wide ? Z_HEADER_TEXT : Z_OVERLAY_TEXT);
	if (ending_count > endings_fit) {   /* where in the list: a thin bar at the right */
		float bar = band * (float)endings_fit / (float)ending_count, pos = band * (float)ending_top / (float)ending_count;
		rect(W - 5.0f, top + pos, 3.0f, bar, UI_TRACK, wide ? Z_HEADER : Z_OVERLAY);
	}
	if (wide) hot_add(endings_back_box.x, endings_back_box.y, endings_back_box.width, endings_back_box.height, &endings_pick, 1);
}

/* The guide laid out with Clay: the heading with how far you have read, and at the bottom a
   hint and Back; between them the text on a card. The text itself is drawn line by line
   (thousands of lines, wrapped once when loaded), only the lines in view. */
static Clay_BoundingBox guide_back_box;
static int guide_pick = -1;   /* the mouse over Back (on the main screen) */

static void draw_guide_clay(void)
{
	const int wide = guide_on_main;
	const float W = guide_width, H = wide ? TOP_H : lower_h(), top = GUIDE_TOP, bottom = GUIDE_BOTTOM;
	const float dz = wide ? Z_OVERLAY - Z_BOX : 0.0f;   /* on the main screen: above the scene */
	const float line_h = GUIDE_LINE_H;
	rect(0, 0, W, H, LIB_BG, Z_TEXT - 0.05f + dz);
	round_rect(8.0f, top, W - 16.0f, bottom - top, UI_RADIUS, LIB_CARD, Z_TEXT - 0.04f + dz);
	int first = (int)(guide_scroll / line_h);
	float y = top + 4.0f - (guide_scroll - (float)first * line_h);
	for (int index = first; index < guide_lines && y < bottom; ++index, y += line_h) {
		int length = guide_ends[index] - guide_starts[index];
		if (length <= 0) continue;
		char line[512];
		if (length >= (int)sizeof(line)) length = (int)sizeof(line) - 1;
		memcpy(line, guide_text + guide_starts[index], (size_t)length);
		line[length] = '\0';
		draw_line(line, 16, y, GUIDE_SCALE, LIB_TEXT, Z_TEXT + dz, 0.0f);
	}
	float max = guide_max_scroll(), track = bottom - top - 12.0f, total = (float)guide_lines * line_h;
	if (total > bottom - top) {   /* where you are: a thin bar inside the card */
		float thumb = fmaxf(14.0f, track * (bottom - top) / total);
		float at = top + 6.0f + (track - thumb) * (max > 0.0f ? guide_scroll / max : 0.0f);
		round_rect(W - 15.0f, at, 3.0f, thumb, 1.5f, UI_TRACK, Z_TEXT + 0.01f + dz);
	}
	static char where[24];
	snprintf(where, sizeof(where), "%d%% read", max > 0.0f ? (int)(guide_scroll * 100.0f / max + 0.5f) : 100);
	const char *hint = wide ? "Up / Down or the wheel scroll   Left / Right a page" : "Drag to scroll";
	clay_setup(W, H);
	if (!clay_ready) return;
	const Clay_Color bg = CC(LIB_BG), fg = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(top - 4.0f)}, .padding = {LIB_PAD, LIB_PAD, 0, 0},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(clay_str(config.labels[LABEL_GUIDE]), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = wide ? 16 : 22, .fontId = 1}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(where), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
		}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(H - bottom - 4.0f)}, .padding = {LIB_PAD, LIB_PAD, 0, 0},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(clay_str(hint), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY({.id = CLAY_ID("gback"), .layout = {.sizing = {CLAY_SIZING_FIXED(wide ? 70 : 96), CLAY_SIZING_FIXED(wide ? 18 : 36)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 9 : 18)}) {
				CLAY_TEXT(CLAY_STRING("Back"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = wide ? 11 : 15}));
			}
		}
	}
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	clay_draw(chrome, Z_TEXT + 0.02f + dz, Z_TEXT + 0.04f + dz);
	Clay_ElementData back = Clay_GetElementData(CLAY_ID("gback"));
	guide_back_box = back.found ? back.boundingBox : (Clay_BoundingBox){0};
	if (wide) hot_add(guide_back_box.x, guide_back_box.y, guide_back_box.width, guide_back_box.height, &guide_pick, 1);
}

/* ---------- the backlog, laid out with Clay ----------
   One description for a phone held upright (the lower page) and one picture (TV, the PC's
   window: the main screen): an open list, the newest line at the bottom on a card of its
   own, each line with who said it (in their colour) and a Voice tag when it can be heard
   again; a heading with where you are, and Back to the story. Up / Down (or a drag) go
   back through it; A or a tap plays a line's voice again. Lines are wrapped by wrap.c. */
#define LOG_SHOWN 14   /* lines laid out at once (enough to fill a tall screen) */
static int log_pick = -1;   /* the mouse over a line (one picture) */
static int log_entry_age[LOG_SHOWN], log_entry_count;
static Clay_BoundingBox log_entry_box[LOG_SHOWN], log_back_box;

static int backlog_clay_active(void)
{
	return options_clay_active();
}

static void log_play_voice(int age)
{
	if (age < 0 || age >= backlog.count) return;
	const char *voice = log_voice[backlog_slot(age)];
	if (!voice[0]) return;
	GsEvent replay;
	memset(&replay, 0, sizeof(replay));
	snprintf(replay.asset, sizeof(replay.asset), "%s", voice);
	audio_stop_sfx();
	play_audio_event(&replay, 0);
}

static void log_layout_chrome(float W, float H, int wide)
{
	const Clay_Color bg = CC(LIB_BG), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	static char where[32];
	snprintf(where, sizeof(where), "%d / %d", backlog.count - backlog_view, backlog.count);
	CLAY({.id = CLAY_ID("lscreen"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, wide ? 8 : 12, 8},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(CLAY_STRING("Backlog"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 18 : 24, .fontId = 1}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(where), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
		}
		CLAY({.id = CLAY_ID("lmiddle"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 6, wide ? 6 : 12},
			.childGap = 10, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM},
			.backgroundColor = bg}) {
			CLAY_TEXT(clay_str(wide ? "Up / Down: earlier and later   A: hear it again" : "Drag for earlier lines; tap one to hear it again"),
				CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			if (wide) CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY({.id = CLAY_ID("lback"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(130) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 26 : 40)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 13 : 20)}) {
				CLAY_TEXT(CLAY_STRING("Back to the story"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = wide ? 12 : 15}));
			}
		}
	}
}

static void draw_backlog_clay(void)
{
	const int wide = options_clay_wide();
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	const float zb = wide ? Z_OVERLAY : Z_BOX, zt = wide ? Z_OVERLAY_TEXT : Z_TEXT;
	const uint16_t f_text = wide ? 13 : 14, f_who = wide ? 11 : 12;
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	log_layout_chrome(W, H, wide);
	Clay_EndLayout();
	Clay_ElementData middle = Clay_GetElementData(CLAY_ID("lmiddle"));
	float top = middle.found ? middle.boundingBox.y : 40.0f, band = middle.found ? middle.boundingBox.height : H - 90.0f;
	/* the lines, wrapped here (wrap.c knows Japanese line breaking) */
	static char lines[LOG_SHOWN][8][160];
	int line_counts[LOG_SHOWN];
	log_entry_count = 0;
	for (int age = backlog_view; age < backlog.count && log_entry_count < LOG_SHOWN; ++age) {
		int k = log_entry_count++;
		log_entry_age[k] = age;
		const BacklogEntry *entry = &backlog.entries[backlog_slot(age)];
		char shown[GS_TEXT_LEN];
		const char *source = entry->text;
		while (*source == '\n' || *source == ' ') ++source;
		snprintf(shown, sizeof(shown), "%s", source);
		unsigned short starts[16], ends[16];
		float previous = measure_scale;
		measure_scale = (float)f_text / 30.0f;
		int count = wrap_text_lines(shown, W - 2.0f * LIB_PAD - 24.0f, measure_text, NULL, starts, ends, 16);
		measure_scale = previous;
		line_counts[k] = 0;
		for (int l = 0; l < count && l < 8; ++l) {
			size_t length = (size_t)(ends[l] - starts[l]);
			if (length >= sizeof(lines[k][l])) length = sizeof(lines[k][l]) - 1;
			memcpy(lines[k][l], shown + starts[l], length);
			lines[k][l][length] = '\0';
			++line_counts[k];
		}
	}
	Clay_BeginLayout();
	CLAY({.id = CLAY_ID("llist"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(band)}, .padding = {LIB_PAD, LIB_PAD, 4, 6},
		.childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM, .childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}}) {
		for (int k = log_entry_count - 1; k >= 0; --k) {   /* oldest at the top, the newest shown at the bottom */
			int age = log_entry_age[k], slot = backlog_slot(age), current = age == backlog_view;
			const BacklogEntry *entry = &backlog.entries[slot];
			CLAY({.id = CLAY_IDI("lentry", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {12, 12, 8, 8},
				.childGap = 2, .layoutDirection = CLAY_TOP_TO_BOTTOM},
				.backgroundColor = current ? CC(LIB_CARD) : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
				int voiced = log_voice[slot][0] != '\0';
				if (entry->speaker[0] || voiced) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
						CLAY_TEXT(clay_str(entry->speaker[0] ? entry->speaker : " "), CLAY_TEXT_CONFIG({.textColor = CC(speaker_color(entry->color)),
							.fontSize = f_who, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
						if (voiced) CLAY_TEXT(CLAY_STRING("Voice"), CLAY_TEXT_CONFIG({.textColor = CC(LIB_ACCENT), .fontSize = f_who}));
					}
				}
				for (int l = 0; l < line_counts[k]; ++l)
					CLAY_TEXT(clay_str(lines[k][l]), CLAY_TEXT_CONFIG({.textColor = current || age == 0 ? CC(LIB_TEXT) : CC(LIB_DIM),
						.fontSize = f_text, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			}
		}
	}
	Clay_RenderCommandArray list = Clay_EndLayout();
	for (int k = 0; k < log_entry_count; ++k) {
		Clay_ElementData data = Clay_GetElementData(CLAY_IDI("lentry", k));
		log_entry_box[k] = data.found ? data.boundingBox : (Clay_BoundingBox){0};
		log_entry_box[k].y += top;
	}
	for (int32_t i = 0; i < list.length; ++i) Clay_RenderCommandArray_Get(&list, i)->boundingBox.y += top;
	if (wide) rect(0, 0, W, H, LIB_BG, Z_SPRITE + 0.05f);   /* over the scene */
	else rect(0, 0, W, H, LIB_BG, Z_BG + 0.02f);
	clay_draw(list, zb, zt);
	/* the heading and Back over the list (laid out again: commands live until the next layout) */
	Clay_BeginLayout();
	log_layout_chrome(W, H, wide);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	Clay_ElementData back = Clay_GetElementData(CLAY_ID("lback"));
	log_back_box = back.found ? back.boundingBox : (Clay_BoundingBox){0};
	clay_draw(chrome, wide ? Z_HEADER : Z_OVERLAY, wide ? Z_HEADER_TEXT : Z_OVERLAY_TEXT);
	if (wide) {   /* the mouse: a click on a line plays it, on Back closes */
		for (int k = 0; k < log_entry_count; ++k) {
			Clay_BoundingBox b = log_entry_box[k];
			if (b.y < top || b.y + b.height > top + band) continue;
			hot_add(b.x, b.y, b.width, b.height, &log_pick, k);
		}
		hot_add(log_back_box.x, log_back_box.y, log_back_box.width, log_back_box.height, &log_pick, LOG_SHOWN);
	}
}

static int log_in_box(Clay_BoundingBox b, float x, float y)
{
	return x >= b.x && y >= b.y && x < b.x + b.width && y < b.y + b.height;
}

/* The keys are handled as before (Up / Down, Left / Right by five, B / L close); this adds A,
   the mouse and touch. */
static void backlog_clay_input(u32 down, u32 held)
{
	if (log_pick >= 0) {   /* the mouse over a line or Back (one picture) */
		int pick = log_pick;
		log_pick = -1;
		if (down & KEY_A) {
			if (pick == LOG_SHOWN) close_panel();
			else if (pick < log_entry_count) log_play_voice(log_entry_age[pick]);
			return;
		}
	}
	if (down & KEY_A) {
		log_play_voice(backlog_view);
		return;
	}
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		log_drag = 1;
		log_drag_moved = 0;
		log_drag_y = touch.py;
		log_drag_x = touch.px;
		log_drag_start = touch.py;
		return;
	}
	if (log_drag && (held & KEY_TOUCH)) {
		hidTouchRead(&touch);
		float delta = (float)touch.py - log_drag_y;
		const float step = 28.0f;   /* a drag down shows older lines, like scrolling a list */
		while (delta >= step) { scroll_backlog(1); log_drag_y += step; delta -= step; log_drag_moved = 1; }
		while (delta <= -step) { scroll_backlog(-1); log_drag_y -= step; delta += step; log_drag_moved = 1; }
		if (fabsf((float)touch.py - log_drag_start) > 8.0f) log_drag_moved = 1;
		return;
	}
	if (log_drag && !(held & KEY_TOUCH)) {   /* lifted: a tap */
		log_drag = 0;
		if (log_drag_moved) return;
		if (log_in_box(log_back_box, log_drag_x, log_drag_start)) { close_panel(); return; }
		for (int k = 0; k < log_entry_count; ++k)
			if (log_in_box(log_entry_box[k], log_drag_x, log_drag_start)) { log_play_voice(log_entry_age[k]); return; }
	}
}

/* ---------- the quick menu, laid out with Clay ----------
   One description for both: a phone held upright (the lower page: the line on screen in a
   card, then a sheet) and one picture (TV, the PC's window: a panel at the right of the
   scene). The sheet: Paused and playtime; Auto / Skip; the menu's items as tiles of four
   (Quit is the round button by Back to the story); text speed and voice sliders. The D-pad
   moves to the nearest control in its direction (the boxes Clay reports). */
enum { QK_AUTO, QK_SKIP, QK_TILE, QK_SPEED, QK_VOICE, QK_BACK, QK_QUIT };
typedef struct { float x, y, w, h; int kind, item; float tx, tw; } QuickItem;   /* item: the menu's index; tx, tw: a slider's track */
static int quick_focus;   /* which of the items has the D-pad focus */

static const char *quick_tile_label(int label)
{
	switch (label) {
	case LABEL_SAVE: return "Save";
	case LABEL_LOAD: return "Load";
	case LABEL_BACKLOG: return "Backlog";
	case LABEL_GLOSSARY: return "Tips";
	case LABEL_ENDINGS: return "Endings";
	case LABEL_GUIDE: return "Guide";
	case LABEL_SYNC: return "Sync";
	case LABEL_OPTIONS: return "Options";
	default: return config.labels[label];
	}
}

/* One picture in landscape (TV, the PC's window, PSP): the quick menu is a panel at the right
   of the main screen, the scene left of it. */
#define QW_W 250.0f
static int quick_menu_wide(void)
{
#ifdef VN_SDL
	return vn_single_screen() && !quick_menu_active();
#else
	return 0;
#endif
}

static void draw_menu_icon(int item, float cx, float cy, u32 color, float z);
static int backlog_slot(int age);

static QuickItem quick_items[LABEL_COUNT + 8];
static int quick_count;

static void quick_item_from(Clay_ElementId id, int kind, int item, Clay_ElementId track)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (!data.found || quick_count >= (int)(sizeof(quick_items) / sizeof(quick_items[0]))) return;
	Clay_BoundingBox b = data.boundingBox;
	QuickItem it = {b.x, b.y, b.width, b.height, kind, item, 0.0f, 0.0f};
	if (track.id != 0) {
		Clay_ElementData t = Clay_GetElementData(track);
		if (t.found) { it.tx = t.boundingBox.x; it.tw = t.boundingBox.width; }
	}
	quick_items[quick_count++] = it;
}

/* Lays the quick menu out (and draws it when draw is set); fills quick_items. */
static void quick_clay(int draw)
{
	const int wide = quick_menu_wide();
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	const Clay_Color sheet = CC(UI_SHEET), card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT),
		on_accent = CC(LIB_ON_ACCENT), on_fill = CC(UI_ON_FILL), track = CC(UI_TRACK), handle = CC(UI_HANDLE);
	const uint16_t pad = wide ? 12 : LIB_PAD, gap = wide ? 5 : 8;
	const float tile_h = wide ? 38.0f : 54.0f, toggle_h = wide ? 26.0f : 40.0f, back_h = wide ? 28.0f : 44.0f;
	const uint16_t f_small = wide ? 10 : 12, f_tile = wide ? 9 : 11, f_toggle = wide ? 11 : 14, f_back = wide ? 12 : 15;
	int tiles = 0, tile_items[LABEL_COUNT];
	for (int i = 0; i < menu_count; ++i) if (menu_items[i] != LABEL_QUIT) tile_items[tiles++] = i;
	/* the line on screen (a phone upright): wrapped by wrap.c (Clay breaks only at spaces) */
	static char line_text[4][GS_TEXT_LEN];
	int line_count = 0;
	const BacklogEntry *entry = !wide && backlog.count > 0 ? &backlog.entries[backlog_slot(0)] : NULL;
	if (entry != NULL) {
		char shown[GS_TEXT_LEN];
		const char *source = entry->text;
		while (*source == '\n' || *source == ' ') ++source;
		snprintf(shown, sizeof(shown), "%s", source);
		for (char *c = shown; *c; ++c) if (*c == '\n') *c = ' ';
		unsigned short starts[16], ends[16];
		float previous = measure_scale;
		measure_scale = 15.0f / 30.0f;
		int count = wrap_text_lines(shown, W - 2.0f * LIB_PAD - 24.0f, measure_text, NULL, starts, ends, 16);
		measure_scale = previous;
		for (int l = 0; l < count && l < 3; ++l) {
			size_t length = (size_t)(ends[l] - starts[l]);
			if (length >= sizeof(line_text[l])) length = sizeof(line_text[l]) - 1;
			memcpy(line_text[l], shown + starts[l], length);
			line_text[l][length] = '\0';
			if (l == 2 && count > 3 && length > 3) strcpy(line_text[l] + length - 3, "...");
			++line_count;
		}
	}
	static char status[96];
	if (notice[0] != '\0') snprintf(status, sizeof(status), "%s", notice);
	else status_text(status, sizeof(status));
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	CLAY({.id = CLAY_ID("qroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)},
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM,
		.childAlignment = {.x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_BOTTOM}}}) {
		if (!wide) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {LIB_PAD, LIB_PAD, 10, 12},
				.childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}}) {
				if (line_count > 0) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(60)}, .padding = CLAY_PADDING_ALL(12),
						.childGap = 3, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_CARD)}) {
						if (entry->speaker[0]) CLAY_TEXT(clay_str(entry->speaker), CLAY_TEXT_CONFIG({.textColor = accent, .fontSize = 12, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						for (int l = 0; l < line_count; ++l)
							CLAY_TEXT(clay_str(line_text[l]), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 15, .wrapMode = CLAY_TEXT_WRAP_NONE}));
					}
				}
			}
		}
		CLAY({.id = CLAY_ID("qsheet"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(QW_W) : CLAY_SIZING_GROW(0), wide ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0)},
			.padding = {pad, pad, wide ? 8 : 7, wide ? 8 : 14}, .childGap = wide ? 6 : 10, .layoutDirection = CLAY_TOP_TO_BOTTOM,
			.childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
			.backgroundColor = sheet, .cornerRadius = {wide ? 0 : UI_RADIUS_SHEET, wide ? 0 : UI_RADIUS_SHEET, 0, 0}}) {
			if (!wide) CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(36), CLAY_SIZING_FIXED(4)}}, .backgroundColor = handle, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				CLAY_TEXT(CLAY_STRING("Paused"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 16 : 19, .fontId = 1}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(status), CLAY_TEXT_CONFIG({.textColor = notice[0] ? accent : dim, .fontSize = f_small, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap}}) {
				for (int k = 0; k < 2; ++k) {
					int index = k, on = k == 0 ? auto_mode : reader_skip, focused = quick_focus == index;
					static char toggle_label[2][24];
					snprintf(toggle_label[k], sizeof(toggle_label[k]), "%s  %s", k == 0 ? "Auto" : "Skip", on ? "on" : "off");
					CLAY({.id = CLAY_IDI("qtoggle", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(toggle_h)},
						.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = focused ? accent : on ? on_fill : card, .cornerRadius = CLAY_CORNER_RADIUS(toggle_h / 2.0f)}) {
						CLAY_TEXT(clay_str(toggle_label[k]), CLAY_TEXT_CONFIG({.textColor = focused ? on_accent : text, .fontSize = f_toggle}));
					}
				}
			}
			for (int row = 0; row * 4 < tiles; ++row) {
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap}}) {
					for (int column = 0; column < 4; ++column) {
						int t = row * 4 + column;
						if (t >= tiles) {   /* keeps the last row's tiles as wide as the others */
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tile_h)}}}) {}
							continue;
						}
						int focused = quick_focus == 2 + t;
						CLAY({.id = CLAY_IDI("qtile", t), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tile_h)},
							.padding = {0, 0, wide ? 4 : 8, 0}, .childGap = wide ? 2 : 4, .layoutDirection = CLAY_TOP_TO_BOTTOM,
							.childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
							.backgroundColor = focused ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 9 : 12)}) {
							CLAY({.id = CLAY_IDI("qicon", t), .layout = {.sizing = {CLAY_SIZING_FIXED(20), CLAY_SIZING_FIXED(wide ? 18 : 20)}}}) {}
							CLAY_TEXT(clay_str(quick_tile_label(menu_items[tile_items[t]])), CLAY_TEXT_CONFIG({.textColor = focused ? on_accent : text,
								.fontSize = f_tile, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						}
					}
				}
			}
			for (int k = 0; k < 2; ++k) {
				int index = 2 + tiles + k, focused = quick_focus == index;
				int value = k == 0 ? display_options.text_speed : display_options.voice_volume, steps = k == 0 ? 3 : 10;
				CLAY({.id = CLAY_IDI("qslider", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 18 : 24)},
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .childGap = 10}}) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(wide ? 80 : 86), CLAY_SIZING_FIT(0)}}}) {
						CLAY_TEXT(k == 0 ? CLAY_STRING("Text speed") : CLAY_STRING("Voice"), CLAY_TEXT_CONFIG({.textColor = focused ? text : dim, .fontSize = f_small}));
					}
					CLAY({.id = CLAY_IDI("qtrack", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(5)}},
						.backgroundColor = track, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT((float)value / (float)steps), CLAY_SIZING_GROW(0)}},
							.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {}
					}
					CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(4), CLAY_SIZING_FIT(0)}}}) {}
				}
			}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				int back = 2 + tiles + 2, focused = quick_focus == back;
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
					.backgroundColor = focused ? text : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f + 2.0f)}) {
					CLAY({.id = CLAY_ID("qback"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(back_h)},
						.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f)}) {
						CLAY_TEXT(CLAY_STRING("Back to the story"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = f_back}));
					}
				}
				CLAY({.id = CLAY_ID("qquit"), .layout = {.sizing = {CLAY_SIZING_FIXED(back_h), CLAY_SIZING_FIXED(back_h)}},
					.backgroundColor = quick_focus == back + 1 ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f)}) {}
			}
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	quick_count = 0;
	quick_item_from(CLAY_IDI("qtoggle", 0), QK_AUTO, -1, (Clay_ElementId){0});
	quick_item_from(CLAY_IDI("qtoggle", 1), QK_SKIP, -1, (Clay_ElementId){0});
	for (int t = 0; t < tiles; ++t) quick_item_from(CLAY_IDI("qtile", t), QK_TILE, tile_items[t], (Clay_ElementId){0});
	quick_item_from(CLAY_IDI("qslider", 0), QK_SPEED, -1, CLAY_IDI("qtrack", 0));
	quick_item_from(CLAY_IDI("qslider", 1), QK_VOICE, -1, CLAY_IDI("qtrack", 1));
	quick_item_from(CLAY_ID("qback"), QK_BACK, -1, (Clay_ElementId){0});
	quick_item_from(CLAY_ID("qquit"), QK_QUIT, -1, (Clay_ElementId){0});
	if (quick_focus >= quick_count) quick_focus = quick_count - 1;
	if (!draw) return;
	const float zb = wide ? Z_OVERLAY : Z_BOX, zt = wide ? Z_OVERLAY_TEXT : Z_TEXT;
	if (wide) rect(0, 0, W - QW_W, H, UI_BG_A(110), Z_OVERLAY - 0.02f);   /* the scene, a little dimmed */
	else rect(0, 0, W, H, LIB_BG, Z_BG);
	clay_draw(commands, zb, zt);
	/* what Clay leaves room for: icons, knobs; and the mouse (hot rows) */
	for (int i = 0; i < quick_count; ++i) {
		const QuickItem *it = &quick_items[i];
		int focused = i == quick_focus;
		if (wide) hot_add(it->x, it->y, it->w, it->h, &quick_focus, i);
		if (it->kind == QK_TILE) {
			Clay_ElementData icon = Clay_GetElementData(CLAY_IDI("qicon", i - 2));
			if (icon.found) draw_menu_icon(menu_items[it->item], icon.boundingBox.x + icon.boundingBox.width / 2.0f,
				icon.boundingBox.y + icon.boundingBox.height / 2.0f, focused ? LIB_ON_ACCENT : LIB_TEXT, zt + 0.01f);
		} else if (it->kind == QK_QUIT) {
			draw_menu_icon(LABEL_QUIT, it->x + it->w / 2.0f, it->y + it->h / 2.0f, focused ? LIB_ON_ACCENT : LIB_TEXT, zt + 0.01f);
		} else if (it->kind == QK_SPEED || it->kind == QK_VOICE) {
			int value = it->kind == QK_SPEED ? display_options.text_speed : display_options.voice_volume;
			float x = it->tx + it->tw * (float)value / (it->kind == QK_SPEED ? 3.0f : 10.0f), mid = it->y + it->h / 2.0f, r = wide ? 5.0f : 6.0f;
			if (focused) round_rect(x - r - 3.0f, mid - r - 3.0f, 2.0f * r + 6.0f, 2.0f * r + 6.0f, r + 3.0f, UI_ACCENT_HALO, zt + 0.008f);
			round_rect(x - r, mid - r, 2.0f * r, 2.0f * r, r, LIB_TEXT, zt + 0.009f);
		}
	}
}

static int quick_layout(QuickItem *out, float *sheet_top)
{
	quick_clay(0);
	memcpy(out, quick_items, sizeof(QuickItem) * (size_t)quick_count);
	*sheet_top = 0.0f;
	return quick_count;
}

static void draw_quick_menu(int cursor)
{
	(void)cursor;
	quick_clay(1);
}

static void draw_quick_menu_wide(void)
{
	quick_clay(1);
}

static void choose_menu_item(int index);
static void quick_set_option(int id, int step);

/* Does what a control does (A or a tap); step: -1 / +1 for a slider (0: a tap at slider_x). */
static void quick_activate(const QuickItem *it, int step, float slider_x)
{
	switch (it->kind) {
	case QK_AUTO: auto_mode = !auto_mode; auto_wait = 0.0f; break;
	case QK_SKIP: reader_skip = !reader_skip; break;
	case QK_TILE: menu_cursor_item = it->item; choose_menu_item(it->item); break;
	case QK_BACK: close_panel(); break;
	case QK_QUIT:
		for (int i = 0; i < menu_count; ++i) if (menu_items[i] == LABEL_QUIT) { choose_menu_item(i); break; }
		break;
	case QK_SPEED:
	case QK_VOICE: {
		int steps = it->kind == QK_SPEED ? 3 : 10;
		int now = it->kind == QK_SPEED ? display_options.text_speed : display_options.voice_volume;
		int want = now + step;
		if (step == 0 && it->tw > 0.0f) want = (int)lroundf((slider_x - it->tx) / it->tw * (float)steps);
		if (want < 0) want = 0;
		if (want > steps) want = steps;
		if (want != now) quick_set_option(it->kind == QK_SPEED ? 3 : 8, want - now);
		break;
	}
	}
}

/* The D-pad between the controls: the nearest one in the pressed direction. */
static void quick_menu_input(u32 down, u32 repeat)
{
	QuickItem items[LABEL_COUNT + 8];
	float sheet_top;
	int count = quick_layout(items, &sheet_top);
	if (quick_focus < 0 || quick_focus >= count) quick_focus = 0;
	const QuickItem *at = &items[quick_focus];
	int slider = at->kind == QK_SPEED || at->kind == QK_VOICE;
	if (slider && (repeat & (KEY_DLEFT | KEY_DRIGHT))) {
		quick_activate(at, (repeat & KEY_DRIGHT) ? 1 : -1, 0.0f);
		return;
	}
	if (repeat & (KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT)) {
		float dx = (repeat & KEY_DRIGHT) ? 1.0f : (repeat & KEY_DLEFT) ? -1.0f : 0.0f;
		float dy = (repeat & KEY_DDOWN) ? 1.0f : (repeat & KEY_DUP) ? -1.0f : 0.0f;
		float cx = at->x + at->w / 2.0f, cy = at->y + at->h / 2.0f, best = 1e9f;
		int pick = -1;
		for (int i = 0; i < count; ++i) {
			if (i == quick_focus) continue;
			const QuickItem *it = &items[i];
			float ox = it->x + it->w / 2.0f - cx, oy = it->y + it->h / 2.0f - cy;
			float along = ox * dx + oy * dy, across = dx != 0.0f ? fabsf(oy) : fabsf(ox);
			if (along <= 1.0f) continue;
			/* in line (sharing a row when moving across, a column when moving up / down) wins
			   over nearer but off to the side: Right from Back goes to Quit, not the slider */
			int in_line = dx != 0.0f ? it->y < at->y + at->h && it->y + it->h > at->y
				: it->x < at->x + at->w && it->x + it->w > at->x;
			float score = along + (in_line ? 0.0f : 1000.0f + across * 2.5f);
			if (score < best) { best = score; pick = i; }
		}
		if (pick >= 0) quick_focus = pick;
		return;
	}
	if (down & KEY_A) {
		quick_activate(at, 1, 0.0f);
		return;
	}
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		for (int i = 0; i < count; ++i) {
			const QuickItem *it = &items[i];
			if (touch.px < it->x || touch.py < it->y - 6.0f || touch.px >= it->x + it->w || touch.py >= it->y + it->h + 6.0f) continue;
			quick_focus = i;
			quick_activate(it, 0, (float)touch.px);
			return;
		}
	}
}

static int menu_touch_labels(const char **labels)
{
	for (int index = 0; index < menu_count; ++index) labels[index] = config.labels[menu_items[index]];
	return menu_count;
}

/* A straight stroke `thickness` wide (two triangles). */
static void draw_stroke(float x0, float y0, float x1, float y1, float thickness, u32 color, float z)
{
	float dx = x1 - x0, dy = y1 - y0, length = sqrtf(dx * dx + dy * dy);
	if (length <= 0.0f) return;
	float nx = -dy / length * thickness * 0.5f, ny = dx / length * thickness * 0.5f;
	C2D_DrawTriangle(x0 + nx, y0 + ny, color, x1 + nx, y1 + ny, color, x1 - nx, y1 - ny, color, z);
	C2D_DrawTriangle(x0 + nx, y0 + ny, color, x1 - nx, y1 - ny, color, x0 - nx, y0 - ny, color, z);
}

/* Endings checklist; the same list on both screens (`width` wide from `x`). */
/* endings in view: 8 on a 240-tall screen, as many as fit a taller one */
#define ENDING_ROWS ((int)((LIST_EXTRA_Y - 44.0f) / 20.0f))
static void draw_endings_list(float x, float width, int touch)
{
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	int seen = 0;
	for (int index = 0; index < ending_count; ++index) seen += ending_seen(&endings[index]);
	draw_line(config.labels[LABEL_ENDINGS], x + 12, 6, 0.6f, theme_accent(), Z_OVERLAY_TEXT, width - 110);
	char count[32];
	snprintf(count, sizeof(count), "%d / %d", seen, ending_count);
	draw_line(count, x + width - 70, 10, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
	for (int row = 0; row < ENDING_ROWS && ending_top + row < ending_count; ++row) {
		const Ending *ending = &endings[ending_top + row];
		int done = ending_seen(ending);
		float y = 36.0f + (float)row * 20.0f;
		/* a check box: outline, filled with a tick when seen */
		const u32 edge = done ? theme_accent() : dim;
		rect(x + 14, y + 2, 13, 13, edge, Z_OVERLAY);
		rect(x + 16, y + 4, 9, 9, done ? theme_accent() : C2D_Color32(12, 18, 22, 255), Z_OVERLAY + 0.01f);
		if (done) {
			const u32 tick = C2D_Color32(12, 18, 22, 255);
			draw_stroke(x + 16.5f, y + 8.5f, x + 19.5f, y + 11.5f, 1.9f, tick, Z_OVERLAY + 0.02f);
			draw_stroke(x + 19.5f, y + 11.5f, x + 25.0f, y + 4.5f, 1.9f, tick, Z_OVERLAY + 0.02f);
		}
		draw_line(ending->name, x + 34, y, 0.46f, done ? theme_text() : dim, Z_OVERLAY_TEXT, width - 56);
	}
	if (ending_count > ENDING_ROWS) {
		char more[48];
		snprintf(more, sizeof(more), HINT("%d-%d of %d   D-pad / swipe to scroll"), ending_top + 1,
			ending_top + ENDING_ROWS < ending_count ? ending_top + ENDING_ROWS : ending_count, ending_count);
		draw_line(more, x + 14, 36.0f + ENDING_ROWS * 20.0f + 2.0f, 0.38f, dim, Z_OVERLAY_TEXT, width - 28);
	}
	if (touch) {
		draw_panel(IMG_ITEM, 20, LIST_EXTRA_Y, BOTTOM_W - 40, 30, theme_item(), Z_BOX);
		draw_centered("Back", 20, LIST_EXTRA_Y, BOTTOM_W - 40, 30, 0.5f, theme_text(), Z_TEXT);
	} else {
		draw_line(HINT("B back"), x + 14, 224, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
	}
}

static void draw_endings_clay(int wide);

static void draw_endings_top(void)
{
	if (options_clay_wide()) {   /* one picture: the Clay checklist */
		draw_endings_clay(1);
		return;
	}
	draw_backdrop(IMG_MENU_BG, 235);
	rect(SCENE_X + 20.0f, 0, 360.0f, TOP_H, theme_panel(225), Z_OVERLAY - 0.01f);   /* calm behind the list */
	draw_endings_list(SCENE_X + 30.0f, 340.0f, 0);
}

static void draw_guide_clay(void);

static void draw_guide(void)
{
	if (options_clay_active() || guide_on_main) {   /* a phone upright, one picture: the Clay layout */
		draw_guide_clay();
		return;
	}
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	const float line_h = GUIDE_LINE_H;
	const float W = guide_width;
	/* on the main screen: above the scene, text box and its text */
	const float dz = guide_on_main ? Z_OVERLAY - Z_BOX : 0.0f;
	u32 bar = config.has_bg ? rgb_color(config.bg, 255) : C2D_Color32(17, 29, 34, 255);
	if (guide_on_main) rect(0, 0, W, TOP_H, bar, Z_TEXT - 0.05f + dz);
	int first = (int)(guide_scroll / line_h);
	float y = GUIDE_TOP + 2.0f - (guide_scroll - (float)first * line_h);
	for (int index = first; index < guide_lines && y < GUIDE_BOTTOM; ++index, y += line_h) {
		int length = guide_ends[index] - guide_starts[index];
		if (length <= 0) continue;
		char line[512];
		if (length >= (int)sizeof(line)) length = (int)sizeof(line) - 1;
		memcpy(line, guide_text + guide_starts[index], (size_t)length);
		line[length] = '\0';
		draw_line(line, 14, y, GUIDE_SCALE, theme_text(), Z_TEXT + dz, 0.0f);
	}
	/* bars over the text that scrolls under them */
	rect(0, 0, W, GUIDE_TOP, bar, Z_TEXT + 0.02f + dz);
	rect(0, GUIDE_BOTTOM, W, (guide_on_main ? TOP_H : lower_h()) - GUIDE_BOTTOM, bar, Z_TEXT + 0.02f + dz);
	rect(0, GUIDE_TOP - 1.0f, W, 1.0f, theme_accent(), Z_TEXT + 0.03f + dz);
	draw_line(config.labels[LABEL_GUIDE], 14, 3, 0.45f, theme_accent(), Z_TEXT + 0.04f + dz, 0.0f);
	char where[32];
	float max = guide_max_scroll();
	snprintf(where, sizeof(where), "%d%%", max > 0.0f ? (int)(guide_scroll * 100.0f / max + 0.5f) : 100);
	draw_line(where, W - 50, 4, 0.42f, dim, Z_TEXT + 0.04f + dz, 0.0f);
	/* scroll bar */
	float track = GUIDE_BOTTOM - GUIDE_TOP - 4.0f;
	float total = (float)guide_lines * line_h;
	if (total > track) {
		float thumb = fmaxf(12.0f, track * track / total);
		float at = GUIDE_TOP + 2.0f + (track - thumb) * (max > 0.0f ? guide_scroll / max : 0.0f);
		rect(W - 6, at, 3, thumb, dim, Z_TEXT + 0.03f + dz);
	}
	const char *how = HINT("Swipe or D-pad to scroll   B back");
	if (guide_on_main) how = "Mouse wheel or arrow keys to scroll      Esc or right click: back";
	draw_line(how, 14, GUIDE_BOTTOM + 12, 0.38f, dim, Z_TEXT + 0.04f + dz, 0.0f);
	if (guide_on_main) return;   /* nothing to tap there: right click / Esc */
	draw_panel(IMG_ITEM, W - 86, GUIDE_BOTTOM + 5, 72, 26, theme_item(), Z_TEXT + 0.03f);
	draw_centered("Back", W - 86, GUIDE_BOTTOM + 5, 72, 26, 0.45f, theme_text(), Z_TEXT + 0.04f);
}

static void draw_guide_top(void)
{
	if (guide_on_main) {   /* PC: the guide itself, across the main screen */
		draw_guide();
		return;
	}
	rect(SCENE_X, 0, 400, 17, theme_panel(255), Z_HEADER);
	draw_line(HINT("Guide open on the touch screen"), SCENE_X + 8, 1, 0.42f, theme_accent(), Z_HEADER_TEXT, 0.0f);
}

static void close_guide(void)
{
	guide_save_position();
	guide_free();
}

static int guide_pick;
static Clay_BoundingBox guide_back_box;

static void guide_input(u32 down, u32 repeat)
{
	const float line_h = GUIDE_LINE_H, page = GUIDE_BOTTOM - GUIDE_TOP - line_h;
	u32 held = hidKeysHeld();
	touchPosition touch;
	int clicked_back = guide_pick >= 0 && (down & KEY_A);   /* the mouse on Back (one picture) */
	guide_pick = -1;
	if ((down & (KEY_B | KEY_X)) || clicked_back) {
		close_guide();
		close_panel();
		return;
	}
#ifdef VN_SDL
	guide_glide += vn_wheel_take() * line_h * 3.0f;   /* three lines a notch */
	if (guide_glide != 0.0f) {
		float step = fabsf(guide_glide) < 0.5f ? guide_glide : guide_glide * 0.35f;
		guide_scroll += step;
		guide_glide -= step;
		guide_velocity = 0.0f;
	}
#endif
	if (repeat & KEY_DUP) { guide_scroll -= line_h * 2.0f; guide_velocity = 0.0f; }
	if (repeat & KEY_DDOWN) { guide_scroll += line_h * 2.0f; guide_velocity = 0.0f; }
	if (repeat & KEY_DLEFT) { guide_scroll -= page; guide_velocity = 0.0f; }
	if (repeat & KEY_DRIGHT) { guide_scroll += page; guide_velocity = 0.0f; }
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		if (options_clay_active() ? touch.px >= guide_back_box.x && touch.py >= guide_back_box.y
				&& touch.px < guide_back_box.x + guide_back_box.width && touch.py < guide_back_box.y + guide_back_box.height
			: touch.py >= GUIDE_BOTTOM && touch.px >= BOTTOM_W - 90) {
			close_guide();
			close_panel();
			return;
		}
		guide_drag = 1;
		guide_drag_moved = 0;
		guide_drag_y = touch.py;
		guide_velocity = 0.0f;
	} else if (guide_drag && (held & KEY_TOUCH)) {
		hidTouchRead(&touch);
		float delta = (float)touch.py - guide_drag_y;
		guide_scroll -= delta;            /* the text follows the finger */
		guide_velocity = guide_velocity * 0.5f - delta * 0.5f;
		guide_drag_y = touch.py;
	} else {
		guide_drag = 0;
		guide_scroll += guide_velocity;   /* keeps gliding after a swipe, slowing down */
		guide_velocity *= 0.92f;
		if (fabsf(guide_velocity) < 0.3f) guide_velocity = 0.0f;
	}
	float max = guide_max_scroll();
	if (guide_scroll < 0.0f) { guide_scroll = 0.0f; guide_velocity = guide_glide = 0.0f; }
	if (guide_scroll > max) { guide_scroll = max; guide_velocity = guide_glide = 0.0f; }
}

static int ending_drag;
static float ending_drag_y;

static int endings_clay_active(void);
static int endings_fit, endings_pick;
static Clay_BoundingBox endings_back_box;

static void endings_input(u32 down, u32 repeat)
{
	int clay = endings_clay_active();
	int shown = clay ? endings_fit : ENDING_ROWS;
	int last_top = ending_count > shown ? ending_count - shown : 0;
	touchPosition touch;
	if (clay && endings_pick >= 0) {   /* the mouse over Back (one picture) */
		endings_pick = -1;
		if (down & KEY_A) { close_panel(); return; }
	}
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if ((repeat & KEY_DUP) && ending_top > 0) --ending_top;
	if ((repeat & KEY_DDOWN) && ending_top < last_top) ++ending_top;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		if (clay ? (touch.px >= endings_back_box.x && touch.py >= endings_back_box.y && touch.px < endings_back_box.x + endings_back_box.width
				&& touch.py < endings_back_box.y + endings_back_box.height)
			: (touch.py >= LIST_EXTRA_Y && touch.py < LIST_EXTRA_Y + 34.0f)) {
			close_panel();
			return;
		}
		ending_drag = 1;
		ending_drag_y = touch.py;
	} else if (ending_drag && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		while ((float)touch.py - ending_drag_y >= 20.0f && ending_top > 0) { --ending_top; ending_drag_y += 20.0f; }
		while ((float)touch.py - ending_drag_y <= -20.0f && ending_top < last_top) { ++ending_top; ending_drag_y -= 20.0f; }
	} else {
		ending_drag = 0;
	}
}

/* ---- Save sync with a game-sync FTP server (sync-server/) ----
   Settings in SETTINGS_DIR/sync.cfg ("address 192.168.0.10:2121", optional "user ...",
   "password ...", "folder /3dvn"). For the game being played: each save slot is
   compared with the server's copy (the newer one by the time it was saved), then the
   player picks Pull (server -> here), Push (here -> server) or Newest of each. Endings
   and unlocks (.3vglobal) and read lines (.3vread) are merged both ways. Saves are
   stored in the shared byte order; older Wii U saves are converted on the way. Every
   replaced file keeps a .bak copy (here and on the server). */
static int autosync_enabled;   /* see Auto sync below */
enum { SYNC_ADDRESS, SYNC_WORKING, SYNC_REVIEW, SYNC_DONE };
enum { SYNC_SAME, SYNC_LOCAL_NEWER, SYNC_REMOTE_NEWER, SYNC_LOCAL_ONLY, SYNC_REMOTE_ONLY };
enum { WORK_NONE, WORK_SCAN, WORK_PULL, WORK_PUSH, WORK_NEWEST };
#define SYNC_KEYS 15

typedef struct {
	int slot, status;
	long long local_time, remote_time;
	unsigned char *remote;
	size_t remote_size;
	char file[64];   /* a KiriKiri game's: the save file's name (slot: its number, or ESYNC_BRIDGE) */
} SyncItem;

static int sync_step, sync_cursor, sync_work, sync_wait;
static char sync_address[64], sync_user[48], sync_password[64], sync_folder[64] = "/3dvn";
static char sync_message[220];
#define SYNC_ITEMS_MAX 128   /* 3DVN: the slots and the resume; KiriKiri: its save files */
static SyncItem sync_items[SYNC_ITEMS_MAX > SAVE_SLOTS + 1 ? SYNC_ITEMS_MAX : SAVE_SLOTS + 1];
/* A KiriKiri game (see "KiriKiri save sync" below): its save folder against the server's
   /3dvn/kirikiri/<name>/, or Import saves (esync_import >= 0: against a folder on this
   computer). The bridge row: its newest save against the converted game's resume. */
#define ESYNC_BRIDGE (-100)
static int esync_import = -1, esync_import_count, esync_then_play;
static char esync_imported[160];   /* what the import on Play did (play_engine) */
static char esync_note[160];       /* the review's remark (why there is no 3DVN row) */
static u32 esync_launch_at;        /* the engine's start, delayed for that notice (now_ms) */
static void esync_launch(void);
static void sync_start(int work, const char *message);
static void open_panel(Panel which);
static char esync_source[400], ksync_prefix[64];
static int sync_item_count, sync_differ;
static const char *const sync_keys[SYNC_KEYS] = {"1", "2", "3", "Delete", "4", "5", "6", ".", "7", "8", "9", ":",
	"Back", "0", "Connect"};

static int sync_configured(void)
{
	sync_load_config();
	return autosync_enabled && sync_address[0] != '\0';
}

static void sync_config_path(char *path, size_t size)
{
	snprintf(path, size, SETTINGS_DIR "/sync.cfg");
}

static void sync_load_config(void)
{
	char path[200], line[160];
	sync_config_path(path, sizeof(path));
	FILE *file = fopen(path, "r");
	if (file == NULL) return;
	while (fgets(line, sizeof(line), file) != NULL) {
		char key[32], value[128];
		if (sscanf(line, "%31s %127s", key, value) != 2) continue;
		if (!strcmp(key, "address")) snprintf(sync_address, sizeof(sync_address), "%s", value);
		else if (!strcmp(key, "user")) snprintf(sync_user, sizeof(sync_user), "%s", value);
		else if (!strcmp(key, "password")) snprintf(sync_password, sizeof(sync_password), "%s", value);
		else if (!strcmp(key, "folder")) snprintf(sync_folder, sizeof(sync_folder), "%s", value);
		else if (!strcmp(key, "auto")) autosync_enabled = atoi(value) != 0;
	}
	fclose(file);
}

static void sync_save_config(void)
{
	char path[200];
	mkdir(ROOT_DIR, 0777);
	mkdir(SETTINGS_DIR, 0777);
	sync_config_path(path, sizeof(path));
	FILE *file = fopen(path, "w");
	if (file == NULL) return;
	fprintf(file, "address %s\n", sync_address);
	if (sync_user[0]) fprintf(file, "user %s\n", sync_user);
	if (sync_password[0]) fprintf(file, "password %s\n", sync_password);
	if (strcmp(sync_folder, "/3dvn")) fprintf(file, "folder %s\n", sync_folder);
	if (autosync_enabled) fprintf(file, "auto 1\n");
	fclose(file);
}

static void sync_free_items(void)
{
	esync_note[0] = '\0';
	for (int i = 0; i < sync_item_count; ++i) free(sync_items[i].remote);
	memset(sync_items, 0, sizeof(sync_items));
	sync_item_count = 0;
}

static void sync_open(void)
{
	resume_checkpoint(0);   /* so the sync has where the player is now */
	autosync_finish();   /* never two syncs at once */
	sync_free_items();
	sync_load_config();
	if (sync_address[0] == '\0') {   /* most home networks: only the last number to type */
		snprintf(sync_address, sizeof(sync_address), "192.168.0.");
	}
	sync_step = SYNC_ADDRESS;
	sync_cursor = 14;   /* Connect */
	sync_work = WORK_NONE;
	sync_message[0] = '\0';
	esync_import = -1;
	esync_then_play = 0;
}

static unsigned char *read_local(const char *path, size_t *size)
{
	FILE *file = fopen(path, "rb");
	if (file == NULL) return NULL;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	unsigned char *data = length >= 0 && length < (4L << 20) ? malloc((size_t)length + 1) : NULL;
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

/* Writes a file, keeping the old one as .bak. */
static int write_local(const char *path, const unsigned char *data, size_t size)
{
	char temporary[230], backup[230];
	snprintf(temporary, sizeof(temporary), "%s.new", path);
	snprintf(backup, sizeof(backup), "%s.bak", path);
	mkdir(ROOT_DIR, 0777);   /* a console that never saved has no folders yet */
	mkdir(SAVES_DIR, 0777);
	mkdir(SETTINGS_DIR, 0777);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL) return -1;
	int ok = fwrite(data, 1, size, file) == size;
	ok = fclose(file) == 0 && ok;
	if (!ok) {
		remove(temporary);
		return -1;
	}
	remove(backup);
	rename(path, backup);
	return rename(temporary, path) == 0 ? 0 : -1;
}

/* When a save was made, read in either byte order; 0 if the data is not a save. */
static long long save_data_time(const unsigned char *data, size_t size)
{
	SaveHeader header;
	return data != NULL && save_peek(data, size, &header) ? header.saved_at : 0;
}

/* A save in the shared format (the byte order every console reads); other data as is. */
static unsigned char *portable_save(const unsigned char *data, size_t size)
{
	unsigned char *out = malloc(size ? size : 1);
	if (out == NULL) return NULL;
	memcpy(out, data, size);
	SaveData *save = size >= SAVE_FILE_SIZE ? malloc(sizeof(*save)) : NULL;
	if (save == NULL) return out;
	if (save_decode(data, size, save)) save_encode(save, out);   /* rest of the file unchanged */
	free(save);
	return out;
}

/* Endings and unlocks: every flag keeps its highest value from either side. */
static char *merge_globals_text(const char *a, const char *b)
{
	enum { MAX_FLAGS = GS_MAX_VARS };
	static char names[MAX_FLAGS][GS_NAME_LEN];
	static long values[MAX_FLAGS];
	int count = 0;
	const char *texts[2] = {a, b};
	for (int t = 0; t < 2; ++t) {
		const char *p = texts[t];
		while (p != NULL && *p) {
			char name[GS_NAME_LEN];
			long value;
			if (sscanf(p, "%31s %ld", name, &value) == 2 && is_global_name(name)) {
				int found = -1;
				for (int i = 0; i < count && found < 0; ++i) if (!strcmp(names[i], name)) found = i;
				if (found >= 0) {
					if (value > values[found]) values[found] = value;
				} else if (count < MAX_FLAGS) {
					snprintf(names[count], GS_NAME_LEN, "%s", name);
					values[count++] = value;
				}
			}
			p = strchr(p, '\n');
			if (p) ++p;
		}
	}
	char *out = malloc((size_t)count * (GS_NAME_LEN + 24) + 1);
	if (out == NULL) return NULL;
	size_t used = 0;
	out[0] = '\0';
	for (int i = 0; i < count; ++i) used += (size_t)sprintf(out + used, "%s %ld\n", names[i], values[i]);
	return out;
}

/* Read lines: records [length][name][u32 size, little-endian][bits]; bits OR-ed. */
static unsigned char *merge_read_marks(const unsigned char *a, size_t a_size, const unsigned char *b,
	size_t b_size, size_t *out_size)
{
	enum { MAX_MAPS = 512 };
	static const unsigned char *names[MAX_MAPS], *bits[MAX_MAPS][2];
	static unsigned name_len[MAX_MAPS], bit_len[MAX_MAPS][2];
	int count = 0;
	const unsigned char *data[2] = {a, b};
	size_t sizes[2] = {a_size, b_size};
	memset(bits, 0, sizeof(bits));
	memset(bit_len, 0, sizeof(bit_len));
	for (int side = 0; side < 2; ++side) {
		size_t pos = 0;
		while (data[side] != NULL && pos + 5 <= sizes[side]) {
			unsigned length = data[side][pos];
			if (pos + 1 + length + 4 > sizes[side]) break;
			const unsigned char *name = data[side] + pos + 1, *s = name + length;
			unsigned size = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
			if (pos + 5 + length + size > sizes[side]) break;
			int found = -1;
			for (int i = 0; i < count && found < 0; ++i) {
				if (name_len[i] == length && !memcmp(names[i], name, length)) found = i;
			}
			if (found < 0 && count < MAX_MAPS) {
				found = count++;
				names[found] = name;
				name_len[found] = length;
			}
			if (found >= 0) {
				bits[found][side] = s + 4;
				bit_len[found][side] = size;
			}
			pos += 5 + length + size;
		}
	}
	size_t total = 0;
	for (int i = 0; i < count; ++i) {
		unsigned size = bit_len[i][0] > bit_len[i][1] ? bit_len[i][0] : bit_len[i][1];
		total += 5 + name_len[i] + size;
	}
	unsigned char *out = malloc(total ? total : 1);
	if (out == NULL) return NULL;
	size_t used = 0;
	for (int i = 0; i < count; ++i) {
		unsigned size = bit_len[i][0] > bit_len[i][1] ? bit_len[i][0] : bit_len[i][1];
		out[used++] = (unsigned char)name_len[i];
		memcpy(out + used, names[i], name_len[i]);
		used += name_len[i];
		out[used++] = (unsigned char)size;
		out[used++] = (unsigned char)(size >> 8);
		out[used++] = (unsigned char)(size >> 16);
		out[used++] = (unsigned char)(size >> 24);
		for (unsigned k = 0; k < size; ++k) {
			unsigned char x = k < bit_len[i][0] ? bits[i][0][k] : 0, y = k < bit_len[i][1] ? bits[i][1][k] : 0;
			out[used++] = x | y;
		}
	}
	*out_size = used;
	return out;
}

static int sync_connect_to(FtpConn *ftp, const char *address, const char *user, const char *password,
	char *message, size_t message_size)
{
	char host[64];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	if (host[0] == '\0' || port <= 0) {
		snprintf(message, message_size, "Enter the server's address, e.g. 192.168.0.10:2121");
		return -1;
	}
	if (ftp_net_init() != 0) {
#ifdef __PSP__
		if (ftp_net_switch_off()) {
			snprintf(message, message_size, "The WLAN switch is off. Slide it on and try again.");
		} else {
			snprintf(message, message_size,
				"Couldn't join Wi-Fi. Is a connection saved in Network Settings, and in range?");
		}
#else
		snprintf(message, message_size, "Couldn't start the network. Is Wi-Fi on?");
#endif
		return -1;
	}
	if (ftp_connect(ftp, host, port, user, password) != 0) {
		snprintf(message, message_size, "%s: %s", address, ftp->error);
		ftp_net_exit();
		return -1;
	}
	return 0;
}

/* Connecting (Wi-Fi, then the server) runs on a worker so the player can cancel it: a
   network or server that does not answer takes up to half a minute to give up. The
   main thread polls it each frame (sync_connect_poll). A cancelled attempt is left to
   finish on its own and is then closed; no new one (manual or auto sync) starts before
   that, so two never start and stop the network at once. */
typedef struct {
	char address[64], user[48], password[64];
	char message[220];
	FtpConn ftp;
	int ok, work;
	volatile int finished, cancelled;
} SyncConnectJob;
static SyncConnectJob *connect_job;
static Thread connect_thread;

static void sync_connect_worker(void *arg)
{
	SyncConnectJob *job = arg;
	job->ok = sync_connect_to(&job->ftp, job->address, job->user, job->password, job->message,
		sizeof(job->message)) == 0;
	if (!job->ok) vn_log("sync: %s", job->message);
	__atomic_store_n(&job->finished, 1, __ATOMIC_RELEASE);
}

static int sync_connect_start(int work)
{
	if (connect_job != NULL) return 0;   /* a cancelled attempt is still giving up */
#ifdef __PSP__
	ftp_net_load_modules();   /* normally loaded at start-up already */
#endif
	SyncConnectJob *job = calloc(1, sizeof(*job));
	if (job == NULL) return 0;
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	job->work = work;
#ifdef __3DS__
	connect_thread = threadCreate(sync_connect_worker, job, 64 * 1024, 0x31, -2, false);
#else
	connect_thread = threadCreate(sync_connect_worker, job, 64 * 1024, 0, 0, false);
#endif
	if (connect_thread == NULL) {   /* said once, not retried every frame */
		free(job);
		vn_log("sync: no thread");
		snprintf(sync_message, sizeof(sync_message), "Couldn't start syncing (not enough memory?).");
		sync_step = work == WORK_SCAN ? SYNC_ADDRESS : SYNC_DONE;
		return 1;
	}
	connect_job = job;
	return 1;
}

static void sync_remote_path(char *path, size_t size, const char *folder, const char *name)
{
	snprintf(path, size, "%s/%s/%s", sync_folder, folder, name);
}

static void slot_file_name(int slot, char *name, size_t size)
{
	if (slot == RESUME_SLOT) snprintf(name, size, "%s_resume" SAVE_EXT, game_name);
	else snprintf(name, size, "%s_%d" SAVE_EXT, game_name, slot + 1);
}

/* Whether "NAME\n" is one of the lines of a listing. */
static int in_listing(const char *listing, const char *line)
{
	size_t length = strlen(line);
	for (const char *p = listing; (p = strstr(p, line)) != NULL; p += length) {
		if (p == listing || p[-1] == '\n') return 1;
	}
	return 0;
}

/* The library's picture of where a resume save is (<game>_resume.jpg, source/thumb.c) goes
   with that save: pushed when the resume is pushed, pulled when it is pulled. A resume pulled
   without a picture drops the local one, so a card never shows another save's scene. */
static void resume_thumb_transfer(FtpConn *ftp, const char *folder, const char *game, int pull)
{
	char local_path[300], remote_path[300];
	snprintf(local_path, sizeof(local_path), SAVES_DIR "/%s_resume.jpg", game);
	snprintf(remote_path, sizeof(remote_path), "%s/saves/%s_resume.jpg", folder, game);
	if (pull) {
		unsigned char *data = NULL;
		size_t size = 0;
		if (ftp_get(ftp, remote_path, &data, &size) == 0 && data != NULL && size > 0) write_local(local_path, data, size);
		else remove(local_path);
		free(data);
		char old[300];   /* the BMP of older versions is replaced either way */
		snprintf(old, sizeof(old), SAVES_DIR "/%s_resume.bmp", game);
		remove(old);
	} else {
		size_t size = 0;
		unsigned char *data = read_local(local_path, &size);
		if (data != NULL) ftp_put(ftp, remote_path, data, size);
		free(data);
	}
}

/* ---- Engine saves: games played in their own engine (KiriKiri, ONScripter) ----
   One sync for both (platform/kirikiri/README.md and platform/onscripter/README.md, "Save
   sync"): the game's save folder saves/<engine>/<name>/ (engine_save_dir) against the
   server's /3dvn/<engine>/<name>/, or Import saves against a folder on this computer
   (esync_import >= 0: esync_source), with the same review (Pull / Push / Newest of each),
   file by file. This shared part lists the other side, compares the slots by the times the
   adapter gave them, copies the chosen ones whole (a replaced file is kept as .bak, here and
   on the server), syncs around Play (before the engine starts, again when it exits) and, on
   a Play with an empty save folder, first imports the saves in the game's folder. Each
   engine's adapter (EngineSaves) knows its own files: which are slots and when each was
   saved, what is merged rather than copied, and the bridge row to its 3DVN conversion. */
typedef struct {
	const char *engine;                       /* saves/<engine>/<name>/, /3dvn/<engine>/<name>/ */
	void (*scan)(FtpConn *ftp);               /* fills sync_items (ftp NULL: Import saves); then esync_scan_done */
	void (*apply)(int work, FtpConn *ftp);    /* copies (esync_copy), merges; sync_message, SYNC_DONE */
	void (*launch)(void);                     /* starts the engine */
	int (*auto_import)(char *message, size_t size);   /* saves imported into an empty save folder */
	const char *review_help;                  /* the review's explanation (server) */
} EngineSaves;
static const EngineSaves kirikiri_saves, onscripter_saves;

/* The game being played in its own engine: its adapter; NULL for 3DVN's own games. */
static const EngineSaves *esync_engine(void)
{
	return kirikiri_game ? &kirikiri_saves : onscripter_game ? &onscripter_saves : NULL;
}

static void esync_local_path(const char *name, char *out, size_t size)
{
	char folder[400];
	engine_save_dir(esync_engine()->engine, folder, sizeof(folder));   /* ends with '/' */
	snprintf(out, size, "%s%s", folder, name);
}

static void esync_remote_path(const char *name, char *out, size_t size)
{
	snprintf(out, size, "%s/%s/%s/%s", sync_folder, esync_engine()->engine, game_name, name);
}

/* The review row of a file (slot: the game's number for it). */
static SyncItem *esync_item(const char *file, int number)
{
	for (int i = 0; i < sync_item_count; ++i) {
		if (!strcmp(sync_items[i].file, file)) return &sync_items[i];
	}
	if (sync_item_count >= SYNC_ITEMS_MAX) return NULL;
	SyncItem *item = &sync_items[sync_item_count++];
	memset(item, 0, sizeof(*item));
	item->slot = number;
	snprintf(item->file, sizeof(item->file), "%s", file);
	return item;
}

/* The other side's file: from the server, or the import folder. 0 on success. */
static int esync_get(FtpConn *ftp, const char *name, unsigned char **data, size_t *size)
{
	char path[600];
	if (ftp == NULL) {
		snprintf(path, sizeof(path), "%s/%s", esync_source, name);
		*data = kirikiri_read_file(path, size);
		return *data != NULL ? 0 : -1;
	}
	esync_remote_path(name, path, sizeof(path));
	return ftp_get(ftp, path, data, size);
}

/* The other side's file names, one per line: the server's folder of the game, or the import
   folder. -1 when the server could not list it (then back to the address, why in the
   message, the connection closed). */
static int esync_list(FtpConn *ftp, char *listing, size_t size)
{
	listing[0] = '\0';
	if (ftp == NULL) {   /* Import saves: the folder's files */
		DIR *source = opendir(esync_source);
		struct dirent *entry;
		size_t used = 0;
		while (source != NULL && (entry = readdir(source)) != NULL) {
			size_t length = strlen(entry->d_name);
			if (used + length + 2 >= size) break;
			memcpy(listing + used, entry->d_name, length);
			used += length;
			listing[used++] = '\n';
			listing[used] = '\0';
		}
		if (source != NULL) closedir(source);
		return 0;
	}
	char folder[400];
	snprintf(folder, sizeof(folder), "%s/%s/%s", sync_folder, esync_engine()->engine, game_name);
	if (ftp_list(ftp, folder, listing, size) < 0) {
		snprintf(sync_message, sizeof(sync_message), "%s", ftp->error);
		ftp_close(ftp);
		ftp_net_exit();
		sync_step = SYNC_ADDRESS;
		return -1;
	}
	return 0;
}

/* The next name of a listing (advances *line), or 0 at its end. */
static int esync_next_name(const char **line, char *name, size_t size)
{
	if (**line == '\0') return 0;
	size_t length = strcspn(*line, "\n");
	snprintf(name, size, "%.*s", (int)(length < size ? length : size - 1), *line);
	*line += length + ((*line)[length] == '\n');
	return 1;
}

/* Each row's status from its two copies (the slots: local_time / remote_time set, remote
   read; the bridge row is the adapter's). */
static void esync_compare(FtpConn *ftp)
{
	char path[600];
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot == ESYNC_BRIDGE) continue;
		size_t size = 0;
		esync_local_path(item->file, path, sizeof(path));
		unsigned char *local = read_local(path, &size);
		if (local == NULL) item->status = SYNC_REMOTE_ONLY;
		else if (item->remote == NULL) item->status = SYNC_LOCAL_ONLY;
		else if (size == item->remote_size && !memcmp(local, item->remote, size)) item->status = SYNC_SAME;
		else if (item->local_time == item->remote_time) item->status = ftp == NULL ? SYNC_REMOTE_NEWER : SYNC_LOCAL_NEWER;
		else item->status = item->local_time > item->remote_time ? SYNC_LOCAL_NEWER : SYNC_REMOTE_NEWER;
		free(local);
		if (ftp == NULL && item->status == SYNC_LOCAL_ONLY) item->status = SYNC_SAME;   /* kept, not imported */
		if (item->status != SYNC_SAME) ++sync_differ;
	}
}

/* The review's rows: the bridge, then what differs, then by slot */
static int esync_order(const void *a, const void *b)
{
	const SyncItem *x = a, *y = b;
	if ((x->slot == ESYNC_BRIDGE) != (y->slot == ESYNC_BRIDGE)) return x->slot == ESYNC_BRIDGE ? -1 : 1;
	if ((x->status == SYNC_SAME) != (y->status == SYNC_SAME)) return x->status == SYNC_SAME ? 1 : -1;
	return x->slot != y->slot ? (x->slot < y->slot ? -1 : 1) : strcmp(x->file, y->file);
}

/* After the adapter's scan: the review (the connection closed), the direction the
   differences point to suggested; with nothing to choose between, straight on to merging
   (the sync around Play). */
static void esync_scan_done(FtpConn *ftp, const char *merging)
{
	if (ftp != NULL) {
		ftp_close(ftp);
		ftp_net_exit();
	}
	qsort(sync_items, (size_t)sync_item_count, sizeof(sync_items[0]), esync_order);
	sync_step = SYNC_REVIEW;
	int remote = 0, local = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		remote += s == SYNC_REMOTE_NEWER || s == SYNC_REMOTE_ONLY;
		local += s == SYNC_LOCAL_NEWER || s == SYNC_LOCAL_ONLY;
	}
	sync_cursor = ftp == NULL ? 0 : remote && !local ? 0 : local && !remote ? 1 : 2;
	sync_message[0] = '\0';
	if (ftp != NULL && sync_differ == 0) sync_start(WORK_NEWEST, merging);
}

/* The server's folders of the game. */
static void esync_server_folders(FtpConn *ftp)
{
	char folder[400];
	snprintf(folder, sizeof(folder), "%s/%s", sync_folder, esync_engine()->engine);
	ftp_mkdir(ftp, sync_folder);
	ftp_mkdir(ftp, folder);
	snprintf(folder, sizeof(folder), "%s/%s/%s", sync_folder, esync_engine()->engine, game_name);
	ftp_mkdir(ftp, folder);
}

/* What esync_copy did. */
typedef struct {
	int pulled, pushed, failed;
	int pulled_items[SYNC_ITEMS_MAX], pushed_items[SYNC_ITEMS_MAX];   /* rows (sync_items) copied */
	int newest_here, newest_there;   /* each side's newest slot afterwards, -1 if none */
} EsyncCopied;

/* Copies the chosen slots whole (work: Pull, Push or Newest of each), the bridge row left
   to the adapter. Files here are written with a .bak of the old one (as on the server). */
static void esync_copy(int work, FtpConn *ftp, EsyncCopied *copied)
{
	char path[600];
	long long time_here = -1, time_there = -1;
	memset(copied, 0, sizeof(*copied));
	copied->newest_here = copied->newest_there = -1;
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		int remote_wins = item->status == SYNC_REMOTE_NEWER || item->status == SYNC_REMOTE_ONLY;
		int pull = item->status != SYNC_SAME && (work == WORK_PULL ? item->remote != NULL : work == WORK_PUSH ? 0 : remote_wins);
		int push = item->status != SYNC_SAME && (work == WORK_PUSH ? item->status != SYNC_REMOTE_ONLY : work == WORK_PULL ? 0 : !remote_wins);
		if (item->slot == ESYNC_BRIDGE) continue;   /* after the slots */
		esync_local_path(item->file, path, sizeof(path));
		if (pull) {
			if (kirikiri_write_file(path, item->remote, item->remote_size) == 0) copied->pulled_items[copied->pulled++] = i;
			else ++copied->failed;
		} else if (push) {
			size_t size = 0;
			unsigned char *local = read_local(path, &size);
			char remote_path[600];
			esync_remote_path(item->file, remote_path, sizeof(remote_path));
			if (local != NULL && ftp_put(ftp, remote_path, local, size) == 0) copied->pushed_items[copied->pushed++] = i;
			else ++copied->failed;
			free(local);
		}
		/* each side's newest slot afterwards (G-Senjou's Continue) */
		long long here = pull ? item->remote_time : item->status == SYNC_REMOTE_ONLY ? -1 : item->local_time;
		long long there = push ? item->local_time : item->remote != NULL ? item->remote_time : -1;
		if (here > time_here) time_here = here, copied->newest_here = item->slot;
		if (there > time_there) time_there = there, copied->newest_there = item->slot;
	}
}

/* ---- KiriKiri's adapter (platform/kirikiri/README.md, "Save sync") ----
   A KiriKiri game's save folder (kirikiri_datapath) against the server's
   /3dvn/kirikiri/<name>/, file by file: slots whole, the newer one by the time stored in it;
   the system flags (<prefix>su.ksd: endings, read marks) merged both ways; the settings
   (<prefix>sc.ksd) keep each side's own and take the bookmark entries of the slots that came
   from the other side. Import saves is the same review against a folder on this computer
   (a Windows install's savedata/, Kirikiri SDL2's own folder): its slots are copied in, the
   flags merged; the source is only read.
   The bridge row, for a game with "converted <name>" in its .kirikiri.txt (the 3DVN
   conversion, in the game list too): the newest KiriKiri save against the converted game's
   resume (here and on the server). KiriKiri newer: a 3DVN resume is made at the same line
   (Continue there, on any console, after its sync). 3DVN newer: a start request
   (3dvn-start.ks in the save folder) makes the engine continue there on the next Play. */
static TjsValue *ksync_parse(const unsigned char *data, size_t size)
{
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	TjsValue *tree = tjs_parse(text);
	free(text);
	return tree;
}

/* The game's conversion ("converted <name>" in its .kirikiri.txt / .onscripter.txt): its
   name and folder (or .3vp archive's folder), 1 if listed. */
static int bridge_converted(char *name, size_t name_size, char *dir, size_t dir_size)
{
	if (!engine_setting(games_dir, game_name, kirikiri_game ? ".kirikiri.txt" : ".onscripter.txt", "converted", name,
		name_size)) return 0;
	for (int i = 0; i < game_count; ++i) {
		if (!strcmp(game_names[i], name) && !game_is_kirikiri[i] && !game_is_onscripter[i]) {
			snprintf(dir, dir_size, "%s/%s", game_bases[i], name);
			return 1;
		}
	}
	return 0;
}

static char *bridge_load(const char *name, void *context)
{
	char path[600];
	size_t size;
	if (strstr(name, "..") != NULL || name[0] == '/') return NULL;
	snprintf(path, sizeof(path), "%s/%s", (const char *)context, name);
	return (char *)read_file(path, &size);
}

/* A chapter of the converted game (folder or .3vp), compiled. */
static GsProgram *bridge_chapter(const char *dir, const char *chapter)
{
	char path[600], error[GS_TEXT_LEN];
	struct stat info;
	size_t size;
	snprintf(path, sizeof(path), "%s" PACK_SUFFIX, dir);
	int packed = stat(path, &info) == 0 && pack_open(path, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
	snprintf(path, sizeof(path), "%s/%s.3vs", dir, chapter);
	char *source = (char *)read_file(path, &size);
	GsProgram *program = source != NULL ? gs_compile_ex(source, bridge_load, (void *)dir, error, sizeof(error)) : NULL;
	if (source != NULL && program == NULL) vn_log("bridge: %s: %s", chapter, error);
	free(source);
	if (packed) pack_close();
	return program;
}

/* The KiriKiri game's scenario file, as text: scenario/<storage> in a prepared folder, else
   from the game's archives (a game folder as installed: data.xp3 and its patches, as the
   game finds it; G-Senjou's Steam folder). */
static char *bridge_scenario(const char *storage)
{
	char path[600];
	size_t size = 0;
	if (strchr(storage, '/') != NULL || strstr(storage, "..") != NULL) return NULL;
	snprintf(path, sizeof(path), "%s/scenario/%s", game_dir, storage);
	unsigned char *data = kirikiri_read_file(path, &size);
	if (data == NULL) {
		snprintf(path, sizeof(path), "scenario/%s", storage);
		data = xp3_game_read(game_dir, path, &size);
	}
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	free(data);
	return text;
}

static long long bridge_consumed(void)
{
	char path[600];
	long long when = 0;
	esync_local_path("3dvn-bridge.txt", path, sizeof(path));
	FILE *file = fopen(path, "rb");
	if (file != NULL) {
		if (fscanf(file, "%lld", &when) != 1) when = 0;
		fclose(file);
	}
	return when;
}

/* The bridge row: the newest KiriKiri save (here or on the server) against the converted
   game's resume. */
static void bridge_scan(FtpConn *ftp)
{
	char name[64], dir[300], path[600];
	if (ftp == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return;
	long long kirikiri = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		if (sync_items[i].local_time > kirikiri) kirikiri = sync_items[i].local_time;
		if (sync_items[i].remote_time > kirikiri) kirikiri = sync_items[i].remote_time;
	}
	size_t local_size = 0, remote_size = 0;
	snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
	unsigned char *local = read_local(path, &local_size), *remote = NULL;
	snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
	if (ftp_get(ftp, path, &remote, &remote_size) != 0) remote = NULL;
	long long here = save_data_time(local, local_size), there = save_data_time(remote, remote_size);
	SyncItem *item = esync_item("3DVN", ESYNC_BRIDGE);
	if (item == NULL) {
		free(local);
		free(remote);
		return;
	}
	item->local_time = kirikiri;
	item->remote_time = here > there ? here : there;
	if (here > there) {   /* the newer resume, for a start request */
		free(remote);
		item->remote = local;
		item->remote_size = local_size;
	} else {
		free(local);
		item->remote = remote;
		item->remote_size = remote_size;
	}
	long long resume = item->remote_time > bridge_consumed() ? item->remote_time : 0;   /* not used up yet */
	if (kirikiri > item->remote_time) item->status = SYNC_LOCAL_NEWER;
	else if (resume > kirikiri && item->remote != NULL) item->status = SYNC_REMOTE_NEWER;
	else item->status = SYNC_SAME;
	if (item->status != SYNC_SAME) ++sync_differ;
}

/* KiriKiri -> 3DVN: the newest slot here as the converted game's resume (here and on the
   server). 1 done; else 0 and why. */
static int bridge_to_3dvn(FtpConn *ftp, char *why, size_t why_size)
{
	char name[64], dir[300], folder[400], path[600], storage[64], label[64];
	static KirikiriFolder here;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	kirikiri_datapath(folder, sizeof(folder));
	kirikiri_folder_scan(folder, ksync_prefix, &here);
	const KirikiriFile *newest = NULL;
	for (int i = 0; i < here.count; ++i) {
		if (here.files[i].kind == KIRIKIRI_FILE_SLOT && (newest == NULL || here.files[i].time > newest->time)) newest = &here.files[i];
	}
	if (newest == NULL) return 0;
	size_t size = 0;
	snprintf(path, sizeof(path), "%s%s", folder, newest->name);
	unsigned char *data = kirikiri_read_file(path, &size);
	TjsValue *slot = ksync_parse(data, size);
	free(data);
	int line = 0, ok = 0;
	char *ks = NULL;
	GsProgram *chapter = NULL;
	SaveData *save = calloc(2, sizeof(SaveData)), *previous = save != NULL ? save + 1 : NULL;
	if (!kirikiri_slot_position(slot, storage, sizeof(storage), label, sizeof(label), &line)) {
		snprintf(why, why_size, "%s: no position in it", newest->name);
	} else if ((ks = bridge_scenario(storage)) == NULL) {
		snprintf(why, why_size, "scenario/%s not in the game folder or its archives", storage);
	} else {
		char chapter_name[80];
		snprintf(chapter_name, sizeof(chapter_name), "ch/%.*s", (int)strcspn(storage, "."), storage);
		chapter = bridge_chapter(dir, chapter_name);
		int pc = chapter != NULL ? kirikiri_find_in_program(chapter, ks, label, line) : -1;
		/* the 3DVN side's own variables (adult scenes or not) from its resume */
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
		size_t old_size = 0;
		unsigned char *old = read_local(path, &old_size);
		int has_previous = old != NULL && previous != NULL && save_decode(old, old_size, previous);
		free(old);
		if (chapter == NULL) {
			snprintf(why, why_size, "%s is not in %s", chapter_name, name);
		} else if (pc < 0) {
			snprintf(why, why_size, "%s %s not found in %s", storage, label, chapter_name);
		} else if (save != NULL && kirikiri_build_save(chapter, chapter_name, pc, slot, has_previous ? &previous->state : NULL,
			newest->time, 0, save)) {
			/* script fingerprint 0: 3DVN finds the line by its text when it loads it */
			size_t cap = SAVE_FILE_SIZE + (size_t)(GS_MAX_VARS - SAVE_FILE_VARS) * (GS_NAME_LEN + GS_STR_LEN + 8) + 8;
			unsigned char *encoded = malloc(cap);
			if (encoded != NULL) {
				save_encode(save, encoded);
				size_t total = SAVE_FILE_SIZE;
				if (save->state.var_count > SAVE_FILE_VARS) {
					unsigned char loop[GS_BGLOOP_SAVE_SIZE];
					GsBgLoop none = {0};
					gs_bgloop_encode(&none, loop);   /* the variables block follows the loop block */
					memcpy(encoded + total, loop, sizeof(loop));
					total += sizeof(loop);
					total += save_encode_vars(save, encoded + total, cap - total);
				}
				snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
				ok = write_local(path, encoded, total) == 0;
				snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
				if (ok && ftp != NULL) {
					snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
					ftp_mkdir(ftp, folder);
					ok = ftp_put(ftp, path, encoded, total) == 0;
				}
				if (!ok) snprintf(why, why_size, "could not write the 3DVN resume");
				vn_log("bridge: %s %s %s -> %s pc %d \"%.40s\"", newest->name, storage, label, chapter_name, pc, save->event.text);
				free(encoded);
			}
		}
	}
	free(save);
	gs_free(chapter);
	free(ks);
	tjs_free(slot);
	return ok;
}

/* 3DVN -> KiriKiri: a start request from the converted game's resume (the bridge row's
   data): KiriKiri continues at the label before its line on the next Play. */
static int bridge_to_kirikiri(const unsigned char *data, size_t size, long long when, char *why, size_t why_size)
{
	char name[64], dir[300], storage[80], label[64], path[600];
	SaveData *save = malloc(sizeof(*save));
	if (save == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir)) || !save_decode(data, size, save)) {
		free(save);
		return 0;
	}
	const char *script = gs_variable_text(&save->state, "_script");
	const char *stem = script != NULL ? strrchr(script, '/') : NULL;
	stem = stem != NULL ? stem + 1 : script;
	int ok = 0, line = 0;
	char *ks = NULL;
	if (stem == NULL || stem[0] == '\0') {
		snprintf(why, why_size, "the 3DVN resume is not in a chapter");
	} else {
		snprintf(storage, sizeof(storage), "%.60s.ks", stem);
		ks = bridge_scenario(storage);
		GsProgram *chapter = ks != NULL ? bridge_chapter(dir, script) : NULL;
		if (ks == NULL) {
			snprintf(why, why_size, "scenario/%s not in the game folder or its archives", storage);
		} else if (!kirikiri_find_label(ks, save, chapter, label, sizeof(label), &line)) {
			snprintf(why, why_size, "the 3DVN line is not in %s", storage);
		} else {
			char *start = kirikiri_start_script(ks, storage, label, line, &save->state);
			size_t file_size = 0;
			unsigned char *file = start != NULL ? kirikiri_encode_text(start, &file_size) : NULL;
			esync_local_path("3dvn-start.ks", path, sizeof(path));
			ok = file != NULL && kirikiri_write_file(path, file, file_size) == 0;
			if (ok) {
				esync_local_path("3dvn-bridge.txt", path, sizeof(path));
				FILE *marker = fopen(path, "wb");
				if (marker != NULL) {
					fprintf(marker, "%lld\n", when);   /* this resume is used up */
					fclose(marker);
				}
				vn_log("bridge: 3DVN %s \"%.40s\" -> %s %s", script, save->event.text, storage, label);
			}
			free(file);
			free(start);
		}
		gs_free(chapter);
	}
	free(ks);
	free(save);
	return ok;
}

/* The engine has exited: the start request (if any) has been used. */
static void kirikiri_start_request_done(void)
{
	char path[600], kept[620];
	esync_local_path("3dvn-start.ks", path, sizeof(path));
	snprintf(kept, sizeof(kept), "%s.bak", path);
	remove(kept);
	rename(path, kept);
}

static void sync_merge_file(FtpConn *ftp, const char *local_path, const char *folder, const char *name,
	int is_text, int *changed);

/* A text file: `path` itself (dir NULL), or `path` in a game folder or its .3vp archive.
   '\0'-terminated, or NULL. */
static char *bridge_text(const char *dir, const char *path)
{
	char full[600];
	struct stat info;
	size_t size = 0;
	int packed = 0;
	if (dir != NULL) {
		snprintf(full, sizeof(full), "%s" PACK_SUFFIX, dir);
		packed = stat(full, &info) == 0 && pack_open(full, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
		snprintf(full, sizeof(full), "%s/%s", dir, path);
	} else {
		snprintf(full, sizeof(full), "%s", path);
	}
	unsigned char *data = read_file(full, &size);
	if (packed) pack_close();
	char *text = data != NULL ? calloc(1, size + 1) : NULL;
	if (text != NULL) memcpy(text, data, size);
	free(data);
	return text;
}

static char *bridge_share_scenario(const char *storage, void *context)
{
	(void)context;
	return bridge_scenario(storage);
}

static GsProgram *bridge_share_chapter(const char *chapter, void *context)
{
	return bridge_chapter((const char *)context, chapter);
}

/* Endings, read marks and image unlocks between the KiriKiri game and its conversion
   (README "Save sync", (c)), after the system flags were merged: the converted game's
   .3vglobal / .3vread are merged with the server's, then each side gets what only the
   other has seen (kirikiri_share_progress), here and on the server. How many were shared. */
static int bridge_share_progress(FtpConn *ftp, int *failed)
{
	char name[64], dir[300], path[600], remote[600], file[400], globals_file[300], reads_file[300], su[96];
	if (ftp == NULL || ksync_prefix[0] == '\0' || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	int changed = 0, count = 0;
	snprintf(file, sizeof(file), "%s/saves", sync_folder);
	ftp_mkdir(ftp, file);
	snprintf(file, sizeof(file), "%s/settings", sync_folder);
	ftp_mkdir(ftp, file);
	snprintf(globals_file, sizeof(globals_file), SAVES_DIR "/%s.3vglobal", name);
	snprintf(file, sizeof(file), "%s.3vglobal", name);
	sync_merge_file(ftp, globals_file, "saves", file, 1, &changed);
	snprintf(reads_file, sizeof(reads_file), SETTINGS_DIR "/%s.3vread", name);
	snprintf(file, sizeof(file), "%s.3vread", name);
	sync_merge_file(ftp, reads_file, "settings", file, 0, &changed);
	snprintf(su, sizeof(su), "%ssu.ksd", ksync_prefix);
	esync_local_path(su, path, sizeof(path));
	esync_remote_path(su, remote, sizeof(remote));
	size_t su_size = 0, globals_size = 0, reads_size = 0;
	unsigned char *su_data = read_local(path, &su_size);
	TjsValue *system = ksync_parse(su_data, su_size);   /* none yet (never played): next time */
	char *globals = system != NULL ? (char *)read_local(globals_file, &globals_size) : NULL;
	unsigned char *reads = system != NULL ? read_local(reads_file, &reads_size) : NULL;
	char *ours = NULL, *theirs = NULL;
	if (system != NULL) {
		snprintf(file, sizeof(file), "%s/%s.endings.txt", games_dir, game_name);
		if ((ours = bridge_text(NULL, file)) == NULL) ours = bridge_text(game_dir, "endings.txt");
		snprintf(file, sizeof(file), "%s/%s.endings.txt", games_dir, name);
		if ((theirs = bridge_text(NULL, file)) == NULL) theirs = bridge_text(dir, "endings.txt");
	}
	KirikiriShared shared;
	if (system != NULL && kirikiri_share_progress(system, globals, reads, reads_size, ours, theirs,
		bridge_share_scenario, bridge_share_chapter, dir, &shared)) {
		count = shared.endings_to_kirikiri + shared.labels_to_kirikiri + shared.images_to_kirikiri
			+ shared.endings_to_3dvn + shared.lines_to_3dvn;
		/* KiriKiri: its system flags with the additions, here and on the server */
		for (int side = 0; side < 2 && shared.system != NULL; ++side) {
			unsigned char *data = NULL;
			size_t size = 0;
			if (side == 1 && ftp_get(ftp, remote, &data, &size) != 0) continue;
			TjsValue *tree = side == 0 ? system : ksync_parse(data, size);
			TjsValue *merged = tree != NULL ? kirikiri_merge_system(tree, shared.system) : NULL;
			char *text = merged != NULL ? tjs_write(merged) : NULL;
			size_t out_size = 0;
			unsigned char *out = text != NULL ? kirikiri_encode_text(text, &out_size) : NULL;
			if (out == NULL || (side == 0 ? kirikiri_write_file(path, out, out_size) : ftp_put(ftp, remote, out, out_size)) != 0) {
				++*failed;
			}
			free(out);
			free(text);
			tjs_free(merged);
			if (side == 1) tjs_free(tree);
			free(data);
		}
		/* the converted game: its globals and read lines, here and on the server */
		for (int kind = 0; kind < 2; ++kind) {
			const unsigned char *data = kind == 0 ? (const unsigned char *)shared.globals : shared.reads;
			size_t size = kind == 0 ? (shared.globals != NULL ? strlen(shared.globals) : 0) : shared.reads_size;
			if (data == NULL) continue;
			snprintf(file, sizeof(file), "%s/%s/%s%s", sync_folder, kind == 0 ? "saves" : "settings", name,
				kind == 0 ? ".3vglobal" : ".3vread");
			if (write_local(kind == 0 ? globals_file : reads_file, data, size) != 0 || ftp_put(ftp, file, data, size) != 0) ++*failed;
		}
		vn_log("bridge: shared %d endings, %d labels, %d images -> KiriKiri; %d endings, %d lines -> %s",
			shared.endings_to_kirikiri, shared.labels_to_kirikiri, shared.images_to_kirikiri, shared.endings_to_3dvn,
			shared.lines_to_3dvn, name);
		kirikiri_shared_free(&shared);
	}
	free(ours);
	free(theirs);
	free(reads);
	free(globals);
	tjs_free(system);
	free(su_data);
	return count;
}

/* Lists the other side (server or import folder) and compares every save file. */
static void kirikiri_sync_scan(FtpConn *ftp)
{
	static KirikiriFolder here;
	static char listing[16384];
	char folder[400], name[128];
	sync_free_items();
	sync_differ = 0;
	if (esync_list(ftp, listing, sizeof(listing)) < 0) return;
	kirikiri_datapath(folder, sizeof(folder));
	if (ftp != NULL) {   /* the game's save name: from the files here, else the server's */
		ksync_prefix[0] = '\0';
		char found[1][64];
		if (kirikiri_folder_prefixes(folder, found, 1) == 1) snprintf(ksync_prefix, sizeof(ksync_prefix), "%s", found[0]);
		for (const char *line = listing; ksync_prefix[0] == '\0' && esync_next_name(&line, name, sizeof(name));) {
			kirikiri_file_prefix(name, ksync_prefix, sizeof(ksync_prefix));
		}
	}
	kirikiri_folder_scan(folder, ksync_prefix, &here);
	/* the other side's settings: bookmark dates, for games that keep no time in a slot */
	TjsValue *settings = NULL;
	{
		unsigned char *data = NULL;
		size_t size = 0;
		snprintf(name, sizeof(name), "%ssc.ksd", ksync_prefix);
		if (ksync_prefix[0] && esync_get(ftp, name, &data, &size) == 0) settings = ksync_parse(data, size);
		free(data);
	}
	for (int i = 0; i < here.count; ++i) {
		const KirikiriFile *file = &here.files[i];
		if (file->kind != KIRIKIRI_FILE_SLOT) continue;
		SyncItem *item = esync_item(file->name, file->number);
		if (item != NULL) item->local_time = file->time;
	}
	for (const char *line = listing; esync_next_name(&line, name, sizeof(name));) {
		int number = 0;
		if (ksync_prefix[0] == '\0' || kirikiri_file_kind(name, ksync_prefix, &number) != KIRIKIRI_FILE_SLOT) continue;
		SyncItem *item = esync_item(name, number);
		if (item == NULL || esync_get(ftp, name, &item->remote, &item->remote_size) != 0) continue;
		char *text = kirikiri_decode_save(item->remote, item->remote_size);
		TjsValue *slot = tjs_parse(text);
		item->remote_time = kirikiri_slot_time(slot, settings, number);
		tjs_free(slot);
		free(text);
	}
	tjs_free(settings);
	esync_compare(ftp);
	bridge_scan(ftp);
	esync_scan_done(ftp, "Merging the game's flags...");
}

/* Copies what was chosen, merges the flags and settings both ways. */
static void kirikiri_sync_apply(int work, FtpConn *ftp)
{
	char folder[400], path[600], why[160] = "";
	if (ftp == NULL) {   /* Import saves */
		kirikiri_datapath(folder, sizeof(folder));
		int copied = kirikiri_import(esync_source, folder, ksync_prefix, sync_message, sizeof(sync_message));
		if (copied >= 0) {
			size_t length = strlen(sync_message);
			snprintf(sync_message + length, sizeof(sync_message) - length, " from %.120s.", esync_source);
		}
		sync_free_items();
		kirikiri_load_system_save();
		sync_step = SYNC_DONE;
		return;
	}
	esync_server_folders(ftp);
	EsyncCopied copied;
	esync_copy(work, ftp, &copied);
	int pulled_slots[SYNC_ITEMS_MAX], pushed_slots[SYNC_ITEMS_MAX];
	int pulled = copied.pulled, pushed = copied.pushed, failed = copied.failed, merged = 0, bridged = 0;
	int newest_here = copied.newest_here, newest_there = copied.newest_there;
	for (int i = 0; i < pulled; ++i) pulled_slots[i] = sync_items[copied.pulled_items[i]].slot;
	for (int i = 0; i < pushed; ++i) pushed_slots[i] = sync_items[copied.pushed_items[i]].slot;
	/* the system flags and the settings, both ways */
	for (int k = 0; k < 2 && ksync_prefix[0]; ++k) {
		char name[96], remote_path[600];
		snprintf(name, sizeof(name), "%s%s", ksync_prefix, k == 0 ? "su.ksd" : "sc.ksd");
		esync_local_path(name, path, sizeof(path));
		esync_remote_path(name, remote_path, sizeof(remote_path));
		size_t here_size = 0, there_size = 0, size_here = 0, size_there = 0;
		unsigned char *here = read_local(path, &here_size), *there = NULL;
		if (ftp_get(ftp, remote_path, &there, &there_size) != 0) there = NULL, there_size = 0;
		if (here == NULL) here_size = 0;
		unsigned char *new_here = NULL, *new_there = NULL;
		if (k == 0) {
			new_here = kirikiri_merge_system_file(here, here_size, there, there_size, newest_here, &size_here);
			new_there = kirikiri_merge_system_file(here, here_size, there, there_size, newest_there, &size_there);
		} else {
			if (pulled > 0 || here == NULL) new_here = kirikiri_settings_file(here, here_size, there, there_size, pulled_slots, pulled, &size_here);
			if (pushed > 0 || there == NULL) new_there = kirikiri_settings_file(there, there_size, here, here_size, pushed_slots, pushed, &size_there);
		}
		if (new_here != NULL && (here == NULL || here_size != size_here || memcmp(here, new_here, size_here))) {
			if (kirikiri_write_file(path, new_here, size_here) == 0) ++merged;
			else ++failed;
		}
		if (new_there != NULL && (there == NULL || there_size != size_there || memcmp(there, new_there, size_there))) {
			if (ftp_put(ftp, remote_path, new_there, size_there) == 0) ++merged;
			else ++failed;
		}
		free(here);
		free(there);
		free(new_here);
		free(new_there);
	}
	int progress = bridge_share_progress(ftp, &failed);   /* endings, read marks, unlocks with the conversion */
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot != ESYNC_BRIDGE || item->status == SYNC_SAME) continue;
		if (item->status == SYNC_LOCAL_NEWER && work != WORK_PULL) bridged = bridge_to_3dvn(ftp, why, sizeof(why)) ? 1 : -1;
		if (item->status == SYNC_REMOTE_NEWER && work != WORK_PUSH) {
			bridged = bridge_to_kirikiri(item->remote, item->remote_size, item->remote_time, why, sizeof(why)) ? 2 : -1;
		}
	}
	ftp_close(ftp);
	ftp_net_exit();
	sync_free_items();
	kirikiri_load_system_save();
	const char *bridge = bridged == 1 ? " The newest save continues in 3DVN (its resume)."
		: bridged == 2 ? " KiriKiri continues the 3DVN resume on the next Play." : "";
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			pulled, pushed, failed, ftp->error[0] ? ftp->error : "could not write");
	} else {
		snprintf(sync_message, sizeof(sync_message), "%s%d save(s) downloaded, %d uploaded%s.%s",
			pulled + pushed ? "Done: " : "", pulled, pushed, merged ? "; flags and settings merged" : "", bridge);
	}
	if (progress > 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Endings and read text shared with 3DVN.");
	}
	if (bridged < 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN / KiriKiri: %s.", why);
	}
	sync_step = SYNC_DONE;
}

static int kirikiri_auto_import(char *message, size_t size);
static const EngineSaves kirikiri_saves = {
	"kirikiri", kirikiri_sync_scan, kirikiri_sync_apply, launch_kirikiri, kirikiri_auto_import,
	"Pull: the server's saves replace yours. Push: yours replace the server's. Endings and "
	"read marks are merged either way. 3DVN: the newest save, continued on the other side.",
};

/* ---- ONScripter's adapter (platform/onscripter/README.md, "Save sync") ----
   The game's save folder (onscripter_savedir) against the server's /3dvn/onscripter/<name>/:
   saveN.dat whole, the newer one by the file's date (the save holds none; ONScripter's own
   save list shows the file date). Dates are kept when a file is copied here; the server
   cannot be trusted to keep them, so they go along in its times.txt ("<seconds> <name>").
   gloval.sav (global variables: endings, unlocks), kidoku.dat (read marks) and NScrflog.dat
   (pictures and music seen) are merged both ways (engine_saves.h: never anything taken
   away); envdata (the engine's settings: window, volume) stays each device's own. */
static char *osync_times;   /* the server's times.txt, from the scan */
static void obridge_scan(FtpConn *ftp);

static void onscripter_sync_scan(FtpConn *ftp)
{
	static char listing[16384];
	char folder[400], name[128], path[600];
	sync_free_items();
	sync_differ = 0;
	free(osync_times);
	osync_times = NULL;
	if (ftp == NULL || esync_list(ftp, listing, sizeof(listing)) < 0) return;
	size_t size = 0;
	unsigned char *times = NULL;
	if (in_listing(listing, "times.txt\n") && esync_get(ftp, "times.txt", &times, &size) == 0) osync_times = (char *)times;
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		int number = nscripter_slot_number(entry->d_name);
		if (number < 0) continue;
		SyncItem *item = esync_item(entry->d_name, number);
		snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
		if (item != NULL) item->local_time = engine_file_time(path);
	}
	if (dir != NULL) closedir(dir);
	for (const char *line = listing; esync_next_name(&line, name, sizeof(name));) {
		int number = nscripter_slot_number(name);
		if (number < 0) continue;
		SyncItem *item = esync_item(name, number);
		if (item == NULL || esync_get(ftp, name, &item->remote, &item->remote_size) != 0) continue;
		item->remote_time = engine_times_get(osync_times, name);
	}
	esync_compare(ftp);
	obridge_scan(ftp);
	esync_scan_done(ftp, "Merging the game's progress...");
}

/* A file both sides add to, merged (merge(local, remote)) and written where it differs:
   here (a .bak kept) and on the server. How many sides changed; *failed counts errors. */
static int esync_merge(FtpConn *ftp, const char *name, unsigned char *(*merge)(const unsigned char *, size_t,
	const unsigned char *, size_t, size_t *), int *failed)
{
	char path[600], remote_path[600];
	esync_local_path(name, path, sizeof(path));
	esync_remote_path(name, remote_path, sizeof(remote_path));
	size_t here_size = 0, there_size = 0, size = 0;
	unsigned char *here = read_local(path, &here_size), *there = NULL;
	if (ftp_get(ftp, remote_path, &there, &there_size) != 0) there = NULL, there_size = 0;
	if (here == NULL) here_size = 0;
	int changed = 0;
	unsigned char *merged = here != NULL || there != NULL ? merge(here, here_size, there, there_size, &size) : NULL;
	if (merged != NULL) {
		if (here == NULL || here_size != size || memcmp(here, merged, size)) {
			if (kirikiri_write_file(path, merged, size) == 0) ++changed;
			else ++*failed;
		}
		if (there == NULL || there_size != size || memcmp(there, merged, size)) {
			if (ftp_put(ftp, remote_path, merged, size) == 0) ++changed;
			else ++*failed;
		}
	}
	free(here);
	free(there);
	free(merged);
	return changed;
}

/* The ONScripter game's 3DVN conversion: bridge_converted. */
static int onscripter_converted(char *name, size_t name_size, char *dir, size_t dir_size)
{
	return bridge_converted(name, name_size, dir, dir_size);
}

/* Endings and the other global flags shared with the 3DVN conversion (README "Save sync",
   (c)): the conversion keeps NScripter's variable numbers, so 3DVN's g_vN in
   saves/<converted>.3vglobal is gloval.sav's variable N. Each side gets the larger value of
   every variable (only numbers; nothing taken away, so running it again changes nothing).
   With a server (ftp), the .3vglobal is first merged with the server's copy (as the
   converted game's own sync does) and both files are written there too (gloval.sav: the
   server's merged with ours first). How many values changed; *failed counts errors. */
static int onscripter_share_progress(FtpConn *ftp, int *failed)
{
	char name[64], dir[300], globals_file[300], file[300], gloval[600], remote[600];
	if (!onscripter_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	int changed = 0, count = 0;
	snprintf(globals_file, sizeof(globals_file), SAVES_DIR "/%s.3vglobal", name);
	if (ftp != NULL) {
		snprintf(file, sizeof(file), "%s/saves", sync_folder);
		ftp_mkdir(ftp, file);
		snprintf(file, sizeof(file), "%s.3vglobal", name);
		sync_merge_file(ftp, globals_file, "saves", file, 1, &changed);
	}
	esync_local_path("gloval.sav", gloval, sizeof(gloval));
	size_t size = 0, text_size = 0;
	unsigned char *data = read_local(gloval, &size);
	static int values[ONSCRIPTER_GLOBALS];
	int held = data != NULL ? nscripter_globals_read(data, size, ONSCRIPTER_GLOBAL_BORDER, values, ONSCRIPTER_GLOBALS) : -1;
	if (held <= 0) {   /* never played (no gloval.sav yet): next time */
		free(data);
		return 0;
	}
	char *text = (char *)read_local(globals_file, &text_size);
	size_t additions_size = 64, additions_used = 0;
	char *additions = malloc(additions_size);
	if (additions == NULL) {
		free(data);
		free(text);
		return 0;
	}
	additions[0] = '\0';
	int updated = 0;
	for (const char *p = text; p != NULL && *p;) {   /* 3DVN -> gloval.sav */
		char key[GS_NAME_LEN];
		long value;
		int number;
		if (sscanf(p, "%31s %ld", key, &value) == 2 && sscanf(key, "g_v%d", &number) == 1
			&& number >= ONSCRIPTER_GLOBAL_BORDER && number - ONSCRIPTER_GLOBAL_BORDER < held
			&& value > values[number - ONSCRIPTER_GLOBAL_BORDER]) {
			size_t new_size = 0;
			unsigned char *next = nscripter_globals_set(data, size, ONSCRIPTER_GLOBAL_BORDER, number, (int)value, &new_size);
			if (next != NULL) {
				free(data);
				data = next;
				size = new_size;
				values[number - ONSCRIPTER_GLOBAL_BORDER] = (int)value;
				++updated;
			}
		}
		p = strchr(p, '\n');
		if (p != NULL) ++p;
	}
	for (int i = 0; i < held && i < ONSCRIPTER_GLOBALS; ++i) {   /* gloval.sav -> 3DVN */
		if (values[i] <= 0) continue;
		if (additions_used + 48 > additions_size) {
			char *more = realloc(additions, additions_size *= 2);
			if (more == NULL) break;
			additions = more;
		}
		additions_used += (size_t)snprintf(additions + additions_used, additions_size - additions_used, "g_v%d %d\n",
			i + ONSCRIPTER_GLOBAL_BORDER, values[i]);
	}
	char *merged = merge_globals_text(text != NULL ? text : "", additions);
	int text_changed = merged != NULL && (text == NULL ? merged[0] != '\0' : strcmp(text, merged) != 0);
	if (text_changed) {
		++count;
		if (write_local(globals_file, (const unsigned char *)merged, strlen(merged)) != 0) ++*failed;
		snprintf(remote, sizeof(remote), "%s/saves/%s.3vglobal", sync_folder, name);
		if (ftp != NULL && ftp_put(ftp, remote, (const unsigned char *)merged, strlen(merged)) != 0) ++*failed;
	}
	if (updated > 0) {
		count += updated;
		if (kirikiri_write_file(gloval, data, size) != 0) ++*failed;
		if (ftp != NULL) {   /* the server's gloval.sav: merged with ours (as esync_merge did) */
			esync_remote_path("gloval.sav", remote, sizeof(remote));
			unsigned char *there = NULL, *both = NULL;
			size_t there_size = 0, both_size = 0;
			if (ftp_get(ftp, remote, &there, &there_size) != 0) there = NULL, there_size = 0;
			both = nscripter_merge_globals(data, size, there, there_size, &both_size);
			if (both == NULL || ftp_put(ftp, remote, both, both_size) != 0) ++*failed;
			free(there);
			free(both);
		}
	}
	if (count > 0) vn_log("onscripter: shared %d globals with %s (%d to gloval.sav)", count, name, updated);
	free(merged);
	free(additions);
	free(text);
	free(data);
	return count + changed;
}

/* ---- ONScripter <-> the 3DVN conversion (README "Save sync" (b); onscripter_bridge.c) ----
   With "converted <name>" and the conversion's onscripter.map (import_tsukihime.py writes
   it), the review has a 3DVN row, as KiriKiri's: the newest saveN.dat (here or on the
   server) against the conversion's resume (here or on the server). ONScripter newer: the
   resume is made from that save. 3DVN newer: a saveN.dat is made from the resume (the newest
   saveN.dat as the template) in a free slot (the same one the next time), dated with the
   resume's time; ONScripter's Load lists it. */

/* The conversion's map and the game's script (nscript.dat decoded), if they belong
   together; else NULL and why. */
static OnsMap *obridge_map(const char *dir, char **script, size_t *script_size, char *why, size_t why_size)
{
	char *text = bridge_text(dir, "onscripter.map"), path[600];
	OnsMap *map = text != NULL ? ons_map_parse(text) : NULL;
	free(text);
	if (map == NULL) {
		snprintf(why, why_size, "the conversion has no onscripter.map (convert it again)");
		return NULL;
	}
	size_t size = 0;
	snprintf(path, sizeof(path), "%s/nscript.dat", game_dir);
	unsigned char *data = kirikiri_read_file(path, &size);
	if (data == NULL || (long)size != ons_map_script_size(map)) {
		snprintf(why, why_size, data == NULL ? "no nscript.dat in the game" : "the conversion is of another nscript.dat");
		free(data);
		ons_map_free(map);
		return NULL;
	}
	for (size_t i = 0; i < size; ++i) data[i] ^= 0x84;
	*script = (char *)data;
	*script_size = size;
	return map;
}

static GsProgram *obridge_part(const char *part, void *context)
{
	return bridge_chapter((const char *)context, part);
}

/* The conversion's save fingerprint: main.3vs and its includes (as start_game counts them). */
static unsigned obridge_hash;
static char *obridge_hash_load(const char *name, void *context)
{
	char *text = bridge_load(name, context);
	for (const char *p = text; p != NULL && *p; ++p) obridge_hash = (obridge_hash ^ (unsigned char)*p) * 16777619u;
	return text;
}

static unsigned obridge_script_hash(const char *dir)
{
	char path[600], error[GS_TEXT_LEN];
	struct stat info;
	size_t size = 0;
	snprintf(path, sizeof(path), "%s" PACK_SUFFIX, dir);
	int packed = stat(path, &info) == 0 && pack_open(path, dir, stat(dir, &info) == 0 && S_ISDIR(info.st_mode));
	snprintf(path, sizeof(path), "%s/" SCRIPT_FILE, dir);
	unsigned char *source = read_file(path, &size);
	obridge_hash = 2166136261u;
	for (size_t i = 0; source != NULL && i < size; ++i) obridge_hash = (obridge_hash ^ source[i]) * 16777619u;
	GsProgram *program_main = source != NULL ? gs_compile_ex((const char *)source, obridge_hash_load, (void *)dir, error, sizeof(error)) : NULL;
	gs_free(program_main);
	free(source);
	if (packed) pack_close();
	return obridge_hash;
}

/* The newest saveN.dat here: its name (and time); 0 if none. */
static int obridge_newest(char *name, size_t size, long long *when)
{
	char folder[400], path[700];
	onscripter_savedir(folder, sizeof(folder));
	DIR *dir = opendir(folder);
	struct dirent *entry;
	long long best = -1;
	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		if (nscripter_slot_number(entry->d_name) < 0) continue;
		snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
		long long time = engine_file_time(path);
		if (time > best) {
			best = time;
			snprintf(name, size, "%s", entry->d_name);
		}
	}
	if (dir != NULL) closedir(dir);
	if (when != NULL) *when = best;
	return best >= 0;
}

/* The 3DVN row (after the slots were compared), or why there is none (esync_note). */
static void obridge_scan(FtpConn *ftp)
{
	char name[64], dir[300], *script = NULL;
	size_t script_size = 0;
	esync_note[0] = '\0';
	if (ftp == NULL || !bridge_converted(name, sizeof(name), dir, sizeof(dir))) return;
	OnsMap *map = obridge_map(dir, &script, &script_size, esync_note, sizeof(esync_note));
	if (map != NULL) bridge_scan(ftp);
	ons_map_free(map);
	free(script);
}

/* A whole 3DVN save file: the main block, then the loop block and the variables past it. */
static int decode_save_file(const unsigned char *data, size_t size, SaveData *save)
{
	if (!save_decode(data, size, save)) return 0;
	if (size <= SAVE_FILE_SIZE + 4) return 1;
	const unsigned char *rest = data + SAVE_FILE_SIZE;
	size_t loop = !memcmp(rest, "BGL1", 4) ? GS_BGLOOP_V1_SAVE_SIZE : !memcmp(rest, "BGL2", 4) ? GS_BGLOOP_SAVE_SIZE : 0;
	if (loop == 0 || SAVE_FILE_SIZE + loop > size) return 1;
	return save_decode_vars(rest + loop, size - SAVE_FILE_SIZE - loop, save) >= 0;
}

/* ONScripter -> 3DVN: the newest saveN.dat here as the conversion's resume (here and on the
   server). 1 done; else 0 and why. */
static int obridge_to_3dvn(FtpConn *ftp, char *why, size_t why_size)
{
	char name[64], dir[300], slot[64], path[600], *script = NULL;
	size_t script_size = 0, size = 0;
	long long when = 0;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir)) || !obridge_newest(slot, sizeof(slot), &when)) return 0;
	OnsMap *map = obridge_map(dir, &script, &script_size, why, why_size);
	if (map == NULL) return 0;
	esync_local_path(slot, path, sizeof(path));
	unsigned char *data = kirikiri_read_file(path, &size);
	esync_local_path("gloval.sav", path, sizeof(path));
	size_t globals_size = 0;
	unsigned char *globals_data = kirikiri_read_file(path, &globals_size);
	static int globals[ONSCRIPTER_GLOBALS];
	int count = nscripter_globals_read(globals_data, globals_size, ONSCRIPTER_GLOBAL_BORDER, globals, ONSCRIPTER_GLOBALS);
	if (count > ONSCRIPTER_GLOBALS) count = ONSCRIPTER_GLOBALS;
	NscripterSave ns;
	SaveData *save = calloc(1, sizeof(SaveData));
	NvlPage *page = malloc(sizeof(NvlPage));
	int ok = 0;
	if (save == NULL || page == NULL) {
		snprintf(why, why_size, "out of memory");
	} else if (!nscripter_save_read(data, size, &ns)) {
		snprintf(why, why_size, "%s can't be read", slot);
	} else if (ons_to_3dvn(map, &ns, script, script_size, obridge_part, dir, globals, count > 0 ? count : 0,
		obridge_script_hash(dir), when, save, page, why, why_size)) {
		size_t total = 0;
		unsigned char *encoded = ons_encode_3vsav(save, page, &total);
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, name);
		ok = encoded != NULL && write_local(path, encoded, total) == 0;
		if (ok && ftp != NULL) {
			snprintf(path, sizeof(path), "%s/saves", sync_folder);
			ftp_mkdir(ftp, path);
			snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, sync_folder, name);
			ok = ftp_put(ftp, path, encoded, total) == 0;
		}
		if (!ok) snprintf(why, why_size, "could not write the 3DVN resume");
		vn_log("bridge: %s line %d -> %s pc %d \"%.40s\"", slot, ns.line + 1, gs_variable_text(&save->state, "_script"),
			save->state.pc, save->event.text);
		free(encoded);
	}
	free(page);
	free(save);
	free(globals_data);
	free(data);
	free(script);
	ons_map_free(map);
	return ok;
}

/* The game's save slots (NScripter's savenumber, default 9). */
static int obridge_slots(const char *script)
{
	const char *at = script != NULL ? strstr(script, "savenumber ") : NULL;
	int count = at != NULL ? atoi(at + 11) : 0;
	return count > 0 && count <= 99 ? count : 9;
}

/* 3DVN -> ONScripter: a saveN.dat from the conversion's resume (data), dated `when`, here;
   *slot its file name. 1 done; else 0 and why. */
static int obridge_from_3dvn(const unsigned char *data, size_t data_size, long long when, char *slot, size_t slot_size,
	char *why, size_t why_size)
{
	char name[64], dir[300], newest[64], path[600], *script = NULL;
	size_t script_size = 0, template_size = 0;
	if (!bridge_converted(name, sizeof(name), dir, sizeof(dir))) return 0;
	if (!obridge_newest(newest, sizeof(newest), NULL)) {
		snprintf(why, why_size, "no ONScripter save to start from yet (save once in the game)");
		return 0;
	}
	OnsMap *map = obridge_map(dir, &script, &script_size, why, why_size);
	if (map == NULL) return 0;
	esync_local_path(newest, path, sizeof(path));
	unsigned char *template_data = kirikiri_read_file(path, &template_size), *out = NULL;
	SaveData *save = calloc(1, sizeof(SaveData));
	size_t size = 0;
	int ok = 0;
	if (save == NULL || !decode_save_file(data, data_size, save)) {
		snprintf(why, why_size, "the 3DVN resume can't be read");
	} else if ((out = ons_from_3dvn(map, template_data, template_size, save, obridge_part, dir, script, script_size,
		&size, why, why_size)) != NULL) {
		/* the slot: the one it wrote the last time, else the first free one */
		int number = 0, slots = obridge_slots(script);
		esync_local_path("3dvn-slot.txt", path, sizeof(path));
		FILE *file = fopen(path, "rb");
		if (file != NULL) {
			if (fscanf(file, "%d", &number) != 1) number = 0;
			fclose(file);
		}
		for (int n = 1; number <= 0 && n <= slots; ++n) {
			char candidate[32];
			snprintf(candidate, sizeof(candidate), "save%d.dat", n);
			esync_local_path(candidate, path, sizeof(path));
			int taken = engine_file_time(path) > 0;
			for (int i = 0; i < sync_item_count && !taken; ++i) taken = !strcmp(sync_items[i].file, candidate);
			if (!taken) number = n;
		}
		if (number <= 0) {
			snprintf(why, why_size, "no free save slot (1-%d)", slots);
		} else {
			snprintf(slot, slot_size, "save%d.dat", number);
			esync_local_path(slot, path, sizeof(path));
			ok = kirikiri_write_file(path, out, size) == 0;
			if (ok) {
				engine_set_file_time(path, when);
				esync_local_path("3dvn-slot.txt", path, sizeof(path));
				file = fopen(path, "wb");
				if (file != NULL) {
					fprintf(file, "%d\n", number);   /* the bridge's slot, used again next time */
					fclose(file);
				}
				vn_log("bridge: 3DVN %s pc %d \"%.40s\" -> %s", gs_variable_text(&save->state, "_script"), save->state.pc,
					save->event.text, slot);
			} else {
				snprintf(why, why_size, "could not write %s", slot);
			}
		}
	}
	free(out);
	free(save);
	free(template_data);
	free(script);
	ons_map_free(map);
	return ok;
}

static void onscripter_sync_apply(int work, FtpConn *ftp)
{
	char path[600], remote_path[600], note[160];
	if (ftp == NULL) return;   /* Import saves copies directly (onscripter_import) */
	snprintf(note, sizeof(note), "%s", esync_note);
	esync_server_folders(ftp);
	EsyncCopied copied;
	esync_copy(work, ftp, &copied);
	int failed = copied.failed, merged = 0;
	/* the dates: kept on the files copied here, sent along with those copied there */
	for (int i = 0; i < copied.pulled; ++i) {
		const SyncItem *item = &sync_items[copied.pulled_items[i]];
		esync_local_path(item->file, path, sizeof(path));
		if (item->remote_time > 0) engine_set_file_time(path, item->remote_time);
	}
	char *times = osync_times != NULL ? strdup(osync_times) : NULL;
	for (int i = 0; i < copied.pushed; ++i) {
		const SyncItem *item = &sync_items[copied.pushed_items[i]];
		char *next = engine_times_set(times, item->file, item->local_time);
		if (next != NULL) {
			free(times);
			times = next;
		}
	}
	/* the 3DVN row: the newest save continued on the other side */
	int bridged = 0, times_changed = copied.pushed > 0;
	char why[160] = "";
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->slot != ESYNC_BRIDGE || item->status == SYNC_SAME) continue;
		if (item->status == SYNC_LOCAL_NEWER && work != WORK_PULL) bridged = obridge_to_3dvn(ftp, why, sizeof(why)) ? 1 : -1;
		if (item->status == SYNC_REMOTE_NEWER && work != WORK_PUSH) {
			char slot[64];
			bridged = obridge_from_3dvn(item->remote, item->remote_size, item->remote_time, slot, sizeof(slot), why,
				sizeof(why)) ? 2 : -1;
			if (bridged == 2) {   /* the new slot on the server too */
				size_t size = 0;
				esync_local_path(slot, path, sizeof(path));
				unsigned char *data = read_local(path, &size);
				esync_remote_path(slot, remote_path, sizeof(remote_path));
				if (data == NULL || ftp_put(ftp, remote_path, data, size) != 0) ++failed;
				free(data);
				char *next = engine_times_set(times, slot, item->remote_time);
				if (next != NULL) {
					free(times);
					times = next;
					times_changed = 1;
				}
			}
		}
	}
	if (times_changed && times != NULL) {
		esync_remote_path("times.txt", remote_path, sizeof(remote_path));
		if (ftp_put(ftp, remote_path, (const unsigned char *)times, strlen(times)) != 0) ++failed;
	}
	free(times);
	/* the game's progress, both ways */
	merged += esync_merge(ftp, "gloval.sav", nscripter_merge_globals, &failed);
	merged += esync_merge(ftp, "kidoku.dat", nscripter_merge_kidoku, &failed);
	merged += esync_merge(ftp, "NScrflog.dat", nscripter_merge_log, &failed);
	int shared = onscripter_share_progress(ftp, &failed);   /* endings with the 3DVN conversion */
	ftp_close(ftp);
	ftp_net_exit();
	sync_free_items();
	free(osync_times);
	osync_times = NULL;
	onscripter_load_globals();
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			copied.pulled, copied.pushed, failed, ftp->error[0] ? ftp->error : "could not write");
	} else {
		snprintf(sync_message, sizeof(sync_message), "%s%d save(s) downloaded, %d uploaded%s.",
			copied.pulled + copied.pushed ? "Done: " : "", copied.pulled, copied.pushed,
			merged ? "; endings, read text and unlocks merged" : "");
	}
	if (shared > 0) {
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Endings shared with 3DVN.");
	}
	if (bridged != 0) {
		size_t length = strlen(sync_message);
		if (bridged > 0) {
			snprintf(sync_message + length, sizeof(sync_message) - length, "%s", bridged == 1
				? " The newest save continues in 3DVN (its resume)." : " The 3DVN resume is a save in ONScripter's Load.");
		} else {
			snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN / ONScripter: %.100s.", why);
		}
	} else if (note[0]) {   /* why the newest save is not carried over */
		size_t length = strlen(sync_message);
		snprintf(sync_message + length, sizeof(sync_message) - length, " Not carried over to 3DVN: %.100s.", note);
	}
	sync_step = SYNC_DONE;
}

static const EngineSaves onscripter_saves = {
	"onscripter", onscripter_sync_scan, onscripter_sync_apply, launch_onscripter, onscripter_auto_import,
	"Pull: the server's saves replace yours. Push: yours replace the server's. Endings, read "
	"text and unlocks are merged either way. Replaced files are kept as .bak.",
};

/* The sync around Play (then_play: before it; else after the engine exits). */
static void esync_begin(int then_play)
{
	char message[300];
	open_panel(PANEL_SYNC);
	esync_then_play = then_play;
	snprintf(message, sizeof(message), "%s%s%s", then_play && esync_imported[0] ? esync_imported : "",
		then_play && esync_imported[0] ? ".\n\n" : "",
		then_play ? "Syncing saves before playing..." : "Syncing the saves just made...");
	sync_start(WORK_SCAN, message);
}

/* The engine has exited: with auto sync on, the saves made meanwhile are synced. */
static void esync_exited(void)
{
	if (sync_configured() && esync_engine()->scan != NULL) esync_begin(0);
}

/* Play, for a game in its own engine: with an empty save folder, the saves in the game's
   folder are imported first (said for a moment before the engine covers the screen); with
   auto sync on, the game's saves are synced (and again when the engine exits); then the
   engine. */
static void play_engine(void)
{
	const EngineSaves *engine = esync_engine();
	esync_imported[0] = '\0';
	if (engine->auto_import != NULL && engine->auto_import(esync_imported, sizeof(esync_imported)) <= 0) {
		esync_imported[0] = '\0';
	} else if (engine->auto_import != NULL) {
		build_title_items();   /* Import saves may be gone */
	}
	if (sync_configured() && engine->scan != NULL) {
		esync_begin(1);
		return;
	}
	esync_launch();
}

/* The engine starts now, or after the import's notice has been seen. */
static void esync_launch(void)
{
	if (esync_imported[0]) {
		snprintf(notice, sizeof(notice), "%.90s", esync_imported);
		esync_imported[0] = '\0';
		esync_launch_at = now_ms() + 2500;
		if (esync_launch_at == 0) esync_launch_at = 1;
		return;
	}
	esync_engine()->launch();
}

/* Each frame: the engine's delayed start (esync_launch). */
static void esync_launch_poll(void)
{
	if (esync_launch_at == 0 || (int)(now_ms() - esync_launch_at) < 0) return;
	esync_launch_at = 0;
	if (esync_engine() != NULL) esync_engine()->launch();
}

/* Play with an empty save folder: the game's own saves (a Windows install's savedata/, or
   "saves FOLDER" in its .kirikiri.txt) imported first, as Import saves does. How many. */
static int kirikiri_import_source(const char *dir, char *prefix, size_t size);
static int kirikiri_auto_import(char *message, size_t size)
{
	static KirikiriFolder here;
	char own[400], places[2][400], prefix[64], why[200];
	kirikiri_datapath(own, sizeof(own));
	if (kirikiri_folder_scan(own, NULL, &here) > 0) return 0;   /* saves here: never */
	int count = 0;
	snprintf(places[count++], sizeof(places[0]), "%s/savedata", game_dir);
	if (kirikiri_setting(games_dir, game_name, "saves", places[count], sizeof(places[0]))) ++count;
	for (int i = 0; i < count; ++i) {
		if (!kirikiri_import_source(places[i], prefix, sizeof(prefix))) continue;
		int copied = kirikiri_import(places[i], own, prefix, why, sizeof(why));
		if (copied < 0) {
			snprintf(message, size, "%.150s", why);
		} else if (copied > 0) {
			snprintf(message, size, "Imported %d save%s from %.80s", copied, copied == 1 ? "" : "s", i == 0 ? "the game folder" : places[i]);
		} else {
			snprintf(message, size, "Imported the game's progress from %.80s", i == 0 ? "the game folder" : places[i]);
		}
		vn_log("kirikiri: %s", message);
		kirikiri_load_system_save();
		return copied != 0 ? (copied < 0 ? 1 : copied) : 1;
	}
	return 0;
}

/* Folders with this game's saves to import: the game's own savedata/ (a Windows install),
   one named in its .kirikiri.txt ("saves FOLDER"), Kirikiri SDL2's shared folder
   ($VN_KIRIKIRI_IMPORT instead, for tests). The save name in each: ksync_prefix. */
static int kirikiri_import_source(const char *dir, char *prefix, size_t size)
{
	char own[400], named[64];
	struct stat info;
	kirikiri_datapath(own, sizeof(own));
	size_t length = strlen(own);
	if (length > 1 && own[length - 1] == '/') own[length - 1] = '\0';
	if (stat(dir, &info) != 0 || !S_ISDIR(info.st_mode) || !strcmp(dir, own)) return 0;
	if (kirikiri_setting(games_dir, game_name, "savename", named, sizeof(named))) {
		snprintf(prefix, size, "%s", named);
	} else if (!kirikiri_pick_prefix(dir, game_dir, prefix, size)) {
		return 0;
	}
	static KirikiriFolder found;
	if (kirikiri_folder_scan(dir, prefix, &found) <= 0) return 0;
	return 1;
}

static int kirikiri_import_sources(char folders[][400], int max)
{
	char places[3][400], prefix[64];
	int count = 0, found = 0;
	snprintf(places[count++], 400, "%s/savedata", game_dir);
	if (kirikiri_setting(games_dir, game_name, "saves", places[count], 400)) ++count;
#ifdef VN_KIRIKIRI
	const char *chosen = getenv("VN_KIRIKIRI_IMPORT"), *data = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
	if (chosen != NULL && chosen[0]) snprintf(places[count++], 400, "%s", chosen);
#if defined(__ANDROID__)
	else if (kirikiri_default_datapath(places[count], 400)) ++count;
#elif defined(__APPLE__)
	else if (home != NULL) snprintf(places[count++], 400, "%s/Library/Application Support/krkrsdl2", home);
#else
	else if (data != NULL && data[0] == '/') snprintf(places[count++], 400, "%s/krkrsdl2", data);
	else if (home != NULL) snprintf(places[count++], 400, "%s/.local/share/krkrsdl2", home);
#endif
	(void)home;
	(void)data;
#endif
	for (int i = 0; i < count; ++i) {
		if (folders == NULL) {
			/* only whether to offer Import saves (each time the menu is built): a folder with
			   save-like files; which are this game's is found when it is picked */
			char own[400], found_prefix[1][64];
			struct stat info;
			kirikiri_datapath(own, sizeof(own));
			size_t length = strlen(own);
			if (length > 1 && own[length - 1] == '/') own[length - 1] = '\0';
			if (stat(places[i], &info) == 0 && S_ISDIR(info.st_mode) && strcmp(places[i], own) != 0
				&& kirikiri_folder_prefixes(places[i], found_prefix, 1) > 0) ++found;
			continue;
		}
		if (!kirikiri_import_source(places[i], prefix, sizeof(prefix))) continue;
		if (found < max) snprintf(folders[found], 400, "%s", places[i]);
		++found;
	}
	return found;
}

/* Import saves: the review of one source folder (the next one with `source`). */
static void kirikiri_import_open(int source)
{
	char folders[3][400];
	int count = kirikiri_import_sources(folders, 3);
	if (count == 0) {
		snprintf(notice, sizeof(notice), "No saves of this game to import");
		return;
	}
	if (panel != PANEL_SYNC) open_panel(PANEL_SYNC);
	esync_import_count = count;
	esync_import = source % count;
	snprintf(esync_source, sizeof(esync_source), "%s", folders[esync_import]);
	kirikiri_import_source(esync_source, ksync_prefix, sizeof(ksync_prefix));
	kirikiri_sync_scan(NULL);
}

/* Compares every slot with the server; fills sync_items. */
static void sync_scan(const FtpConn *connected)
{
	if (esync_engine() != NULL) {
		FtpConn ftp = *connected;
		esync_engine()->scan(&ftp);
		return;
	}
	FtpConn ftp = *connected;
	sync_free_items();
	char folder[128];
	snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
	static char listing[16384];
	if (ftp_list(&ftp, folder, listing, sizeof(listing)) < 0) {
		snprintf(sync_message, sizeof(sync_message), "%s", ftp.error);
		ftp_close(&ftp);
		ftp_net_exit();
		sync_step = SYNC_ADDRESS;
		return;
	}
	sync_differ = 0;
	for (int slot = RESUME_SLOT; slot < SAVE_SLOTS; ++slot) {
		char name[160], local_path[200], remote_path[260], wanted[170];
		slot_file_name(slot, name, sizeof(name));
		save_path(slot, local_path, sizeof(local_path));
		snprintf(wanted, sizeof(wanted), "%s\n", name);
		size_t local_size = 0;
		unsigned char *local = read_local(local_path, &local_size);
		int on_server = in_listing(listing, wanted);
		SyncItem item = {slot, SYNC_SAME, save_data_time(local, local_size), 0, NULL, 0};
		if (on_server) {
			sync_remote_path(remote_path, sizeof(remote_path), "saves", name);
			if (ftp_get(&ftp, remote_path, &item.remote, &item.remote_size) == 0) {
				item.remote_time = save_data_time(item.remote, item.remote_size);
			}
		}
		if (local == NULL && item.remote == NULL) continue;
		if (local == NULL) item.status = SYNC_REMOTE_ONLY;
		else if (item.remote == NULL) item.status = SYNC_LOCAL_ONLY;
		else if (local_size == item.remote_size && !memcmp(local, item.remote, local_size)) item.status = SYNC_SAME;
		else if (item.local_time == item.remote_time) {
			/* the same save in the other byte order (an older Wii U save) */
			unsigned char *a = portable_save(local, local_size), *b = portable_save(item.remote, item.remote_size);
			item.status = a && b && local_size == item.remote_size && !memcmp(a, b, local_size)
				? SYNC_SAME : SYNC_LOCAL_NEWER;
			free(a);
			free(b);
		} else {
			item.status = item.local_time > item.remote_time ? SYNC_LOCAL_NEWER : SYNC_REMOTE_NEWER;
		}
		free(local);
		if (item.status != SYNC_SAME) ++sync_differ;
		sync_items[sync_item_count++] = item;
	}
	ftp_close(&ftp);
	ftp_net_exit();
	sync_step = SYNC_REVIEW;
	/* suggest the direction the differences point to */
	int remote = 0, local = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		remote += s == SYNC_REMOTE_NEWER || s == SYNC_REMOTE_ONLY;
		local += s == SYNC_LOCAL_NEWER || s == SYNC_LOCAL_ONLY;
	}
	sync_cursor = remote && !local ? 0 : local && !remote ? 1 : 2;
	sync_message[0] = '\0';
}

/* Merges a file that both sides add to (globals, read lines) and writes it both ways. */
static void sync_merge_file(FtpConn *ftp, const char *local_path, const char *folder, const char *name,
	int is_text, int *changed)
{
	char remote_path[260];
	sync_remote_path(remote_path, sizeof(remote_path), folder, name);
	size_t local_size = 0, remote_size = 0, merged_size = 0;
	unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
	if (ftp_get(ftp, remote_path, &remote, &remote_size) != 0) remote = NULL;
	if (local == NULL && remote == NULL) return;
	unsigned char *merged;
	if (is_text) {
		merged = (unsigned char *)merge_globals_text(local ? (char *)local : "", remote ? (char *)remote : "");
		merged_size = merged ? strlen((char *)merged) : 0;
	} else {
		merged = merge_read_marks(local, local_size, remote, remote_size, &merged_size);
	}
	if (merged != NULL) {
		if (local == NULL || local_size != merged_size || memcmp(local, merged, merged_size)) {
			if (write_local(local_path, merged, merged_size) == 0) ++*changed;
		}
		if (remote == NULL || remote_size != merged_size || memcmp(remote, merged, merged_size)) {
			if (ftp_put(ftp, remote_path, merged, merged_size) == 0) ++*changed;
		}
	}
	free(local);
	free(remote);
	free(merged);
}

static void sync_apply(int work, const FtpConn *connected)
{
	FtpConn ftp = *connected;
	if (esync_engine() != NULL) {
		esync_engine()->apply(work, &ftp);
		return;
	}
	char folder[128];
	ftp_mkdir(&ftp, sync_folder);
	snprintf(folder, sizeof(folder), "%s/saves", sync_folder);
	ftp_mkdir(&ftp, folder);
	snprintf(folder, sizeof(folder), "%s/settings", sync_folder);
	ftp_mkdir(&ftp, folder);
	int pulled = 0, pushed = 0, failed = 0, merged = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		SyncItem *item = &sync_items[i];
		if (item->status == SYNC_SAME) continue;
		int remote_wins = item->status == SYNC_REMOTE_NEWER || item->status == SYNC_REMOTE_ONLY;
		int pull = work == WORK_PULL ? item->remote != NULL
			: work == WORK_PUSH ? 0 : remote_wins;
		int push = work == WORK_PUSH ? item->status != SYNC_REMOTE_ONLY
			: work == WORK_PULL ? 0 : !remote_wins;
		char name[160], local_path[200], remote_path[260];
		slot_file_name(item->slot, name, sizeof(name));
		save_path(item->slot, local_path, sizeof(local_path));
		sync_remote_path(remote_path, sizeof(remote_path), "saves", name);
		if (pull) {
			unsigned char *data = portable_save(item->remote, item->remote_size);
			if (data != NULL && write_local(local_path, data, item->remote_size) == 0) {
				++pulled;
				if (item->slot == RESUME_SLOT) resume_thumb_transfer(&ftp, sync_folder, game_name, 1);
			} else ++failed;
			free(data);
		} else if (push) {
			size_t size = 0;
			unsigned char *local = read_local(local_path, &size);
			unsigned char *data = local ? portable_save(local, size) : NULL;
			if (data != NULL && ftp_put(&ftp, remote_path, data, size) == 0) {
				++pushed;
				if (item->slot == RESUME_SLOT) resume_thumb_transfer(&ftp, sync_folder, game_name, 0);
			} else ++failed;
			free(local);
			free(data);
		}
	}
	/* endings / unlocks and read lines: merged both ways (flush ours first) */
	read_save();
	char local_path[220], name[160];
	globals_path(local_path, sizeof(local_path));
	snprintf(name, sizeof(name), "%s.3vglobal", game_name);
	sync_merge_file(&ftp, local_path, "saves", name, 1, &merged);
	read_path(local_path, sizeof(local_path));
	snprintf(name, sizeof(name), "%s.3vread", game_name);
	sync_merge_file(&ftp, local_path, "settings", name, 0, &merged);
	ftp_close(&ftp);
	ftp_net_exit();
	globals_load();
	read_load();
	refresh_slots();
	sync_free_items();
	if (failed) {
		snprintf(sync_message, sizeof(sync_message), "%d save(s) downloaded, %d uploaded, %d failed: %s",
			pulled, pushed, failed, ftp.error[0] ? ftp.error : "could not write");
	} else if (pulled + pushed == 0) {
		snprintf(sync_message, sizeof(sync_message), "Saves were already the same%s.",
			merged ? "; endings and read lines merged" : "");
	} else {
		snprintf(sync_message, sizeof(sync_message), "Done: %d save(s) downloaded, %d uploaded%s.",
			pulled, pushed, merged ? "; endings and read lines merged" : "");
	}
	sync_step = SYNC_DONE;
}

/* Each frame: a finished connection attempt goes on to its work (or shows why it failed);
   a cancelled one is closed. */
static void sync_connect_poll(void)
{
	SyncConnectJob *job = connect_job;
	if (job == NULL || !__atomic_load_n(&job->finished, __ATOMIC_ACQUIRE)) return;
	threadJoin(connect_thread, UINT64_MAX);
	threadFree(connect_thread);
	connect_thread = NULL;
	connect_job = NULL;
	if (job->cancelled) {
		if (job->ok) {
			ftp_close(&job->ftp);
			ftp_net_exit();
		}
	} else if (!job->ok) {
		snprintf(sync_message, sizeof(sync_message), "%s", job->message);
		sync_step = job->work == WORK_SCAN ? SYNC_ADDRESS : SYNC_DONE;
	} else if (job->work == WORK_SCAN) {
		sync_scan(&job->ftp);
	} else {
		sync_apply(job->work, &job->ftp);
	}
	free(job);
}

static void sync_start(int work, const char *message)
{
#if defined(__PSP__)
	const char *back = vn_psp_back_button();
#elif defined(VN_SDL) && !defined(__WIIU__) && !defined(__ANDROID__)
	const char *back = "Esc";
#else
	const char *back = "B";
#endif
	sync_work = work;
	sync_wait = 2;   /* draw the "working" screen before starting */
	snprintf(sync_message, sizeof(sync_message), "%s\n\n%s cancels until the server answers.", message, back);
	sync_step = SYNC_WORKING;
}

static int sync_review_labels(const char **labels, char text[4][48])
{
	int pull = 0, push = 0;
	for (int i = 0; i < sync_item_count; ++i) {
		int s = sync_items[i].status;
		if (sync_items[i].slot == ESYNC_BRIDGE) {   /* goes one way only */
			pull += s == SYNC_REMOTE_NEWER;
			push += s == SYNC_LOCAL_NEWER;
			continue;
		}
		pull += s != SYNC_SAME && sync_items[i].remote != NULL;
		push += s != SYNC_SAME && s != SYNC_REMOTE_ONLY;
	}
	if (esync_import >= 0) {
		int slots = 0;
		for (int i = 0; i < sync_item_count; ++i) slots += sync_items[i].remote != NULL;
		snprintf(text[0], 48, "Import %d save(s)", slots);
		snprintf(text[1], 48, "Another folder to import from");
		labels[0] = text[0];
		labels[1] = text[1];
		return esync_import_count > 1 ? 2 : 1;
	}
	snprintf(text[0], 48, "Pull from server (%d)", pull);
	snprintf(text[1], 48, "Push to server (%d)", push);
	snprintf(text[2], 48, "Newest of each");
	snprintf(text[3], 48, "Auto sync while playing: %s", autosync_enabled ? "On" : "Off");
	for (int i = 0; i < 4; ++i) labels[i] = text[i];
	return 4;
}

static void sync_keypad_buttons(Button *buttons)
{
	const float gap = 6.0f, top = 64.0f, h = 32.0f;
	const float w = (BOTTOM_W - 28.0f - 3 * gap) / 4.0f;
	for (int i = 0; i < SYNC_KEYS; ++i) {
		int row = i / 4, col = i % 4;
		buttons[i] = (Button){14.0f + col * (w + gap), top + row * (h + gap), i == 14 ? 2 * w + gap : w, h, sync_keys[i]};
	}
}

static void sync_key(int key)
{
	size_t length = strlen(sync_address);
	if (key == 3) {
		if (length > 0) sync_address[length - 1] = '\0';
	} else if (key == 12) {
		close_panel();
	} else if (key == 14) {
		sync_save_config();
#ifdef __PSP__
		sync_start(WORK_SCAN, "Joining Wi-Fi and connecting to the server...");
#else
		sync_start(WORK_SCAN, "Connecting to the server...");
#endif
	} else if (length + 1 < sizeof(sync_address) && length < 21) {
		sync_address[length] = sync_keys[key][0];
		sync_address[length + 1] = '\0';
	}
}

static void sync_input(u32 down, u32 repeat)
{
	touchPosition touch;
	if (sync_step == SYNC_WORKING) {
		int connecting = connect_job != NULL && !connect_job->cancelled;
		if (down & KEY_B) {   /* cancel: only while connecting (never halfway through writing saves) */
			if (connecting) {
				connect_job->cancelled = 1;
			} else if (sync_work == WORK_NONE) {
				return;   /* already connected and working */
			}
			sync_work = WORK_NONE;
			snprintf(sync_message, sizeof(sync_message), "Cancelled.");
			sync_step = SYNC_ADDRESS;
			return;
		}
		if (sync_wait > 0) --sync_wait;   /* draw the "working" screen first */
		if (sync_wait == 0 && sync_work != WORK_NONE && esync_import >= 0) {   /* Import saves: no network */
			int work = sync_work;
			sync_work = WORK_NONE;
			esync_engine()->apply(work, NULL);
			return;
		}
		if (sync_wait == 0 && sync_work != WORK_NONE && sync_connect_start(sync_work)) {
			sync_work = WORK_NONE;
		}
		return;
	}
	if (sync_step == SYNC_ADDRESS) {
		Button buttons[SYNC_KEYS];
		sync_keypad_buttons(buttons);
		if (down & KEY_B) {
			if (sync_address[0]) sync_key(3);
			else close_panel();
			return;
		}
		if (down & KEY_START) return;
		if (repeat & KEY_DRIGHT) sync_cursor = sync_cursor == 13 ? 14 : (sync_cursor + 1) % SYNC_KEYS;
		if (repeat & KEY_DLEFT) sync_cursor = sync_cursor == 0 ? 14 : sync_cursor - 1;
		if (repeat & KEY_DDOWN) sync_cursor = sync_cursor + 4 < SYNC_KEYS ? sync_cursor + 4 : sync_cursor % 4;
		if (repeat & KEY_DUP) sync_cursor = sync_cursor >= 4 ? sync_cursor - 4 : (sync_cursor + 12 < SYNC_KEYS ? sync_cursor + 12 : 14);
		if (down & KEY_Y) sync_key(3);
		if (down & KEY_A) sync_key(sync_cursor);
		if (down & KEY_TOUCH) {
			hidTouchRead(&touch);
			int hit = hit_button(buttons, SYNC_KEYS, &touch);
			if (hit >= 0) {
				sync_cursor = hit;
				sync_key(hit);
			}
		}
		return;
	}
	if (sync_step == SYNC_REVIEW) {
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		if (down & KEY_B) {
			sync_free_items();
			close_panel();
			return;
		}
		if (repeat & KEY_DDOWN) sync_cursor = (sync_cursor + 1) % (count + 1);
		if (repeat & KEY_DUP) sync_cursor = (sync_cursor + count) % (count + 1);
		int chosen = -1;
		if (down & KEY_A) chosen = sync_cursor;
		if (down & KEY_TOUCH) {
			hidTouchRead(&touch);
			Button buttons[LABEL_COUNT + 2];
			chosen = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Cancel"), &touch);
		}
		if (esync_import >= 0) {   /* Import saves: import, the next folder, cancel */
			if (chosen == 0) {
				sync_start(WORK_PULL, "Importing...");
			} else if (chosen == 1 && count == 2) {
				sync_cursor = 0;
				kirikiri_import_open(esync_import + 1);
			} else if (chosen == count) {
				sync_free_items();
				close_panel();
			}
			return;
		}
		if (chosen == 0) sync_start(WORK_PULL, "Downloading from the server...");
		else if (chosen == 1) sync_start(WORK_PUSH, "Uploading to the server...");
		else if (chosen == 2) sync_start(WORK_NEWEST, "Syncing...");
		else if (chosen == 3) {   /* Auto sync on / off; stays on this screen */
			autosync_enabled = !autosync_enabled;
			sync_save_config();
		} else if (chosen == 4) {
			sync_free_items();
			close_panel();
		}
		return;
	}
	if (esync_then_play && !strstr(sync_message, "failed") && !strstr(sync_message, "Not carried")) {
		close_panel();   /* synced before Play: on to the game (a problem waits to be read) */
		return;
	}
	if (down & (KEY_A | KEY_B | KEY_TOUCH)) close_panel();   /* SYNC_DONE */
}

static const char *sync_status_text(int status)
{
	if (esync_import >= 0) {   /* Import saves: what importing does to each slot here */
		switch (status) {
		case SYNC_LOCAL_NEWER: return "replaces a newer one";
		case SYNC_REMOTE_NEWER: return "replaces an older one";
		case SYNC_REMOTE_ONLY: return "new";
		default: return "same";
		}
	}
	switch (status) {
	case SYNC_LOCAL_NEWER: return "newer here";
	case SYNC_REMOTE_NEWER: return "newer on server";
	case SYNC_LOCAL_ONLY: return "only here";
	case SYNC_REMOTE_ONLY: return "only on server";
	default: return "same";
	}
}

static void format_time(long long when, char *out, size_t size)
{
	time_t t = (time_t)when;
	struct tm *parts = when ? localtime(&t) : NULL;
	if (parts == NULL) snprintf(out, size, "-");
	else strftime(out, size, "%Y-%m-%d %H:%M", parts);
}

/* A row's first cell: the slot (KiriKiri: the game's own slot number; the bridge row). */
static void sync_slot_cell(const SyncItem *item, char *out, size_t size)
{
	if (item->slot == ESYNC_BRIDGE) snprintf(out, size, "3DVN");
	else if (esync_engine() != NULL) snprintf(out, size, "%d", item->slot);
	else if (item->slot == RESUME_SLOT) snprintf(out, size, "Res.");
	else snprintf(out, size, "%d", item->slot + 1);
}

/* Sync Saves on one picture (TV, the PC's window, PSP), laid out with Clay: the step's text at
   the left, its controls at the right (the address keypad, or Pull / Push / Newest / Auto sync /
   Cancel beside the table of slots). The D-pad and A work as before (sync_cursor); the mouse
   moves the cursor and clicks (hot_rows). */
static void draw_sync_clay(void)
{
	const float W = TOP_W, H = TOP_H;
	const Clay_Color fg = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), card = CC(LIB_CARD),
		warn = CC(C2D_Color32(255, 170, 140, 255));
	rect(0, 0, W, H, LIB_BG, Z_SPRITE + 0.05f);
	clay_setup(W, H);
	if (!clay_ready) return;
	static char address[96], subtitle[160], help[400], cells[8][4][32];
	const char *labels[5];
	char text[4][48];
	int count = sync_step == SYNC_REVIEW ? sync_review_labels(labels, text) : 0;
	if (sync_step == SYNC_REVIEW) labels[count] = "Cancel";
	snprintf(address, sizeof(address), "%s_", sync_address);
	int rows = 0;
	if (sync_step == SYNC_REVIEW) {
		snprintf(subtitle, sizeof(subtitle), "%.60s \xc2\xb7 %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		snprintf(help, sizeof(help), "%s", esync_import >= 0 ? "Import: these saves replace the same slots here (kept as .bak); "
			"endings and read marks are merged."
			: esync_engine() != NULL ? esync_engine()->review_help
			: "Pull: the server's saves replace yours. Push: yours replace the server's. Endings and read lines "
			"are merged either way. Replaced files are kept as .bak.");
		for (int i = 0; i < sync_item_count && rows < 8; ++i, ++rows) {
			sync_slot_cell(&sync_items[i], cells[rows][0], sizeof(cells[rows][0]));
			format_time(sync_items[i].local_time, cells[rows][1], sizeof(cells[rows][1]));
			format_time(sync_items[i].remote_time, cells[rows][2], sizeof(cells[rows][2]));
			snprintf(cells[rows][3], sizeof(cells[rows][3]), "%s", sync_status_text(sync_items[i].status));
		}
	}
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = CLAY_PADDING_ALL(LIB_PAD), .childGap = 14}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .childGap = 6, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			CLAY_TEXT(CLAY_STRING("Sync saves"), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = 18, .fontId = 1}));
			if (sync_step == SYNC_ADDRESS) {
				CLAY_TEXT(CLAY_STRING("Server address"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(28)}, .padding = {10, 10, 0, 0},
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
					CLAY_TEXT(clay_str(address), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = 15, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
				CLAY_TEXT(CLAY_STRING("The game-sync FTP server on your network (sync-server/README.md). The port is 2121 unless you changed it."),
					CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11}));
				if (sync_message[0]) CLAY_TEXT(clay_str(sync_message), CLAY_TEXT_CONFIG({.textColor = warn, .fontSize = 11}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
				CLAY_TEXT(CLAY_STRING("D-pad + A   Y delete   B back"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
			} else if (sync_step == SYNC_REVIEW) {
				CLAY_TEXT(clay_str(subtitle), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(6), .layoutDirection = CLAY_TOP_TO_BOTTOM},
					.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(10)}) {
					static const char *heads[4] = {"Slot", "Here", "Server", ""};
					for (int r = -1; r < rows; ++r) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(13)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
							static const float widths[3] = {30, 62, 62};
							for (int c = 0; c < 4; ++c) {
								const char *cell = r < 0 ? (c == 2 && esync_import >= 0 ? "Import" : heads[c]) : cells[r][c];
								Clay_Color color = r < 0 ? accent : sync_items[r].status == SYNC_SAME ? dim : fg;
								CLAY({.layout = {.sizing = {c < 3 ? CLAY_SIZING_FIXED(widths[c]) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {
									CLAY_TEXT(clay_str(cell), CLAY_TEXT_CONFIG({.textColor = color, .fontSize = 9, .wrapMode = CLAY_TEXT_WRAP_NONE}));
								}
							}
						}
					}
					if (rows == 0) CLAY_TEXT(CLAY_STRING("No saves here or on the server yet."), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = 11}));
				}
				CLAY_TEXT(clay_str(help), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 9}));
			} else {
				CLAY_TEXT(clay_str(sync_message), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = 13}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
				if (sync_step == SYNC_DONE) CLAY_TEXT(CLAY_STRING("A / B close"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
				else CLAY_TEXT(CLAY_STRING("B cancel (while connecting)"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
			}
		}
		if (sync_step == SYNC_ADDRESS) {   /* the keypad: rows of four, Connect two wide */
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(170), CLAY_SIZING_FIT(0)}, .childGap = 5, .layoutDirection = CLAY_TOP_TO_BOTTOM,
				.padding = {0, 0, 30, 0}}}) {
				for (int row = 0; row * 4 < SYNC_KEYS; ++row) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(30)}, .childGap = 5}}) {
						for (int k = row * 4; k < SYNC_KEYS && k < row * 4 + 4; ++k) {
							int on = k == sync_cursor;
							CLAY({.id = CLAY_IDI("skey", k), .layout = {.sizing = {k == 14 ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(38.75f), CLAY_SIZING_GROW(0)},
								.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
								.backgroundColor = on ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
								CLAY_TEXT(clay_str(sync_keys[k]), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : fg, .fontSize = k == 3 || k >= 12 ? 11 : 14,
									.wrapMode = CLAY_TEXT_WRAP_NONE}));
							}
						}
					}
				}
			}
		} else if (sync_step == SYNC_REVIEW) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(150), CLAY_SIZING_FIT(0)}, .childGap = 5, .layoutDirection = CLAY_TOP_TO_BOTTOM,
				.padding = {0, 0, 30, 0}}}) {
				for (int k = 0; k <= count; ++k) {
					int on = k == sync_cursor;
					CLAY({.id = CLAY_IDI("schoice", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(26)}, .padding = {10, 10, 0, 0},
						.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = on ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(13)}) {
						CLAY_TEXT(clay_str(labels[k]), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : fg, .fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
					}
				}
			}
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	clay_draw(commands, Z_OVERLAY, Z_OVERLAY_TEXT);
	int targets = sync_step == SYNC_ADDRESS ? SYNC_KEYS : sync_step == SYNC_REVIEW ? count + 1 : 0;
	for (int k = 0; k < targets; ++k) {
		Clay_ElementData data = Clay_GetElementData(sync_step == SYNC_ADDRESS ? CLAY_IDI("skey", k) : CLAY_IDI("schoice", k));
		if (data.found) hot_add(data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height, &sync_cursor, k);
	}
}

static void draw_sync_top(void)
{
	if (options_clay_wide()) {   /* one picture: the Clay layout, keypad and all */
		draw_sync_clay();
		return;
	}
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	draw_backdrop(IMG_MENU_BG, 235);
	float x = SCENE_X + 24.0f;
	draw_line("Sync saves", x, 8, 0.6f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
	if (sync_step == SYNC_ADDRESS) {
		char line[96];
		snprintf(line, sizeof(line), "Server: %s_", sync_address);
		draw_line(line, x, 44, 0.55f, theme_text(), Z_OVERLAY_TEXT, 352.0f);
		draw_wrapped("The game-sync FTP server on your network (see sync-server/README.md). "
			"Type its address on the touch screen; the port is 2121 unless you changed it.",
			x, 76, 352.0f, 0.42f, dim, Z_OVERLAY_TEXT);
		if (sync_message[0]) draw_wrapped(sync_message, x, 150, 352.0f, 0.44f, C2D_Color32(255, 170, 140, 255), Z_OVERLAY_TEXT);
		draw_line(HINT("D-pad + A or touch   Y delete   B back"), x, 222, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
		return;
	}
#ifdef VN_NO_TOUCH
	if (sync_step == SYNC_REVIEW) {   /* no lower screen: the table and the choices together */
		char line[128];
		snprintf(line, sizeof(line), "%.60s - %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		draw_line(line, x, 30, 0.42f, dim, Z_OVERLAY_TEXT, 352.0f);
		const float columns[4] = {0.0f, 40.0f, 130.0f, 220.0f};
		const char *heads[3] = {"Slot", "Here", esync_import >= 0 ? "Import" : "Server"};
		for (int c = 0; c < 3; ++c) draw_line(heads[c], x + columns[c], 46, 0.42f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
		enum { ROWS = 5 };
		int order[64], shown = 0;   /* slots that differ first */
		for (int pass = 0; pass < 2; ++pass) {
			for (int i = 0; i < sync_item_count && shown < 64; ++i) {
				if ((sync_items[i].status != SYNC_SAME) == (pass == 0)) order[shown++] = i;
			}
		}
		for (int row = 0; row < shown && row < ROWS; ++row) {
			const SyncItem *item = &sync_items[order[row]];
			char cells[4][32];
			sync_slot_cell(item, cells[0], sizeof(cells[0]));
			format_time(item->local_time, cells[1], sizeof(cells[1]));
			format_time(item->remote_time, cells[2], sizeof(cells[2]));
			snprintf(cells[3], sizeof(cells[3]), "%s", sync_status_text(item->status));
			u32 color = item->status == SYNC_SAME ? dim : theme_text();
			for (int c = 0; c < 4; ++c) draw_line(cells[c], x + columns[c], 61 + row * 14, 0.42f, color, Z_OVERLAY_TEXT, 0.0f);
		}
		if (shown > ROWS) {
			char more[32];
			snprintf(more, sizeof(more), "+%d more", shown - ROWS);
			draw_line(more, x, 61 + ROWS * 14, 0.38f, dim, Z_OVERLAY_TEXT, 0.0f);
		}
		if (sync_item_count == 0) draw_line("No saves here or on the server yet.", x, 64, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		for (int i = 0; i <= count; ++i) {
			float y = 142.0f + (float)i * 15.5f;
			int selected = i == sync_cursor;
			if (selected) rect(x - 6, y - 1, 300, 15, theme_accent(), Z_OVERLAY);
			draw_line(i < count ? labels[i] : "Cancel", x, y, 0.44f, selected ? theme_dark_text() : theme_text(),
				Z_OVERLAY_TEXT, 290.0f);
		}
		draw_line(HINT("D-pad choose   A confirm   B back"), x, 224, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
		return;
	}
#endif
	if (sync_step == SYNC_REVIEW) {
		char line[128];
		snprintf(line, sizeof(line), "%.60s - %d slot(s) differ%s%.60s", esync_import >= 0 ? esync_source : sync_address,
			sync_differ, esync_note[0] ? ". 3DVN: " : "", esync_note);
		draw_line(line, x, 32, 0.42f, dim, Z_OVERLAY_TEXT, 352.0f);
		const float columns[4] = {0.0f, 40.0f, 130.0f, 220.0f};
		const char *heads[4] = {"Slot", "Here", esync_import >= 0 ? "Import" : "Server", ""};
		for (int c = 0; c < 3; ++c) draw_line(heads[c], x + columns[c], 50, 0.42f, theme_accent(), Z_OVERLAY_TEXT, 0.0f);
		int row = 0;
		for (int i = 0; i < sync_item_count && row < 9; ++i, ++row) {
			char cells[4][32];
			sync_slot_cell(&sync_items[i], cells[0], sizeof(cells[0]));
			format_time(sync_items[i].local_time, cells[1], sizeof(cells[1]));
			format_time(sync_items[i].remote_time, cells[2], sizeof(cells[2]));
			snprintf(cells[3], sizeof(cells[3]), "%s", sync_status_text(sync_items[i].status));
			u32 color = sync_items[i].status == SYNC_SAME ? dim : theme_text();
			for (int c = 0; c < 4; ++c) draw_line(cells[c], x + columns[c], 66 + row * 15, 0.42f, color, Z_OVERLAY_TEXT, 0.0f);
		}
		if (sync_item_count == 0) draw_line("No saves here or on the server yet.", x, 70, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		char help[400];
		snprintf(help, sizeof(help), "%s%s%s", esync_import >= 0 ? "Import: these saves replace the same slots here (kept as .bak); "
			"endings and read marks are merged. The folder they come from is not changed."
			: esync_engine() != NULL ? esync_engine()->review_help
			: "Pull: the server's saves replace yours. Push: yours replace the server's. Endings and "
			"read lines are merged either way. Replaced files are kept as .bak.",
			esync_note[0] ? " No 3DVN row: " : "", esync_note);
		draw_wrapped(help, x, 204, 352.0f, 0.36f, dim, Z_OVERLAY_TEXT);
		return;
	}
	draw_wrapped(sync_message, x, 60, 352.0f, 0.5f, theme_text(), Z_OVERLAY_TEXT);
	if (sync_step == SYNC_DONE) draw_line(HINT("A / B close"), x, 222, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
}

static void draw_sync_bottom(void)
{
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (sync_step == SYNC_ADDRESS) {
#ifdef __PSP__
		/* the top screen's text is under this panel on a PSP: the error goes in the header */
		if (sync_message[0]) {
			draw_wrapped(sync_message, 14, 2, BOTTOM_W - 28, 0.36f, C2D_Color32(255, 170, 140, 255), Z_TEXT);
		} else {
			draw_line(HINT("Server address   (D-pad + A, \xE2\x96\xA1 delete)"), 14, 6, 0.5f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		}
#else
		draw_line("Server address", 14, 6, 0.55f, theme_accent(), Z_TEXT, 0.0f);
#endif
		rect(14, 30, BOTTOM_W - 28, 26, theme_item(), Z_BOX);
		char shown[80];
		snprintf(shown, sizeof(shown), "%s_", sync_address);
		draw_line(shown, 22, 34, 0.55f, theme_text(), Z_TEXT, BOTTOM_W - 44);
		Button buttons[SYNC_KEYS];
		sync_keypad_buttons(buttons);
		for (int i = 0; i < SYNC_KEYS; ++i) draw_button_box(&buttons[i], i == sync_cursor);
		return;
	}
	if (sync_step == SYNC_REVIEW) {
		const char *labels[4];
		char text[4][48];
		int count = sync_review_labels(labels, text);
		draw_touch_list("Sync saves", labels, count, sync_cursor, "Cancel");
		return;
	}
	draw_line("Sync saves", 14, 6, 0.55f, theme_accent(), Z_TEXT, 0.0f);
	draw_wrapped(sync_message, 14, 40, BOTTOM_W - 28, 0.45f, sync_step == SYNC_DONE ? theme_text() : dim, Z_TEXT);
	if (sync_step == SYNC_DONE) draw_line(HINT("Tap or press A to close"), 14, 216, 0.42f, dim, Z_TEXT, 0.0f);
}

/* ---- Auto sync: in the background while playing ----
   With a server set up and "Auto sync" on (settings/sync.cfg "auto 1"), the game's saves
   are synced newest-of-each when the player saves (only then: no other network traffic), on
   a worker thread; endings / read lines go along with it.
   The worker does only network work and works out what changes; the main thread then writes
   the downloaded saves (only into slots not saved over in the meantime) and merges the
   endings / read lines with what the game holds right now (autosync_poll). */
typedef struct {
	char game[128];
	char address[64], user[48], password[64], folder[64];
	struct { int slot; long long expected; unsigned char *data; size_t size; } pulls[SAVE_SLOTS];
	int pull_count, pushed;
	int resume_written;          /* the resume was just written here: upload it */
	int resume_ended;            /* the story ended here: retire the server's resume */
	char *globals;               /* merged endings / unlocks, or NULL */
	unsigned char *reads;        /* merged read lines, or NULL */
	size_t reads_size;
	char error[160];
} AutoSyncJob;

static AutoSyncJob *autosync_job;
static Thread autosync_thread;
static volatile int autosync_running, autosync_finished, autosync_again;

static void autosync_worker(void *arg)
{
	AutoSyncJob *job = arg;
	char host[64];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", job->address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	FtpConn ftp;
	if (ftp_net_init() != 0) {
		snprintf(job->error, sizeof(job->error), "no network");
		__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
		return;
	}
	if (ftp_connect(&ftp, host, port, job->user, job->password) != 0) {
		snprintf(job->error, sizeof(job->error), "%s", ftp.error);
		ftp_net_exit();
		__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
		return;
	}
	char path[300];
	ftp_mkdir(&ftp, job->folder);
	snprintf(path, sizeof(path), "%s/saves", job->folder);
	ftp_mkdir(&ftp, path);
	snprintf(path, sizeof(path), "%s/settings", job->folder);
	ftp_mkdir(&ftp, path);
	static char listing[16384];
	snprintf(path, sizeof(path), "%s/saves", job->folder);
	if (ftp_list(&ftp, path, listing, sizeof(listing)) < 0) listing[0] = '\0';
	for (int slot = RESUME_SLOT; slot < SAVE_SLOTS; ++slot) {
		char name[160], local_path[300], wanted[170];
		if (slot == RESUME_SLOT) snprintf(name, sizeof(name), "%s_resume" SAVE_EXT, job->game);
		else snprintf(name, sizeof(name), "%s_%d" SAVE_EXT, job->game, slot + 1);
		snprintf(local_path, sizeof(local_path), SAVES_DIR "/%s", name);
		snprintf(wanted, sizeof(wanted), "%s\n", name);
		size_t local_size = 0, remote_size = 0;
		unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
		snprintf(path, sizeof(path), "%s/saves/%s", job->folder, name);
		if (in_listing(listing, wanted) && ftp_get(&ftp, path, &remote, &remote_size) != 0) remote = NULL;
		long long here = save_data_time(local, local_size), there = save_data_time(remote, remote_size);
		if (slot == RESUME_SLOT && job->resume_ended && local == NULL) {
			if (remote != NULL) {
				ftp_retire(&ftp, path);   /* kept as .bak on the server */
				char thumb[320];
				snprintf(thumb, sizeof(thumb), "%s_resume.jpg\n", job->game);
				if (in_listing(listing, thumb)) {
					snprintf(thumb, sizeof(thumb), "%s/saves/%s_resume.jpg", job->folder, job->game);
					ftp_retire(&ftp, thumb);
				}
			}
			free(remote);
			continue;
		}
		if (slot == RESUME_SLOT) {
			/* uploaded when just written here (where the player really was last, whatever the
			   clocks say) or newer; never downloaded by itself: Continue asks */
			if (local != NULL && here > 0 && (remote == NULL || job->resume_written || here > there)
				&& !(remote != NULL && remote_size == local_size && !memcmp(remote, local, local_size))) {
				unsigned char *data = portable_save(local, local_size);
				if (data != NULL && ftp_put(&ftp, path, data, local_size) == 0) {
					job->pushed++;
					resume_thumb_transfer(&ftp, job->folder, job->game, 0);
				}
				free(data);
			}
			free(local);
			free(remote);
			continue;
		}
		if (local != NULL && here > 0 && (remote == NULL || here > there)) {
			unsigned char *data = portable_save(local, local_size);
			if (data != NULL && ftp_put(&ftp, path, data, local_size) == 0) job->pushed++;
			free(data);
		} else if (remote != NULL && there > 0 && (local == NULL || there > here)) {
			unsigned char *data = portable_save(remote, remote_size);
			if (data != NULL) {
				int n = job->pull_count++;
				job->pulls[n].slot = slot;
				job->pulls[n].expected = here;   /* only if the slot is still as it was */
				job->pulls[n].data = data;
				job->pulls[n].size = remote_size;
			}
		}
		free(local);
		free(remote);
	}
	/* endings / unlocks and read lines: merged; uploaded here, applied by the main thread */
	for (int kind = 0; kind < 2; ++kind) {
		char name[160], local_path[300];
		snprintf(name, sizeof(name), kind == 0 ? "%s.3vglobal" : "%s.3vread", job->game);
		snprintf(local_path, sizeof(local_path), kind == 0 ? SAVES_DIR "/%s" : SETTINGS_DIR "/%s", name);
		snprintf(path, sizeof(path), "%s/%s/%s", job->folder, kind == 0 ? "saves" : "settings", name);
		size_t local_size = 0, remote_size = 0, merged_size = 0;
		unsigned char *local = read_local(local_path, &local_size), *remote = NULL;
		if (ftp_get(&ftp, path, &remote, &remote_size) != 0) remote = NULL;
		if (local != NULL || remote != NULL) {
			unsigned char *merged = kind == 0
				? (unsigned char *)merge_globals_text(local ? (char *)local : "", remote ? (char *)remote : "")
				: merge_read_marks(local, local_size, remote, remote_size, &merged_size);
			if (merged != NULL && kind == 0) merged_size = strlen((char *)merged);
			if (merged != NULL && (remote == NULL || remote_size != merged_size || memcmp(remote, merged, merged_size))) {
				ftp_put(&ftp, path, merged, merged_size);
			}
			if (kind == 0) job->globals = (char *)merged;
			else {
				job->reads = merged;
				job->reads_size = merged_size;
			}
		}
		free(local);
		free(remote);
	}
	ftp_close(&ftp);
	ftp_net_exit();
	__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
}

/* ---- Continue: the resume here, or a newer one from the server ----
   With auto sync on, Continue first fetches the server's resume (one request, in the
   background). If it differs from the one here, the player picks which to continue from:
   the times are shown rather than the newest taken, as console clocks are often off. */
typedef struct {
	char game[128], address[64], user[48], password[64], folder[64];
	unsigned char *remote, *thumb;   /* the server's resume, and its picture (or NULL) */
	size_t remote_size, thumb_size;
} ResumeCheck;

static ResumeCheck *resume_check;
static Thread resume_thread;
static volatile int resume_check_done;
static unsigned char *continue_remote;   /* the server's resume, while the player chooses */
static size_t continue_remote_size;
static unsigned char *continue_thumb;    /* and its picture for the library (or NULL) */
static size_t continue_thumb_size;

static void resume_check_worker(void *arg)
{
	ResumeCheck *job = arg;
	char host[64], path[300];
	int port = 2121;
	snprintf(host, sizeof(host), "%s", job->address);
	char *colon = strchr(host, ':');
	if (colon != NULL) {
		*colon = '\0';
		port = atoi(colon + 1);
	}
	FtpConn ftp;
	if (ftp_net_init() == 0) {
		if (ftp_connect(&ftp, host, port, job->user, job->password) == 0) {
			snprintf(path, sizeof(path), "%s/saves/%s_resume" SAVE_EXT, job->folder, job->game);
			if (ftp_get(&ftp, path, &job->remote, &job->remote_size) != 0) job->remote = NULL;
			snprintf(path, sizeof(path), "%s/saves/%s_resume.jpg", job->folder, job->game);
			if (job->remote != NULL && ftp_get(&ftp, path, &job->thumb, &job->thumb_size) != 0) job->thumb = NULL;
			ftp_close(&ftp);
		}
		ftp_net_exit();
	}
	__atomic_store_n(&resume_check_done, 1, __ATOMIC_RELEASE);
}

static void continue_local(void)
{
	free(continue_remote);
	continue_remote = NULL;
	free(continue_thumb);
	continue_thumb = NULL;
	notice[0] = '\0';
	if (resume_exists() && load_slot(RESUME_SLOT)) {
		mode = MODE_PLAY;
		return;
	}
	if (notice[0] == '\0')   /* load_slot says why when it can */
		snprintf(notice, sizeof(notice), resume_exists() ? "Could not continue" : "Nothing to continue yet");
	build_title_items();
}

static void continue_server(void)
{
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	unsigned char *data = continue_remote ? portable_save(continue_remote, continue_remote_size) : NULL;
	if (data == NULL || write_local(path, data, continue_remote_size) != 0) {
		snprintf(notice, sizeof(notice), "Could not use the server's resume");
	} else {   /* its picture with it (resume_thumb_transfer): or none rather than this one's */
		char thumb[200], old[200];
		snprintf(thumb, sizeof(thumb), SAVES_DIR "/%s_resume.jpg", game_name);
		if (continue_thumb == NULL || write_local(thumb, continue_thumb, continue_thumb_size) != 0) remove(thumb);
		snprintf(old, sizeof(old), SAVES_DIR "/%s_resume.bmp", game_name);
		remove(old);
	}
	free(data);
	continue_local();
}

static void continue_start(void)
{
	if (!sync_configured() || resume_check != NULL) {
		continue_local();
		return;
	}
	ResumeCheck *job = calloc(1, sizeof(*job));
	if (job == NULL) {
		continue_local();
		return;
	}
	snprintf(job->game, sizeof(job->game), "%s", game_name);
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	snprintf(job->folder, sizeof(job->folder), "%s", sync_folder);
	resume_check_done = 0;
#ifdef __3DS__
	resume_thread = threadCreate(resume_check_worker, job, 32 * 1024, 0x31, -2, false);
#else
	resume_thread = threadCreate(resume_check_worker, job, 32 * 1024, 0, 0, false);
#endif
	if (resume_thread == NULL) {
		free(job);
		continue_local();
		return;
	}
	resume_check = job;
	title_count = 1;
	title_items[0] = TITLE_WAIT;
	title_cursor = 0;
}

/* Each frame: when the server's answer is in, continue or ask. */
static void continue_poll(void)
{
	if (resume_check == NULL || !__atomic_load_n(&resume_check_done, __ATOMIC_ACQUIRE)) return;
	threadJoin(resume_thread, UINT64_MAX);
	threadFree(resume_thread);
	resume_thread = NULL;
	ResumeCheck *job = resume_check;
	resume_check = NULL;
	int waiting_here = mode == MODE_TITLE && title_items[0] == TITLE_WAIT;
	if (!waiting_here) {   /* the player went back meanwhile */
		free(job->remote);
		free(job->thumb);
		free(job);
		return;
	}
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	size_t local_size = 0;
	unsigned char *local = read_local(path, &local_size);
	long long here = save_data_time(local, local_size);
	long long there = save_data_time(job->remote, job->remote_size);
	continue_thumb = job->thumb;   /* kept only while the server's resume may be taken */
	continue_thumb_size = job->thumb_size;
	if (job->remote == NULL || there == 0) {            /* none there (or no server) */
		free(job->remote);
		continue_local();
	} else if (local == NULL || here == 0) {            /* only there: take it */
		continue_remote = job->remote;
		continue_remote_size = job->remote_size;
		continue_server();
	} else if (here == there || (local_size == job->remote_size && !memcmp(local, job->remote, local_size))) {
		free(job->remote);
		continue_local();
	} else {                                            /* both, different: ask */
		char when[32];
		format_time(here, when, sizeof(when));
		snprintf(continue_here_label, sizeof(continue_here_label), "Continue here (%s)", when);
		format_time(there, when, sizeof(when));
		snprintf(continue_server_label, sizeof(continue_server_label), "Continue from server (%s)", when);
		continue_remote = job->remote;
		continue_remote_size = job->remote_size;
		title_count = 0;
		title_items[title_count++] = there > here ? TITLE_SERVER : TITLE_HERE;
		title_items[title_count++] = there > here ? TITLE_HERE : TITLE_SERVER;
		title_cursor = 0;
	}
	free(local);
	free(job);
}

/* Starts a background sync of the current game (or queues one if one is running). */
static void autosync_request(void)
{
	if (game_name[0] == '\0' || panel == PANEL_SYNC) return;
	sync_load_config();
	if (!autosync_enabled || sync_address[0] == '\0') return;
	if (connect_job != NULL) return;   /* a cancelled manual sync is still giving up */
	if (autosync_running) {
		autosync_again = 1;
		return;
	}
	AutoSyncJob *job = calloc(1, sizeof(*job));
	if (job == NULL) return;
	snprintf(job->game, sizeof(job->game), "%s", game_name);
	snprintf(job->address, sizeof(job->address), "%s", sync_address);
	snprintf(job->user, sizeof(job->user), "%s", sync_user);
	snprintf(job->password, sizeof(job->password), "%s", sync_password);
	snprintf(job->folder, sizeof(job->folder), "%s", sync_folder);
	job->resume_written = autosync_resume_written;
	job->resume_ended = autosync_resume_ended;
	autosync_resume_written = 0;
	autosync_resume_ended = 0;
	read_save();   /* the worker reads the files: put the latest read lines there */
	autosync_job = job;
	autosync_finished = 0;
	autosync_running = 1;
	autosync_again = 0;
#ifdef __3DS__
	autosync_thread = threadCreate(autosync_worker, job, 64 * 1024, 0x31, -2, false);
#else
	autosync_thread = threadCreate(autosync_worker, job, 64 * 1024, 0, 0, false);
#endif
	if (autosync_thread == NULL) {
		autosync_running = 0;
		autosync_job = NULL;
		free(job);
	}
}

static void autosync_free(AutoSyncJob *job)
{
	for (int i = 0; i < job->pull_count; ++i) free(job->pulls[i].data);
	free(job->globals);
	free(job->reads);
	free(job);
}

/* Each frame: when the worker is done, apply what it brought back. */
static void autosync_poll(void)
{
	if (!autosync_running || !__atomic_load_n(&autosync_finished, __ATOMIC_ACQUIRE)) return;
	threadJoin(autosync_thread, UINT64_MAX);
	threadFree(autosync_thread);
	autosync_thread = NULL;
	autosync_running = 0;
	AutoSyncJob *job = autosync_job;
	autosync_job = NULL;
	int pulled = 0;
	if (job->error[0] == '\0' && strcmp(job->game, game_name) == 0) {
		for (int i = 0; i < job->pull_count; ++i) {
			char path[200];
			save_path(job->pulls[i].slot, path, sizeof(path));
			size_t size = 0;
			unsigned char *now = read_local(path, &size);
			long long current = save_data_time(now, size);
			free(now);
			if (current == job->pulls[i].expected && write_local(path, job->pulls[i].data, job->pulls[i].size) == 0) {
				++pulled;
			}
		}
		if (job->globals != NULL) {
			char path[220];
			globals_path(path, sizeof(path));
			size_t size = 0;
			unsigned char *now = read_local(path, &size);
			char *merged = merge_globals_text(now ? (char *)now : "", job->globals);
			if (merged != NULL && (now == NULL || strcmp((char *)now, merged) != 0)) {
				write_local(path, (unsigned char *)merged, strlen(merged));
				globals_load();
				if (program != NULL) globals_apply();
			}
			free(now);
			free(merged);
		}
		if (job->reads != NULL) {
			char path[220];
			read_save();
			read_path(path, sizeof(path));
			size_t size = 0, merged_size = 0;
			unsigned char *now = read_local(path, &size);
			unsigned char *merged = merge_read_marks(now, size, job->reads, job->reads_size, &merged_size);
			if (merged != NULL && (now == NULL || size != merged_size || memcmp(now, merged, merged_size))) {
				write_local(path, merged, merged_size);
				read_load();
			}
			free(now);
			free(merged);
		}
		refresh_slots();
		if (pulled + job->pushed > 0) {
			snprintf(notice, sizeof(notice), "Auto sync: %d save(s) downloaded, %d uploaded", pulled, job->pushed);
		}
	} else if (job->error[0] != '\0') {
		snprintf(notice, sizeof(notice), "Auto sync: %.80s", job->error);
	}
	autosync_free(job);
	if (autosync_again) autosync_request();
}

/* Leaving a game or the app: wait for a running sync to finish (it has timeouts). */
static void autosync_finish(void)
{
	if (!autosync_running) return;
	threadJoin(autosync_thread, UINT64_MAX);
	__atomic_store_n(&autosync_finished, 1, __ATOMIC_RELEASE);
	autosync_again = 0;
	autosync_poll();
}

static float select_pitch(void)
{
	return lower_h() > 240.0f ? 52.0f : 28.0f;
}

static int select_rows(void)
{
	if (lower_h() <= 240.0f) return 6;
	int fit = (int)((SELECT_EXIT_Y - 8.0f - 34.0f) / select_pitch());
	return fit < 1 ? 1 : fit;
}

static float select_top(void)
{
	if (lower_h() <= 240.0f) return 30.0f;
	int shown = game_count < SELECT_ROWS ? game_count : SELECT_ROWS;
	float needed = (float)shown * select_pitch();
	return tall_block_bottom(34.0f, needed, SELECT_EXIT_Y - 8.0f) - needed;   /* the heading just above */
}

static void draw_bottom(C3D_RenderTarget *target)
{
	C2D_TargetClear(target, C2D_Color32(15, 26, 34, 255));   /* Ocean slate (3DVN's own screens) */
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	const u32 white = C2D_Color32(235, 235, 235, 255);

	if (mode == MODE_SELECT && library_tall()) {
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
		if (lower_h() > 240.0f) draw_endings_clay(0);   /* a phone upright: the Clay checklist */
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
	if (panel == PANEL_OPTIONS && (mode == MODE_TITLE || mode == MODE_PLAY) && lower_h() > 240.0f) {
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
		if (lower_h() > 240.0f) {   /* a phone upright: the card, as on one picture */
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

	if (panel == PANEL_MENU && quick_menu_active()) {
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

static void autosync_poll(void);

static void leave_game(void)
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

static void open_panel(Panel which)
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
static void close_panel(void)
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

static void choose_menu_item(int index)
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

static void choose_title_item(void)
{
	switch (title_items[title_cursor]) {
	case TITLE_CONTINUE:
		continue_start();
		break;
	case TITLE_HERE:
		continue_local();
		break;
	case TITLE_SERVER:
		continue_server();
		break;
	case TITLE_START:
		begin_game();
		break;
	case TITLE_KIRIKIRI:
		play_engine();
		break;
	case TITLE_ONSCRIPTER:
		play_engine();
		break;
	case TITLE_ONSCRIPTER_IMPORT:
		onscripter_import(1, notice, sizeof(notice), NULL);
		onscripter_load_globals();
		build_title_items();
		break;
	case TITLE_LOAD:
		open_panel(PANEL_LOAD);
		break;
	case TITLE_ENDINGS:
		open_panel(PANEL_ENDINGS);
		break;
	case TITLE_GUIDE:
		open_panel(PANEL_GUIDE);
		break;
	case TITLE_SYNC:
		open_panel(PANEL_SYNC);
		break;
	case TITLE_KIRIKIRI_IMPORT:
		kirikiri_import_open(0);
		break;
	case TITLE_OPTIONS:
		open_panel(PANEL_OPTIONS);
		break;
	case TITLE_EXTRAS:
		start_extras();
		break;
	}
}

static int hit_button(const Button *buttons, int count, const touchPosition *touch);

static void handle_title_input(u32 down, u32 repeat)
{
	if (down & KEY_B) {
		if (title_items[0] == TITLE_WAIT || title_items[0] == TITLE_HERE) {
			build_title_items();   /* back from Continue's question */
			return;
		}
		leave_game();
		return;
	}
	if (list_extra_chosen(down)) {
		leave_game();   /* Game list */
		return;
	}
	list_nav_grid(&title_cursor, title_count, repeat);
	if (down & KEY_A) {
		choose_title_item();
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		const char *labels[8];
		Button buttons[10];
		int count = title_touch_labels(labels);
		int hit = hit_button(buttons, touch_list_buttons(buttons, labels, count, "Game list"), &touch);
		if (hit >= 0 && hit < count) {
			title_cursor = hit;
			choose_title_item();
		} else if (hit == count) {
			leave_game();
		}
	}
}

static int hit_button(const Button *buttons, int count, const touchPosition *touch)
{
	for (int index = 0; index < count; ++index) {
		const Button *b = &buttons[index];
		if (touch->px >= b->x && touch->px < b->x + b->w && touch->py >= b->y && touch->py < b->y + b->h) {
			return index;
		}
	}
	return -1;
}

static void scroll_backlog(int direction)
{
	int target = backlog_view + direction;
	if (target >= 0 && target < backlog.count) {
		backlog_view = target;
	}
}

static void confirm_slot(void)
{
	if (panel == PANEL_SAVE) {
#ifdef __PSP__
		if (slots[panel_cursor].used) {   /* saving over a save: asked in the system's dialog */
			char question[64];
			snprintf(question, sizeof(question), "Overwrite slot %d?", panel_cursor + 1);
			if (vn_psp_ask(question) == 0) return;
		}
#endif
		save_slot(panel_cursor);
		panel = panel_return = PANEL_NONE;
	} else if (!slots[panel_cursor].used) {
		snprintf(notice, sizeof(notice), "slot %d is empty", panel_cursor + 1);
	} else if (load_slot(panel_cursor)) {
		panel = panel_return = PANEL_NONE;
		mode = MODE_PLAY;
	} else {
		refresh_slots();
	}
}

/* Touch lists longer than their screen (Options, saves): dragging scrolls them a row at a time;
   a touch that does not move is a tap, acted on when it lifts. Returns 1 for a tap (at *tap);
   *rows: rows to scroll (a drag upwards shows later rows). */
static int list_drag, list_drag_moved;
static float list_drag_y, list_drag_start;
static touchPosition list_drag_at;

static int list_touch(u32 down, float pitch, int *rows, touchPosition *tap)
{
	touchPosition t;
	*rows = 0;
	if (down & KEY_TOUCH) {
		hidTouchRead(&t);
		list_drag = 1;
		list_drag_moved = 0;
		list_drag_y = list_drag_start = (float)t.py;
		list_drag_at = t;
		return 0;
	}
	if (list_drag && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&t);
		if (fabsf((float)t.py - list_drag_start) > 8.0f) list_drag_moved = 1;
		float d = list_drag_y - (float)t.py;
		while (pitch > 0.0f && d >= pitch) { ++*rows; list_drag_y -= pitch; d -= pitch; }
		while (pitch > 0.0f && d <= -pitch) { --*rows; list_drag_y += pitch; d += pitch; }
		return 0;
	}
	if (list_drag) {
		list_drag = 0;
		if (!list_drag_moved) {
			*tap = list_drag_at;
			return 1;
		}
	}
	return 0;
}

/* Moves a list's window by `rows`, keeping the cursor inside it. */
static void scroll_list_window(int *top, int *cursor, int visible, int total, int rows)
{
	*top += rows;
	if (*top > total - visible) *top = total - visible;
	if (*top < 0) *top = 0;
	if (*cursor < *top) *cursor = *top;
	if (*cursor >= *top + visible) *cursor = *top + visible - 1;
}

static float button_pitch(const Button *buttons, int count)
{
	return count >= 2 && buttons[1].y > buttons[0].y ? buttons[1].y - buttons[0].y : 30.0f;
}

static void handle_panel_input(u32 down, u32 repeat)
{
	switch (panel) {
	case PANEL_MENU: {
		if (quick_menu_active() || quick_menu_wide()) {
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
		if (options_clay_active()) {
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
			if (lower_h() > 240.0f) touch_list_top = 80.0f;   /* below a heading */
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
		if (backlog_clay_active()) backlog_clay_input(down, hidKeysHeld());
		else backlog_touch_input(down, hidKeysHeld());
		if (down & (KEY_B | KEY_L)) {
			close_panel();
		}
		break;
	}
	case PANEL_SAVE:
	case PANEL_LOAD: {
		if (saves_clay_active()) {   /* a phone upright, one picture: the Clay layout */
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
			int hit = lower_h() > 240.0f ? choice_hit(&touch)   /* the card (a phone upright) */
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
				if (library_tall() || library_wide() ? lib_in(lib_exit_box, (float)touch.px, (float)touch.py)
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
			if (game_count > 0 && (library_tall() || library_wide())) {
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
			if (down & (options_clay_wide() ? KEY_B | KEY_A : KEY_B)) {   /* one picture: its one button is A */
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
				|| (panel == PANEL_SYNC && sync_step == SYNC_ADDRESS && !options_clay_wide());   /* the keypad (Clay: on the main screen) */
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
		if (lower_screen_shown && !(mode == MODE_SELECT || (mode == MODE_ERROR && !options_clay_wide()) || (panel == PANEL_SYNC && !options_clay_wide())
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
		if (mode == MODE_SELECT && library_wide()) {   /* the whole library is on the main screen */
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
