/* 3DVN: the shared state, start-up and the main loop, each frame's top and bottom screens and
   the panels' input. The other parts are in the files app.h lists. */

#include "app.h"
#include "tween.h"

/* The default 32 KB stack is too small for the script VM state. */
u32 __stacksize__ = 256 * 1024;

/* The top screen is 400x240 (3DS). On a Wii U TV it can be 427 wide (16:9): the interface
   uses the extra width, the scene (backgrounds, sprites) stays 400 wide in the middle. */
float top_w = 400.0f;
#define FF_SPEED 8.0f
#define TEXT_CHARS_PER_SEC 45.0f

/* Transient screen effects; not saved. */
float shake_left, shake_total, shake_amp, flash_left, flash_total, flash_shade;
float fx_x, fx_y;
float cam_pan_x, cam_pan_y, cam_zoom = 1.0f;
float cam_from[3], cam_to[3] = {0.0f, 0.0f, 1.0f}, cam_t = 1.0f, cam_dur;
float hop_t[16]; /* seconds left, indexed by sprite slot */
float cur_hop;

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
int kirikiri_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
char *kirikiri_system_save;   /* its system save (the "sf" flags) as text, or NULL */
/* NScripter / ONScripter games (PC, Android): a folder with an NScripter script (nscript.dat, 0.txt,
   ...), played in the ONScripter engine (a separate program, see onscripter.h), with 3DVN's
   menu as for KiriKiri games. games/<name>.onscripter.txt (optional): "title ...", "args ..."
   (engine options), "guide <name>", "converted <name>" (its 3DVN conversion: the guide and
   endings list are taken from it when the game has none of its own), "saves <folder>" (where
   Import saves copies from; default the game folder, where NScripter keeps them), "font smooth"
   (the engine's smooth font instead of the game's default.ttf; or "font <file>", "font game"). */
unsigned char game_is_onscripter[MAX_GAMES];
int onscripter_game;      /* the chosen game is an ONScripter game */
int onscripter_playing;   /* the engine runs (3DVN's window is hidden meanwhile) */
int onscripter_globals[ONSCRIPTER_GLOBALS];   /* gloval.sav, for the endings */
/* The folder each listed game is in: GAMES_DIR, or one of the extra folders in VN_GAMES_DIRS
   ("dir1;dir2": Android's USB drives and SD cards). Saves and settings stay under ROOT_DIR. */
char game_bases[MAX_GAMES][200];
char games_dir[200] = GAMES_DIR;   /* the folder of the game being played */
int game_count;
char game_dir[160];
char game_name[64];
GsProgram *program;
char current_script[GS_STR_LEN]; /* script switched to by `script`; empty while main.3vs runs */
GsState state;
GsEvent event;
/* The last line of dialogue, kept on screen during a wait that directly follows it
   (sound may play in between): the original games keep their text window up. */
GsEvent held_say;
int say_held;
Scene scene;
GsBgLoop bgloop;
NvlPage nvl_page;
/* speaker of the current paragraph of an accumulating game (for its ADV display) */
char paragraph_speaker[GS_NAME_LEN];
u32 paragraph_color;
Picture *loop_pictures[3];
Mode mode = MODE_SELECT;
Wait waiting = PLAY_NONE;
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
float timer_left;
float chars_shown;
u32 advance_started;
int advance_visible;
int advance_available;
int menu_cursor;
int select_cursor;
int title_items[9], title_count, title_cursor;
int extras_available, extras_mode;
Panel panel;
int panel_cursor;
int last_slot;
int backlog_view;
unsigned script_hash;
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
float top_clip0, top_clip1;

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

int reader_active(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	return display_options.reader && vn_phone_portrait();
#else
	return 0;
#endif
}

/* Lines gather on a page (NVL, Reader) instead of one at a time. */
int text_accumulates(void)
{
	return display_options.nvl || reader_active();
}

int bottom_text_active(void)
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
int touch_layout_active(void)
{
	return bottom_text_active() || choices_below_active();
}

/* Text speed and auto-mode pacing from Options. */
float text_chars_per_sec(void)
{
	static const float speeds[] = {25.0f, 45.0f, 90.0f, 100000.0f};
	int index = display_options.text_speed;
	return speeds[index >= 0 && index <= 3 ? index : 1];
}

