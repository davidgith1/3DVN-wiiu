/* app.h: what main.c and the files split from it share (3DVN's own program: the
   library, reading, saves, menus, sync); each .c file keeps its own things static. */
#ifndef APP_H
#define APP_H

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
#define SAVE_SLOTS 15
#define LIST_ROWS 8
#define LOG_SCALE 0.45f
#define GLOSSARY_VISIBLE_LINES 10

/* Draw depth: citro2d draws higher z on top, so layers must be explicit. */
#define Z_BG 0.10f
#define Z_SPRITE 0.20f
#define Z_BOX 0.30f
#define Z_TEXT 0.40f
#define Z_OVERLAY 0.50f
#define Z_OVERLAY_TEXT 0.60f
#define Z_HEADER 0.70f
#define Z_HEADER_TEXT 0.80f
#define SCRIPT_FILE "main.3vs"
#define SAVE_EXT ".3vsav"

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

/* One of 3DVN's own screens (a panel): what opening it sets up, what it draws on the main
   and the lower screen, its input, and what closing it does (any may be NULL). screens[] in
   main.c has one for each Panel; adding a screen is one entry there. */
typedef struct {
	void (*open)(void);                    /* after panel is set (and panel_return) */
	void (*draw_main)(void);               /* the main screen, over the scene or the title's backdrop */
	void (*draw_lower)(void);              /* the lower screen (NULL: a note that the menu is on the main one) */
	void (*input)(u32 down, u32 repeat);
	void (*close)(void);                   /* after it closed (panel is the one gone back to) */
	unsigned char on_title;                /* the title menu opens it too (else the title menu stays drawn) */
	unsigned char lower_over_play;         /* playing: its lower screen goes over the reading screen's
	                                          backdrop, and a video or the gallery there comes first */
} Screen;
extern const Screen screens[];

typedef enum { MODE_SELECT, MODE_TITLE, MODE_PLAY, MODE_ERROR } Mode;
typedef enum { TITLE_START, TITLE_LOAD, TITLE_OPTIONS, TITLE_EXTRAS, TITLE_ENDINGS, TITLE_GUIDE, TITLE_SYNC,
	TITLE_CONTINUE, TITLE_WAIT, TITLE_HERE, TITLE_SERVER, TITLE_KIRIKIRI, TITLE_KIRIKIRI_IMPORT,
	TITLE_ONSCRIPTER, TITLE_ONSCRIPTER_IMPORT } TitleItem;
typedef enum {
	PLAY_NONE, PLAY_TEXT, PLAY_MENU, PLAY_TIMER, PLAY_END, PLAY_VIDEO, PLAY_WAITBG, PLAY_GALLERY, PLAY_PHONE
} Wait;
/* A phone upright: the bottom buttons (Exit, Game list, Close, Back) lifted off the screen's
   bottom edge, nearer the thumb and the choices above them */
#define TALL_LIFT (ui_tall() ? lower_h() * 0.07f : 0.0f)
#define SELECT_EXIT_Y (lower_h() - 40.0f - TALL_LIFT)   /* the game list's Exit button */
/* Android: a TV remote has only the D-pad, A and Back, and START never quits there, so the
   D-pad also stops on every list's bottom button (VN_DPAD_EXTRA_BUTTON, as on the PSP): the
   game list's Exit was out of reach otherwise. Exit asks for a second press, and Back on the
   game list selects Exit. VN_LIST_EXIT_TEST builds the same on PC, to test it. */
#if defined(__ANDROID__) || defined(VN_LIST_EXIT_TEST)
#ifndef VN_DPAD_EXTRA_BUTTON
#define VN_DPAD_EXTRA_BUTTON 1
#endif
#endif
/* The game list on the bottom screen: 6 rows from the top; on a phone upright, taller rows
   (larger type) stacked from the Exit button up, where a thumb reaches. */
#define SELECT_ROWS select_rows()
#define ONSCRIPTER_GLOBAL_BORDER 200   /* NScripter's globalon: variables 200 and up */
#define ONSCRIPTER_GLOBALS 3896        /* 200 .. 4095 */

