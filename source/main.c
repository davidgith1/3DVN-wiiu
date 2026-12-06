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
#include "onscripter_bridge.h"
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
	PLAY_NONE, PLAY_TEXT, PLAY_MENU, PLAY_TIMER, PLAY_END, PLAY_VIDEO, PLAY_WAITBG, PLAY_GALLERY, PLAY_PHONE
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
static char talking[16];                 /* whose voice plays: its file's prefix ("may") */
static unsigned char talk_levels[1024];  /* its loudness every 50 ms (audio_envelope) */
static int talk_level_count;
static u32 talk_started;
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
#define GUIDE_TOP 22.0f
#define GUIDE_BOTTOM (guide_on_main ? 206.0f : lower_h() - 34.0f)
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
static unsigned char gloss_shown[CFG_MAX_TERMS];   /* glossary_watch: terms visible so far */
static int gloss_watch_ready;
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
		/* whose voice: the file name up to its first '_' (may_0001: "may"), for the mouths */
		const char *base = strrchr(e->asset, '/') + 1;
		size_t length = strcspn(base, "_");
		snprintf(talking, sizeof(talking), "%.*s", (int)(length < sizeof(talking) ? length : sizeof(talking) - 1), base);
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
		if (ok && !strncmp(e->asset, "v/", 2)) {   /* a voice: how loud, for the mouths */
			talk_level_count = audio_envelope(path, talk_levels, (int)sizeof(talk_levels), 50);
			talk_started = now_ms();
		}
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

