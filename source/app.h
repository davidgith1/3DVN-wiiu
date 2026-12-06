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

/* Draw depth: citro2d draws higher z on top, so layers must be explicit. */
#define Z_BG 0.10f
#define Z_BOX 0.30f
#define Z_TEXT 0.40f
#define Z_OVERLAY 0.50f
#define Z_OVERLAY_TEXT 0.60f
#include "../third_party/clay/clay.h"

#define CC(c) ((Clay_Color){(float)(((c) >> 0) & 0xFF), (float)(((c) >> 8) & 0xFF), (float)(((c) >> 16) & 0xFF), (float)(((c) >> 24) & 0xFF)})

/* main.c */
extern float top_w;
extern char notice[96];
extern GameConfig config;
float lower_h(void);
extern float measure_scale;
float measure_text(const char *text, size_t length, void *user);
void rect(float x, float y, float w, float h, u32 color, float z);
void round_rect(float x, float y, float w, float h, float r, u32 color, float z);
void draw_heading(const char *text, float x, float y, float scale, u32 color, float z, float max_width);
void draw_line(const char *text, float x, float y, float scale, u32 color, float z, float max_width);
void hot_add(float x, float y, float w, float h, int *cursor, int index);

/* ui_clay.c */
extern int clay_ready;
void clay_setup(float width, float height);
void clay_draw(Clay_RenderCommandArray commands, float z_box, float z_text);
Clay_String clay_str(const char *text);
void clay_choice_card(int lower, const char *title, const char *text, const char *const *labels, int count, int shown, int *cursor, const char *hint);
void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint);
int choice_hit(const touchPosition *touch);

#endif