#ifdef AUTOTEST
#define TEST_LOG(...) test_log(__VA_ARGS__)
#else
#define TEST_LOG(...) ((void)0)
#endif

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
#else
#define HINT(text) (text)
#endif
#define MAX_ENDINGS 40
#define ENDING_VARS 6
typedef struct {
	char name[64];
	char vars[ENDING_VARS][GS_NAME_LEN];
	int var_count;
} Ending;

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

#define RESUME_SLOT (-1)   /* <game>_resume.3vsav: where the player left off */

#if defined(__WIIU__) || (defined(VN_SDL) && !defined(__PSP__))
#define OPTION_ROWS 10   /* + TV screen (Wii U) / Pictures (PC, Android) */
#else
#define OPTION_ROWS 9
#endif
/* Options rows in view: 6, or all that fit a taller lower screen (a phone upright) */
#define OPTION_VISIBLE option_visible()

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
/* Off-TV play (Wii U): Minus shows everything on the GamePad. The GamePad's screen has
   the same logical size as the wide TV picture (427 x 240), so the TV's picture is drawn
   into the GamePad's target as it is; the TV shows a note. Touches there count as A
   while playing (the touch buttons are not on screen), except in the Guide, which is
   shown on the GamePad as usual. */
#define OFF_TV 1
#endif

#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
/* Wii U: START asks where to go (Homebrew Launcher, Wii U Menu) instead of quitting.
   VN_EXIT_MENU_TEST builds the same menu on PC, with stand-ins, to test it. */
#define EXIT_MENU 1
enum { EXIT_HBL, EXIT_WIIU_MENU };
#endif
#include "../third_party/clay/clay.h"

#define CC(c) ((Clay_Color){(float)(((c) >> 0) & 0xFF), (float)(((c) >> 8) & 0xFF), (float)(((c) >> 16) & 0xFF), (float)(((c) >> 24) & 0xFF)})
#define AUTO_BUTTON 4        /* in strip_buttons */
#define SKIP_ACTION 8   /* 5 is Guide: an index into the panels a strip button opens */
#define PHONE_ACTION 9   /* Reader: the player looks at the phone (as D-pad right) */
#define LIST_EXTRA_Y (lower_h() - 36.0f - TALL_LIFT)
#define SLOT_VISIBLE slot_visible()

enum { ICON_SKIP = -1, ICON_AUTO = -2, ICON_MENU = -3, ICON_PHONE = -4 };   /* icons besides the menu's items */
enum { SYNC_ADDRESS, SYNC_WORKING, SYNC_REVIEW, SYNC_DONE };
enum { SYNC_SAME, SYNC_LOCAL_NEWER, SYNC_REMOTE_NEWER, SYNC_LOCAL_ONLY, SYNC_REMOTE_ONLY };
enum { WORK_NONE, WORK_SCAN, WORK_PULL, WORK_PUSH, WORK_NEWEST };

typedef struct {
	int slot, status;
	long long local_time, remote_time;
	unsigned char *remote;
	size_t remote_size;
	char file[64];   /* a KiriKiri game's: the save file's name (slot: its number, or ESYNC_BRIDGE) */
} SyncItem;
#define SYNC_ITEMS_MAX 128   /* 3DVN: the slots and the resume; KiriKiri: its save files */
/* A KiriKiri game (see "KiriKiri save sync" below): its save folder against the server's
   /3dvn/kirikiri/<name>/, or Import saves (esync_import >= 0: against a folder on this
   computer). The bridge row: its newest save against the converted game's resume. */
#define ESYNC_BRIDGE (-100)
typedef struct {
	const char *engine;                       /* saves/<engine>/<name>/, /3dvn/<engine>/<name>/ */
	void (*scan)(FtpConn *ftp);               /* fills sync_items (ftp NULL: Import saves); then esync_scan_done */
	void (*apply)(int work, FtpConn *ftp);    /* copies (esync_copy), merges; sync_message, SYNC_DONE */
	void (*launch)(void);                     /* starts the engine */
	int (*auto_import)(char *message, size_t size);   /* saves imported into an empty save folder */
	const char *review_help;                  /* the review's explanation (server) */
} EngineSaves;