static void refresh_slots(void)
{
	for (int slot = 0; slot < SAVE_SLOTS; ++slot) {
		char path[200];
		SaveHeader header;
		unsigned char head[SAVE_HEADER_SIZE];
		save_path(slot, path, sizeof(path));
		memset(&slots[slot], 0, sizeof(slots[slot]));
		FILE *file = fopen(path, "rb");
		if (file != NULL) {
			if (fread(head, sizeof(head), 1, file) == 1 && save_peek(head, sizeof(head), &header)) {
				slots[slot].used = 1;
				slots[slot].saved_at = header.saved_at;
				header.preview[sizeof(header.preview) - 1] = '\0';
				snprintf(slots[slot].preview, sizeof(slots[slot].preview), "%s", header.preview);
			}
			fclose(file);
		}
	}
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
	gloss_watch_ready = 0;   /* what is visible now is not new */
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
		float vx, vy, vw, vh;
		if (!strcmp(e->pos, "view") && sscanf(e->text, "%f %f %f %f", &vx, &vy, &vw, &vh) == 4 && vw > 1.0f && vh > 1.0f) {
			/* that rectangle fills the screen: zoomed to its height, its centre to the middle */
			target[2] = 240.0f / vh;
			target[0] = -(vx + vw / 2.0f - 200.0f) * target[2];
			target[1] = -(vy + vh / 2.0f - 120.0f) * target[2];
		} else if (e->pos[0] == 'l') { target[0] = reach; target[2] = zoom; }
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


/* ---------- the phone (phonemail / phonecall / dmail / phone) ----------
   Steins;Gate's phone trigger: mails arrive while the story runs (a notice, no wait); the
   player opens the phone any time (D-pad right; P on a PC keyboard), reads them, and may
   reply with one of a mail's [[reply words]] (sets the mail's reply variable). Calls ring
   until answered or ignored; a D-mail picks one of a few messages to send. The inbox is
   kept in script variables (_phn, _ph<k>f/s/b/v/r/a), so saves carry it. */
enum { PHONE_LIST, PHONE_READ, PHONE_CALL, PHONE_DMAIL, PHONE_MENU };
static int phone_menu_cursor;   /* the menu's icon (0 mail, 1 contacts, 2 web, 3 settings) */
static int phone_via_menu;      /* the player came to the inbox from the menu (B goes back) */

/* One cell of a picture laid out as a grid (cols x rows), drawn w wide and h high. */
static void draw_grid_cell(Picture *picture, int cols, int rows, int col, int row, float x, float y,
	float w, float h, float z)
{
	Tex3DS_SubTexture sub = *picture->image.subtex;
	float u0 = sub.left, u1 = sub.right, v0 = sub.top, v1 = sub.bottom;   /* top > bottom */
	sub.left = u0 + (u1 - u0) * col / cols;
	sub.right = u0 + (u1 - u0) * (col + 1) / cols;
	sub.top = v0 + (v1 - v0) * row / rows;
	sub.bottom = v0 + (v1 - v0) * (row + 1) / rows;
	sub.width = (u16)(picture->width / cols);
	sub.height = (u16)(picture->height / rows);
	C2D_Image image = { picture->image.tex, &sub };
	C2D_DrawImageAt(image, x, y, z, NULL, w / (float)sub.width, h / (float)sub.height);
}
#define PHONE_MAX_WORDS 8
static int phone_mode, phone_cursor, phone_reading, phone_word, phone_choice;
static Wait phone_prev_wait;
static int phone_by_script;          /* opened by the script ("phone", a call, a D-mail) */
static float phone_ring_total, phone_ring_left, phone_clock;
static char phone_var[GS_NAME_LEN], phone_caller[GS_NAME_LEN];
static int phone_dmail_count;
static char phone_dmail[GS_MAX_CHOICES][GS_STR_LEN];
static char phone_toast[96];
static float phone_toast_left, phone_note_left;
static char phone_note[64];
static float phone_anim;             /* 0 = put away, 1 = up: the phone slides between them */

static int phone_mail_count(void) { return (int)gs_variable_number(&state, "_phn"); }

static const char *phone_field(int k, char field)
{
	char name[GS_NAME_LEN];
	snprintf(name, sizeof(name), "_ph%d%c", k, field);
	const char *text = gs_variable_text(&state, name);
	return text != NULL ? text : "";
}

/* A mail's body: the text itself, or "file:PATH" for a long one kept in the game folder. */
#define PHONE_BODY_MAX 16384   /* a long mail with its attachment */
static void phone_body(int k, char *out, size_t size)
{
	const char *body = phone_field(k, 'b');
	out[0] = '\0';
	if (strncmp(body, "file:", 5) != 0) {
		snprintf(out, size, "%s", body);
		return;
	}
	char path[600];
	size_t length = 0;
	snprintf(path, sizeof(path), "%s/%s", game_dir, body + 5);
	unsigned char *text = strstr(body, "..") == NULL ? read_file(path, &length) : NULL;
	if (text == NULL) return;
	if (length >= size) length = size - 1;
	memcpy(out, text, length);
	out[length] = '\0';
	free(text);
}

static int phone_scroll;   /* the first line shown of the mail being read */
static int phone_body_lines, phone_body_shown;   /* its lines, and how many fit (last drawn) */

static int phone_unread(void)
{
	int unread = 0;
	for (int k = 1; k <= phone_mail_count(); ++k) {
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", k);
		if (gs_variable_number(&state, name) == 0) ++unread;
	}
	return unread;
}

/* The body without the [[ ]] marks, and its reply words. */
static int phone_parse_body(const char *body, char *plain, size_t plain_size,
	char words[PHONE_MAX_WORDS][GS_NAME_LEN])
{
	int count = 0;
	size_t length = 0;
	while (*body != '\0' && length + 1 < plain_size) {
		if (body[0] == '[' && body[1] == '[') {
			const char *end = strstr(body + 2, "]]");
			if (end != NULL) {
				size_t word = (size_t)(end - body - 2);
				if (count < PHONE_MAX_WORDS) {
					size_t copy = word < GS_NAME_LEN - 1 ? word : GS_NAME_LEN - 1;
					memcpy(words[count], body + 2, copy);
					words[count][copy] = '\0';
					++count;
				}
				for (size_t i = 0; i < word && length + 1 < plain_size; ++i) plain[length++] = body[2 + i];
				body = end + 2;
				continue;
			}
		}
		plain[length++] = *body++;
	}
	plain[length] = '\0';
	return count;
}

/* A sound from audio/ when the game has it (phone_mail, phone_ring, phone_send); else none. */
static void phone_sound(const char *name, int loop)
{
	char path[400];
	int found = 0;
	static const char *extensions[] = {".ogg", ".wav", ".flac"};
	for (int i = 0; i < 3 && !found; ++i) {
		snprintf(path, sizeof(path), "%s/audio/%s%s", game_dir, name, extensions[i]);
		found = vn_exists(path);
	}
	if (!found) return;
	GsEvent sound;
	memset(&sound, 0, sizeof(sound));
	sound.type = GS_EV_SFX;
	snprintf(sound.asset, sizeof(sound.asset), "%s", name);
	if (loop) snprintf(sound.pos, sizeof(sound.pos), "loop");
	play_audio_event(&sound, 0);
}

static void phone_open(int mode, int by_script)
{
	phone_prev_wait = waiting;
	phone_by_script = by_script;
	phone_mode = mode;
	phone_cursor = phone_mail_count() > 0 ? phone_mail_count() - 1 : 0;   /* the newest */
	phone_word = phone_choice = 0;
	waiting = PLAY_PHONE;
	ui_hidden = 0;
	fast_forward = 0;
}

static void phone_close(void)
{
	waiting = phone_by_script ? PLAY_NONE : phone_prev_wait;
	phone_by_script = 0;
}

/* GS_EV_PHONE from the script; returns 1 when the story waits for the phone. */
static int phone_event(const GsEvent *e)
{
	if (!strcmp(e->asset, "mail")) {
		snprintf(phone_toast, sizeof(phone_toast), e->seconds > 0.0f ? "Mail sent: %s" : "New mail: %s",
			e->seconds > 0.0f && !strncmp(e->name, "To: ", 4) ? e->name + 4 : e->name);
		phone_toast_left = 3.0f;
		phone_sound(e->seconds > 0.0f ? "phone_send" : "phone_mail", 0);
		return 0;
	}
	if (!strcmp(e->asset, "call")) {
		snprintf(phone_caller, sizeof(phone_caller), "%s", e->name);
		snprintf(phone_var, sizeof(phone_var), "%s", e->text);
		phone_ring_total = phone_ring_left = e->seconds;
		phone_open(PHONE_CALL, 1);
		phone_sound("phone_ring", 1);
		return 1;
	}
	if (!strcmp(e->asset, "dmail")) {
		snprintf(phone_var, sizeof(phone_var), "%s", e->text);
		phone_dmail_count = e->choice_count;
		for (int i = 0; i < e->choice_count; ++i) {
			snprintf(phone_dmail[i], sizeof(phone_dmail[i]), "%s", e->choices[i]);
		}
		phone_open(PHONE_DMAIL, 1);
		return 1;
	}
	if (!strcmp(e->asset, "up") || !strcmp(e->asset, "down")) {
		return 0;   /* the picture follows _phup (it slides in drawing) */
	}
	phone_open(PHONE_LIST, 1);   /* "phone" */
	return 1;
}

static void phone_answer(int answered)
{
	audio_stop_sfx();
	gs_variable_set_number(&state, phone_var, answered);
	char entry[GS_STR_LEN];
	snprintf(entry, sizeof(entry), answered ? "(Answered %s's call)" : "(Ignored %s's call)", phone_caller);
	backlog_push("", 0, entry);
	phone_close();
}

/* A glossary term that becomes visible while reading (its @unlock variable set, e.g. a TIP the
   story adds) says so with a notice, as the game's own "New TIP" does; starting a game or
   loading a save only notes what is visible (gloss_watch_ready = 0 there). */

static void glossary_watch(void)
{
	if (glossary.count == 0) return;
	int indices[CFG_MAX_TERMS];
	unsigned char now[CFG_MAX_TERMS];
	memset(now, 0, sizeof(now));
	int visible = glossary_visible_indices(&glossary, &state, indices);
	for (int i = 0; i < visible; ++i) now[indices[i]] = 1;
	for (int t = 0; gloss_watch_ready && t < glossary.count; ++t) {
		if (now[t] && !gloss_shown[t]) {
			snprintf(phone_toast, sizeof(phone_toast), "New in %s: %s", config.labels[LABEL_GLOSSARY],
				glossary.terms[t].name);
			phone_toast_left = 3.0f;
		}
	}
	memcpy(gloss_shown, now, sizeof(gloss_shown));
	gloss_watch_ready = 1;
}

/* Runs the script until something needs the player's attention. */
static void advance(void)
{
	hidden_now_count = 0;   /* a new step: earlier hides were shown on their own */
	for (;;) {
		gs_next(program, &state, &event);
		if (event.type != GS_EV_HIDE && event.type != GS_EV_BG) hidden_now_count = 0;
		if (!extras_mode) globals_sync();
		if (!extras_mode) glossary_watch();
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
		case GS_EV_PHONE:
			if (phone_event(&event)) return;
			continue;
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

static const u32 COLOR_ACCENT = 0xFF5BACE0;  /* ABGR of (224,172,91) */

static u32 rgb_color(unsigned rgb, u8 alpha)
{
	return C2D_Color32((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, alpha);
}

static u32 theme_accent(void)
{
	return config.has_accent ? rgb_color(config.accent, 255) : COLOR_ACCENT;
}

static u32 theme_panel(u8 alpha)
{
	return config.has_panel ? rgb_color(config.panel, alpha) : C2D_Color32(24, 40, 46, alpha);
}

/* Buttons and list rows on the bottom screen. */
static u32 theme_item(void)
{
	return config.has_panel ? rgb_color(config.panel, 255) : C2D_Color32(40, 62, 66, 255);
}

static u32 theme_text(void)
{
	return config.has_text ? rgb_color(config.text, 255) : C2D_Color32(225, 232, 228, 255);
}

static u32 theme_dark_text(void)
{
	return C2D_Color32(10, 16, 18, 255);
}

static void rect(float x, float y, float w, float h, u32 color, float z)
{
	C2D_DrawRectangle(x, y, z, w, h, color, color, color, color);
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
	return config.images[which][0] != '\0' ? get_picture("ui", config.images[which]) : NULL;
}

/* The game's image stretched over the rectangle, or the flat color if it has none. */
static void draw_panel(int image, float x, float y, float w, float h, u32 color, float z)
{
	Picture *picture = ui_image(image);
	if (picture != NULL) {
		C2D_DrawImageAt(picture->image, x, y, z, NULL, w / (float)picture->width, h / (float)picture->height);
	} else {
		rect(x, y, w, h, color, z);
	}
}

/* The first `visible` bytes of `full`, with a line break wherever the whole text wraps, so a
   word being typed out does not start at the end of one line and jump to the next once it no
   longer fits. Lines are measured with 2 px to spare so the renderer keeps these breaks. */
#define REWRAP_SLACK 1.2f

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
		used = visible < size - 1 ? visible : size - 1;
		memcpy(out, full, used);
		out[used] = '\0';
		return;
	}
	for (int i = 0; i < count && starts[i] < visible; ++i) {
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
		float py = y + icon_line * line_height + (float)config.num[NUM_ADVANCE_Y];   /* advance_y: down */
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
		reveal -= (float)chars + 1.0f;   /* the line break stands for the space it replaced */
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


/* Mouths: a sprite IMG with frames sprites/IMG_m1 and IMG_m2 moves its mouth (IMG, _m1, _m2,
   _m1 ...) while a voice of the same name plays (voice may_0001 and sprite may_ama: "may"). */
static const char *talking_frame(const char *asset)
{
	static char cache_asset[8][GS_STR_LEN];
	static signed char cache_has[8];
	static int cache_next;
	static char frame[GS_STR_LEN + 4];
	size_t prefix = strcspn(asset, "_");
	if (talking[0] == '\0' || prefix != strlen(talking) || strncasecmp(asset, talking, prefix) != 0
		|| !audio_sfx_playing()) {
		return asset;
	}
	int has = -1;
	for (int i = 0; i < 8; ++i) {
		if (!strcmp(cache_asset[i], asset)) has = cache_has[i];
	}
	if (has < 0) {
		char path[600];
		snprintf(path, sizeof(path), "%s/sprites/%s_m1.png", game_dir, asset);
		has = vn_exists(path) ? 1 : 0;
		snprintf(cache_asset[cache_next], sizeof(cache_asset[0]), "%s", asset);
		cache_has[cache_next] = (signed char)has;
		cache_next = (cache_next + 1) % 8;
	}
	if (!has) return asset;
	int step;
	if (talk_level_count > 0) {   /* as open as the voice is loud (the game's way) */
		u32 at = (now_ms() - talk_started) / 50u;
		int level = at < (u32)talk_level_count ? talk_levels[at] : 0;
		step = level < 70 ? 0 : level < 150 ? 1 : 2;
	} else {
		static const int order[6] = {0, 1, 2, 1, 0, 0};
		step = order[(now_ms() / 120u) % 6u];
	}
	if (step == 0) return asset;
	snprintf(frame, sizeof(frame), "%s_m%d", asset, step);
	return frame;
}

/* The status plate ("phone date IMG"; IMGm when mail is unread), or NULL. */
static Picture *date_plate_picture(void)
{
	const char *date = gs_variable_text(&state, "_phdate");
	if (date == NULL || !date[0]) return NULL;
	Picture *plate = NULL;
	if (phone_unread() > 0) {
		char with_mail[GS_STR_LEN + 2];
		snprintf(with_mail, sizeof(with_mail), "%sm", date);
		plate = get_picture("ui", with_mail);
	}
	return plate != NULL ? plate : get_picture("ui", date);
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
		Picture *picture = sprite->active ? get_picture("sprites", talking_frame(sprite->asset)) : NULL;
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
	const char *close_up = gs_variable_number(&state, "_phup") ? gs_variable_text(&state, "_phscr") : NULL;
	if (close_up != NULL && strncmp(close_up, "video", 5) && strncmp(close_up, "page", 4)) close_up = NULL;
	/* not over a menu, nor over the phone held up close (a video, a page) */
	if (gs_variable_number(&state, "_phplate") && panel == PANEL_NONE && close_up == NULL) {   /* "phone plate on": the date on every screen (not over a menu) */
		Picture *plate = date_plate_picture();
		if (plate != NULL) {
			C2D_DrawImageAt(plate->image, (float)SCENE_X + (float)config.num[NUM_PHONE_DATE_X],
				(float)config.num[NUM_PHONE_DATE_Y], Z_OVERLAY, NULL, 1.0f, 1.0f);
		}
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


static int reader_skip;
/* The game's AUTO / SKIP badges (auto_badge_img, skip_badge_img: off above, on below). */
static void draw_mode_badges(void)
{
	float x = (float)SCENE_X + (float)config.num[NUM_BADGES_X], y = (float)config.num[NUM_BADGES_Y];
	const int which[2] = {IMG_AUTO_BADGE, IMG_SKIP_BADGE};
	const int on[2] = {auto_mode, fast_forward || reader_skip};
	for (int i = 0; i < 2; ++i) {
		Picture *badge = config.images[which[i]][0] ? ui_image(which[i]) : NULL;
		if (badge == NULL) continue;
		C2D_Image half = badge->image;
		Tex3DS_SubTexture sub = *half.subtex;
		float mid = (sub.top + sub.bottom) / 2.0f;   /* top > bottom, as on the 3DS */
		if (on[i]) sub.top = mid; else sub.bottom = mid;
		sub.height = (u16)(sub.height / 2);
		half.subtex = &sub;
		C2D_DrawImageAt(half, x, y, Z_HEADER, NULL, 1.0f, 1.0f);
		x += (float)badge->width + 1.0f;
	}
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


/* The left edge of the phone's picture when it is up (TOP_W if none is drawn there). */
static float phone_left_edge(void)
{
	const int *n = config.num;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin == NULL) return (TOP_W - 172.0f) / 2.0f;
	float k = (float)n[NUM_PHONE_SIZE] / (float)n[NUM_PHONE_SCREEN_H];
	float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
	return centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k;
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
			u32 border = custom ? theme_accent() : COLOR_ACCENT;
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
		rect(bx, by, bw, 2, custom ? theme_accent() : COLOR_ACCENT, Z_BOX);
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
		Picture *plate_right = custom && !display_options.nvl && config.images[IMG_NAMEBOX_RIGHT][0]
			? ui_image(IMG_NAMEBOX_RIGHT) : NULL;
		float name_x = display_options.nvl ? (float)n[NUM_NVL_MARGIN_X] : fmaxf((float)n[NUM_NAME_X], face_inset);
		if (!display_options.nvl && custom && n[NUM_NAME_CENTER]) {
			/* the name centred in the box (name_x moves it), a plate's two halves either side */
			float previous = swap_measure_scale((float)n[NUM_NAME_SIZE] / 100.0f);
			float name_w = measure_text(speaker, strlen(speaker), NULL);
			swap_measure_scale(previous);
			name_x = bw / 2.0f + (float)n[NUM_NAME_X] - name_w / 2.0f;
			if (plate != NULL && plate_right != NULL) {
				float py = by + (float)n[NUM_NAMEBOX_Y];
				C2D_DrawImageAt(plate->image, bx + name_x - 4.0f - (float)plate->width, py, Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
				C2D_DrawImageAt(plate_right->image, bx + name_x + name_w + 4.0f, py, Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
				plate = NULL;
			}
		}
		if (plate != NULL) {
			C2D_DrawImageAt(plate->image, bx + (float)n[NUM_NAMEBOX_X], by + (float)n[NUM_NAMEBOX_Y],
				Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
		}
		draw_line(speaker, bx + name_x,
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
	const float full_width = width;
	/* the room for the lines: the box below them, or down to the name when a game puts its name
	   plate under the text (STEINS;GATE), so a long line never runs into the name */
	float text_room = bh - text_y - 4.0f;
	if (!display_options.nvl && named && (float)n[NUM_NAME_Y] > text_y && (float)n[NUM_NAME_Y] - text_y < text_room) {
		text_room = (float)n[NUM_NAME_Y] - text_y;
	}
	int phone_narrowed = 0;
	if (!display_options.nvl && (gs_variable_number(&state, "_phup") || waiting == PLAY_PHONE)) {
		/* the phone is up at the side ("phone up"): the lines wrap before it (unless they would
		   not fit then: see below) */
		float phone_left = phone_left_edge();
		if (phone_left > bx + text_x + 60.0f && bx + text_x + width > phone_left - 4.0f) {
			width = phone_left - 4.0f - bx - text_x;
			phone_narrowed = 1;
		}
	}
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
		size_t skip = paragraph_page_start(before, before_length, full, width, text_room, scale);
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
		/* a line too long to fit beside the phone runs on over its lower part, as in STEINS;GATE,
		   rather than getting smaller */
		if (phone_narrowed && fit_text_scale(full, width, text_room, scale) < scale) width = full_width;
		scale = fit_text_scale(full, width, text_room, scale);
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
			selected ? theme_accent() : theme_panel(235), Z_OVERLAY);
		hot_add(x, y, width, height, &menu_cursor, index);
		draw_line(event.choices[index], x + (float)n[NUM_CHOICE_TEXT_X], y + (height - 30.0f * scale) / 2.0f,
			scale, selected && !skinned ? theme_dark_text() : theme_text(), Z_OVERLAY_TEXT,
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

static void draw_backlog(void)
{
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
#define LOG_ROW_H 36.0f
#define LOG_TOP 24.0f
static int log_drag, log_drag_moved;   /* touch drag state */
static float log_drag_y;

static int log_rows(void)   /* 5 on a 240-tall screen, more on a taller one (Reader) */
{
	int fit = (int)((lower_h() - 36.0f - LOG_TOP) / LOG_ROW_H);
	return fit < 5 ? 5 : fit;
}
static int hit_button(const Button *buttons, int count, const touchPosition *touch);
/* The Close button beside the hint along the bottom edge. */
static Button log_close_button(void)
{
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
	draw_line(close.label, close.x + 14.0f, close.y + 5.0f, 0.45f, theme_text(), Z_TEXT, 0.0f);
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
	int fit = (int)((lower_h() - 36.0f - TALL_LIFT - 8.0f - 34.0f + 5.0f) / 35.0f);   /* as LIST_EXTRA_Y */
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

static void draw_options(void)
{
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


/* ---------- the phone: drawing ---------- */
static float phone_text_width(const char *text, float scale)
{
	float previous = swap_measure_scale(scale);
	float width = measure_text(text, strlen(text), NULL);
	swap_measure_scale(previous);
	return width;
}

/* Where the phone is drawn across the scene (x0..x1, scene units), as draw_phone_at places it
   in use: a phone upright shows only this part, larger (Reader). */
static void phone_extent(float *x0, float *x1)
{
	const int *n = config.num;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin != NULL) {
		float k = (float)n[NUM_PHONE_SIZE] / (float)n[NUM_PHONE_SCREEN_H];
		float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
		*x0 = centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k;
		*x1 = *x0 + (float)skin->width * k;
	} else {
		*x0 = (TOP_W - 172.0f) / 2.0f;
		*x1 = *x0 + 172.0f;
	}
	*x0 = fmaxf(*x0 - 4.0f, 0.0f);
	*x1 = fminf(*x1 + 4.0f, TOP_W);
}

/* Hints on the phone's own screen: a controller's buttons; none in Reader (a phone upright),
   where the page below has touch buttons and says what to tap */
#define PHONE_HINT(text) (reader_active() ? "" : HINT(text))

/* The mail being read can be answered: reply words, not answered yet */
static int phone_can_reply(void)
{
	static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
	char words[PHONE_MAX_WORDS][GS_NAME_LEN];
	phone_body(phone_reading, body, sizeof(body));
	int word_count = phone_parse_body(body, plain, sizeof(plain), words);
	return phone_field(phone_reading, 'v')[0] != '\0' && word_count > 0 && phone_field(phone_reading, 'a')[0] == '\0';
}

static void draw_phone_at(int blank);
static void draw_phone(void)
{
	draw_phone_at(0);
}

/* The phone shown without input ("phone up"), or sliding away: the game's phone, blank screen. */
static void draw_phone_shown(void)
{
	if (phone_anim > 0.001f) draw_phone_at(1);
}

/* "phone screen page TEXT": a page read on the phone (STEINS;GATE's @channel threads), TEXT or
   "file:PATH" in the game folder, wrapped on a white sheet and scrolled down slowly from two
   seconds after it appears, as the game scrolls its browser. */
static void draw_phone_page(const char *source, float sx, float top, float sw, float bottom, float tz)
{
	static char cached_source[GS_STR_LEN], text[PHONE_BODY_MAX];
	static u32 since;
	if (strcmp(cached_source, source) != 0) {   /* a new page: loaded once, timed from now */
		snprintf(cached_source, sizeof(cached_source), "%s", source);
		since = now_ms();
		text[0] = '\0';
		if (!strncmp(source, "file:", 5) && strstr(source, "..") == NULL) {
			char path[600];
			size_t length = 0;
			snprintf(path, sizeof(path), "%s/%s", game_dir, source + 5);
			unsigned char *data = read_file(path, &length);
			if (data != NULL) {
				if (length >= sizeof(text)) length = sizeof(text) - 1;
				memcpy(text, data, length);
				text[length] = '\0';
				free(data);
			}
		} else {
			snprintf(text, sizeof(text), "%s", source);
		}
	}
	const u32 ink = C2D_Color32(20, 20, 30, 255);
	const float scale = 0.3f, line_h = 9.5f, width = sw - 10;
	rect(sx + 2, top + 2, sw - 4, bottom - top - 4, C2D_Color32(250, 250, 250, 255), tz - 0.0005f);
	int shown = (int)((bottom - top - 8) / line_h);
	if (shown < 1) shown = 1;
	/* the lines, wrapped at spaces (a word too long for a line is cut) */
	static const char *starts[1024];
	static int lengths[1024];
	int count = 0;
	for (const char *p = text; *p && count < 1024; ) {
		const char *q = p, *good_end = NULL;
		char row[512];
		size_t len = 0;
		while (*q && *q != '\n' && len + 1 < sizeof(row)) {
			row[len++] = *q++;
			row[len] = '\0';
			if (phone_text_width(row, scale) > width) { --q; --len; break; }
			if (*q == ' ' || *q == '\0' || *q == '\n') good_end = q;
		}
		if (*q && *q != '\n' && good_end != NULL) q = good_end;
		if (q == p && *q != '\n') ++q;   /* never stuck (a blank line stays empty) */
		starts[count] = p;
		lengths[count++] = (int)(q - p);
		p = q;
		while (*p == ' ') ++p;
		if (*p == '\n') ++p;
	}
	float elapsed = (float)(now_ms() - since) / 1000.0f;
	int scroll = elapsed > 2.0f ? (int)((elapsed - 2.0f) / 0.45f) : 0;
	if (scroll > count - shown) scroll = count - shown > 0 ? count - shown : 0;
	for (int i = 0; i < shown && scroll + i < count; ++i) {
		char row[512];
		snprintf(row, sizeof(row), "%.*s", lengths[scroll + i], starts[scroll + i]);
		draw_line(row, sx + 6, top + 5 + (float)i * line_h, scale, ink, tz, width);
	}
}

/* The shown phone's screen ("phone screen KIND A B C"): dark, receiving, calling NAME NUMBER,
   gotmail, mail WHEN, attach WHEN, video, address NAMES SELECTED POPUP, outgoing, sent. */
static void draw_phone_screen(float sx, float sy, float sw, float sh)
{
	const float z = Z_BOX - 0.03f, tz = Z_BOX - 0.02f;
	const u32 black = C2D_Color32(6, 8, 10, 255), white = C2D_Color32(250, 250, 250, 255);
	const u32 ink = C2D_Color32(20, 20, 30, 255), head = C2D_Color32(30, 80, 200, 255);
	const u32 red = C2D_Color32(220, 30, 30, 255), dim = C2D_Color32(120, 120, 130, 255);
	const char *spec = gs_variable_text(&state, "_phscr");
	char kind[24] = "dark", arg[3][GS_STR_LEN] = {"", "", ""};
	if (spec != NULL && spec[0]) {   /* KIND, then up to three arguments, byte 31 between */
		const char *p = spec;
		for (int part = 0; part < 4; ++part) {
			const char *end = strchr(p, 31);
			size_t length = end ? (size_t)(end - p) : strlen(p);
			char *out = part == 0 ? kind : arg[part - 1];
			size_t size = part == 0 ? sizeof(kind) : sizeof(arg[0]);
			snprintf(out, size, "%.*s", (int)(length < size ? length : size - 1), p);
			if (!end) break;
			p = end + 1;
		}
	}
	rect(sx, sy, sw, sh, black, z);
	if (!strcmp(kind, "dark")) return;
	Picture *bar = config.images[IMG_PHONE_BAR][0] ? ui_image(IMG_PHONE_BAR) : NULL;
	float top = sy;
	if (bar != NULL) {   /* the status bar, as on every screen of the game's phone */
		float hb = sw * (float)bar->height / (float)bar->width;
		C2D_DrawImageAt(bar->image, sx, sy, z + 0.002f, NULL, sw / (float)bar->width, hb / (float)bar->height);
		top += hb;
	}
	float h = sy + sh - top, cx = sx + sw / 2;
	float clock = (float)(now_ms() % 100000u) / 1000.0f;
	if (!strcmp(kind, "receiving") || !strcmp(kind, "calling") || !strcmp(kind, "sent")) {
		const char *title = kind[0] == 'r' ? "Receiving" : kind[0] == 'c' ? "Calling" : "Mail sent";
		float w = phone_text_width(title, 0.36f);
		float by = top + (kind[0] == 'c' ? h * 0.18f : h * 0.38f);
		draw_line(title, cx - w / 2, by, 0.36f, white, tz, sw);
		if (kind[0] != 's') {   /* a ring of dots going round */
			int lit = (int)(clock * 12.0f) % 16;
			for (int i = 0; i < 16; ++i) {
				int side = i / 4, step = i % 4;
				float bx = side == 0 ? cx - w / 2 - 4 + step * (w + 8) / 4 : side == 1 ? cx + w / 2 + 4
					: side == 2 ? cx + w / 2 + 4 - step * (w + 8) / 4 : cx - w / 2 - 4;
				float dy = side == 1 ? -3 + step * 4.5f : side == 3 ? 15 - step * 4.5f : side == 0 ? -3 : 15;
				u32 col = ((i - lit + 16) % 16) < 4 ? white : C2D_Color32(90, 90, 100, 255);
				rect(bx, by + dy, 1.6f, 1.6f, col, tz);
			}
		}
		if (kind[0] == 'c') {
			draw_line(arg[0], sx + 8, top + h * 0.56f, 0.33f, white, tz, sw - 12);
			draw_line(arg[1], sx + 8, top + h * 0.56f + 11, 0.45f, white, tz, sw - 12);
		}
		return;
	}
	if (!strcmp(kind, "page")) {   /* a page being read (held up close, as a video) */
		draw_phone_page(arg[0], sx, top, sw, sy + sh, tz);
		return;
	}
	if (!strcmp(kind, "video")) {   /* a video playing: static */
		unsigned seed = now_ms() / 50u;
		for (int i = 0; i < 2600; ++i) {   /* fine grain, as the game's */
			seed = seed * 1103515245u + 12345u;
			float x = sx + (float)((seed >> 8) % 1000u) / 1000.0f * sw;
			seed = seed * 1103515245u + 12345u;
			float y = top + (float)((seed >> 8) % 1000u) / 1000.0f * h;
			u8 v = (u8)(60 + (seed >> 20) % 140u);
			rect(x, y, 0.7f, 0.7f, C2D_Color32(v, v, v, 200), tz);
		}
		return;
	}
	Picture *wall = config.images[IMG_PHONE_BG][0] ? ui_image(IMG_PHONE_BG) : NULL;
	if (!strcmp(kind, "gotmail")) {
		if (wall != NULL) C2D_DrawImageAt(wall->image, sx, top, z + 0.001f, NULL, sw / (float)wall->width, h / (float)wall->height);
		rect(sx + 3, top + h * 0.3f, sw - 6, h * 0.36f, white, tz - 0.001f);
		const char *got = "You've got mail.";
		float w = phone_text_width(got, 0.36f);
		Picture *icon = config.images[IMG_PHONE_MAIL_ICON][0] ? ui_image(IMG_PHONE_MAIL_ICON) : NULL;
		if (icon != NULL) C2D_DrawImageAt(icon->image, cx - 6, top + h * 0.34f, tz, NULL, 12.0f / icon->width, 8.0f / icon->height);
		draw_line(got, cx - w / 2, top + h * 0.47f, 0.36f, red, tz, sw);
		return;
	}
	/* the rest: a blue title strip and a white sheet, as the game's mail screens */
	const char *title = !strcmp(kind, "address") ? "Address book" : !strcmp(kind, "outgoing") ? "Outgoing" : "Receive mail";
	rect(sx, top, sw, 11, head, tz - 0.001f);
	draw_line(title, sx + 4, top, 0.32f, white, tz, sw - 6);
	rect(sx, top + 11, sw, h - 11, white, z + 0.001f);
	float y = top + 13;
	if (!strcmp(kind, "address")) {   /* NAMES (| between), SELECTED, POPUP (Call / Mail) */
		int selected = atoi(arg[1]), row = 0;
		const char *p = arg[0];
		while (*p && y < top + h - 9) {
			const char *end = strchr(p, '|');
			char name[64];
			size_t length = end ? (size_t)(end - p) : strlen(p);
			snprintf(name, sizeof(name), "%.*s", (int)(length < sizeof(name) ? length : sizeof(name) - 1), p);
			if (row == selected) rect(sx + 1, y, sw - 2, 10, C2D_Color32(250, 160, 120, 255), tz - 0.0005f);
			draw_line(name, sx + 4, y, 0.32f, ink, tz, sw - 8);
			y += 10;
			++row;
			if (!end) break;
			p = end + 1;
		}
		if (arg[2][0]) {   /* the small menu over the list */
			float py = top + h * 0.45f;
			rect(sx + 6, py, sw - 12, h * 0.4f, C2D_Color32(230, 90, 60, 255), tz + 0.001f);
			rect(sx + 7, py + 1, sw - 14, h * 0.4f - 2, white, tz + 0.002f);
			char line[48];
			snprintf(line, sizeof(line), "> %s", arg[2]);
			draw_line(line, sx + 10, py + 2, 0.32f, red, tz + 0.003f, sw - 16);
		}
		return;
	}
	int k = phone_mail_count();   /* mail / attach / outgoing: the newest mail */
	if (k < 1) return;
	if (!strcmp(kind, "outgoing")) {
		char line[GS_STR_LEN + 8];
		draw_line(phone_field(k, 'f'), sx + 4, y, 0.32f, ink, tz, sw - 8);
		snprintf(line, sizeof(line), "%s", phone_field(k, 's'));
		draw_line(line, sx + 4, y + 10, 0.32f, ink, tz, sw - 8);
		static char body[PHONE_BODY_MAX];
		phone_body(k, body, sizeof(body));
		draw_wrapped(body, sx + 4, y + 21, sw - 8, 0.3f, ink, tz);
		return;
	}
	if (arg[0][0]) draw_line(arg[0], sx + 4, y, 0.32f, ink, tz, sw - 8);   /* when it came */
	draw_line(phone_field(k, 'f'), sx + 4, y + 10, 0.32f, ink, tz, sw - 8);
	if (!strcmp(kind, "attach")) {
		float by = y + 24;
		rect(sx + 5, by, sw - 10, h * 0.4f, C2D_Color32(230, 90, 60, 255), tz - 0.0005f);
		rect(sx + 6, by + 1, sw - 12, h * 0.4f - 2, white, tz - 0.0004f);
		draw_line("> Attachments", sx + 9, by + 2, 0.3f, red, tz, sw - 16);
	} else {
		rect(sx + 3, y + 21, sw - 6, 0.6f, dim, tz);
		static char body[PHONE_BODY_MAX];
		phone_body(k, body, sizeof(body));
		char *mark = strstr(body, "[Attachment]");   /* the attachment is a separate screen */
		if (mark) *mark = '\0';
		draw_wrapped(body, sx + 4, y + 23, sw - 8, 0.3f, ink, tz);
	}
}

static void draw_phone_at(int blank)
{
	{   /* the status plate ("phone date IMG"): top left while the phone is up, fading with it */
		const char *date = gs_variable_text(&state, "_phdate");
		/* shown while the player uses the phone, or while the story has something on its screen
		   (not on a dark one, as during the opening call) */
		const char *scr = gs_variable_text(&state, "_phscr");
		int on_screen = !blank || (scr != NULL && scr[0] && strncmp(scr, "dark", 4) != 0);
		(void)date;
		/* with "phone plate on" the scene draws it already */
		Picture *plate = on_screen && !gs_variable_number(&state, "_phplate") ? date_plate_picture() : NULL;
		if (plate != NULL) {
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, phone_anim);
			C2D_DrawImageAt(plate->image, (float)SCENE_X + (float)config.num[NUM_PHONE_DATE_X],
				(float)config.num[NUM_PHONE_DATE_Y], Z_OVERLAY, &tint, 1.0f, 1.0f);
		}
	}
	const u32 frame = C2D_Color32(34, 36, 42, 255), edge = C2D_Color32(70, 74, 84, 255);
	const u32 screen = C2D_Color32(14, 20, 26, 255), bar = C2D_Color32(28, 44, 56, 255);
	const u32 text = C2D_Color32(225, 232, 236, 255), dim = C2D_Color32(140, 156, 165, 255);
	const u32 accent = theme_accent(), unread = C2D_Color32(90, 190, 255, 255);
	float shake = 0.0f;
	if (phone_mode == PHONE_CALL && fmodf(phone_clock, 1.2f) < 0.6f) {
		shake = sinf(phone_clock * 60.0f) * 2.0f;   /* ringing: the phone buzzes */
	}
	const int *n = config.num;
	float slide = 1.0f - phone_anim;
	slide = slide * slide * 260.0f;   /* slides up from below the screen */
	/* in use: the scene dimmed behind it (not with the game's own phone: it keeps the scene) */
	if (!blank && !(config.images[IMG_PHONE][0] && n[NUM_PHONE_SCREEN_W] > 0))
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)(120 * phone_anim)), Z_OVERLAY - 0.02f);
	float sx, sy, sw, sh;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin != NULL) {
		/* the game's own phone: scaled so its screen is 200 high, the screen near the top (the
		   rest of the phone, a keypad, may go off the bottom) */
		float size = (float)n[NUM_PHONE_SIZE], top = (float)n[NUM_PHONE_Y] + slide;
		float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
		const char *screen_kind = gs_variable_text(&state, "_phscr");
		if (blank && screen_kind != NULL && (!strncmp(screen_kind, "video", 5) || !strncmp(screen_kind, "page", 4))) {
			/* a video on it: held up close, the screen filling the view, the scene in a white haze */
			rect(0, 0, TOP_W, TOP_H, C2D_Color32(235, 235, 235, (u8)(210 * phone_anim)), Z_BOX - 0.05f);
			size = TOP_H * 1.12f;
			top = -TOP_H * 0.04f + slide;
			centre = TOP_W * 0.43f;
		}
		float k = size / (float)n[NUM_PHONE_SCREEN_H];
		float px = centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k + shake;
		float py = top - (float)n[NUM_PHONE_SCREEN_Y] * k;
		/* behind the text box, over the characters, as in the game (its screen stays above the
		   box; the keypad goes under it) */
		C2D_DrawImageAt(skin->image, px, py, Z_BOX - 0.04f, NULL, k, k);
		sx = px + (float)n[NUM_PHONE_SCREEN_X] * k + 1.0f;   /* inside the screen's own edge */
		sy = top + 1.0f;
		sw = (float)n[NUM_PHONE_SCREEN_W] * k - 2.0f;
		sh = size - 2.0f;
		if (blank) {   /* shown, not in use: what the story puts on its screen ("phone screen") */
			draw_phone_screen(sx, sy, sw, sh);
			return;
		}
	} else {
		const float w = 172.0f, h = 234.0f, x = (TOP_W - w) / 2.0f + shake, y = 3.0f + slide;
		rect(x - 1, y - 1, w + 2, h + 2, edge, Z_OVERLAY - 0.01f);
		rect(x, y, w, h, frame, Z_OVERLAY);
		rect(x + w / 2 - 16, y + 7, 32, 3, edge, Z_OVERLAY + 0.01f);   /* the speaker */
		rect(x + w / 2 - 12, y + h - 13, 24, 9, edge, Z_OVERLAY + 0.01f);   /* the button */
		sx = x + 7;
		sy = y + 18;
		sw = w - 14;
		sh = h - 34;
		if (blank) {
			rect(sx, sy, sw, sh, C2D_Color32(6, 8, 10, 255), Z_OVERLAY + 0.01f);
			return;
		}
	}
	/* the game's own screen graphics, when it has them: a status bar, a wallpaper, the inbox's
	   title strip and a sheet for reading mail (phone_bar_img, _bg_img, _title_img, _paper_img) */
	Picture *bar_img = skin && config.images[IMG_PHONE_BAR][0] ? get_picture("ui", config.images[IMG_PHONE_BAR]) : NULL;
	Picture *bg_img = skin && config.images[IMG_PHONE_BG][0] ? get_picture("ui", config.images[IMG_PHONE_BG]) : NULL;
	Picture *title_img = skin && config.images[IMG_PHONE_TITLE][0] ? get_picture("ui", config.images[IMG_PHONE_TITLE]) : NULL;
	Picture *paper_img = skin && config.images[IMG_PHONE_PAPER][0] ? get_picture("ui", config.images[IMG_PHONE_PAPER]) : NULL;
	if (bar_img != NULL) {
		float hb = sw * (float)bar_img->height / (float)bar_img->width;
		C2D_DrawImageAt(bar_img->image, sx, sy, Z_OVERLAY + 0.02f, NULL, sw / (float)bar_img->width,
			hb / (float)bar_img->height);
		Picture *icon = config.images[IMG_PHONE_MAIL_ICON][0] ? ui_image(IMG_PHONE_MAIL_ICON) : NULL;
		if (icon != NULL && phone_unread() > 0) {   /* unread mail: an envelope left of the battery */
			float ih = hb * 0.62f, iw = ih * (float)icon->width / (float)icon->height;
			C2D_DrawImageAt(icon->image, sx + sw * 0.74f - iw, sy + (hb - ih) / 2, Z_OVERLAY + 0.03f, NULL,
				iw / (float)icon->width, ih / (float)icon->height);
		}
		sy += hb;
		sh -= hb;
	}
	if (bg_img != NULL) {
		C2D_DrawImageAt(bg_img->image, sx, sy, Z_OVERLAY + 0.01f, NULL, sw / (float)bg_img->width,
			sh / (float)bg_img->height);
	} else {
		rect(sx, sy, sw, sh, screen, Z_OVERLAY + 0.01f);
	}
	float head = 14.0f;   /* the header's height (the inbox's title strip may be taller) */
	if (title_img != NULL && phone_mode == PHONE_LIST) {
		head = sw * (float)title_img->height / (float)title_img->width;
		C2D_DrawImageAt(title_img->image, sx, sy, Z_OVERLAY + 0.02f, NULL, sw / (float)title_img->width,
			head / (float)title_img->height);
	} else if ((bg_img == NULL || phone_mode != PHONE_LIST) && phone_mode != PHONE_MENU) {
		rect(sx, sy, sw, 14, bar, Z_OVERLAY + 0.02f);
	}
	const float tz = Z_OVERLAY_TEXT;
	int count = phone_mail_count();

	if (phone_mode == PHONE_MENU) {   /* the game's menu icons, 2 x 2; the cursor's one lit */
		Picture *icons = ui_image(IMG_PHONE_MENU);
		if (icons != NULL) {
			float size = fminf(sw * 0.3f, sh * 0.28f);
			for (int i = 0; i < 4; ++i) {
				float cx = sx + sw * (i % 2 ? 0.7f : 0.3f), cy = sy + sh * (i / 2 ? 0.66f : 0.36f);
				draw_grid_cell(icons, 4, 2, i, i == phone_menu_cursor, cx - size / 2, cy - size / 2,
					size, size, tz);
				hot_add(cx - size / 2, cy - size / 2, size, size, &phone_menu_cursor, i);
			}
		}
		draw_line(PHONE_HINT("A open   B close"), sx + 6, sy + sh - 13, 0.33f, dim, tz, sw - 12);
		return;
	}

	if (phone_mode == PHONE_CALL) {
		draw_line("Incoming call", sx + 4, sy + 1, 0.36f, dim, tz, sw - 8);
		float scale = 0.62f, width = phone_text_width(phone_caller, scale);
		if (width > sw - 10) { scale *= (sw - 10) / width; width = sw - 10; }
		draw_line(phone_caller, sx + (sw - width) / 2, sy + 52, scale, text, tz, sw - 10);
		if (fmodf(phone_clock, 1.2f) < 0.6f) {
			draw_line("((( ringing )))", sx + 40, sy + 84, 0.4f, accent, tz, sw - 20);
		}
		if (phone_ring_total > 0.0f) {   /* how long it keeps ringing */
			float left = phone_ring_left / phone_ring_total;
			rect(sx + 10, sy + 108, (sw - 20) * (left > 0 ? left : 0), 3, accent, tz);
		}
		const char *labels[2] = {reader_active() ? "Answer" : HINT("A Answer"), reader_active() ? "Ignore" : HINT("B Ignore")};
		const u32 colors[2] = {C2D_Color32(40, 150, 80, 255), C2D_Color32(170, 50, 50, 255)};
		for (int i = 0; i < 2; ++i) {
			float bx = sx + 6 + (float)i * (sw / 2), bw = sw / 2 - 12, by = sy + sh - 44;
			if (phone_choice == i) rect(bx - 2, by - 2, bw + 4, 30, text, tz - 0.005f);
			rect(bx, by, bw, 26, colors[i], tz - 0.004f);
			draw_line(labels[i], bx + 6, by + 6, 0.4f, text, tz, bw - 12);
			hot_add(bx, by, bw, 26, &phone_choice, i);
		}
		return;
	}

	if (phone_mode == PHONE_DMAIL) {
		draw_line("TO THE PAST", sx + 4, sy + 1, 0.38f, C2D_Color32(255, 110, 110, 255), tz, sw - 8);
		draw_line("Send to the past:", sx + 6, sy + 20, 0.38f, dim, tz, sw - 12);
		float row_y = sy + 38;
		for (int i = 0; i < phone_dmail_count; ++i, row_y += 30) {
			if (i == phone_choice) rect(sx + 3, row_y - 2, sw - 6, 28, C2D_Color32(80, 40, 46, 255), tz - 0.005f);
			draw_wrapped(phone_dmail[i], sx + 7, row_y, sw - 14, 0.36f, i == phone_choice ? text : dim, tz);
			hot_add(sx + 3, row_y - 2, sw - 6, 28, &phone_choice, i);
		}
		draw_line(PHONE_HINT("A send   B don't send"), sx + 6, sy + sh - 14, 0.34f, dim, tz, sw - 12);
		return;
	}

	if (phone_mode == PHONE_READ && phone_reading >= 1 && phone_reading <= count) {
		int k = phone_reading;
		static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
		char words[PHONE_MAX_WORDS][GS_NAME_LEN];
		phone_body(k, body, sizeof(body));
		int word_count = phone_parse_body(body, plain, sizeof(plain), words);
		const char *reply_var = phone_field(k, 'v'), *sent = phone_field(k, 'a');
		draw_line("Mail", sx + 4, sy + 1, 0.36f, dim, tz, sw - 8);
		/* the sheet reaches the hint line, or the reply words when there are some */
		int replying = reply_var[0] != '\0' && word_count > 0 && sent[0] == '\0';
		int word_rows = 1;   /* rows the reply words take (as they are laid out below) */
		if (replying) {
			float cx = sx + 5;
			for (int i = 0; i < word_count; ++i) {
				float cw = phone_text_width(words[i], 0.34f) + 8;
				if (cx + cw > sx + sw - 4) { cx = sx + 5; ++word_rows; }
				cx += cw + 4;
			}
		}
		/* words that would take more than one row: one at a time, < word >, so the body keeps
		   the room (the small phones of the games' own skins) */
		int word_chip = word_rows > 1;
		if (word_chip) word_rows = 1;
		/* the chip stands where the hint was (its arrows say Left/Right) */
		float base = sy + sh - (replying ? (word_chip ? 16.0f : 16.0f + 15.0f * word_rows)
			: sent[0] != '\0' ? 30.0f : 16.0f);
		const float body_top = 44.0f;   /* below From, the subject and the rule */
		u32 ink = text, ink_head = accent;
		if (paper_img != NULL) {   /* the mail on the game's white sheet, in dark ink */
			C2D_DrawImageAt(paper_img->image, sx + 2, sy + 15, Z_OVERLAY + 0.02f, NULL,
				(sw - 4) / (float)paper_img->width, (base - sy - 18) / (float)paper_img->height);
			ink = C2D_Color32(30, 30, 40, 255);
			ink_head = C2D_Color32(30, 70, 150, 255);
		}
		char header[GS_STR_LEN + 8];
		/* a sent mail's sender field already says "To: ..." */
		snprintf(header, sizeof(header), strncmp(phone_field(k, 'f'), "To: ", 4) ? "From: %s" : "%s", phone_field(k, 'f'));
		draw_line(header, sx + 7, sy + 17, 0.35f, ink_head, tz, sw - 14);
		draw_line(phone_field(k, 's'), sx + 7, sy + 28, 0.35f, ink, tz, sw - 14);
		rect(sx + 6, sy + 41, sw - 12, 1, paper_img ? C2D_Color32(170, 170, 180, 255) : C2D_Color32(60, 80, 92, 255), tz);
		{   /* the body, wrapped, from phone_scroll on, as many lines as the sheet holds; the
			   reply words ([[word]]) in blue as in the game */
			const float scale = 0.34f, line_h = 11.0f, width = sw - 14;
			const u32 word_ink = C2D_Color32(40, 90, 200, 255);
			int shown_lines = (int)((base - 4 - (sy + body_top)) / line_h);
			if (shown_lines < 1) shown_lines = 1;
			static char marked[PHONE_BODY_MAX];
			size_t mlen = 0;   /* the body with [[ and ]] as single bytes 1 and 2 */
			for (const char *b = body; *b && mlen + 1 < sizeof(marked); ++b) {
				if (b[0] == '[' && b[1] == '[') { marked[mlen++] = 1; ++b; }
				else if (b[0] == ']' && b[1] == ']') { marked[mlen++] = 2; ++b; }
				else marked[mlen++] = *b;
			}
			marked[mlen] = '\0';
			int line = 0, in_word = 0;
			const char *p = marked;
			while (*p) {
				/* one line: as many words as fit (a word too long for a line is cut) */
				char row[512], bare[512];
				size_t len = 0, blen = 0, good = 0;
				const char *q = p, *good_end = p;
				while (*q && *q != '\n' && len + 1 < sizeof(row)) {
					char ch = *q++;
					row[len++] = ch;
					if (ch != 1 && ch != 2) bare[blen++] = ch;
					bare[blen] = '\0';
					if (blen > 0 && phone_text_width(bare, scale) > width) { --q; --len; break; }
					if (*q == ' ' || *q == '\0' || *q == '\n') { good = len; good_end = q; }
				}
				if (*q && *q != '\n' && good > 0) { len = good; q = good_end; }
				if (len == 0 && *q && *q != '\n') { row[0] = *q++; len = 1; }   /* never stuck */
				row[len] = '\0';
				int visible_row = line >= phone_scroll && line < phone_scroll + shown_lines;
				float x = sx + 7, y = sy + body_top + (line - phone_scroll) * line_h;
				char piece[512];
				size_t plen = 0;
				for (size_t c = 0; c <= len; ++c) {   /* pieces between the word marks */
					char ch = row[c];
					if (ch == 1 || ch == 2 || ch == '\0') {
						piece[plen] = '\0';
						if (plen > 0 && visible_row) {
							draw_line(piece, x, y, scale, in_word ? word_ink : ink, tz, width);
							if (in_word) rect(x, y + 9.5f, phone_text_width(piece, scale), 0.6f, word_ink, tz);
						}
						if (plen > 0) x += phone_text_width(piece, scale);
						plen = 0;
						if (ch == 1) in_word = 1;
						if (ch == 2) in_word = 0;
					} else if (plen + 1 < sizeof(piece)) {
						piece[plen++] = ch;
					}
				}
				++line;
				while (*q == ' ') ++q;
				if (*q == '\n') ++q;
				p = q;
			}
			phone_body_lines = line;
			phone_body_shown = shown_lines;
			if (line > shown_lines) {   /* more above / below: a small bar at the right */
				float track = base - 4 - (sy + body_top), bar = track * shown_lines / line;
				rect(sx + sw - 4, sy + body_top + track * phone_scroll / line, 2, bar, C2D_Color32(120, 130, 150, 255), tz);
			}
		}
		if (reply_var[0] != '\0' && word_count > 0 && sent[0] == '\0') {
			float cx = sx + 5, cy = base + 1;   /* one row of words above the hint */
			if (word_chip) {
				cy = sy + sh - 15;
				char chip[GS_NAME_LEN + 16];
				snprintf(chip, sizeof(chip), "< %s >", words[phone_word]);
				float cw = fminf(phone_text_width(chip, 0.34f) + 8, sw - 10);
				rect(sx + (sw - cw) / 2, cy, cw, 13, C2D_Color32(40, 120, 200, 255), tz - 0.005f);
				draw_line(chip, sx + (sw - cw) / 2 + 4, cy + 1, 0.34f, text, tz, cw - 4);
				hot_add(sx + (sw - cw) / 2, cy, cw, 13, &phone_word, phone_word);
			}
			for (int i = 0; i < word_count && !word_chip; ++i) {
				float cw = phone_text_width(words[i], 0.34f) + 8;
				if (cx + cw > sx + sw - 4) { cx = sx + 5; cy += 15; }
				rect(cx, cy, cw, 13, i == phone_word ? C2D_Color32(40, 120, 200, 255)
					: C2D_Color32(30, 50, 66, 255), tz - 0.005f);
				draw_line(words[i], cx + 4, cy + 1, 0.34f, i == phone_word ? text : unread, tz, cw);
				hot_add(cx, cy, cw, 13, &phone_word, i);
				cx += cw + 4;
			}
			if (!word_chip) draw_line(PHONE_HINT("Left/Right word  A reply"), sx + 5, sy + sh - 13, 0.31f, dim, tz,
				sw - 10);
		} else {
			if (sent[0] != '\0') {
				char line[GS_STR_LEN];
				snprintf(line, sizeof(line), "Replied: %s", sent);
				draw_line(line, sx + 5, base + 1, 0.34f, unread, tz, sw - 10);
			}
			draw_line(PHONE_HINT("B back"), sx + 5, sy + sh - 13, 0.31f, dim, tz, sw - 10);
		}
		return;
	}

	/* the inbox */
	if (phone_note_left > 0.0f) {
		rect(sx + 4, sy + sh - 32, sw - 8, 15, C2D_Color32(30, 70, 40, 255), tz - 0.005f);
		draw_line(phone_note, sx + 8, sy + sh - 31, 0.34f, C2D_Color32(220, 255, 220, 255), tz, sw - 16);
	}
	char title[32];
	int unread_count = phone_unread();
	if (title_img != NULL) {   /* the strip is the title: the count goes small, at its right */
		snprintf(title, sizeof(title), unread_count ? "%d new" : "", unread_count);
		draw_line(title, sx + sw - 4 - phone_text_width(title, 0.34f), sy + head - 12, 0.34f, text, tz, sw - 8);
	} else {
		snprintf(title, sizeof(title), unread_count ? "Inbox (%d new)" : "Inbox", unread_count);
		draw_line(title, sx + 4, sy + 1, 0.36f, text, tz, sw - 8);
	}
	if (count == 0) {
		draw_line("No mail", sx + sw / 2.0f - 18.0f, sy + sh / 2.0f - 8.0f, 0.42f, dim, tz, sw - 8);
	}
	const int visible = (int)((sh - head - 18.0f) / 33.0f);
	int at = count - 1 - phone_cursor;   /* the cursor's row, newest mail at the top */
	int scroll = at >= visible ? at - visible + 1 : 0;
	float row_y = sy + head + 3;
	for (int row = 0; row < visible; ++row) {
		int index = count - 1 - (scroll + row);   /* 0-based mail index */
		if (index < 0) break;
		int k = index + 1;
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", k);
		int is_new = gs_variable_number(&state, name) == 0;
		if (index == phone_cursor) {
			rect(sx + 2, row_y - 1, sw - 4, 31, bg_img != NULL ? C2D_Color32(70, 110, 190, 200)
				: C2D_Color32(36, 62, 80, 255), tz - 0.005f);
			rect(sx + 2, row_y - 1, 2, 31, C2D_Color32(235, 245, 255, 255), tz);   /* the cursor's edge */
		} else if (bg_img != NULL) {
			rect(sx + 2, row_y - 1, sw - 4, 31, C2D_Color32(10, 20, 50, 140), tz - 0.006f);
		}
		if (is_new) rect(sx + 5, row_y + 5, 5, 5, unread, tz);
		draw_line(phone_field(k, 'f'), sx + 14, row_y + 1, 0.37f, is_new ? text : dim, tz, sw - 20);
		draw_line(phone_field(k, 's'), sx + 14, row_y + 14, 0.33f, dim, tz, sw - 20);
		hot_add(sx + 2, row_y - 1, sw - 4, 31, &phone_cursor, index);
		row_y += 33;
	}
	draw_line(PHONE_HINT("A read   B close"), sx + 6, sy + sh - 13, 0.33f, dim, tz, sw - 12);
}

/* A notice when mail arrives, and the unread count while playing. */
static void draw_phone_status(void)
{
	if (phone_toast_left > 0.0f) {
		float alpha = phone_toast_left < 0.5f ? phone_toast_left / 0.5f : 1.0f;
		float width = phone_text_width(phone_toast, 0.42f) + 14;
		rect((TOP_W - width) / 2, 6, width, 18, C2D_Color32(20, 40, 60, (u8)(220 * alpha)), Z_HEADER);
		draw_line(phone_toast, (TOP_W - width) / 2 + 7, 8, 0.42f,
			C2D_Color32(220, 240, 255, (u8)(255 * alpha)), Z_HEADER_TEXT, width);
	}
	if (phone_note_left > 0.0f) {
		float width = phone_text_width(phone_note, 0.42f) + 14;
		rect((TOP_W - width) / 2, 26, width, 18, C2D_Color32(30, 60, 30, 220), Z_HEADER);
		draw_line(phone_note, (TOP_W - width) / 2 + 7, 28, 0.42f, C2D_Color32(220, 255, 220, 255),
			Z_HEADER_TEXT, width);
	}
	int unread = phone_unread();
	/* a game with its own phone (phone_img) says so with the "New mail" notice only */
	if (unread > 0 && (waiting == PLAY_TEXT || waiting == PLAY_MENU) && !config.images[IMG_PHONE][0]) {
		char badge[32];
		snprintf(badge, sizeof(badge), HINT("Mail %d (Right)"), unread);   /* D-pad right opens the phone */
		rect(4, 4, phone_text_width(badge, 0.4f) + 10, 16, C2D_Color32(20, 80, 140, 220), Z_HEADER);
		draw_line(badge, 9, 6, 0.4f, C2D_Color32(235, 245, 255, 255), Z_HEADER_TEXT, 0.0f);
	}
}

static void draw_title_menu(void)
{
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

static void draw_top(C3D_RenderTarget *target)
{
	++frame_counter;
	hot_count = 0;
	C2D_TargetClear(target, C2D_Color32(0, 0, 0, 255));
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);

	if (mode == MODE_SELECT || mode == MODE_ERROR) {
		draw_line("3DVN", 20, 20, 0.7f, COLOR_ACCENT, Z_TEXT, 0.0f);
		if (mode == MODE_ERROR) {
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
	if (waiting == PLAY_PHONE) {
		draw_scene();
		/* the game's own phone leaves the line on screen under it (as the game does) */
		if (phone_prev_wait == PLAY_TEXT && config.images[IMG_PHONE][0] && !phone_by_script
			&& !ui_hidden && !bottom_text_active()) {
			draw_textbox();
		}
		draw_phone();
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
		draw_game_menu();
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
	if (panel == PANEL_NONE) {
		draw_phone_shown();
		draw_phone_status();
	}
	if (panel == PANEL_NONE && !ui_hidden && shown_box_frame == frame_counter && shown_box_w > 0.0f) {
		draw_mode_badges();   /* with the text box */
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
#define PHONE_ACTION 9   /* Reader: the player looks at the phone (as D-pad right) */
static int phone_page_buttons(Button *out, int *actions);
static int phone_mail_count(void);
/* the player may open the phone: once a mail came, or any time in a game with its own phone */
static int phone_available(void)
{
	return phone_mail_count() > 0 || config.images[IMG_PHONE][0] != '\0';
}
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
	static const char *labels[] = {">> Skip", "Auto", "Log", "Guide", "Phone", "Menu"};
	static const int does[] = {SKIP_ACTION, AUTO_BUTTON, 1, 5, PHONE_ACTION, 0};
	int count = 0;
	for (int i = 0; i < 6; ++i) {
		if (does[i] == 5 && guide_file[0] == '\0') continue;   /* a game without a guide */
		if (does[i] == PHONE_ACTION && !phone_available()) continue;   /* no phone (yet) */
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
	draw_line(button->label, button->x + 12, button->y + button->h / 2.0f - 9.0f, 0.55f,
		selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT, button->w - 24);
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
			selected ? theme_accent() : theme_item(), Z_BOX + 0.01f);
		if (!selected) {
			/* Light tint and outline so the buttons read as tappable in any theme. */
			const u32 tint = C2D_Color32(255, 255, 255, 22), edge = C2D_Color32(255, 255, 255, 70);
			rect(b->x, b->y, b->w, b->h, tint, Z_BOX + 0.015f);
			rect(b->x, b->y, b->w, 1.0f, edge, Z_BOX + 0.016f);
			rect(b->x, b->y + b->h - 1.0f, b->w, 1.0f, edge, Z_BOX + 0.016f);
			rect(b->x, b->y, 1.0f, b->h, edge, Z_BOX + 0.016f);
			rect(b->x + b->w - 1.0f, b->y, 1.0f, b->h, edge, Z_BOX + 0.016f);
		}
		float scale = fminf(0.5f, b->h / 44.0f);
		draw_line(b->label, b->x + 10.0f, b->y + (b->h - 30.0f * scale) / 2.0f, scale,
			selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT, b->w - 20.0f);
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

static void draw_slot_list(void)
{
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

static void draw_quit_confirm(void)
{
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
static void list_nav_grid(int *cursor, int count, u32 keys)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	int columns = lower_screen_shown && count > 6 ? 2 : 1;   /* PC / PSP: the grid is what is seen */
#else
	int columns = 1;   /* 3DS, Wii U: the main screen shows these as a vertical list */
#endif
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

static int touch_list_buttons(Button *out, const char *const *labels, int count, const char *extra)
{
	const float top = 34.0f, gap = 5.0f;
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
			selected ? theme_accent() : theme_item(), Z_BOX);
		if (!selected) {
			const u32 tint = C2D_Color32(255, 255, 255, 22), edge = C2D_Color32(255, 255, 255, 70);
			rect(b->x, b->y, b->w, b->h, tint, Z_BOX + 0.005f);
			rect(b->x, b->y, b->w, 1.0f, edge, Z_BOX + 0.006f);
			rect(b->x, b->y + b->h - 1.0f, b->w, 1.0f, edge, Z_BOX + 0.006f);
		}
		float scale = lower_h() > 240.0f ? fminf(0.66f, b->h / 44.0f) : fminf(0.55f, b->h / 42.0f);
		draw_line(b->label, b->x + 12.0f, b->y + (b->h - 30.0f * scale) / 2.0f, scale,
			selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_TEXT, b->w - 24.0f);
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
	int fit = (int)((LIST_EXTRA_Y - 8.0f - 34.0f + 5.0f) / 35.0f);   /* rows of 30 px and more */
	return fit < 6 ? 6 : fit > SAVE_SLOTS ? SAVE_SLOTS : fit;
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

static void draw_slot_panel(void)
{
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
		draw_line("Back", 32, LIST_EXTRA_Y + 6, 0.5f, theme_text(), Z_TEXT, 0.0f);
	} else {
		draw_line(HINT("B back"), x + 14, 224, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
	}
}

static void draw_endings_top(void)
{
	draw_backdrop(IMG_MENU_BG, 235);
	rect(SCENE_X + 20.0f, 0, 360.0f, TOP_H, theme_panel(225), Z_OVERLAY - 0.01f);   /* calm behind the list */
	draw_endings_list(SCENE_X + 30.0f, 340.0f, 0);
}

static void draw_guide(void)
{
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
	draw_line("Back", W - 72, GUIDE_BOTTOM + 9, 0.45f, theme_text(), Z_TEXT + 0.04f, 0.0f);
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

static void guide_input(u32 down, u32 repeat)
{
	const float line_h = GUIDE_LINE_H, page = GUIDE_BOTTOM - GUIDE_TOP - line_h;
	u32 held = hidKeysHeld();
	touchPosition touch;
	if (down & (KEY_B | KEY_X)) {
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
		if (touch.py >= GUIDE_BOTTOM && touch.px >= BOTTOM_W - 90) {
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

static void endings_input(u32 down, u32 repeat)
{
	int last_top = ending_count > ENDING_ROWS ? ending_count - ENDING_ROWS : 0;
	touchPosition touch;
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if ((repeat & KEY_DUP) && ending_top > 0) --ending_top;
	if ((repeat & KEY_DDOWN) && ending_top < last_top) ++ending_top;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		if (touch.py >= LIST_EXTRA_Y && touch.py < LIST_EXTRA_Y + 34.0f) {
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
			if (data != NULL && write_local(local_path, data, item->remote_size) == 0) ++pulled;
			else ++failed;
			free(data);
		} else if (push) {
			size_t size = 0;
			unsigned char *local = read_local(local_path, &size);
			unsigned char *data = local ? portable_save(local, size) : NULL;
			if (data != NULL && ftp_put(&ftp, remote_path, data, size) == 0) ++pushed;
			else ++failed;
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

static void draw_sync_top(void)
{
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
			if (remote != NULL) ftp_retire(&ftp, path);   /* kept as .bak on the server */
			free(remote);
			continue;
		}
		if (slot == RESUME_SLOT) {
			/* uploaded when just written here (where the player really was last, whatever the
			   clocks say) or newer; never downloaded by itself: Continue asks */
			if (local != NULL && here > 0 && (remote == NULL || job->resume_written || here > there)
				&& !(remote != NULL && remote_size == local_size && !memcmp(remote, local, local_size))) {
				unsigned char *data = portable_save(local, local_size);
				if (data != NULL && ftp_put(&ftp, path, data, local_size) == 0) job->pushed++;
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
	unsigned char *remote;
	size_t remote_size;
} ResumeCheck;

static ResumeCheck *resume_check;
static Thread resume_thread;
static volatile int resume_check_done;
static unsigned char *continue_remote;   /* the server's resume, while the player chooses */
static size_t continue_remote_size;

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
		free(job);
		return;
	}
	char path[200];
	save_path(RESUME_SLOT, path, sizeof(path));
	size_t local_size = 0;
	unsigned char *local = read_local(path, &local_size);
	long long here = save_data_time(local, local_size);
	long long there = save_data_time(job->remote, job->remote_size);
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
	C2D_TargetClear(target, config.has_bg ? rgb_color(config.bg, 255) : C2D_Color32(17, 29, 34, 255));
	C2D_SceneBegin(target);
	C2D_TextBufClear(text_buf);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	const u32 white = C2D_Color32(235, 235, 235, 255);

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
			rect(14, y, BOTTOM_W - 28, pitch - 4.0f,
				selected ? COLOR_ACCENT : C2D_Color32(40, 62, 66, 255), Z_BOX);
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
		draw_endings_list(0.0f, BOTTOM_W, 1);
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
	if (waiting == PLAY_PHONE && reader_active()) {
		Button buttons[6];
		int actions[6];
		int count = phone_page_buttons(buttons, actions);
		for (int i = 0; i < count; ++i) {
			draw_panel(IMG_ITEM, buttons[i].x, buttons[i].y, buttons[i].w, buttons[i].h, theme_item(), Z_TEXT - 0.01f);
			float lw = phone_text_width(buttons[i].label, 0.5f);
			draw_line(buttons[i].label, buttons[i].x + (buttons[i].w - fminf(lw, buttons[i].w - 8.0f)) / 2.0f,
				buttons[i].y + buttons[i].h / 2.0f - 9.0f, 0.5f, theme_text(), Z_TEXT, buttons[i].w - 8.0f);
		}
		draw_line(phone_mode == PHONE_READ ? (phone_can_reply() ? "Tap a highlighted word to reply" : "")
			: phone_mode == PHONE_LIST ? "Tap a mail to read it" : phone_mode == PHONE_MENU ? "Tap an icon"
			: "", 14, 66, 0.42f, C2D_Color32(140, 156, 165, 255), Z_TEXT, BOTTOM_W - 28);
		return;
	}
	if (waiting == PLAY_PHONE) {
		draw_line("Phone", 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		draw_line(phone_mode == PHONE_CALL ? HINT("A answer   B ignore")
			: phone_mode == PHONE_DMAIL ? HINT("D-pad choose   A send   B don't send")
			: phone_mode == PHONE_READ ? HINT("Left/Right reply word   A reply   B back")
			: HINT("D-pad choose   A read   B close"), 14, 40, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
		return;
	}
	if (waiting == PLAY_GALLERY) {
		draw_line("CG Gallery", 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
		draw_line(gallery_detail ? HINT("Left/Right browse  A grid") : HINT("D-pad choose  A preview"),
			14, 40, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
		draw_line(HINT("B back / exit"), 14, 58, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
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
		for (int index = 0; index < strip_count; ++index) {
			int on = (strip_actions[index] == AUTO_BUTTON && auto_mode)
				|| (strip_actions[index] == SKIP_ACTION && reader_skip);
			draw_strip_button(&strip[index], on);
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
	} else if (which == PANEL_GLOSSARY) {
		panel_cursor = 0;
		gloss_visible_count = glossary_visible_indices(&glossary, &state, gloss_indices);
		gloss_layout_for = -1;
		gloss_detail = 0;
		gloss_scroll = 0;
	} else if (which == PANEL_OPTIONS) {
		panel_cursor = 0;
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
			int total = touch_list_buttons(buttons, labels, count, "Back");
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
		backlog_touch_input(down, hidKeysHeld());
		if (down & (KEY_B | KEY_L)) {
			close_panel();
		}
		break;
	}
	case PANEL_SAVE:
	case PANEL_LOAD: {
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
			int hit = hit_button(buttons, touch_list_buttons(buttons, labels, count, "No, keep playing"), &touch);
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


static void phone_input(u32 down, float dt)
{
	int count = phone_mail_count();
	if (phone_mode == PHONE_CALL) {
		if (phone_ring_total > 0.0f) {
			phone_ring_left -= dt;
			if (phone_ring_left <= 0.0f) {
				phone_answer(0);
				return;
			}
		}
		if (down & (KEY_DLEFT | KEY_DRIGHT)) phone_choice = !phone_choice;
		if (down & KEY_B) phone_answer(0);
		else if (down & KEY_A) phone_answer(phone_choice == 0);
		return;
	}
	if (phone_mode == PHONE_DMAIL) {
		if ((down & KEY_DDOWN) && phone_dmail_count > 0) phone_choice = (phone_choice + 1) % phone_dmail_count;
		if ((down & KEY_DUP) && phone_dmail_count > 0)
			phone_choice = (phone_choice + phone_dmail_count - 1) % phone_dmail_count;
		if (down & KEY_B) {
			gs_variable_set_number(&state, phone_var, 0);
			backlog_push("", 0, "(No D-mail sent)");
			phone_close();
		} else if ((down & KEY_A) && phone_choice < phone_dmail_count) {
			gs_variable_set_number(&state, phone_var, phone_choice + 1);
			char entry[GS_STR_LEN + 24];
			snprintf(entry, sizeof(entry), "(D-mail sent: %s)", phone_dmail[phone_choice]);
			backlog_push("", 0, entry);
			phone_sound("phone_send", 0);
			GsEvent flash;
			memset(&flash, 0, sizeof(flash));
			snprintf(flash.asset, sizeof(flash.asset), "flash");
			snprintf(flash.pos, sizeof(flash.pos), "white");
			flash.seconds = 1.2f;
			start_effect(&flash);
			phone_close();
		}
		return;
	}
	if (phone_mode == PHONE_READ) {
		static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
		char words[PHONE_MAX_WORDS][GS_NAME_LEN];
		phone_body(phone_reading, body, sizeof(body));
		int word_count = phone_parse_body(body, plain, sizeof(plain), words);
		/* up / down (or the wheel) scroll a long mail, two lines a press */
		if (down & KEY_DDOWN) phone_scroll = phone_scroll + 2 + phone_body_shown <= phone_body_lines
			? phone_scroll + 2 : (phone_body_lines > phone_body_shown ? phone_body_lines - phone_body_shown : 0);
		if (down & KEY_DUP) phone_scroll = phone_scroll > 2 ? phone_scroll - 2 : 0;
		const char *reply_var = phone_field(phone_reading, 'v');
		int can_reply = reply_var[0] != '\0' && word_count > 0 && phone_field(phone_reading, 'a')[0] == '\0';
		if (down & (KEY_B | KEY_START | KEY_SELECT)) {
			phone_mode = PHONE_LIST;
		} else if (!can_reply && (down & (KEY_DLEFT | KEY_DRIGHT))) {
			phone_mode = PHONE_LIST;
		} else if (can_reply && (down & KEY_DRIGHT)) {
			phone_word = (phone_word + 1) % word_count;
		} else if (can_reply && (down & KEY_DLEFT)) {
			phone_word = (phone_word + word_count - 1) % word_count;
		} else if (can_reply && (down & KEY_A) && phone_word < word_count) {
			char name[GS_NAME_LEN];
			char reply_var_copy[GS_NAME_LEN];
			snprintf(reply_var_copy, sizeof(reply_var_copy), "%s", reply_var);
			snprintf(name, sizeof(name), "_ph%da", phone_reading);
			gs_variable_set_text(&state, name, words[phone_word]);
			gs_variable_set_text(&state, reply_var_copy, words[phone_word]);
			{   /* the reply's own mail, when the script gave one (VAR_Nf / _Ns / _Nb for word N):
				   filed at once as the player's sent mail */
				char key[GS_NAME_LEN + 8], from[GS_STR_LEN], subject[GS_STR_LEN], text[GS_STR_LEN];
				snprintf(key, sizeof(key), "%s_%df", reply_var_copy, phone_word + 1);
				const char *f = gs_variable_text(&state, key);
				if (f != NULL) {
					snprintf(from, sizeof(from), "%s", f);
					snprintf(key, sizeof(key), "%s_%ds", reply_var_copy, phone_word + 1);
					snprintf(subject, sizeof(subject), "%s", gs_variable_text(&state, key) ? gs_variable_text(&state, key) : "");
					snprintf(key, sizeof(key), "%s_%db", reply_var_copy, phone_word + 1);
					snprintf(text, sizeof(text), "%s", gs_variable_text(&state, key) ? gs_variable_text(&state, key) : "");
					long k = gs_variable_number(&state, "_phn") + 1;
					if (k <= GS_PHONE_MAX_MAILS) {
						char field[GS_NAME_LEN];
						gs_variable_set_number(&state, "_phn", k);
						snprintf(field, sizeof(field), "_ph%ldf", k); gs_variable_set_text(&state, field, from);
						snprintf(field, sizeof(field), "_ph%lds", k); gs_variable_set_text(&state, field, subject);
						snprintf(field, sizeof(field), "_ph%ldb", k); gs_variable_set_text(&state, field, text);
						snprintf(field, sizeof(field), "_ph%ldv", k); gs_variable_set_text(&state, field, "");
						snprintf(field, sizeof(field), "_ph%ldr", k); gs_variable_set_number(&state, field, 1);
						snprintf(field, sizeof(field), "_ph%lda", k); gs_variable_set_text(&state, field, "");
					}
				}
			}
			char entry[GS_STR_LEN];
			snprintf(entry, sizeof(entry), "(Replied to %s: %s)", phone_field(phone_reading, 'f'), words[phone_word]);
			backlog_push("", 0, entry);
			snprintf(phone_note, sizeof(phone_note), "Reply sent: %s", words[phone_word]);
			phone_note_left = 2.0f;
			phone_sound("phone_send", 0);
			phone_mode = PHONE_LIST;
		}
		return;
	}
	/* the inbox: index 0 = the oldest; the list shows the newest at the top */
	if (count > 0) {
		if (down & KEY_DUP) phone_cursor = phone_cursor + 1 < count ? phone_cursor + 1 : phone_cursor;
		if (down & KEY_DDOWN) phone_cursor = phone_cursor > 0 ? phone_cursor - 1 : 0;
		if (phone_cursor >= count) phone_cursor = count - 1;
	}
	if (phone_mode == PHONE_MENU) {   /* the menu: a 2 x 2 grid of icons */
		if (down & (KEY_DLEFT | KEY_DRIGHT)) phone_menu_cursor ^= 1;
		if (down & (KEY_DUP | KEY_DDOWN)) phone_menu_cursor ^= 2;
		if (down & (KEY_B | KEY_START | KEY_SELECT)) {
			phone_close();
		} else if (down & KEY_A) {
			if (phone_menu_cursor == 0) {
				phone_mode = PHONE_LIST;
				phone_cursor = count > 0 ? count - 1 : 0;
			} else {
				snprintf(phone_note, sizeof(phone_note), "Not available");
				phone_note_left = 1.5f;
			}
		}
		return;
	}
	if (phone_via_menu && (down & (KEY_B | KEY_DLEFT))) {   /* back to the menu */
		phone_mode = PHONE_MENU;
	} else if (down & (KEY_B | KEY_START | KEY_SELECT | KEY_DLEFT | KEY_DRIGHT)) {   /* right / P again: put it away */
		phone_close();
	} else if ((down & KEY_A) && count > 0) {
		phone_reading = phone_cursor + 1;
		phone_scroll = 0;
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", phone_reading);
		gs_variable_set_number(&state, name, 1);
		phone_word = 0;
		phone_mode = PHONE_READ;
	}
}

/* The player looks at the phone (D-pad right, P, the Reader strip's Phone): its menu first
   when the game has one. */
static void player_open_phone(void)
{
	phone_via_menu = config.images[IMG_PHONE_MENU][0] && ui_image(IMG_PHONE_MENU) != NULL;
	phone_open(phone_via_menu ? PHONE_MENU : PHONE_LIST, 0);
}

/* Reader (a phone upright), the phone in use: touch buttons on the page below it instead of a
   controller's. Actions: 0 back (B), 1 close, 2 up, 3 down, 4 yes (A), 5 no (B). */
static int phone_page_buttons(Button *out, int *actions)
{
	int count = 0;
	if (phone_mode == PHONE_CALL) {
		out[count] = (Button){0, 0, 0, 0, "Answer"}; actions[count++] = 4;
		out[count] = (Button){0, 0, 0, 0, "Ignore"}; actions[count++] = 5;
	} else if (phone_mode == PHONE_DMAIL) {
		out[count] = (Button){0, 0, 0, 0, "Send"}; actions[count++] = 4;
		out[count] = (Button){0, 0, 0, 0, "Don't send"}; actions[count++] = 5;
	} else {
		if (phone_mode == PHONE_READ) {
			out[count] = (Button){0, 0, 0, 0, "Up"}; actions[count++] = 2;
			out[count] = (Button){0, 0, 0, 0, "Down"}; actions[count++] = 3;
		}
		if (phone_mode != PHONE_MENU) {
			out[count] = (Button){0, 0, 0, 0, "Back"}; actions[count++] = 0;
		}
		out[count] = (Button){0, 0, 0, 0, "Close"}; actions[count++] = 1;
	}
	const float y = 14.0f, w = (BOTTOM_W - 4.0f) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = 4.0f + (float)i * w;
		out[i].y = y;
		out[i].w = w - 4.0f;
		out[i].h = 40.0f;
	}
	return count;
}

static void handle_play_input(u32 down, u32 held, float dt)
{
	phone_clock += dt;
	{   /* the phone slides up (in use, or "phone up") and away again over a quarter second */
		float target = waiting == PLAY_PHONE || gs_variable_number(&state, "_phup") ? 1.0f : 0.0f;
		float step = dt * 4.0f;
		if (phone_anim < target) phone_anim = phone_anim + step > target ? target : phone_anim + step;
		else if (phone_anim > target) phone_anim = phone_anim - step < target ? target : phone_anim - step;
	}
	if (phone_toast_left > 0.0f) phone_toast_left -= dt;
	if (phone_note_left > 0.0f) phone_note_left -= dt;
	if (waiting == PLAY_PHONE) {
		if (reader_active() && (down & KEY_TOUCH)) {
			touchPosition touch;
			hidTouchRead(&touch);
			Button buttons[6];
			int actions[6];
			int count = phone_page_buttons(buttons, actions);
			int hit = hit_button(buttons, count, &touch);
			down &= ~(u32)KEY_TOUCH;
			if (hit >= 0) {
				static const u32 as_key[] = {KEY_B, 0, KEY_DUP, KEY_DDOWN, KEY_A, KEY_B};
				if (actions[hit] == 1) {   /* close: put the phone away from any of its screens */
					phone_close();
					fast_forward = 0;
					return;
				}
				if (actions[hit] == 4 && phone_mode == PHONE_CALL) phone_choice = 0;
				down |= as_key[actions[hit]];
			}
		}
		phone_input(down, dt);
		fast_forward = 0;
		return;
	}
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
	{   /* PC function keys (the MAGES. games' own): F1 help (the guide), F4 TIPS (the glossary),
		   F5 load, F6 save, F9 options, F10 back to the title (asked first), F12 a screenshot */
		int fkey = vn_take_fkey();
		if (fkey == 12) {
			vn_screenshot();
		} else if (fkey == 100 && panel == PANEL_NONE) {
			reader_skip = !reader_skip;   /* E: skip mode on / off */
		} else if (fkey != 0 && panel == PANEL_NONE && !extras_mode) {
			Panel open = fkey == 1 && guide_file[0] ? PANEL_GUIDE : fkey == 4 && glossary.count > 0 ? PANEL_GLOSSARY
				: fkey == 5 ? PANEL_LOAD : fkey == 6 ? PANEL_SAVE : fkey == 9 ? PANEL_OPTIONS
				: fkey == 10 ? PANEL_QUIT : PANEL_NONE;
			if (open != PANEL_NONE) {
				open_panel(open);
				return;
			}
		}
	}
#endif
	/* the phone opens once a mail came, or any time in a game with its own phone (phone_img) */
	if ((down & KEY_DRIGHT) && panel == PANEL_NONE && phone_available()
		&& (waiting == PLAY_TEXT || waiting == PLAY_MENU)) {
		player_open_phone();
		return;
	}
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
		if (button == PHONE_ACTION) {
			if (waiting == PLAY_TEXT || waiting == PLAY_MENU) player_open_phone();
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
				audio_stop_sfx_oneshots();   /* looping ambience goes on */
				mark_read(current_script, text_pc);
				waiting = PLAY_NONE;
			}
		} else if ((down & KEY_A) || tap_text) {
			if (chars_shown < (float)total) {
				chars_shown = (float)total;
			} else {
				audio_stop_sfx_oneshots();   /* looping ambience goes on */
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
	case PLAY_PHONE:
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
		{   /* a phone upright: a tap on the scene while the phone is in use chooses what is under
			   it (an icon, a mail, a reply word); elsewhere it does nothing (not A on the selection) */
			float tx, ty;
			if (vn_take_top_tap(&tx, &ty) && mode == MODE_PLAY && waiting == PLAY_PHONE && (down & KEY_A)) {
				int hit = 0;
				for (int i = 0; i < hot_count; ++i) {
					const HotRow *row = &hot_rows[i];
					if (tx < row->x || ty < row->y || tx >= row->x + row->w || ty >= row->y + row->h) continue;
					*row->cursor = row->index;
					hit = 1;
					break;
				}
				if (!hit) down &= ~(u32)KEY_A;
			}
		}
#endif
#if defined(VN_SDL) && !defined(__ANDROID__) && !defined(__WIIU__) && !defined(__PSP__)
		{   /* PC: the mouse over a menu row on the main screen selects it; a click chooses it */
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
				if (touch.py >= SELECT_EXIT_Y && touch.py < SELECT_EXIT_Y + 34.0f) {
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
			if (game_count > 0) {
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
			if (down & KEY_B) {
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
				|| (panel == PANEL_SYNC && sync_step == SYNC_ADDRESS);   /* the keypad */
		}
#endif
		int menu_on_main = 0;
#if !defined(__ANDROID__) && !defined(VN_NO_TOUCH)
		/* PC: the menus, slots, options, choices, backlog... are on the main screen and answer
		   the mouse (hot_rows); the overlay only where its controls exist nowhere else (the
		   game list, Sync Saves, the gallery) */
		if (lower_screen_shown && !(mode == MODE_SELECT || mode == MODE_ERROR || panel == PANEL_SYNC
			|| waiting == PLAY_GALLERY || (mode == MODE_PLAY && touch_layout_active()))) {
			lower_screen_shown = 0;
			menu_on_main = 1;
		}
#endif
		/* the phone in use is such a menu too: right click goes back, the wheel scrolls, a click
		   opens a mail, picks a reply word or a menu icon */
		if (mode == MODE_PLAY && waiting == PLAY_PHONE && panel == PANEL_NONE && !lower_screen_shown) menu_on_main = 1;
		if (panel == PANEL_GUIDE && guide_on_main) lower_screen_shown = menu_on_main = 0;
#ifdef __ANDROID__
		if (drawer_open) {   /* the side panel: taps are the engine's (vn_mouse_top), Back closes it */
			lower_screen_shown = 0;
			menu_on_main = 1;
		}
#endif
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
				if (listing && waiting != PLAY_GALLERY) layout = 2;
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
			if (vn_phone_portrait() && layout == 1 && mode == MODE_PLAY && waiting == PLAY_PHONE) {
				/* the phone in use: only it, as large as the screen allows above the page's buttons */
				phone_extent(&crop0, &crop1);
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