float auto_delay_factor(void)
{
	static const float factors[] = {0.5f, 1.0f, 1.7f};
	int index = display_options.auto_speed;
	return factors[index >= 0 && index <= 2 ? index : 1];
}

#define IDLE_LIMIT_MS 90000u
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
int custom_textbox_available, custom_nvl_available;
Glossary glossary;
int gloss_indices[CFG_MAX_TERMS], gloss_visible_count;
unsigned short gloss_starts[CFG_TEXT_LEN], gloss_ends[CFG_TEXT_LEN];
int gloss_line_count, gloss_scroll, gloss_detail;
int gloss_layout_for = -1;
int menu_items[LABEL_COUNT];
int menu_count;
int menu_cursor_item;
Panel panel_return;
int ui_hidden;
int fast_forward;
float ff_wait;
/* Auto mode: advance by itself once the line is shown and its voice has finished. */
int auto_mode;
float auto_wait;
int line_voiced;
int text_pc;      /* script position of the line on screen (read tracking) */
int ff_blocked;   /* R held, but the line is unread and Fast-forward is "Read only" */
char gallery_items[MAX_GALLERY_ITEMS][GS_STR_LEN];
int gallery_count, gallery_cursor, gallery_detail;

CacheEntry cache[MAX_TEXTURES];
unsigned cache_clock;
C2D_Font font;         /* in use: the game's font if it has one */
C2D_Font system_font;
C2D_Font game_font;
Video video;
C2D_TextBuf text_buf;

u32 now_ms(void) { return (u32)osGetTime(); }

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
#define START_HINT "START exit menu   \xe2\x88\x92 GamePad only"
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
	if (lower_h() > 240.0f && (panel == PANEL_BACKLOG || panel == PANEL_GUIDE || panel == PANEL_QUIT
		|| panel == PANEL_SAVE || panel == PANEL_LOAD || panel == PANEL_OPTIONS || panel == PANEL_ENDINGS)) {
		return;   /* a phone upright: these are on the page below; the scene above stays as it is */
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

#define PLAY_AUTO_BUTTON 5   /* in play_buttons */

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
		quick_menu_slide_in();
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
				/* the quick menu, the backlog, the guide and the quit question: the scene stays above
				   (the screen does not jump between reading and these) */
				int over_scene = panel == PANEL_MENU || panel == PANEL_BACKLOG || panel == PANEL_GUIDE || panel == PANEL_QUIT
					|| panel == PANEL_SAVE || panel == PANEL_LOAD || panel == PANEL_OPTIONS || panel == PANEL_ENDINGS;
				if (mode == MODE_PLAY && over_scene && waiting != PLAY_GALLERY) layout = 1;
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
		/* a new screen (or panel) fades in over 150 ms instead of appearing at once; opening the
		   quick menu from reading slides it in instead (quick_menu_slide_in) */
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
		vn_keep_awake(mode == MODE_PLAY && (auto_mode || reader_skip || fast_forward || waiting == PLAY_VIDEO));
#endif
		static int seen_mode = -1, seen_panel = -1;
		static Tween fade_top, fade_bottom;
		if ((int)mode != seen_mode || (int)panel != seen_panel) {
			int sheet = panel == PANEL_MENU && seen_panel == PANEL_NONE && (int)mode == seen_mode;
			if (seen_mode >= 0 && !sheet) {
				/* a phone upright while playing: the scene above stays, only the page fades */
				int scene_stays = lower_h() > 240.0f && mode == MODE_PLAY && (int)mode == seen_mode;
				if (!scene_stays) tween_start(&fade_top, 1.0f, 0.0f, TWEEN_SHORT, EASE_DECELERATE, now_ms());
				tween_start(&fade_bottom, 1.0f, 0.0f, TWEEN_SHORT, EASE_DECELERATE, now_ms());
			}
			seen_mode = (int)mode;
			seen_panel = (int)panel;
		}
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
		float fade = tween_value(&fade_top, now_ms());
		if (fade > 0.0f) rect(0, 0, TOP_W, TOP_H, UI_BG_A((u8)(fade * 255.0f)), 0.99f);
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
		fade = tween_value(&fade_bottom, now_ms());
		if (fade > 0.0f) rect(0, 0, BOTTOM_W, lower_h(), UI_BG_A((u8)(fade * 255.0f)), 0.99f);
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