/* main.c */
extern float top_w;
extern float shake_left, shake_total, shake_amp, flash_left, flash_total, flash_shade;
extern float fx_x, fx_y;
extern float cam_pan_x, cam_pan_y, cam_zoom;
extern float cam_from[3], cam_to[3], cam_t, cam_dur;
extern float bg_view[4], bg_view_prev[4], bgv_from[4], bgv_to[4], bgv_t, bgv_dur;
void bg_view_reset(void);
int voice_playing(void);
void stop_line_sounds(void);
extern float hop_t[16];
extern float cur_hop;
extern char game_names[MAX_GAMES][64];
extern char game_titles[MAX_GAMES][64];
extern long long game_played_at[MAX_GAMES];
extern char game_last_line[MAX_GAMES][72];
extern signed char game_thumb_state[MAX_GAMES];
extern Picture *game_thumb[MAX_GAMES];
extern signed char game_cover_state[MAX_GAMES];
extern Picture *game_cover[MAX_GAMES];
extern unsigned char game_is_kirikiri[MAX_GAMES];
extern int kirikiri_game;
extern int kirikiri_playing;
extern char *kirikiri_system_save;
extern unsigned char game_is_onscripter[MAX_GAMES];
extern int onscripter_game;
extern int onscripter_playing;
extern int onscripter_globals[ONSCRIPTER_GLOBALS];
extern char game_bases[MAX_GAMES][200];
extern char games_dir[200];
extern int game_count;
extern char game_dir[160];
extern char game_name[64];
extern GsProgram *program;
extern char current_script[GS_STR_LEN];
extern GsState state;
extern GsEvent event;
extern GsEvent held_say;
extern int say_held;
extern Scene scene;
extern GsBgLoop bgloop;
extern NvlPage nvl_page;
extern char paragraph_speaker[GS_NAME_LEN];
extern u32 paragraph_color;
extern Picture *loop_pictures[3];
extern Mode mode;
extern Wait waiting;
extern char message[GS_TEXT_LEN];
extern char notice[96];
#ifdef AUTOTEST
void test_log(const char *format, ...);
#endif
extern float timer_left;
extern float chars_shown;
extern u32 advance_started;
extern int advance_visible;
extern int advance_available;
extern int menu_cursor;
extern int select_cursor;
extern int title_items[9], title_count, title_cursor;
extern int extras_available, extras_mode;
extern Panel panel;
extern int panel_cursor;
extern int last_slot;
extern int backlog_view;
extern unsigned script_hash;
extern Backlog backlog;
extern WrapLayout log_layout[BACKLOG_MAX];
extern char log_voice[BACKLOG_MAX][GS_STR_LEN];
extern char pending_voice[GS_STR_LEN];
extern SlotInfo slots[SAVE_SLOTS];
extern C2D_TextBuf measure_buf;
extern GameConfig config;
extern DisplayOptions display_options;
extern int off_tv;
extern float top_clip0, top_clip1;
int reader_possible(void);
int reader_active(void);
int text_accumulates(void);
int bottom_text_active(void);
#ifdef __PSP__
const char *psp_hint(const char *text);
#endif
int touch_layout_active(void);
float text_chars_per_sec(void);
float auto_delay_factor(void);
float lower_h(void);
int ui_two_screens(void);
int ui_tall(void);
int ui_one_picture(void);
extern int custom_textbox_available, custom_nvl_available;
extern Glossary glossary;
extern int gloss_indices[CFG_MAX_TERMS], gloss_visible_count;
extern unsigned short gloss_starts[CFG_TEXT_LEN], gloss_ends[CFG_TEXT_LEN];
extern int gloss_line_count, gloss_scroll, gloss_detail;
extern int gloss_layout_for;
extern int menu_items[LABEL_COUNT];
extern int menu_count;
extern int menu_cursor_item;
extern Panel panel_return;
extern int ui_hidden;
extern int fast_forward;
extern float ff_wait;
extern int auto_mode;
extern float auto_wait;
extern int line_voiced;
extern int text_pc;
extern int ff_blocked;
extern char gallery_items[MAX_GALLERY_ITEMS][GS_STR_LEN];
extern int gallery_count, gallery_cursor, gallery_detail;
extern CacheEntry cache[MAX_TEXTURES];
extern unsigned cache_clock;
extern C2D_Font font;
extern C2D_Font system_font;
extern C2D_Font game_font;
extern Video video;
extern C2D_TextBuf text_buf;
u32 now_ms(void);
void quick_menu_slide_in(void);   /* ui_quick_menu.c: the sheet slides in as the menu opens */
#if defined(__WIIU__) || defined(VN_EXIT_MENU_TEST)
#ifdef VN_EXIT_MENU_TEST
int vn_wiiu_can_exit_to_hbl(void);
#endif
int choose_exit(int item);
#endif
void leave_game(void);
void open_panel(Panel which);
void close_panel(void);
void choose_menu_item(int index);

