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
#define TOP_W top_w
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
#define LIST_ROWS 8

/* Draw depth: citro2d draws higher z on top, so layers must be explicit. */
#define Z_BG 0.10f
#define Z_SPRITE 0.20f
#define Z_BOX 0.30f
#define Z_TEXT 0.40f
#define Z_OVERLAY 0.50f
#define Z_OVERLAY_TEXT 0.60f

typedef struct {
	C3D_Tex tex;
	Tex3DS_SubTexture sub;
	C2D_Image image;
	int width, height;
} Picture;

typedef struct {
	float x, y, w, h;
	const char *label;
} Button;
/* A phone upright: the bottom buttons (Exit, Game list, Close, Back) lifted off the screen's
   bottom edge, nearer the thumb and the choices above them */
#define TALL_LIFT (ui_tall() ? lower_h() * 0.07f : 0.0f)
/* Android: a TV remote has only the D-pad, A and Back, and START never quits there, so the
   D-pad also stops on every list's bottom button (VN_DPAD_EXTRA_BUTTON, as on the PSP): the
   game list's Exit was out of reach otherwise. Exit asks for a second press, and Back on the
   game list selects Exit. VN_LIST_EXIT_TEST builds the same on PC, to test it. */
#if defined(__ANDROID__) || defined(VN_LIST_EXIT_TEST)
#ifndef VN_DPAD_EXTRA_BUTTON
#define VN_DPAD_EXTRA_BUTTON 1
#endif
#endif

#ifdef AUTOTEST
#define TEST_LOG(...) test_log(__VA_ARGS__)
#else
#define TEST_LOG(...) ((void)0)
#endif

/* PC: the menus on the main screen answer the mouse. Each frame their rows note where they
   were drawn and which cursor they belong to; the mouse over a row moves that cursor there,
   a click also chooses it (A). */
typedef struct {
	float x, y, w, h;
	int *cursor, index;
} HotRow;
#include "../third_party/clay/clay.h"

#define CC(c) ((Clay_Color){(float)(((c) >> 0) & 0xFF), (float)(((c) >> 8) & 0xFF), (float)(((c) >> 16) & 0xFF), (float)(((c) >> 24) & 0xFF)})
#define LIST_EXTRA_Y (lower_h() - 36.0f - TALL_LIFT)

/* main.c */
extern float top_w;
extern float fx_x, fx_y;
extern float cam_pan_x, cam_pan_y, cam_zoom;
extern float cur_hop;
extern char notice[96];
#ifdef AUTOTEST
void test_log(const char *format, ...);
#endif
extern C2D_TextBuf measure_buf;
extern GameConfig config;
float lower_h(void);
int ui_tall(void);
extern C2D_Font font;
extern C2D_TextBuf text_buf;
Picture *get_picture(const char *folder, const char *name);
extern float measure_scale;
float measure_text(const char *text, size_t length, void *user);
size_t utf8_prefix(const char *text, size_t chars);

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
void draw_bg_layer(const char *name, float alpha, float z);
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
extern HotRow hot_rows[40];
extern int hot_count;
void hot_add(float x, float y, float w, float h, int *cursor, int index);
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

/* ui_clay.c */
extern int clay_ready;
void clay_setup(float width, float height);
void clay_draw(Clay_RenderCommandArray commands, float z_box, float z_text);
Clay_String clay_str(const char *text);
void clay_choice_card(int lower, const char *title, const char *text, const char *const *labels, int count, int shown, int *cursor, const char *hint);
void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint);
int choice_hit(const touchPosition *touch);

#endif