/* game.c */
extern int read_map_count, read_dirty;
int line_read(const char *script, int pc);
void mark_read(const char *script, int pc);
extern int autosync_resume_written;
extern int autosync_resume_ended;
int is_global_name(const char *name);
void globals_path(char *path, size_t size);
void globals_load(void);
void globals_apply(void);
void globals_sync(void);
extern double playtime;
extern float playtime_unsaved;
extern u32 last_activity;
void playtime_save(void);
void status_text(char *out, size_t size);
void clock_battery_text(char *out, size_t size);
extern Ending endings[MAX_ENDINGS];
extern int ending_count, ending_top;
void endings_parse(const char *text);
void endings_load(void);
int ending_seen(const Ending *ending);
void record_story_end(void);
void read_path(char *path, size_t size);
void read_load(void);
void read_save(void);
int engine_setting(const char *base, const char *name, const char *suffix, const char *key, char *out, size_t size);
int kirikiri_setting(const char *base, const char *name, const char *key, char *out, size_t size);
int onscripter_setting(const char *base, const char *name, const char *key, char *out, size_t size);
void save_path(int slot, char *path, size_t size);
void options_path(char *path, size_t size);
int current_textbox_available(void);
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
extern float game_art_density;
float picture_density(const Picture *picture);
#endif
extern SlotInfo resume_info;
void refresh_slots(void);
int save_slot(int slot);
void apply_italics(char *text);
void show_event(void);
int load_slot(int slot);
extern int resume_due;
int resume_exists(void);
void resume_checkpoint(int sync);
#ifdef __3DS__
void apt_hook(APT_HookType hook, void *param);
#endif
#ifdef VN_SDL
void background_hook(void);
#endif
void resume_forget(void);
void fail_with(const char *text);
void set_game_font(const char *name);
int switch_script(const char *name);
void start_game(const char *name);
void build_title_items(void);
void begin_game(void);
void start_extras(void);
void return_to_title(void);

/* ui_guide.c */
extern char guide_file[256];
extern int guide_drag, guide_drag_moved;
extern int guide_on_main;
void guide_find(void);
int guide_load(void);
void draw_guide(void);
void draw_guide_top(void);
void guide_input(u32 down, u32 repeat);
void guide_open(void);
void guide_draw_main(void);

/* images.c */
unsigned char *read_file(const char *path, size_t *size);
Picture *load_picture(const char *path);
void free_picture(Picture *picture);
void clear_cache(void);
void clear_bgloop(void);
int prepare_bgloop(const char *base, const GsBgLoop *next);
#ifdef VN_SDL
extern unsigned frame_mark;
int free_unused_pictures(void);
#endif
Picture *get_picture(const char *folder, const char *name);
void stop_video(void);
void start_video(const GsEvent *e);
void update_video(float dt, u32 down);

/* play.c */
extern int leaving_count;
extern int hidden_now_count;
void update_scene(float dt);
void play_audio_event(const GsEvent *e, int is_music);
void advance(void);
size_t utf8_prefix(const char *text, size_t chars);
u32 speaker_color(unsigned rgb);
void draw_scene(void);
extern u32 shown_box_frame, frame_counter;
void draw_auto_indicator(void);
void draw_textbox(void);
void draw_choices(void);
void draw_glossary(void);
void glossary_open(void);
void glossary_input(u32 down, u32 repeat);
void draw_gallery(void);
const Button *play_button_set(int *count);
float strip_y(void);
extern int reader_skip;
int strip_set(Button *out, int *actions);
#ifdef __ANDROID__
extern int drawer_open;
void draw_drawer(void);
void drawer_input(u32 down);
#endif
void draw_button_box(const Button *button, int selected);
void draw_strip_button(const Button *button, int selected);
void draw_choice_buttons(void);
void draw_bottom_controls(void);
void draw_phone_controls(void);
int phone_bar_active(void);
extern int page_rebuild_pending;
void draw_bottom_dialogue(void);
void handle_play_input(u32 down, u32 held, float dt);
/* ui_glossary.c: the glossary (TIPS) on a phone upright or one picture */
void draw_glossary_clay(int wide);
void glossary_draw_lower(void);
void glossary_reset_scroll(void);
int glossary_clay_input(u32 down, u32 repeat);
void start_effect(const GsEvent *e);
void draw_mode_badges(void);

/* game_phone.c: a game's phone (phonemail / phonecall / dmail / phone), mouths, the date plate */
extern char talking[16];
extern unsigned char talk_levels[1024];
extern int talk_level_count;
extern u32 talk_started;
extern int gloss_watch_ready;
extern Wait phone_prev_wait;
extern int phone_by_script;
void glossary_watch(void);
int phone_event(const GsEvent *e);
const char *talking_frame(const char *asset);
Picture *date_plate_picture(void);
float phone_left_edge(void);
void phone_extent(float *x0, float *x1);
void draw_phone(void);
void draw_phone_shown(void);
void draw_phone_status(void);
void draw_phone_lower(void);
int phone_available(void);
void player_open_phone(void);
int phone_play_input(u32 *down, float dt);

/* ui_library.c */
void write_resume_thumb(void);
void scan_games(void);
void draw_picture_cover(Picture *thumb, float x, float y, float w, float h, float z);
void draw_library_top(void);
int library_exit_at(float x, float y);
void draw_library_bottom(void);
u32 library_wide_pointer(u32 down);
u32 library_input(u32 down);
float select_pitch(void);
int select_rows(void);
float select_top(void);

/* ui_backlog.c */
extern float measure_scale;
float swap_measure_scale(float scale);
float measure_text(const char *text, size_t length, void *user);
int backlog_slot(int age);
void backlog_push(const char *speaker, unsigned color, const char *text);
void draw_backlog(void);
void draw_backlog_touch(void);
void backlog_touch_input(u32 down, u32 held);
void backlog_clay_input(u32 down, u32 held);
void scroll_backlog(int direction);
void backlog_open(void);
void backlog_draw_main(void);
void backlog_input(u32 down, u32 repeat);

/* ui_options.c */
void apply_screen_options(void);
void load_display_options(void);
int *volume_field(DisplayOptions *options, int row);
void toggle_display_option_ex(int step, int wrap);
void quick_set_option(int id, int step);
void toggle_display_option(int step);
int option_visible(void);
extern int option_top;
int option_rows(void);
int option_id(int row);
int option_first(void);
void draw_options(void);
extern int opt_focus;
extern float opt_scroll;
void draw_options_clay(float width, float height, int wide);
void options_clay_input(u32 down, u32 repeat);
int option_touch_labels(const char **labels);
void options_open(void);
void options_draw_main(void);
void options_draw_lower(void);
void options_input(u32 down, u32 repeat);

/* engine_launch.c */
void engine_save_dir(const char *engine, char *out, size_t size);
void kirikiri_datapath(char *out, size_t size);
void kirikiri_load_system_save(void);
void start_kirikiri_menu(void);
void launch_kirikiri(void);
int kirikiri_wait(void);
void onscripter_savedir(char *out, size_t size);
void onscripter_load_globals(void);
int onscripter_import(int copy, char *message, size_t message_size, int *slots);
int onscripter_auto_import(char *message, size_t size);
void start_onscripter_menu(void);
void launch_onscripter(void);
int onscripter_wait(void);

/* draw.c */
extern const u32 COLOR_ACCENT;
u32 rgb_color(unsigned rgb, u8 alpha);
u32 game_accent(void);
u32 game_panel(u8 alpha);
u32 game_text(void);
u32 theme_accent(void);
u32 theme_panel(u8 alpha);
u32 theme_item(void);
u32 theme_text(void);
u32 theme_dark_text(void);
void rect(float x, float y, float w, float h, u32 color, float z);
u32 lighten(u32 color, int amount);
void round_rect(float x, float y, float w, float h, float r, u32 color, float z);
void draw_picture_z(const Picture *picture, float x, float y, float alpha, float z);
void draw_picture(const Picture *picture, float x, float y, float alpha);
void draw_bg_layer(const char *name, float alpha, float z, const float *view);
void draw_bg_picture(Picture *picture, float alpha, float z, const float *view);
/* rule (mask) wipes: the incoming background, its alpha from rule/MASK as the fade goes */
int rule_begin(const char *bg_name, const char *mask_name, int soft, int reverse);
void rule_step(float progress);
void rule_end(void);
Picture *rule_picture(void);
Picture *ui_image(int which);
void draw_panel(int image, float x, float y, float w, float h, u32 color, float z);
void draw_heading(const char *text, float x, float y, float scale, u32 color, float z, float max_width);
void draw_centered(const char *text, float x, float y, float w, float h, float scale, u32 color, float z);
void reveal_with_breaks(const char *full, size_t visible, float width, float scale, char *out, size_t size);
extern int text_shadow;
void draw_wrapped(const char *text, float x, float y, float width, float scale, u32 color, float z);
void draw_line(const char *text, float x, float y, float scale, u32 color, float z, float max_width);
float fit_text_scale(const char *text, float width, float height, float scale);
#ifdef VN_SDL
void draw_text_reveal(const char *text, float x, float y, float scale, u32 color, float reveal);
#endif
void draw_stroke(float x0, float y0, float x1, float y1, float thickness, u32 color, float z);

/* ui_common.c */
/* What can be chosen on screen, noted each frame while it is drawn (ui_common.c): taps, the
   mouse (PC, a TV, a phone sideways: over a target moves its cursor, a click is A) and the
   D-pad use the same boxes. */
enum { UI_TAP = 1, UI_POINT = 2, UI_FOCUS = 4 };   /* what a target answers: taps, the mouse, the D-pad */
#define UI_TARGETS_MAX 128
typedef struct {
	Clay_BoundingBox box;
	float clip0, clip1;    /* only its part between these y answers taps and the mouse (a card under a band) */
	int what;              /* what it is: the screen's own number (a row, a slot, an action) */
	int *cursor;           /* the mouse over it moves *cursor to what (NULL: none) */
	unsigned char flags;   /* UI_TAP, UI_POINT, UI_FOCUS */
} UiTarget;
typedef struct { int first, count, frame; } UiTargets;   /* the targets one screen noted, in order */
extern UiTarget ui_targets[UI_TARGETS_MAX];
extern int ui_target_count, ui_target_frame;
extern int ui_pointed;   /* the target the mouse moved over or clicked this frame, or -1 */
void ui_targets_clear(void);
int ui_target(Clay_BoundingBox box, int what, int *cursor, unsigned flags);
int ui_target_from(Clay_ElementId id, float dy, int what, unsigned flags);
void hot_add(float x, float y, float w, float h, int *cursor, int index);
UiTargets ui_targets_begin(void);
void ui_targets_end(UiTargets *span);
int ui_targets_live(UiTargets span);
int ui_target_at(UiTargets span, float x, float y, float slack);
int ui_target_find(UiTargets span, int what);
int ui_pointed_in(UiTargets span);
int ui_target_under(float x, float y);
int ui_mouse(float x, float y, int moved, int clicked);
int ui_nearest(UiTargets span, int from, u32 keys, int in_line_only);
void draw_backdrop(int image, u8 tint_alpha);
int list_first(int cursor, int total);
void draw_list_row(float y, const char *label, int selected);
extern int list_extra_focus;
extern int lower_screen_shown;
void list_nav(int *cursor, int count, u32 keys);
void list_nav_grid(int *cursor, int count, u32 keys);
int list_extra_chosen(u32 down);
float tall_block_bottom(float top, float needed, float bottom_limit);
float menu_header_y(float first_y);
extern float touch_list_top;
int touch_list_buttons(Button *out, const char *const *labels, int count, const char *extra);
void draw_touch_list(const char *header, const char *const *labels, int count, int cursor, const char *extra);
void draw_touch_buttons(const char *header, const Button *buttons, int total, int cursor);
void draw_touch_scrollbar(int first, int visible, int total);
int hit_button(const Button *buttons, int count, const touchPosition *touch);
int list_touch(u32 down, float pitch, int *rows, touchPosition *tap);
void scroll_list_window(int *top, int *cursor, int visible, int total, int rows);
float button_pitch(const Button *buttons, int count);

/* ui_quick_menu.c */
void draw_game_menu(void);
void draw_quit_confirm(void);
extern int quit_app;
int quit_choices(const char **labels, int *actions);
#ifdef __PSP__
int psp_ask_quit(void);
#endif
void choose_quit(int action);
void draw_menu_icon(int item, float cx, float cy, u32 color, float z);
extern int quick_focus;
void draw_quick_menu(int cursor);
void draw_quick_menu_wide(void);
void quick_menu_input(u32 down, u32 repeat);
int menu_touch_labels(const char **labels);
void menu_open(void);
void menu_draw_main(void);
void menu_draw_lower(void);
void menu_input(u32 down, u32 repeat);
void quit_open(void);
void quit_draw_main(void);
void quit_draw_lower(void);
void quit_input(u32 down, u32 repeat);

/* ui_title.c */
extern char continue_here_label[64], continue_server_label[64];
void draw_title_menu(void);
int title_touch_labels(const char **labels);
void handle_title_input(u32 down, u32 repeat);

/* ui_clay.c */
extern int clay_ready;
void clay_setup(float width, float height);
void clay_draw(Clay_RenderCommandArray commands, float z_box, float z_text);
Clay_String clay_str(const char *text);
void clay_choice_card(int lower, const char *title, const char *text, const char *const *labels, int count, int shown, int *cursor, const char *hint);
void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint);
int choice_hit(const touchPosition *touch);
/* the widget kit */
typedef struct {
	Clay_ElementId id;       /* to find it again: a target, a label or an icon drawn into it */
	const char *label;       /* NULL: none */
	float width, height;     /* width 0: grows to fill */
	float radius;            /* 0: round ends (height / 2) */
	u32 fill, ink;           /* 0: the accent, and the ink on it */
	uint16_t font, pad_x;    /* the label's size; room left and right of it */
	int left;                /* the label at the left (else centred) */
	Clay_TextElementConfigWrapMode wrap;
	int ring, focused;       /* ring: in a 2-pixel ring, white when focused */
} UiButton;
typedef struct UiScroll UiScroll;
struct UiScroll {
	float width, height;
	void (*chrome)(UiScroll *s);         /* lays out the heading and the foot, ui_band() between */
	void (*content)(UiScroll *s);        /* lays out what scrolls, from y = 0 (the band is known) */
	void (*placed)(UiScroll *s);         /* the content laid out (its boxes readable): sets scroll */
	void (*drawn)(UiScroll *s);          /* the content drawn, moved by dy: pictures, marks, targets */
	void (*chrome_drawn)(UiScroll *s);   /* the chrome laid out again and drawn: its boxes */
	int whole;                           /* lay all the content out (Clay leaves out what is off screen) */
	float bg_z, z_box, z_text, chrome_z_box, chrome_z_text;
	void *user;
	Clay_BoundingBox band;               /* between heading and foot; top, bottom: its edges */
	float top, bottom, scroll, dy;       /* the content scrolled by scroll, moved by dy = top - scroll */
};
void ui_spacer(void);
void ui_heading(const char *text, uint16_t size);
void ui_text(const char *text, uint16_t size, u32 color);
void ui_text_line(const char *text, uint16_t size, u32 color);
Clay_ElementDeclaration ui_screen(float width, float height);
void ui_page_head(const char *title, int wide, const char *note, u32 note_color);
Clay_ElementDeclaration ui_page_foot(int wide, uint16_t gap, int column);
void ui_band(void);
Clay_ElementDeclaration ui_card(Clay_ElementId id, uint16_t pad, uint16_t gap, float radius);
void ui_button(UiButton b);
void ui_segmented(Clay_String id, uint32_t first, const char *const *labels, int count, int chosen, float height,
	float radius, uint16_t font);
void ui_slider_track(Clay_ElementId id, float fraction);
void ui_knob(float x, float mid, float r, int focused, float z);
void ui_switch(Clay_ElementId id, int on);
void ui_scroll_screen(UiScroll *s);

/* ui_saves.c */
void draw_slot_list(void);
int slot_visible(void);
extern int slot_top;
int slot_first(void);
extern int slot_delete_mode;
extern int slot_deleting;
int slot_panel_buttons(Button *out, const char **labels, int *slot_count);
void draw_slot_panel(void);
void delete_slot(int slot);
extern int saves_place;
void saves_clay_input(u32 down, u32 repeat);
void confirm_slot(void);
void saves_open(void);
void saves_input(u32 down, u32 repeat);

/* ui_endings.c */
void draw_endings_clay(int wide);
void draw_endings_list(float x, float width, int touch);
void draw_endings_top(void);
void endings_input(u32 down, u32 repeat);
void endings_open(void);
void endings_draw_lower(void);

/* sync.c */
extern int sync_step, sync_cursor, sync_work, sync_wait;
extern char sync_address[64], sync_user[48], sync_password[64], sync_folder[64];
extern char sync_message[220];
extern SyncItem sync_items[SYNC_ITEMS_MAX > SAVE_SLOTS + 1 ? SYNC_ITEMS_MAX : SAVE_SLOTS + 1];
extern int esync_import, esync_import_count, esync_then_play;
extern char esync_imported[160];
extern char esync_note[160];
extern u32 esync_launch_at;
extern char esync_source[400], ksync_prefix[64];
extern int sync_item_count, sync_differ;
int sync_configured(void);
void sync_free_items(void);
void sync_open(void);
void sync_close(void);
unsigned char *read_local(const char *path, size_t *size);
int write_local(const char *path, const unsigned char *data, size_t size);
long long save_data_time(const unsigned char *data, size_t size);
char *merge_globals_text(const char *a, const char *b);
int in_listing(const char *listing, const char *line);
void sync_merge_file(FtpConn *ftp, const char *local_path, const char *folder, const char *name, int is_text, int *changed);
void sync_connect_poll(void);
void sync_start(int work, const char *message);
void sync_input(u32 down, u32 repeat);
void draw_sync_top(void);
void draw_sync_bottom(void);
void continue_local(void);
void continue_server(void);
void continue_start(void);
void continue_start_from_list(void);
int sync_server_set(void);
void continue_poll(void);
void autosync_request(void);
void autosync_poll(void);
void autosync_finish(void);

/* sync_engines.c */
const EngineSaves *esync_engine(void);
void kirikiri_start_request_done(void);
int onscripter_share_progress(FtpConn *ftp, int *failed);
void esync_exited(void);
void play_engine(void);
void esync_launch(void);
void esync_launch_poll(void);
int kirikiri_import_sources(char folders[][400], int max);
void kirikiri_import_open(int source);

#endif
