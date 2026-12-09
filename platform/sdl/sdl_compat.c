/* SDL2 implementation of the 3DS API subset in sdl_compat.h. See that file for the model. */
#include <time.h>
#include "sdl_compat.h"

#include <SDL.h>
#if defined(__ANDROID__) || (!defined(__WIIU__) && !defined(__PSP__) && !defined(_WIN32))
#include <unistd.h>   /* chdir: Android's files folder, a Linux AppImage's data folder */
#endif
#include <SDL_ttf.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifndef ROOT_DIR
#define ROOT_DIR "."
#endif

#if !defined(__WIIU__) && !defined(__PSP__)
/* SDL_GameControllerDB, compiled in (tools/gen_gamecontrollerdb.py): the Wii U GamePad and the
   PSP's buttons are fixed, every other SDL build meets unknown pads */
#include "../../third_party/sdl_gamecontrollerdb/gamecontrollerdb.h"
#endif

#ifdef __WIIU__
#include <coreinit/debug.h>
#include <coreinit/memory.h>
#endif

#ifdef __PSP__
/* PSP: one 480x272 screen. The scene is drawn in the wide layout (427x240) at 1.125x, which
   is 480x270, pixel for pixel; menus, choices, the title and the game list appear as an
   overlay (the PC desktop mode), drawn at the same scale. Buttons are read directly. */
#include <pspkernel.h>
#include <pspctrl.h>
#include <pspdisplay.h>
#include <psppower.h>
#include <psputility.h>
#include <pspgu.h>
#include <pspge.h>
#include <psputility_msgdialog.h>
#include <malloc.h>
#include <malloc.h>
#include <psprtc.h>
#include <time.h>
#include "psp_pgf.h"
int ftp_net_load_modules(void);   /* source/ftp.c */
int pack_reopen(void);            /* source/pack.c */

/* Sleep, and the PSP Go's Pause Game, leave every open file dead: a power callback (on a
   thread of its own, as callbacks need) notes the wake-up, and the main loop reopens the
   game's archive (aptMainLoop). */
static volatile int psp_resumed;
static int power_callback(int unknown, int flags, void *arg)
{
	(void)unknown;
	(void)arg;
	if (flags & PSP_POWER_CB_RESUME_COMPLETE) psp_resumed = 1;
	return 0;
}
static int power_callback_thread(SceSize args, void *argp)
{
	(void)args;
	(void)argp;
	int id = sceKernelCreateCallback("3dvn power", power_callback, NULL);
	scePowerRegisterCallback(-1, id);
	sceKernelSleepThreadCB();
	return 0;
}
PSP_HEAP_SIZE_KB(-1024);
/* memory kept outside the heap: thread stacks and the Wi-Fi modules (Sync) come from it;
   without this, libcglue leaves under 1 MB, too little to start Wi-Fi on a real PSP */
PSP_HEAP_THRESHOLD_SIZE_KB(3072);
#define PSP_SCALE 1.125f
static int psp_enter_cross = 1;   /* the system's confirm button: X (1) or O (0) */

/* Memory outside the heap (thread stacks and system modules come from it), for boot.log. */
void vn_psp_log_memory(const char *where)
{
	struct mallinfo heap = mallinfo();
	vn_log("%s: free %u KB, largest block %u KB; heap %u KB, in use %u KB", where,
		(unsigned)(sceKernelTotalFreeMemSize() / 1024), (unsigned)(sceKernelMaxFreeMemSize() / 1024),
		(unsigned)(heap.arena / 1024), (unsigned)(heap.uordblks / 1024));
}

/* Seconds since 1970 (UTC) from the PSP's real-time clock: the C library's time() is not
   reliable on hardware (saves showed 01-01). */
time_t vn_psp_time(void)
{
	ScePspDateTime now;
	time_t t = 0;
	if (sceRtcGetCurrentClock(&now, 0) < 0 || sceRtcGetTime_t(&now, &t) < 0) return time(NULL);
	return t;
}

/* The back button's symbol (the one that is not confirm). */
const char *vn_psp_back_button(void)
{
	return psp_enter_cross ? "\xE2\x97\x8B" : "\xC3\x97";   /* U+25CB circle, U+00D7 cross */
}

/* The confirm button's symbol. */
const char *vn_psp_confirm_button(void)
{
	return psp_enter_cross ? "\xC3\x97" : "\xE2\x97\x8B";
}

#ifdef VN_DEBUG
static void save_screenshot(const char *name);
#endif

/* A yes/no question in the PSP's own message dialog (the system draws it, in the system's
   language and with its confirm button), over the picture that is on screen. 1 yes, 0 no,
   -1 if the dialog could not be shown. Blocks until it is answered. */
int vn_psp_ask(const char *message)
{
	static unsigned int __attribute__((aligned(16))) list[1024];
	pspUtilityMsgDialogParams params;
	memset(&params, 0, sizeof(params));
	params.base.size = sizeof(params);
	int language = PSP_SYSTEMPARAM_LANGUAGE_ENGLISH;
	sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &language);
	params.base.language = language;
	params.base.buttonSwap = psp_enter_cross ? PSP_UTILITY_ACCEPT_CROSS : PSP_UTILITY_ACCEPT_CIRCLE;
	params.base.graphicsThread = 0x11;
	params.base.accessThread = 0x13;
	params.base.fontThread = 0x12;
	params.base.soundThread = 0x10;
	params.mode = PSP_UTILITY_MSGDIALOG_MODE_TEXT;
	params.options = PSP_UTILITY_MSGDIALOG_OPTION_TEXT | PSP_UTILITY_MSGDIALOG_OPTION_YESNO_BUTTONS
		| PSP_UTILITY_MSGDIALOG_OPTION_DEFAULT_NO;
	snprintf(params.message, sizeof(params.message), "%s", message);

	/* the picture on screen, kept to show behind the dialog. SDL draws double-buffered (the
	   draw buffer is the one not shown); the buffers are swapped an even number of times
	   here, so SDL's own idea of which is which stays right. */
	void *shown = NULL;
	int width = 512, format = PSP_DISPLAY_PIXEL_FORMAT_8888;
	sceDisplayGetFrameBuf(&shown, &width, &format, PSP_DISPLAY_SETBUF_NEXTFRAME);
	if (shown == NULL || width <= 0) return -1;
	int bytes = format == PSP_DISPLAY_PIXEL_FORMAT_8888 ? 4 : 2;
	int gu_psm = format == PSP_DISPLAY_PIXEL_FORMAT_8888 ? GU_PSM_8888
		: format == PSP_DISPLAY_PIXEL_FORMAT_565 ? GU_PSM_5650
		: format == PSP_DISPLAY_PIXEL_FORMAT_5551 ? GU_PSM_5551 : GU_PSM_4444;
	size_t frame = (size_t)width * 272 * (size_t)bytes;
	unsigned char *saved = memalign(16, frame);
	if (saved == NULL) return -1;
	unsigned char *buffer0 = (unsigned char *)((uintptr_t)sceGeEdramGetAddr() | 0x40000000u);   /* uncached */
	unsigned char *shown_abs = (unsigned char *)(((uintptr_t)shown & 0x0fffffffu) | 0x40000000u);
	unsigned char *buffer1 = buffer0 + frame;
	memcpy(saved, shown_abs, frame);
	sceKernelDcacheWritebackAll();

	if (sceUtilityMsgDialogInitStart(&params) < 0) {
		free(saved);
		return -1;
	}
	unsigned char *draw = shown_abs == buffer0 ? buffer1 : buffer0;
	int swaps = 0, done = 0;
#ifdef VN_DEBUG
	static int asked;
	char shot[32];
	snprintf(shot, sizeof(shot), "dialog-%d", ++asked);
	vn_log("psp dialog %d shown", asked);   /* a test can answer it (and see it in shots/) */
#endif
	while (!done || (swaps & 1)) {
#ifdef VN_DEBUG
		if (swaps == 60) save_screenshot(shot);
#endif
		sceGuStart(GU_DIRECT, list);
		sceGuCopyImage(gu_psm, 0, 0, 480, 272, width, saved, 0, 0, width,
			(void *)((uintptr_t)draw & 0x0fffffffu));
		sceGuTexSync();
		sceGuFinish();
		sceGuSync(0, 0);
		if (!done) {
			switch (sceUtilityMsgDialogGetStatus()) {
			case PSP_UTILITY_DIALOG_VISIBLE: sceUtilityMsgDialogUpdate(1); break;
			case PSP_UTILITY_DIALOG_QUIT: sceUtilityMsgDialogShutdownStart(); break;
			case PSP_UTILITY_DIALOG_NONE: done = 1; break;
			default: break;
			}
		}
		sceDisplayWaitVblankStart();
		sceGuSwapBuffers();
		draw = draw == buffer0 ? buffer1 : buffer0;
		++swaps;
	}
	free(saved);
	/* the answering button is still down: wait until it is let go, so the game does not take
	   it as a new press */
	SceCtrlData pad;
	do {
		sceCtrlReadBufferPositive(&pad, 1);
	} while (pad.Buttons & (PSP_CTRL_CROSS | PSP_CTRL_CIRCLE));
	return params.base.result == 0 && params.buttonPressed == PSP_UTILITY_MSGDIALOG_RESULT_YES ? 1 : 0;
}
#endif

#define TOP_W 400
#define TOP_H 240
#ifdef VN_BOTTOM_W
#define BOTTOM_W VN_BOTTOM_W
#elif defined(__WIIU__)
#define BOTTOM_W 427   /* the GamePad's full 854x480 at 2x */
#else
#define BOTTOM_W 320
#endif
#define BOTTOM_H 240

/* ---------------------------------------------------------------- outputs */

/* A window with its renderer. PC: one window shows both screens. Wii U: the top
   screen goes to a TV-only window and the bottom screen to a GamePad-only one. */
typedef struct {
	SDL_Window *window;
	SDL_Renderer *renderer;
	int width, height;
} Output;

struct C3D_RenderTarget {
	int screen;            /* GFX_TOP or GFX_BOTTOM */
	int output;            /* index into outputs[] */
	float scale;           /* render-texture pixels per logical pixel */
	int logical_w, logical_h;
	SDL_Texture *texture;  /* render target, logical size * scale */
	SDL_Rect place;        /* where it is shown in its output window */
	u32 clear;
	int tex_w, tex_h;      /* the texture's size in pixels */
};

static Output outputs[2];
/* PC desktop mode (see sdl_compat.h) */
static int desktop, overlay_visible, fullscreen;
static int layout_changed;   /* Android: the phone was turned (one screen <-> two stacked) */
static u32 mouse_keys;            /* buttons the mouse pressed this frame (one-frame pulses) */
static Uint32 last_mouse_move;
static int output_count;
static C3D_RenderTarget targets[2];
static C3D_RenderTarget *current_target;
static int running = 1;

#ifdef __WIIU__
static float TOP_SCALE = 3.0f;      /* 1200x720 on a 720p TV; 4.5 (1800x1080) on a 1080p one */
#define BOTTOM_SCALE 2.0f           /* 640x480 on the 854x480 GamePad (its full resolution) */
#else
static float TOP_SCALE = 2.0f, BOTTOM_SCALE = 2.0f;
#endif


/* A phone held upright (Android, or VN_PORTRAIT=WxH on a PC to try it): the screens stacked.
   With the reader layout (the Reader display style) the scene spans the width at the top and
   the lower screen takes all the rest, as a text page: taller than 240 (vn_bottom_height). */
static int portrait_test, reader_layout;

static int phone_portrait(void)
{
#ifdef __ANDROID__
	return !desktop;
#else
	return portrait_test;
#endif
}

int vn_phone_portrait(void) { return phone_portrait(); }

/* The window's band free of the status bar (and camera cutout) and the gesture bar, which
   recent Android keeps over the app; the activity reports them (VN_INSET_TOP / _BOTTOM). */
static void usable_band(const Output *out, int *top, int *bottom)
{
	const char *t = getenv("VN_INSET_TOP"), *b = getenv("VN_INSET_BOTTOM");
	int it = t != NULL ? atoi(t) : 0, ib = b != NULL ? atoi(b) : 0;
	if (it < 0 || it > out->height / 4) it = 0;
	if (ib < 0 || ib > out->height / 4) ib = 0;
	*top = it;
	*bottom = out->height - ib;
}
void vn_set_reader_layout(int on) { reader_layout = on; }

/* Reader: the part of the top screen shown (top-screen units; 0, 0 = all of it), e.g. only a
   4:3 picture's width, so the picture fills the phone's width */
static float top_crop_x0, top_crop_x1;
void vn_set_top_crop(float x0, float x1)
{
	top_crop_x0 = x0;
	top_crop_x1 = x1;
}

static float top_shown_w(void)
{
	return phone_portrait() && reader_layout != 2 && top_crop_x1 > top_crop_x0 ? top_crop_x1 - top_crop_x0
		: (float)targets[GFX_TOP].logical_w;
}
int vn_bottom_height(void) { return targets[GFX_BOTTOM].logical_h > 0 ? targets[GFX_BOTTOM].logical_h : BOTTOM_H; }

/* Reader layout: the lower screen's logical height for this window (taller than 240: a text
   page); its texture is made again to the size it is shown at (fit_targets_to_places). */
static float top_fit_for_width(int width);
static void size_bottom_target(void)
{
	C3D_RenderTarget *t = &targets[GFX_BOTTOM];
	int want_h = BOTTOM_H;
	if (phone_portrait() && reader_layout) {
		Output *out = &outputs[t->output];
		SDL_GetRendererOutputSize(out->renderer, &out->width, &out->height);
		int band_top, band_bottom;
		usable_band(out, &band_top, &band_bottom);
		/* 1: the scene above the page; 2: the page alone (guide, backlog, saves) */
		float top_h = reader_layout == 2 ? 0.0f : (float)(int)((float)TOP_H * top_fit_for_width(out->width));
		float want_scale = (float)out->width / (float)BOTTOM_W;
		want_h = (int)(((float)(band_bottom - band_top) - top_h) / want_scale);
		if (want_h < BOTTOM_H) want_h = BOTTOM_H;
	}
	t->logical_h = want_h;
}

/* Picture scaling (Options, PC and Android): 0 smooth (linear, as before), 1 sharp (each art
   pixel enlarged to a whole number of pixels, then one small smooth step to the size drawn:
   "sharp bilinear"), 2 pixel perfect (as 1, with the scene shown at the largest whole multiple
   of the game's art that fits: borders round it). Text is drawn by the font at the window's
   own pixels in every mode. */
static int picture_scaling;
/* the game's art pixels per top-screen unit (its HD pictures' size over the 3DS-size ones:
   Ever17's 800x600 for 320x240 is 2.5); 0: no game art (menus), no whole-multiple snapping */
static float art_density;

void vn_set_picture_scaling(int mode) { picture_scaling = mode >= 0 && mode <= 2 ? mode : 0; }
void vn_set_art_density(float density) { art_density = density > 0.0f ? density : 0.0f; }

/* Pixel perfect: the largest scale at most `fit` showing the art at a whole multiple (none
   smaller than 1:1; art larger than the window keeps the fit). */
static float snap_fit(float fit)
{
	if (picture_scaling != 2 || art_density <= 0.0f) return fit;
	float k = floorf(fit / art_density + 0.001f);
	return k >= 1.0f ? k * art_density : fit;
}

/* Reader layout: the scene's scale for a phone this wide. Cropped to a narrow part (a game's
   phone in use) it grows, but leaves the page below a quarter of the height for its buttons. */
static float top_fit_for_width(int width)
{
	float fit = (float)width / top_shown_w();
	if (phone_portrait() && reader_layout == 1 && top_crop_x1 > top_crop_x0) {
		Output *out = &outputs[targets[GFX_TOP].output];
		int band_top, band_bottom;
		usable_band(out, &band_top, &band_bottom);
		float most = (float)(band_bottom - band_top) * 0.74f / (float)TOP_H;
		if (most > 0.0f && fit > most) fit = most;
	}
	return snap_fit(fit);
}

/* A phone upright: where the last tap on the scene landed, in scene units (the crop allowed
   for), for the engine to hit-test what is drawn there (the game's phone) */
static float top_tap_x, top_tap_y;
static int top_tap_pending;

static void note_top_tap(int output, float x, float y)
{
	C3D_RenderTarget *t = &targets[GFX_TOP];
	if (t->output != output || t->place.w <= 0 || t->place.h <= 0) return;
	if (x < t->place.x || y < t->place.y || x >= t->place.x + t->place.w || y >= t->place.y + t->place.h) {
		/* beside the scene (the bars round the enlarged phone): a tap on nothing */
		top_tap_x = top_tap_y = -1.0f;
		top_tap_pending = 1;
		return;
	}
	float x0 = top_crop_x1 > top_crop_x0 ? top_crop_x0 : 0.0f;
	top_tap_x = x0 + (x - (float)t->place.x) * top_shown_w() / (float)t->place.w;
	top_tap_y = (y - (float)t->place.y) * (float)TOP_H / (float)t->place.h;
	top_tap_pending = 1;
}

int vn_take_top_tap(float *x, float *y)
{
	if (!top_tap_pending) return 0;
	top_tap_pending = 0;
	*x = top_tap_x;
	*y = top_tap_y;
	return 1;
}

static void place_targets(void)
{
#ifdef __WIIU__
	for (int i = 0; i < 2; ++i) {
		Output *out = &outputs[targets[i].output];
		int w = (int)(targets[i].logical_w * targets[i].scale), h = (int)(targets[i].logical_h * targets[i].scale);
		targets[i].place = (SDL_Rect){(out->width - w) / 2, (out->height - h) / 2, w, h};
	}
#else
	if (desktop) {
		/* the top screen fits the window (bars where the shape differs); the bottom screen,
		   when shown, is a centred overlay three quarters of its height */
		Output *out = &outputs[0];
		SDL_GetRendererOutputSize(out->renderer, &out->width, &out->height);
		float lw = (float)targets[GFX_TOP].logical_w, lh = TOP_H;
		float fit = fminf(out->width / lw, out->height / lh);
#ifdef __PSP__
		fit = PSP_SCALE;   /* 480x270, the render target's own size */
#endif
		float scene_fit = snap_fit(fit);
		int w = (int)(lw * scene_fit), h = (int)(lh * scene_fit);
		targets[GFX_TOP].place = (SDL_Rect){(out->width - w) / 2, (out->height - h) / 2, w, h};
#ifdef __PSP__
		int oh = h, ow = oh * BOTTOM_W / BOTTOM_H;   /* a small screen: the overlay at full height */
#else
		int oh = (int)(lh * fit) * 3 / 4, ow = oh * BOTTOM_W / BOTTOM_H;   /* as large as without borders */
#endif
		targets[GFX_BOTTOM].place = overlay_visible == 1
			? (SDL_Rect){(out->width - ow) / 2, (out->height - oh) / 2, ow, oh} : (SDL_Rect){0, 0, 0, 0};
		return;
	}
	if (phone_portrait() && reader_layout) {   /* the scene across the top, the page below it */
		Output *out = &outputs[0];
		SDL_GetRendererOutputSize(out->renderer, &out->width, &out->height);
		int band_top, band_bottom;
		usable_band(out, &band_top, &band_bottom);
		float fit = top_fit_for_width(out->width);
		int th = reader_layout == 2 ? 0 : (int)((float)TOP_H * fit);
		int tw = th > 0 ? (int)lroundf(top_shown_w() * fit) : 0;
		if (tw > out->width) tw = out->width;
		targets[GFX_TOP].place = (SDL_Rect){(out->width - tw) / 2, band_top, tw, th};
		targets[GFX_BOTTOM].place = (SDL_Rect){0, band_top + th, out->width, band_bottom - band_top - th};
		return;
	}
	if (phone_portrait()) {   /* phone held upright: the two screens stacked, as large as the window allows */
		Output *out = &outputs[0];
		SDL_GetRendererOutputSize(out->renderer, &out->width, &out->height);
		int band_top, band_bottom;
		usable_band(out, &band_top, &band_bottom);
		/* each screen as wide as the phone (the lower one is narrower, 320 against 427), both
		   smaller only if together they would not fit the height */
		float top_fit = out->width / top_shown_w(), bottom_fit = out->width / (float)BOTTOM_W;
		float total = (float)TOP_H * top_fit + (float)BOTTOM_H * bottom_fit, room = (float)(band_bottom - band_top);
		if (total > room) {
			top_fit *= room / total;
			bottom_fit *= room / total;
		}
		top_fit = snap_fit(top_fit);
		int tw = (int)(top_shown_w() * top_fit), th = (int)(TOP_H * top_fit);
		int bw = (int)(BOTTOM_W * bottom_fit), bh = (int)(BOTTOM_H * bottom_fit);
		int y0 = band_top + (band_bottom - band_top - th - bh) / 2;
		targets[GFX_TOP].place = (SDL_Rect){(out->width - tw) / 2, y0, tw, th};
		targets[GFX_BOTTOM].place = (SDL_Rect){(out->width - bw) / 2, y0 + th, bw, bh};
		return;
	}
	int top_w = (int)(targets[GFX_TOP].logical_w * TOP_SCALE), top_h = (int)(TOP_H * TOP_SCALE);
	int bottom_w = (int)(BOTTOM_W * BOTTOM_SCALE), bottom_h = (int)(BOTTOM_H * BOTTOM_SCALE);
	targets[GFX_TOP].place = (SDL_Rect){0, 0, top_w, top_h};
	targets[GFX_BOTTOM].place = (SDL_Rect){(top_w - bottom_w) / 2, top_h, bottom_w, bottom_h};
#endif
}

#if !defined(__WIIU__) && !defined(__PSP__)
/* Each screen's render texture at the size it is shown (after place_targets), so what is drawn
   into it, above all the text the font rasterises at that scale, reaches the window pixel for
   pixel instead of being resampled once more (it was made for the display's height: a smaller
   window shrank it, softening the text). Made again when the window or layout changes. */
static void fit_targets_to_places(void)
{
	SDL_RendererInfo info;
	int max_size = SDL_GetRendererInfo(outputs[0].renderer, &info) == 0 && info.max_texture_width > 0
		? (info.max_texture_width < info.max_texture_height ? info.max_texture_width : info.max_texture_height) : 16384;
	for (int i = 0; i < 2; ++i) {
		C3D_RenderTarget *t = &targets[i];
		SDL_Rect p = t->place;
		if (p.w <= 0 || p.h <= 0) continue;   /* not shown (the desktop's lower-screen overlay): kept */
		float shown_w = i == GFX_TOP ? top_shown_w() : (float)t->logical_w;
		int cropped = shown_w < (float)t->logical_w;
		/* the larger of the two: the drawing covers the place (at most a pixel cut off) */
		float scale = fmaxf((float)p.w / shown_w, (float)p.h / (float)t->logical_h);
		int w = cropped ? (int)ceilf((float)t->logical_w * scale) : p.w, h = p.h;
		if (w > max_size || h > max_size) {   /* too big for the GPU: smaller, scaled when shown */
			float shrink = fminf((float)max_size / (float)w, (float)max_size / (float)h);
			scale *= shrink;
			w = (int)((float)w * shrink);
			h = (int)((float)h * shrink);
		}
		t->scale = scale;
		if (t->texture != NULL && w == t->tex_w && h == t->tex_h) continue;
		SDL_Texture *texture = SDL_CreateTexture(outputs[t->output].renderer, SDL_PIXELFORMAT_RGBA32,
			SDL_TEXTUREACCESS_TARGET, w, h);
		if (texture == NULL) {   /* keep the old one, drawn at its own scale */
			if (t->tex_w > 0) t->scale = (float)t->tex_h / (float)t->logical_h;
			continue;
		}
		if (t->texture != NULL) SDL_DestroyTexture(t->texture);
		SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
		SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
		t->texture = texture;
		t->tex_w = w;
		t->tex_h = h;
	}
}
#endif

/* Start-up trace in <ROOT_DIR>/boot.log, for diagnosing a console or emulator that shows nothing. */
static void boot_log(const char *format, ...);
#ifdef VN_DEBUG
#define boot_debug(...) boot_log(__VA_ARGS__)
#else
#define boot_debug(...) ((void)0)
#endif
static void boot_log(const char *format, ...)
{
	static FILE *file;
	static int tried;
	static SDL_mutex *lock;   /* worker threads log too; the first line comes from the main thread */
	if (!tried) {
		tried = 1;
		file = fopen(ROOT_DIR "/boot.log", "w");
		lock = SDL_CreateMutex();
	}
	if (lock != NULL) SDL_LockMutex(lock);
	va_list args;
#ifdef __WIIU__
	char line[256];
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	OSReport("3DVN: %s\n", line);
#endif
	if (file == NULL) {
		if (lock != NULL) SDL_UnlockMutex(lock);
		return;
	}
	va_start(args, format);
	vfprintf(file, format, args);
	va_end(args);
	fputc('\n', file);
	fflush(file);
#ifdef __PSP__
	/* the memory stick's directory entry (the file's size) is written on close: reopen so
	   the lines before a hang survive holding the power switch */
	fclose(file);
	file = fopen(ROOT_DIR "/boot.log", "a");
#endif
	if (lock != NULL) SDL_UnlockMutex(lock);
}

#if !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
#include "app_icon.h"
unsigned char *stbi_load_from_memory(const unsigned char *buffer, int len, int *x, int *y, int *channels,
	int desired_channels);   /* source/stb_image.h, built in main.c */
void stbi_image_free(void *data);

/* PC: the 3DVN icon on the window (taskbar, alt-tab; Wayland through xdg-toplevel-icon). */
static void set_window_icon(SDL_Window *window)
{
	int w, h, channels;
	unsigned char *pixels = stbi_load_from_memory(app_icon_png, (int)sizeof(app_icon_png), &w, &h, &channels, 4);
	if (pixels == NULL) return;
	SDL_Surface *icon = SDL_CreateRGBSurfaceWithFormatFrom(pixels, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
	if (icon != NULL) {
		SDL_SetWindowIcon(window, icon);
		SDL_FreeSurface(icon);
	}
	stbi_image_free(pixels);
}
#endif

void gfxInitDefault(void)
{
#if !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__) && !defined(_WIN32)
	/* Linux AppImage (the runtime sets APPIMAGE): the image is read-only, so games, saves and
	   settings go in $XDG_DATA_HOME/3dvn (~/.local/share/3dvn); ROOT_DIR is relative. */
	if (getenv("APPIMAGE") != NULL) {
		char data[1024];
		const char *xdg = getenv("XDG_DATA_HOME"), *home = getenv("HOME");
		if (xdg != NULL && xdg[0] == '/') snprintf(data, sizeof(data), "%s", xdg);
		else if (home != NULL) snprintf(data, sizeof(data), "%s/.local/share", home);
		else data[0] = '\0';
		if (data[0] != '\0') {
			char games[1100];
			snprintf(games, sizeof(games), "%s/3dvn/games", data);
			for (char *p = games + 1; *p; ++p) {   /* mkdir -p */
				if (*p != '/') continue;
				*p = '\0';
				mkdir(games, 0755);
				*p = '/';
			}
			mkdir(games, 0755);
			if (chdir(data) != 0) fprintf(stderr, "3DVN: cannot use %s\n", data);
		}
	}
#endif
#ifdef __ANDROID__
	/* games, saves and settings under the app's files folder (ROOT_DIR is relative), which
	   a PC reaches over USB at Android/data/<app>/files; Back stays with the app (menu / back) */
	const char *files = SDL_AndroidGetExternalStoragePath();
	if (files == NULL || chdir(files) != 0) {
		files = SDL_AndroidGetInternalStoragePath();
		if (files != NULL) chdir(files);
	}
	SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
	SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight Portrait");
#endif
#ifdef __PSP__
	/* The Wi-Fi modules (for Sync) load first thing: a real PSP froze loading them once
	   graphics, sound and the clock change were running, and loads them fine here. */
	ftp_net_load_modules();
	scePowerSetClockFrequency(333, 333, 166);   /* decoding and drawing both want it */
	{
		SceUID thread = sceKernelCreateThread("3dvn power", power_callback_thread, 0x11, 0x1000, 0, NULL);
		if (thread >= 0) sceKernelStartThread(thread, 0, NULL);
	}
	sceCtrlSetSamplingCycle(0);
	sceCtrlSetSamplingMode(PSP_CTRL_MODE_ANALOG);
	{
		int swap = 1;
		if (sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &swap) == 0) psp_enter_cross = swap == 1;
	}
#endif
#ifndef VN_DEBUG
	remove(ROOT_DIR "/boot.log");   /* written again only if this run hits a problem */
#endif
	boot_debug("3DVN SDL start, root %s", ROOT_DIR);
#ifdef __PSP__
	{   /* local time as the PSP's settings have it (time zone, daylight saving) */
		int zone = 0, summer = 0;
		sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_TIMEZONE, &zone);   /* minutes east of UTC */
		sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_DAYLIGHTSAVINGS, &summer);
		int east = zone + (summer == PSP_SYSTEMPARAM_DAYLIGHTSAVINGS_SAVING ? 60 : 0);
		char tz[32];   /* POSIX: the offset to add to local time to get UTC */
		snprintf(tz, sizeof(tz), "LOC%c%d:%02d", east > 0 ? '-' : '+', abs(east) / 60, abs(east) % 60);
		setenv("TZ", tz, 1);
		tzset();
		boot_debug("time zone %s", tz);
	}
#ifdef VN_DEBUG
	vn_psp_log_memory("start");
#endif
#endif
#if !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
	/* PC: the window's app id is "3dvn", so the desktop matches it to 3dvn.desktop (name, icon)
	   however it was started. SDL3 (also under sdl2-compat) reads SDL_APP_ID; SDL2 the class. */
	SDL_SetHint("SDL_APP_ID", "3dvn");
	SDL_SetHint("SDL_VIDEO_WAYLAND_WMCLASS", "3dvn");
	SDL_SetHint("SDL_VIDEO_X11_WMCLASS", "3dvn");
#endif
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		boot_log("SDL_Init failed: %s", SDL_GetError());
		exit(1);
	}
	TTF_Init();
	boot_debug("SDL_Init ok, video driver %s", SDL_GetCurrentVideoDriver());
	Uint32 renderer_flags = SDL_RENDERER_ACCELERATED | SDL_RENDERER_TARGETTEXTURE | SDL_RENDERER_PRESENTVSYNC;
	if (getenv("VN_SOFTWARE_RENDERER") != NULL) {
		renderer_flags = SDL_RENDERER_SOFTWARE | SDL_RENDERER_TARGETTEXTURE;
	}
#ifdef __WIIU__
	/* One GX2 swap updates TV and GamePad together. Presenting each window would swap twice
	   per frame (each screen alternating between new and stale buffers: flicker), so the TV
	   window never swaps and the GamePad window, presented last, swaps both. */
	/* Match the console's TV output: 1080p when it is set to 1080p, else 720p. */
	int tv_w = 1280, tv_h = 720;
	for (int d = 0; d < SDL_GetNumVideoDisplays(); ++d) {
		SDL_DisplayMode mode;
		if (SDL_GetDesktopDisplayMode(d, &mode) == 0) {
			boot_debug("display %d: %dx%d", d, mode.w, mode.h);
			if (d == 0 && mode.w >= 1920 && mode.h >= 1080) {
				tv_w = 1920;
				tv_h = 1080;
			}
		}
	}
	outputs[0].window = SDL_CreateWindow("3DVN", 0, 0, tv_w, tv_h,
		SDL_WINDOW_WIIU_TV_ONLY | SDL_WINDOW_WIIU_PREVENT_SWAP);
	if (outputs[0].window == NULL && tv_h > 720) {   /* fall back to 720p */
		boot_log("1080p TV window failed: %s", SDL_GetError());
		tv_w = 1280;
		tv_h = 720;
		outputs[0].window = SDL_CreateWindow("3DVN", 0, 0, tv_w, tv_h,
			SDL_WINDOW_WIIU_TV_ONLY | SDL_WINDOW_WIIU_PREVENT_SWAP);
	}
	TOP_SCALE = tv_h >= 1080 ? 4.5f : 3.0f;
	outputs[1].window = SDL_CreateWindow("3DVN", 0, 0, 854, 480, SDL_WINDOW_WIIU_GAMEPAD_ONLY);
	output_count = 2;
	targets[GFX_TOP] = (C3D_RenderTarget){GFX_TOP, 0, TOP_SCALE, TOP_W, TOP_H, NULL, {0}, 0};
	targets[GFX_BOTTOM] = (C3D_RenderTarget){GFX_BOTTOM, 1, BOTTOM_SCALE, BOTTOM_W, BOTTOM_H, NULL, {0}, 0};
#else
	const char *scale = getenv("VN_SCALE");
	if (scale != NULL && atof(scale) >= 1.0) {
		TOP_SCALE = BOTTOM_SCALE = (float)atof(scale);
	}
	desktop = getenv("VN_DESKTOP") != NULL || (getenv("VN_DUAL") == NULL && getenv("VN_SCRIPT") == NULL);
	int portrait_w = 0, portrait_h = 0;   /* VN_PORTRAIT=540x1200: a phone held upright, to try it */
	if (getenv("VN_PORTRAIT") != NULL && sscanf(getenv("VN_PORTRAIT"), "%dx%d", &portrait_w, &portrait_h) == 2
		&& portrait_w > 0 && portrait_h > portrait_w) {
		portrait_test = 1;
		desktop = 0;
	}
#ifdef __ANDROID__
	desktop = 1;   /* phones and tablets: the single-screen layout, full screen */
	SDL_DisableScreenSaver();   /* keep the screen on while reading */
#endif
#ifdef __PSP__
	desktop = 1;
#endif
	int top_logical = getenv("VN_WIDE") != NULL || desktop ? 427 : TOP_W;   /* wide layout (as on a TV) */
	int width = (int)(top_logical * TOP_SCALE), height = (int)((TOP_H + BOTTOM_H) * TOP_SCALE);
	Uint32 window_flags = 0;
	if (desktop) {
		/* one window, 16:9, sized to the screen; render sharply for the screen's height */
		SDL_DisplayMode mode;
		int screen_h = SDL_GetDesktopDisplayMode(0, &mode) == 0 ? mode.h : 1080;
#ifdef __ANDROID__
		if (mode.w < screen_h) screen_h = mode.w;   /* landscape: the short side */
#endif
		if (getenv("VN_SCALE") == NULL) {
			TOP_SCALE = (float)screen_h / TOP_H;
			BOTTOM_SCALE = TOP_SCALE * 0.75f;
		}
		height = screen_h * 2 / 3;
		width = height * 16 / 9;
		window_flags = SDL_WINDOW_RESIZABLE;
		fullscreen = getenv("VN_FULLSCREEN") != NULL;
#ifdef __ANDROID__
		fullscreen = 1;
#endif
		if (fullscreen) window_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
#ifdef __PSP__
		TOP_SCALE = BOTTOM_SCALE = PSP_SCALE;
		width = 480;
		height = 272;
		window_flags = 0;
		fullscreen = 0;
#endif
	}
	if (portrait_test) {
		top_logical = 427;   /* as on a phone */
		width = portrait_w;
		height = portrait_h;
		TOP_SCALE = (float)portrait_w / (float)top_logical;
		BOTTOM_SCALE = (float)portrait_w / (float)BOTTOM_W;
	}
	outputs[0].window = SDL_CreateWindow("3DVN", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
		width, height, window_flags);
	output_count = 1;
	targets[GFX_TOP] = (C3D_RenderTarget){GFX_TOP, 0, TOP_SCALE, top_logical, TOP_H, NULL, {0}, 0};
	targets[GFX_BOTTOM] = (C3D_RenderTarget){GFX_BOTTOM, 0, BOTTOM_SCALE, BOTTOM_W, BOTTOM_H, NULL, {0}, 0};
#endif
	for (int i = 0; i < output_count; ++i) {
		if (outputs[i].window == NULL) {
			fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
			boot_log("SDL_CreateWindow %d failed: %s", i, SDL_GetError());
			exit(1);
		}
		Uint32 flags = renderer_flags;
#ifdef __WIIU__
		if (i == 0) flags &= ~(Uint32)SDL_RENDERER_PRESENTVSYNC;   /* only the swapping window waits */
#endif
		outputs[i].renderer = SDL_CreateRenderer(outputs[i].window, -1, flags);
		if (outputs[i].renderer == NULL) {
			outputs[i].renderer = SDL_CreateRenderer(outputs[i].window, -1,
				SDL_RENDERER_SOFTWARE | SDL_RENDERER_TARGETTEXTURE);
		}
		SDL_GetWindowSize(outputs[i].window, &outputs[i].width, &outputs[i].height);
		boot_debug("output %d: %dx%d, renderer %s", i, outputs[i].width, outputs[i].height,
			outputs[i].renderer != NULL ? "ok" : SDL_GetError());
		SDL_SetRenderDrawBlendMode(outputs[i].renderer, SDL_BLENDMODE_BLEND);
#if !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
		set_window_icon(outputs[i].window);
#endif
	}
	for (int i = 0; i < 2; ++i) {
		C3D_RenderTarget *t = &targets[i];
#ifdef __PSP__
		/* 16-bit: VRAM is 2 MB and the 16-bit screen takes 0.55 MB. Two 480x270 targets are
		   512x512 textures, 1 MB each at 32 bits: they would not both fit, and SDL would copy
		   one out to main memory with the CPU every frame (slow, and black in PPSSPP's
		   hardware renderers, where the CPU does not see what the GPU drew). */
		t->texture = SDL_CreateTexture(outputs[t->output].renderer, SDL_PIXELFORMAT_BGR565,
			SDL_TEXTUREACCESS_TARGET, (int)(t->logical_w * t->scale), (int)(t->logical_h * t->scale));
#else
		t->texture = SDL_CreateTexture(outputs[t->output].renderer, SDL_PIXELFORMAT_RGBA32,
			SDL_TEXTUREACCESS_TARGET, (int)(t->logical_w * t->scale), (int)(t->logical_h * t->scale));
#endif
		t->tex_w = (int)(t->logical_w * t->scale);
		t->tex_h = (int)(t->logical_h * t->scale);
#ifdef __PSP__
		/* the PSP's GPU keeps the stencil in a render target's alpha bits, so drawing into it
		   leaves alpha undefined (0 in PPSSPP): copy both screens opaque, they are anyway */
		SDL_SetTextureBlendMode(t->texture, SDL_BLENDMODE_NONE);
#else
		SDL_SetTextureBlendMode(t->texture, SDL_BLENDMODE_BLEND);
#endif
	}
	place_targets();
	boot_debug("targets ready: top %p, bottom %p, window %s", (void *)targets[0].texture, (void *)targets[1].texture,
		SDL_GetPixelFormatName(SDL_GetWindowPixelFormat(outputs[0].window)));
#ifdef GAMECONTROLLERDB_COUNT
	/* The community mappings, before any pad is opened. They come in at API priority: SDL's own
	   mappings for the same pad give way, SDL_GAMECONTROLLERCONFIG(_FILE) from the user wins. */
	{
		int before = SDL_GameControllerNumMappings(), failed = 0;
		for (int i = 0; i < GAMECONTROLLERDB_COUNT; ++i)
			if (SDL_GameControllerAddMapping(gamecontrollerdb[i]) < 0) ++failed;
		if (getenv("VN_PAD_DEBUG") != NULL)
			fprintf(stderr, "gamecontrollerdb: %d mappings, %d before, %d now, %d failed\n",
				GAMECONTROLLERDB_COUNT, before, SDL_GameControllerNumMappings(), failed);
	}
#endif
	for (int i = 0; i < SDL_NumJoysticks(); ++i) {
		if (SDL_IsGameController(i)) SDL_GameControllerOpen(i);
	}
}

void gfxExit(void)
{
	for (int i = 0; i < output_count; ++i) {
		SDL_DestroyRenderer(outputs[i].renderer);
		SDL_DestroyWindow(outputs[i].window);
	}
	TTF_Quit();
	SDL_Quit();
}

static u64 paused_ms;   /* time spent with the PSP's HOME menu open, left out of the clock */
u64 osGetTime(void) { return SDL_GetTicks64() - paused_ms; }
void *linearAlloc(size_t size) { return malloc(size); }
void linearFree(void *mem) { free(mem); }

C3D_RenderTarget *C2D_CreateScreenTarget(gfxScreen_t screen, gfx3dSide_t side)
{
	(void)side;
	return &targets[screen == GFX_BOTTOM ? GFX_BOTTOM : GFX_TOP];
}

/* ---------------------------------------------------------------- textures */

typedef struct {
	SDL_Texture *texture[2];   /* one per output renderer */
	SDL_Texture *sharp[2];     /* sharp scaling: the picture enlarged k times with sharp pixels */
	int sharp_k[2];
	unsigned sharp_generation[2];
} TexHandle;

static unsigned sharp_generation = 1;
static unsigned tex_changes;   /* bumped whenever a texture's pixels change */   /* render-target contents lost (Android): made again */

static void drop_sharp(TexHandle *handle, int output)
{
	if (handle->sharp[output] != NULL) SDL_DestroyTexture(handle->sharp[output]);
	handle->sharp[output] = NULL;
	handle->sharp_k[output] = 0;
}

bool C3D_TexInit(C3D_Tex *tex, u16 width, u16 height, GPU_TEXCOLOR format)
{
	(void)format;
	memset(tex, 0, sizeof(*tex));
	tex->data = calloc((size_t)width * height, 4);
	tex->handle = calloc(1, sizeof(TexHandle));
	if (tex->data == NULL || tex->handle == NULL) {
		free(tex->data);
		free(tex->handle);
		return false;
	}
	tex->width = width;
	tex->height = height;
	tex->dirty = 1;
	++tex_changes;   /* a picture changed: the next frame is drawn (frame_same) */
	tex->linear_filter = 1;
	return true;
}

void C3D_TexDelete(C3D_Tex *tex)
{
	TexHandle *handle = tex->handle;
	if (handle != NULL) {
		for (int i = 0; i < 2; ++i) {
			if (handle->texture[i] != NULL) SDL_DestroyTexture(handle->texture[i]);
			drop_sharp(handle, i);
		}
	}
	free(handle);
	free(tex->data);
	free(tex->hd_data);
	memset(tex, 0, sizeof(*tex));
}

void C3D_TexSetFilter(C3D_Tex *tex, GPU_TEXTURE_FILTER_PARAM mag, GPU_TEXTURE_FILTER_PARAM min)
{
	(void)min;
	tex->linear_filter = mag == GPU_LINEAR;
}

void C3D_TexUploadRGBA(C3D_Tex *tex, const unsigned char *pixels, int width, int height)
{
	if (tex->shrunk) {   /* new pixels: the smaller copy of the old ones is stale */
		free(tex->hd_data);
		tex->hd_data = NULL;
		tex->shrunk = 0;
	}
	tex->failed = 0;
	tex->opaque = 1;
	for (int y = 0; y < height && tex->opaque; ++y) {
		const unsigned char *row = pixels + (size_t)y * width * 4;
		for (int x = 0; x < width; ++x) {
			if (row[x * 4 + 3] != 255) {
				tex->opaque = 0;
				break;
			}
		}
	}
	if (tex->data == NULL) {   /* dropped after the last upload (PSP, see texture_for) */
		tex->data = calloc((size_t)tex->width * tex->height, 4);
		if (tex->data == NULL) return;
	}
	for (int y = 0; y < height && y < tex->height; ++y) {
		memcpy((unsigned char *)tex->data + (size_t)y * tex->width * 4, pixels + (size_t)y * width * 4,
			(size_t)(width < tex->width ? width : tex->width) * 4);
	}
	tex->dirty = 1;
	++tex_changes;   /* a picture changed: the next frame is drawn (frame_same) */
}

void C3D_TexUploadHD(C3D_Tex *tex, const unsigned char *pixels, int width, int height,
	int logical_w, int logical_h)
{
	void *copy = malloc((size_t)width * height * 4);
	if (copy == NULL) boot_log("%u ms: out of memory for a %dx%d HD image", (unsigned)SDL_GetTicks(), width, height);
	if (copy == NULL || logical_w <= 0 || logical_h <= 0) {
		free(copy);
		return;
	}
	memcpy(copy, pixels, (size_t)width * height * 4);
	free(tex->hd_data);
	tex->hd_data = copy;
	tex->hd_w = width;
	tex->hd_h = height;
	tex->density_x = (float)width / (float)logical_w;
	tex->density_y = (float)height / (float)logical_h;
	tex->dirty = 1;
	++tex_changes;   /* a picture changed: the next frame is drawn (frame_same) */
}

int (*vn_texture_memory_hook)(void);

/* An SDL texture holding the pixels. PSP: opaque images as BGR565, which is what the screen
   shows anyway, at half the memory. */
static SDL_Texture *make_texture(SDL_Renderer *renderer, const void *pixels, int w, int h, int opaque)
{
#ifdef __PSP__
	if (opaque) {
		void *packed = malloc((size_t)w * h * 2);
		if (packed == NULL) return NULL;
		SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_BGR565, SDL_TEXTUREACCESS_STATIC, w, h);
		if (texture != NULL) {
			SDL_ConvertPixels(w, h, SDL_PIXELFORMAT_RGBA32, pixels, w * 4, SDL_PIXELFORMAT_BGR565, packed, w * 2);
			SDL_UpdateTexture(texture, NULL, packed, w * 2);
		}
		free(packed);
		return texture;
	}
#else
	(void)opaque;
#endif
	SDL_Texture *texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, w, h);
	if (texture != NULL) SDL_UpdateTexture(texture, NULL, pixels, w * 4);
	return texture;
}

#ifdef __PSP__
#define PSP_TEXTURE_MAX 512   /* the GPU's limit, in either direction */
/* Replaces a texture too big for the PSP's GPU with one halved (or quartered...) until it
   fits, drawn at the same size through the HD path (density below 1). Colours average by
   alpha, so edges of transparent sprites don't darken. */
static void psp_shrink_to_fit(C3D_Tex *tex)
{
	int f = 2;
	while (tex->width / f > PSP_TEXTURE_MAX || tex->height / f > PSP_TEXTURE_MAX) f *= 2;
	int w = tex->width / f, h = tex->height / f;
	unsigned char *out = malloc((size_t)w * h * 4);
	if (out == NULL) return;
	const unsigned char *in = tex->data;
	for (int y = 0; y < h; ++y) {
		for (int x = 0; x < w; ++x) {
			unsigned r = 0, g = 0, b = 0, a = 0;
			for (int dy = 0; dy < f; ++dy) {
				const unsigned char *p = in + ((size_t)(y * f + dy) * tex->width + (size_t)x * f) * 4;
				for (int dx = 0; dx < f; ++dx, p += 4) {
					r += p[0] * p[3];
					g += p[1] * p[3];
					b += p[2] * p[3];
					a += p[3];
				}
			}
			unsigned char *q = out + ((size_t)y * w + x) * 4;
			q[0] = a ? (unsigned char)(r / a) : 0;
			q[1] = a ? (unsigned char)(g / a) : 0;
			q[2] = a ? (unsigned char)(b / a) : 0;
			q[3] = (unsigned char)(a / (unsigned)(f * f));
		}
	}
	free(tex->hd_data);
	tex->hd_data = out;
	tex->hd_w = w;
	tex->hd_h = h;
	tex->density_x = tex->density_y = 1.0f / (float)f;
	tex->shrunk = 1;
	free(tex->data);   /* the copy is what gets drawn */
	tex->data = NULL;
}
#endif

static SDL_Texture *texture_for(C3D_Tex *tex, int output)
{
	TexHandle *handle = tex->handle;
	if (handle == NULL) return NULL;
	const void *pixels = tex->hd_data != NULL ? tex->hd_data : tex->data;
	int w = tex->hd_data != NULL ? tex->hd_w : tex->width, h = tex->hd_data != NULL ? tex->hd_h : tex->height;
	if (tex->dirty) {
		for (int i = 0; i < 2; ++i) {
			if (handle->texture[i] != NULL) {   /* size may have changed (HD upload): recreate */
				SDL_DestroyTexture(handle->texture[i]);
				handle->texture[i] = NULL;
			}
			drop_sharp(handle, i);
		}
		tex->dirty = 0;
	}
#ifdef __PSP__
	if (handle->texture[output] == NULL && tex->hd_data == NULL && tex->data != NULL
		&& (w > PSP_TEXTURE_MAX || h > PSP_TEXTURE_MAX)) {
		psp_shrink_to_fit(tex);
		pixels = tex->hd_data != NULL ? tex->hd_data : tex->data;
		w = tex->hd_data != NULL ? tex->hd_w : tex->width;
		h = tex->hd_data != NULL ? tex->hd_h : tex->height;
	}
#endif
	if (handle->texture[output] == NULL) {
		if (pixels == NULL) return NULL;
		SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, tex->linear_filter ? "1" : "0");
		SDL_Texture *texture = make_texture(outputs[output].renderer, pixels, w, h, tex->opaque);
		if (texture == NULL && vn_texture_memory_hook != NULL && vn_texture_memory_hook() > 0) {
			texture = make_texture(outputs[output].renderer, pixels, w, h, tex->opaque);   /* room made */
		}
		if (texture == NULL) {   /* tried again next frame: logged once */
			if (!tex->failed) {
				tex->failed = 1;
				boot_log("%u ms: texture %dx%d for output %d failed: %s", (unsigned)SDL_GetTicks(), w, h,
					output, SDL_GetError());
			}
			return NULL;
		}
		tex->failed = 0;
		SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
		handle->texture[output] = texture;
#ifdef __PSP__
		/* one output, and SDL keeps its own copy: the pixels are not needed again until the
		   next upload (which allocates them anew). Halves what an image costs in 24 MB. */
		free(tex->data);   /* hd_data stays: drawing tells it by it (a shrunk copy on the PSP) */
		tex->data = NULL;
#endif
	}
	return handle->texture[output];
}

#if !defined(__WIIU__) && !defined(__PSP__)
/* Sharp scaling: the picture enlarged `k` times, each pixel a k x k block (made once on the
   GPU and kept while k stays), so drawing it smoothly at the final size only blends the edge
   of each block, instead of blurring a small picture across the whole enlargement. */
static SDL_Texture *sharp_texture_for(C3D_Tex *tex, int output, SDL_Texture *base, int k)
{
	TexHandle *handle = tex->handle;
	if (handle->sharp[output] != NULL && handle->sharp_k[output] == k
		&& handle->sharp_generation[output] == sharp_generation) return handle->sharp[output];
	drop_sharp(handle, output);
	int w, h;
	if (SDL_QueryTexture(base, NULL, NULL, &w, &h) != 0) return NULL;
	SDL_Renderer *r = outputs[output].renderer;
	SDL_Texture *sharp = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w * k, h * k);
	if (sharp == NULL) return NULL;
	SDL_Texture *previous = SDL_GetRenderTarget(r);
	SDL_SetRenderTarget(r, sharp);
	/* copied as it is, transparent pixels' colours too (blending them in would darken the
	   smooth step's edges) */
	SDL_SetTextureBlendMode(base, SDL_BLENDMODE_NONE);
	SDL_SetTextureScaleMode(base, SDL_ScaleModeNearest);
	SDL_SetTextureAlphaMod(base, 255);
	SDL_RenderCopy(r, base, NULL, NULL);
	SDL_SetTextureBlendMode(base, SDL_BLENDMODE_BLEND);
	SDL_SetRenderTarget(r, previous);
	SDL_SetTextureBlendMode(sharp, SDL_BLENDMODE_BLEND);
	SDL_SetTextureScaleMode(sharp, SDL_ScaleModeLinear);
	handle->sharp[output] = sharp;
	handle->sharp_k[output] = k;
	handle->sharp_generation[output] = sharp_generation;
	return sharp;
}
#endif

void C2D_AlphaImageTint(C2D_ImageTint *tint, float alpha) { tint->alpha = alpha; }

/* ---------------------------------------------------------------- fonts */

struct C2D_Font_s {
	void *data;            /* font file in memory (kept alive for SDL_ttf) */
	size_t size;
	TTF_Font *sized[64];   /* by pixel size */
	int system;            /* the system font (PSP: drawn with the PSP's own fonts, psp_pgf.c) */
};

/* Logical metrics like the 3DS system font: a line is 30 units tall at scale 1. */
#define LINE_UNITS 30.0f
#define FONT_UNITS 24.0f

FILE *vn_fopen(const char *path, const char *mode);   /* source/pack.c: also inside .3vp archives */

static void *read_whole(const char *path, size_t *size)
{
	FILE *file = vn_fopen(path, "rb");   /* a game's ui/ font may be in its archive */
	if (file == NULL) return NULL;
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	void *data = length > 0 ? malloc((size_t)length) : NULL;
	if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
		free(data);
		data = NULL;
	}
	fclose(file);
	*size = data != NULL ? (size_t)length : 0;
	return data;
}

C2D_Font C2D_FontLoad(const char *path)
{
	size_t size;
	void *data = read_whole(path, &size);
	if (data == NULL) return NULL;
	C2D_Font font = calloc(1, sizeof(*font));
	font->data = data;
	font->size = size;
	SDL_RWops *probe = SDL_RWFromConstMem(data, (int)size);
	TTF_Font *test = probe != NULL ? TTF_OpenFontRW(probe, 1, 16) : NULL;
	if (test == NULL) {   /* not a TrueType/OpenType font (e.g. a 3DS .bcfnt) */
		free(data);
		free(font);
		return NULL;
	}
	TTF_CloseFont(test);
	return font;
}

C2D_Font C2D_FontLoadSystem(CFG_Region region)
{
	(void)region;
#ifdef __WIIU__
	void *data = NULL;
	uint32_t size = 0;
	if (OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &data, &size) && data != NULL) {
		boot_debug("system font %u bytes", (unsigned)size);
		C2D_Font font = calloc(1, sizeof(*font));
		font->data = NULL;   /* system memory, not ours to free */
		font->size = size;
		font->sized[0] = NULL;
		font->data = data;
		return font;
	}
	/* No system font available (e.g. some emulators): use one from the SD card. */
	C2D_Font sd_font = C2D_FontLoad(ROOT_DIR "/font.ttf");
	if (sd_font == NULL) boot_log("no system font, and no font.ttf");
	else boot_debug("no system font; font.ttf loaded");
	return sd_font;
#else
	char bundled[1100] = "";   /* the AppImage's own font */
	if (getenv("APPDIR") != NULL) snprintf(bundled, sizeof(bundled), "%s/usr/share/3dvn/font.ttf", getenv("APPDIR"));
	const char *candidates[] = {getenv("VN_FONT"), "font.ttf", bundled[0] ? bundled : NULL,
		"/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf", "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
		"/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
		"/usr/share/fonts/TTF/DejaVuSans.ttf", "C:/Windows/Fonts/segoeui.ttf",
		"/system/fonts/Roboto-Regular.ttf", "/system/fonts/NotoSans-Regular.ttf", "/system/fonts/DroidSans.ttf"};
	for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); ++i) {
		if (candidates[i] == NULL) continue;
		C2D_Font font = C2D_FontLoad(candidates[i]);
		if (font != NULL) {
			font->system = 1;
			return font;
		}
	}
	fprintf(stderr, "No font found: set VN_FONT to a .ttf file\n");
	exit(1);
#endif
}

void C2D_FontFree(C2D_Font font)
{
	if (font == NULL) return;
	for (int i = 0; i < 64; ++i) {
		if (font->sized[i] != NULL) TTF_CloseFont(font->sized[i]);
	}
#ifndef __WIIU__
	free(font->data);
#endif
	free(font);
}

static C2D_Font default_font;

static TTF_Font *font_at(C2D_Font font, int pixels)
{
	if (font == NULL) font = default_font;
	if (font == NULL) font = default_font = C2D_FontLoadSystem(CFG_REGION_USA);
	if (font == NULL) return NULL;
	if (pixels < 4) pixels = 4;
	if (pixels > 63 * 2) pixels = 63 * 2;
	int slot = pixels / 2;
	if (font->sized[slot] == NULL) {
		SDL_RWops *rw = SDL_RWFromConstMem(font->data, (int)font->size);
		font->sized[slot] = TTF_OpenFontRW(rw, 1, slot * 2);
		/* light hinting: letter shapes stay smooth at small sizes instead of being snapped
		   to the pixel grid (blocky) */
		if (font->sized[slot] != NULL) TTF_SetFontHinting(font->sized[slot], TTF_HINTING_LIGHT);
	}
	return font->sized[slot];
}

/* ---------------------------------------------------------------- text */

struct C2D_TextBuf_s {
	char *data;
	size_t used, capacity;
};

C2D_TextBuf C2D_TextBufNew(size_t max_glyphs)
{
	C2D_TextBuf buf = calloc(1, sizeof(*buf));
	buf->capacity = max_glyphs * 4 + 1024;
	buf->data = malloc(buf->capacity);
	return buf;
}

void C2D_TextBufDelete(C2D_TextBuf buf)
{
	if (buf == NULL) return;
	free(buf->data);
	free(buf);
}

void C2D_TextBufClear(C2D_TextBuf buf) { buf->used = 0; }

const char *C2D_TextFontParse(C2D_Text *text, C2D_Font font, C2D_TextBuf buf, const char *str)
{
	size_t length = strlen(str) + 1;
	if (buf->used + length > buf->capacity) {
		buf->used = 0;   /* overflow: reuse from the start (draws are copied when queued) */
	}
	if (length > buf->capacity) length = buf->capacity;
	memcpy(buf->data + buf->used, str, length);
	buf->data[buf->used + length - 1] = '\0';
	text->buf = buf;
	text->text = buf->data + buf->used;
	text->font = font;
	buf->used += length;
	return str + strlen(str);
}

#ifdef __PSP__
/* System-font text the PSP's own fonts can show: drawn and measured with them. */
static int use_pgf(C2D_Font font, const char *text)
{
	return (font == NULL || font->system) && pgf_supports(text);
}
#endif

/* Style markers in drawn text: italic on / off, highlight on / off. They take no space. */
static int text_marker(char c)
{
#ifdef VN_HAS_HIGHLIGHT
	if (c == VN_HIGHLIGHT_ON || c == VN_HIGHLIGHT_OFF) return 1;
#endif
	return c == VN_ITALIC_ON || c == VN_ITALIC_OFF;
}

static int has_text_markers(const char *str)
{
	for (; *str; ++str) if (text_marker(*str)) return 1;
	return 0;
}

/* Width of a single line in logical units. Measured at 4x for sub-pixel accuracy. */
static float measure_line(C2D_Font font, const char *line, size_t length, float scale)
{
	if (length == 0) return 0.0f;
#ifdef __PSP__
	{   /* measured at the size it is drawn (targets are PSP_SCALE): the same glyphs */
		char text[1024];
		size_t n = length < sizeof(text) - 1 ? length : sizeof(text) - 1;
		memcpy(text, line, n);
		text[n] = '\0';
		if (use_pgf(font, text)) {
			return pgf_measure(text, n, (int)lroundf(FONT_UNITS * scale * PSP_SCALE)) / PSP_SCALE;
		}
	}
#endif
	char stack[1024];
	char *copy = length < sizeof(stack) ? stack : malloc(length + 1);
	size_t kept = 0;
	for (size_t i = 0; i < length; ++i) {   /* italic markers take no space */
		if (!text_marker(line[i])) copy[kept++] = line[i];
	}
	copy[kept] = '\0';
	int width = 0, height = 0;
	TTF_Font *ttf = font_at(font, (int)lroundf(FONT_UNITS * scale * 4.0f));
	if (ttf != NULL) TTF_SizeUTF8(ttf, copy, &width, &height);
	if (copy != stack) free(copy);
	return (float)width / 4.0f;
}

void C2D_TextGetDimensions(const C2D_Text *text, float scale_x, float scale_y, float *width, float *height)
{
	float widest = 0.0f;
	int lines = 1;
	const char *start = text->text;
	for (const char *c = text->text;; ++c) {
		if (*c == '\n' || *c == '\0') {
			float w = measure_line(text->font, start, (size_t)(c - start), scale_x);
			if (w > widest) widest = w;
			if (*c == '\0') break;
			++lines;
			start = c + 1;
		}
	}
	if (width != NULL) *width = widest;
	if (height != NULL) *height = LINE_UNITS * scale_y * (float)lines;
}

/* ---------------------------------------------------------------- draw queue */

enum { CMD_IMAGE, CMD_RECT, CMD_TEXT, CMD_TRIANGLE };
typedef struct {
	int type;
	float z;
	unsigned seq;
	float x, y, w, h;          /* logical units */
	u32 color;
	u32 color1, color2;        /* triangle: its second and third corners' colours */
	/* image */
	C3D_Tex *tex;
	float src_x, src_y, src_w, src_h;
	float alpha;
	/* text */
	char *text;
	C2D_Font font;
	float scale, wrap;
	float clip;     /* > 0: draw only this many units of the text's width (typewriter reveal) */
} DrawCmd;

typedef struct {
	DrawCmd *items;
	int count, capacity;
} DrawQueue;

static DrawQueue queues[2];
static unsigned draw_seq;

static DrawCmd *push_cmd(void)
{
	if (current_target == NULL) return NULL;
	DrawQueue *q = &queues[current_target->screen];
	if (q->count == q->capacity) {
		int capacity = q->capacity ? q->capacity * 2 : 256;
		DrawCmd *items = realloc(q->items, (size_t)capacity * sizeof(DrawCmd));
		if (items == NULL) return NULL;
		q->items = items;
		q->capacity = capacity;
	}
	DrawCmd *cmd = &q->items[q->count++];
	memset(cmd, 0, sizeof(*cmd));
	cmd->seq = draw_seq++;
	return cmd;
}

void C2D_TargetClear(C3D_RenderTarget *target, u32 color) { target->clear = color; }
void C2D_SceneBegin(C3D_RenderTarget *target) { current_target = target; }

/* Logical units per pixel of the screen being drawn (a soft edge one pixel wide). */
float vn_logical_per_pixel(void)
{
	return current_target != NULL && current_target->scale > 0.0f ? 1.0f / current_target->scale : 1.0f;
}
bool C3D_FrameBegin(u8 flags) { (void)flags; return true; }

bool C2D_DrawImageAt(C2D_Image image, float x, float y, float depth, const C2D_ImageTint *tint,
	float scale_x, float scale_y)
{
	if (image.tex == NULL || image.subtex == NULL) return false;
	DrawCmd *cmd = push_cmd();
	if (cmd == NULL) return false;
	const Tex3DS_SubTexture *sub = image.subtex;
	cmd->type = CMD_IMAGE;
	cmd->z = depth;
	cmd->tex = image.tex;
	cmd->src_x = sub->left * image.tex->width;
	cmd->src_w = (sub->right - sub->left) * image.tex->width;
	cmd->src_y = (1.0f - sub->top) * image.tex->height;
	cmd->src_h = (sub->top - sub->bottom) * image.tex->height;
	cmd->x = x;
	cmd->y = y;
	cmd->w = sub->width * scale_x;
	cmd->h = sub->height * scale_y;
	cmd->alpha = tint != NULL ? tint->alpha : 1.0f;
	return true;
}

bool C2D_DrawRectangle(float x, float y, float z, float w, float h, u32 c0, u32 c1, u32 c2, u32 c3)
{
	(void)c1; (void)c2; (void)c3;
	DrawCmd *cmd = push_cmd();
	if (cmd == NULL) return false;
	cmd->type = CMD_RECT;
	cmd->z = z;
	cmd->x = x; cmd->y = y; cmd->w = w; cmd->h = h;
	cmd->color = c0;
	return true;
}

/* One colour (c0) only; the corners are kept in x,y / w,h / src_x,src_y. */
bool C2D_DrawTriangle(float x0, float y0, u32 c0, float x1, float y1, u32 c1, float x2, float y2, u32 c2, float z)
{
	DrawCmd *cmd = push_cmd();
	if (cmd == NULL) return false;
	cmd->type = CMD_TRIANGLE;
	cmd->z = z;
	cmd->x = x0; cmd->y = y0; cmd->w = x1; cmd->h = y1; cmd->src_x = x2; cmd->src_y = y2;
	cmd->color = c0;
	cmd->color1 = c1;   /* blended across the triangle (soft edges: fringe anti-aliasing) */
	cmd->color2 = c2;
	return true;
}

static float next_text_clip;

void C2D_DrawText(const C2D_Text *text, u32 flags, float x, float y, float z, float scale_x, float scale_y, ...)
{
	(void)scale_y;
	va_list args;
	va_start(args, scale_y);
	u32 color = C2D_Color32(0, 0, 0, 255);
	float wrap = 0.0f;
	if (flags & C2D_WithColor) color = va_arg(args, u32);
	if (flags & C2D_WordWrap) wrap = (float)va_arg(args, double);
	va_end(args);
	DrawCmd *cmd = push_cmd();
	if (cmd == NULL) return;
	cmd->type = CMD_TEXT;
	cmd->z = z;
	cmd->x = x; cmd->y = y;
	cmd->color = color;
	cmd->text = strdup(text->text);
	cmd->font = text->font;
	cmd->scale = scale_x;
	cmd->wrap = wrap;
	cmd->clip = next_text_clip;
	next_text_clip = 0.0f;
}

void vn_clip_next_text(float width)
{
	next_text_clip = width;
}

/* Rendered text, cached: white glyphs, tinted at draw time. */
typedef struct {
	char *text;
	C2D_Font font;
	int pixels, wrap, output;
	SDL_Texture *texture;
	int w, h;
	unsigned used;
} TextCache;
#ifdef __PSP__
#define TEXT_CACHE 64   /* 24 MB: a screen needs a few dozen lines */
#else
#define TEXT_CACHE 384
#endif
static TextCache text_cache[TEXT_CACHE];
static unsigned text_clock;

/* The highlight colour (game.3vc highlight); runs between VN_HIGHLIGHT_ON / _OFF take it */
static SDL_Color highlight_color = {255, 120, 150, 255};
void vn_set_highlight_color(unsigned rgb)
{
	highlight_color = (SDL_Color){(Uint8)(rgb >> 16), (Uint8)(rgb >> 8), (Uint8)rgb, 255};
}

/* Width of text[0..length) with italic markers, as rendered. */
static int styled_width(TTF_Font *ttf, const char *text, size_t length, int italic)
{
	int total = 0;
	char run[1024];
	size_t used = 0;
	for (size_t i = 0; i <= length; ++i) {
		char c = i < length ? text[i] : '\0';
		if (c == '\0' || text_marker(c)) {
			if (used) {
				run[used] = '\0';
				int w = 0, h = 0;
				/* upright advance: synthetic italics report extra width for the slant */
				TTF_SetFontStyle(ttf, TTF_STYLE_NORMAL);
				TTF_SizeUTF8(ttf, run, &w, &h);
				total += w;
				used = 0;
			}
			if (c == VN_ITALIC_ON) italic = 1;
			if (c == VN_ITALIC_OFF) italic = 0;
		} else if (used < sizeof(run) - 1) {
			run[used++] = c;
		}
	}
	TTF_SetFontStyle(ttf, TTF_STYLE_NORMAL);
	return total;
}

/* Renders text containing italic markers: lines at '\n' (and greedy word wrap at `wrap`
   pixels when given), each line as runs in normal or italic style. */
static SDL_Surface *render_styled(TTF_Font *ttf, const char *str, int wrap)
{
	enum { MAX_LINES = 64 };
	const char *starts[MAX_LINES];
	size_t lengths[MAX_LINES];
	int italic_at[MAX_LINES], count = 0, italic = 0;
	const char *p = str;
	while (*p && count < MAX_LINES) {
		const char *end = strchr(p, '\n');
		size_t length = end ? (size_t)(end - p) : strlen(p);
		/* wrap this paragraph */
		size_t from = 0;
		while (count < MAX_LINES) {
			size_t take = length - from, last_space = 0;
			if (wrap > 0) {
				size_t i = from;
				take = 0;
				while (i < length) {
					size_t next = i;
					while (next < length && p[next] != ' ') ++next;   /* end of word */
					if (styled_width(ttf, p + from, next - from, italic) > wrap && i > from) break;
					take = next - from;
					last_space = next;
					i = next < length ? next + 1 : next;
				}
				if (take == 0) take = length - from;   /* a single overlong word */
			}
			starts[count] = p + from;
			lengths[count] = take;
			italic_at[count] = italic;
			for (size_t i = 0; i < take; ++i) {   /* italic state at the end of the line */
				if (p[from + i] == VN_ITALIC_ON) italic = 1;
				if (p[from + i] == VN_ITALIC_OFF) italic = 0;
			}
			++count;
			(void)last_space;
			from += take;
			while (from < length && p[from] == ' ') ++from;
			if (from >= length) break;
		}
		if (!end) break;
		p = end + 1;
	}
	int skip = TTF_FontLineSkip(ttf), width = 1;
	int lean = TTF_FontHeight(ttf) / 4;   /* room for slanted glyphs at line ends */
	for (int l = 0; l < count; ++l) {
		int w = styled_width(ttf, starts[l], lengths[l], italic_at[l]) + lean;
		if (w > width) width = w;
	}
	SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, width, skip * (count ? count : 1), 32,
		SDL_PIXELFORMAT_RGBA32);
	if (surface == NULL) return NULL;
	SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
	SDL_FillRect(surface, NULL, SDL_MapRGBA(surface->format, 255, 255, 255, 0));
	SDL_Color white = {255, 255, 255, 255};
	int lit = 0;   /* in a highlighted run (it may go on across lines) */
	for (int l = 0; l < count; ++l) {
		int x = 0, style = italic_at[l];
		char run[1024];
		size_t used = 0;
		for (size_t i = 0; i <= lengths[l]; ++i) {
			char c = i < lengths[l] ? starts[l][i] : '\0';
			if (c == '\0' || text_marker(c)) {
				if (used) {
					run[used] = '\0';
					TTF_SetFontStyle(ttf, style ? TTF_STYLE_ITALIC : TTF_STYLE_NORMAL);
					SDL_Surface *part = TTF_RenderUTF8_Blended(ttf, run, lit ? highlight_color : white);
					if (part != NULL) {
						SDL_SetSurfaceBlendMode(part, SDL_BLENDMODE_BLEND);
						SDL_Rect at = {x, l * skip, part->w, part->h};
						SDL_BlitSurface(part, NULL, surface, &at);
						int advance = 0, h = 0;
						TTF_SetFontStyle(ttf, TTF_STYLE_NORMAL);   /* upright advance, see styled_width */
						TTF_SizeUTF8(ttf, run, &advance, &h);
						x += advance;
						SDL_FreeSurface(part);
					}
					used = 0;
				}
				if (c == VN_ITALIC_ON) style = 1;
				if (c == VN_ITALIC_OFF) style = 0;
#ifdef VN_HAS_HIGHLIGHT
				if (c == VN_HIGHLIGHT_ON) lit = 1;
				if (c == VN_HIGHLIGHT_OFF) lit = 0;
#endif
			} else if (used < sizeof(run) - 1) {
				run[used++] = c;
			}
		}
	}
	TTF_SetFontStyle(ttf, TTF_STYLE_NORMAL);
	return surface;
}

static TextCache *render_text(int output, C2D_Font font, const char *str, int pixels, int wrap)
{
	TextCache *slot = NULL, *oldest = &text_cache[0];
	for (int i = 0; i < TEXT_CACHE; ++i) {
		TextCache *c = &text_cache[i];
		if (c->text != NULL && c->output == output && c->font == font && c->pixels == pixels
			&& c->wrap == wrap && !strcmp(c->text, str)) {
			c->used = ++text_clock;
			return c;
		}
		if (c->used < oldest->used) oldest = c;
	}
	slot = oldest;
	if (slot->texture != NULL) SDL_DestroyTexture(slot->texture);
	free(slot->text);
	memset(slot, 0, sizeof(*slot));
	if (str[0] == '\0') return NULL;
	SDL_Surface *surface = NULL;
#ifdef __PSP__
	if (use_pgf(font, str)) surface = pgf_render(str, pixels, wrap);
#endif
	TTF_Font *ttf = surface == NULL ? font_at(font, pixels) : NULL;
	if (surface == NULL && ttf == NULL) return NULL;
	SDL_Color white = {255, 255, 255, 255};
	if (surface == NULL) surface = has_text_markers(str)
		? render_styled(ttf, str, wrap)
		: wrap > 0 ? TTF_RenderUTF8_Blended_Wrapped(ttf, str, white, (Uint32)wrap)
		: TTF_RenderUTF8_Blended(ttf, str, white);
	if (surface == NULL) return NULL;
#ifdef __PSP__
	if (surface->w < 8) {   /* the PSP draws nothing from a texture under 8 pixels wide (".") */
		SDL_Surface *wide = SDL_CreateRGBSurfaceWithFormat(0, 8, surface->h, 32, SDL_PIXELFORMAT_RGBA32);
		if (wide != NULL) {
			SDL_FillRect(wide, NULL, 0);
			SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
			SDL_BlitSurface(surface, NULL, wide, NULL);
			SDL_FreeSurface(surface);
			surface = wide;
		}
	}
#endif
	slot->texture = SDL_CreateTextureFromSurface(outputs[output].renderer, surface);
	slot->w = surface->w;
	slot->h = surface->h;
	SDL_FreeSurface(surface);
	if (slot->texture == NULL) return NULL;
	SDL_SetTextureBlendMode(slot->texture, SDL_BLENDMODE_BLEND);
	/* text is drawn at its own size on whole pixels (see replay): no filtering, so the
	   anti-aliased glyphs stay sharp instead of being blended across two pixels */
	SDL_SetTextureScaleMode(slot->texture, SDL_ScaleModeNearest);
	slot->text = strdup(str);
	slot->font = font;
	slot->pixels = pixels;
	slot->wrap = wrap;
	slot->output = output;
	slot->used = ++text_clock;
	return slot;
}

/* Sorted as pointers: moving the commands themselves (~2000 for the quick menu, 80-100 bytes
   each) took 6 ms a frame on the PSP. */
static int cmd_order(const void *a, const void *b)
{
	const DrawCmd *x = *(DrawCmd *const *)a, *y = *(DrawCmd *const *)b;
	if (x->z != y->z) return x->z < y->z ? -1 : 1;
	return x->seq < y->seq ? -1 : x->seq > y->seq;
}

/* Untextured triangles in a row (the rounded boxes: about a hundred each) go to the renderer
   as one SDL_RenderGeometry call instead of one call each: on the PSP each call is a GPU
   command list of its own and cost more than the triangles (the library and the quick menu
   took 80-100 ms a frame). */
static SDL_Vertex *batch;
static int batch_count, batch_capacity;

static void batch_flush(SDL_Renderer *r)
{
	if (batch_count > 0) SDL_RenderGeometry(r, NULL, batch, batch_count, NULL, 0);
	batch_count = 0;
}

static void batch_add(SDL_Renderer *r, float x, float y, u32 k)
{
	if (batch_count == batch_capacity) {
		int capacity = batch_capacity ? batch_capacity * 2 : 768;
		SDL_Vertex *grown = realloc(batch, (size_t)capacity * sizeof(SDL_Vertex));
		if (grown == NULL) {
			batch_flush(r);
			if (batch_capacity == 0) return;
		} else {
			batch = grown;
			batch_capacity = capacity;
		}
	}
	SDL_Vertex *v = &batch[batch_count++];
	v->position.x = x;
	v->position.y = y;
	v->color.r = k & 255;
	v->color.g = k >> 8 & 255;
	v->color.b = k >> 16 & 255;
	v->color.a = k >> 24 & 255;
	v->tex_coord.x = v->tex_coord.y = 0.0f;
}

static void replay(C3D_RenderTarget *t)
{
	SDL_Renderer *r = outputs[t->output].renderer;
	DrawQueue *q = &queues[t->screen];
	float s = t->scale;
	SDL_SetRenderTarget(r, t->texture);
	u32 c = t->clear;
	SDL_SetRenderDrawColor(r, c & 255, c >> 8 & 255, c >> 16 & 255, c >> 24 & 255);
	SDL_RenderClear(r);
	static DrawCmd **order;
	static int order_capacity;
	if (q->count > order_capacity) {
		DrawCmd **grown = realloc(order, (size_t)q->count * sizeof(*order));
		if (grown == NULL) {
			for (int i = 0; i < q->count; ++i) free(q->items[i].text);
			q->count = 0;
			return;
		}
		order = grown;
		order_capacity = q->count;
	}
	for (int i = 0; i < q->count; ++i) order[i] = &q->items[i];
	qsort(order, (size_t)q->count, sizeof(*order), cmd_order);
	for (int i = 0; i < q->count; ++i) {
		DrawCmd *cmd = order[i];
#ifdef __PSP__
		/* rectangles join the triangles' batch: SDL's PSP renderer turns texturing back on
		   after untextured geometry without noting it, so a filled rectangle after triangles
		   was drawn with the last texture's corner (black: the quick menu's tiles, buttons) */
		if (cmd->type == CMD_RECT) {
			float x0 = cmd->x * s, y0 = cmd->y * s, x1 = (cmd->x + cmd->w) * s, y1 = (cmd->y + cmd->h) * s;
			batch_add(r, x0, y0, cmd->color); batch_add(r, x1, y0, cmd->color); batch_add(r, x1, y1, cmd->color);
			batch_add(r, x0, y0, cmd->color); batch_add(r, x1, y1, cmd->color); batch_add(r, x0, y1, cmd->color);
			continue;
		}
#endif
		if (cmd->type == CMD_TRIANGLE) {
			batch_add(r, cmd->x * s, cmd->y * s, cmd->color);
			batch_add(r, cmd->w * s, cmd->h * s, cmd->color1);
			batch_add(r, cmd->src_x * s, cmd->src_y * s, cmd->color2);
			continue;
		}
		batch_flush(r);
		if (cmd->type == CMD_RECT) {
			u32 k = cmd->color;
			SDL_SetRenderDrawColor(r, k & 255, k >> 8 & 255, k >> 16 & 255, k >> 24 & 255);
			SDL_FRect rect = {cmd->x * s, cmd->y * s, cmd->w * s, cmd->h * s};
			SDL_RenderFillRectF(r, &rect);
		} else if (cmd->type == CMD_IMAGE) {
			SDL_Texture *texture = texture_for(cmd->tex, t->output);
			if (texture == NULL) continue;
			SDL_SetTextureAlphaMod(texture, (Uint8)(fminf(fmaxf(cmd->alpha, 0.0f), 1.0f) * 255.0f));
			float dx = cmd->tex->hd_data != NULL ? cmd->tex->density_x : 1.0f;
			float dy = cmd->tex->hd_data != NULL ? cmd->tex->density_y : 1.0f;
			SDL_Rect src = {(int)lroundf(cmd->src_x * dx), (int)lroundf(cmd->src_y * dy),
				(int)lroundf(cmd->src_w * dx), (int)lroundf(cmd->src_h * dy)};
			SDL_FRect dst = {cmd->x * s, cmd->y * s, cmd->w * s, cmd->h * s};
#if !defined(__WIIU__) && !defined(__PSP__)
			if (picture_scaling != 0 && cmd->tex->linear_filter && src.w > 0 && src.h > 0) {
				/* art pixels to window pixels */
				float ax = dst.w / (float)src.w, ay = dst.h / (float)src.h, a = fmaxf(ax, ay);
				float kx = roundf(ax), ky = roundf(ay);
				if (a < 0.98f) {   /* made smaller: smooth (sharp pixels would drop some) */
					SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
				} else if (kx >= 1.0f && ky >= 1.0f && fabsf(dst.w - (float)src.w * kx) < 1.0f
					&& fabsf(dst.h - (float)src.h * ky) < 1.0f) {
					/* a whole multiple: each pixel an exact block, from a whole window pixel */
					dst = (SDL_FRect){roundf(dst.x), roundf(dst.y), (float)src.w * kx, (float)src.h * ky};
					SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
				} else {
					int k = (int)ceilf(a - 0.02f);
					int tw, th;
					SDL_QueryTexture(texture, NULL, NULL, &tw, &th);
					while (k > 1 && (tw * k > 8192 || th * k > 8192)) --k;
					SDL_Texture *sharp = k > 1 ? sharp_texture_for(cmd->tex, t->output, texture, k) : NULL;
					if (sharp != NULL) {
						SDL_SetTextureAlphaMod(sharp, (Uint8)(fminf(fmaxf(cmd->alpha, 0.0f), 1.0f) * 255.0f));
						src = (SDL_Rect){src.x * k, src.y * k, src.w * k, src.h * k};
						texture = sharp;
					} else {
						SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
					}
				}
			} else if (cmd->tex->linear_filter) {
				SDL_SetTextureScaleMode(texture, SDL_ScaleModeLinear);
			}
#endif
			SDL_RenderCopyF(r, texture, &src, &dst);
		} else if (cmd->type == CMD_TEXT) {
			int pixels = (int)lroundf(FONT_UNITS * cmd->scale * s);
			int wrap = cmd->wrap > 0.0f ? (int)(cmd->wrap * s) : 0;
			TextCache *rendered = render_text(t->output, cmd->font, cmd->text, pixels, wrap);
			if (rendered != NULL) {
				u32 k = cmd->color;
				SDL_SetTextureColorMod(rendered->texture, k & 255, k >> 8 & 255, k >> 16 & 255);
				SDL_SetTextureAlphaMod(rendered->texture, k >> 24 & 255);
				/* Center the TTF line box in the 3DS-style line height. */
				float line = LINE_UNITS * cmd->scale * s;
				int skip;
#ifdef __PSP__
				if (use_pgf(cmd->font, cmd->text)) skip = pgf_line_skip(pixels);
				else
#endif
				skip = TTF_FontLineSkip(font_at(cmd->font, pixels));
				float pad = (line - (float)skip) / 2.0f;
				float text_x = roundf(cmd->x * s);   /* whole pixels: sharp text */
				SDL_FRect dst = {text_x, roundf(cmd->y * s + pad), (float)rendered->w, (float)rendered->h};
				if (cmd->clip > 0.0f && cmd->clip * s < (float)rendered->w) {
					/* reveal: the visible part only, with a soft right edge */
					float visible = cmd->clip * s;
					int whole = (int)visible;
					SDL_Rect src = {0, 0, whole, rendered->h};
					dst.w = (float)whole;
					if (whole > 0) SDL_RenderCopyF(r, rendered->texture, &src, &dst);
					int fade = (int)(4.0f * s);   /* the last few pixels fade in */
					for (int step = 0; step < 4 && whole + step < rendered->w; ++step) {
						int x0 = whole + step * fade / 4, x1 = whole + (step + 1) * fade / 4;
						if (x1 > rendered->w) x1 = rendered->w;
						if (x1 <= x0) continue;
						float strength = (visible + fade - (float)x0) / (float)(fade * 2);
						if (strength <= 0.0f) break;
						if (strength > 1.0f) strength = 1.0f;
						SDL_Rect part = {x0, 0, x1 - x0, rendered->h};
						SDL_FRect at = {text_x + (float)x0, dst.y, (float)(x1 - x0), (float)rendered->h};
						SDL_SetTextureAlphaMod(rendered->texture, (Uint8)((float)(k >> 24 & 255) * strength * 0.5f));
						SDL_RenderCopyF(r, rendered->texture, &part, &at);
					}
					SDL_SetTextureAlphaMod(rendered->texture, k >> 24 & 255);
				} else {
					SDL_RenderCopyF(r, rendered->texture, NULL, &dst);
				}
			}
			free(cmd->text);
		}
	}
	batch_flush(r);
	q->count = 0;
}

static void save_screenshot(const char *name);
static const char *pending_shot;
#ifdef __WIIU__
/* SDL's Wii U renderer reads pixels back with the surface's pitch in pixels taken as bytes:
   each row it returns starts a quarter row on, so a read gives only the top quarter (seen in
   Cemu, which also has a window's pixels only as shown a frame or few before, and a texture's
   not at all). So a screenshot takes several frames, each showing another part of the screen
   at the top under a marker row naming the part, read as one stream (rows a quarter apart
   overlap with the same pixels); each part is kept when its marker comes back. For test
   scripts in Cemu (VN_DEBUG); a real Wii U's buffers are tiled, not readable like this. */
#define SHOT_PARTS 5
static int shot_frame, shot_got[2], shot_serial;   /* the marker's green: this shot's, not an earlier one's */
static SDL_Surface *shot_surfaces[2];

static int shot_part_rows(int o) { return outputs[o].height / 4 - 1; }

/* Frame composing: where the screens go while a shot is taken, and the marker row on top. */
static int shot_shift(int o) { return pending_shot != NULL ? (shot_frame % SHOT_PARTS) * shot_part_rows(o) - 1 : 0; }

static void shot_marker(int o)
{
	if (pending_shot == NULL) return;
	SDL_Renderer *r = outputs[o].renderer;
	SDL_SetRenderDrawColor(r, (Uint8)(16 * (shot_frame % SHOT_PARTS + 1)), (Uint8)(128 + shot_serial % 128), 0x5a, 255);
	SDL_Rect row = {0, 0, outputs[o].width, 1};
	SDL_RenderFillRect(r, &row);
}

static void wiiu_shot_part(void)
{
	int done = 1;
	for (int o = 0; o < output_count; ++o) {
		int w = outputs[o].width, h = outputs[o].height, rows = shot_part_rows(o);
		int pitch_px = (w + 63) & ~63;
		if (shot_surfaces[o] == NULL) shot_surfaces[o] = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA8888);
		u8 *stream = malloc((size_t)pitch_px * (size_t)h + (size_t)w * 4);
		SDL_Rect all = {0, 0, w, h};
		if (shot_surfaces[o] != NULL && stream != NULL
			&& SDL_RenderReadPixels(outputs[o].renderer, &all, SDL_PIXELFORMAT_RGBA8888, stream, pitch_px) == 0) {
			/* RGBA8888 in a big-endian word: R, G, B, A in memory */
			int part = stream[0] / 16 - 1;
			if (stream[0] % 16 == 0 && stream[1] == 128 + shot_serial % 128 && stream[2] == 0x5a && part >= 0 && part < SHOT_PARTS
				&& !(shot_got[o] & 1 << part)) {
				shot_got[o] |= 1 << part;
				for (int y = part * rows; y < (part + 1) * rows && y < h; ++y) {
					memcpy((u8 *)shot_surfaces[o]->pixels + (size_t)y * shot_surfaces[o]->pitch,
						stream + (size_t)(y - part * rows + 1) * pitch_px * 4, (size_t)w * 4);
				}
			}
		}
		free(stream);
		if (shot_got[o] != (1 << SHOT_PARTS) - 1) done = 0;
	}
	if (!done && ++shot_frame < 60) return;
	if (!done) boot_log("screenshot %s: parts missing (%x %x)", pending_shot, shot_got[0], shot_got[1]);
	save_screenshot(pending_shot);
	pending_shot = NULL;
	shot_frame = shot_got[0] = shot_got[1] = 0;
	++shot_serial;
}
#endif
static char frame_note[64] = "";

void vn_frame_note(const char *note)
{
	snprintf(frame_note, sizeof(frame_note), "%s", note);
}

void vn_log(const char *format, ...)
{
	char line[256];
	va_list args;
	va_start(args, format);
	vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	boot_log("%u ms: %s", (unsigned)SDL_GetTicks(), line);
}

/* FNV-1a over a frame's description: what is drawn (each command, texts by content), the
   pictures' change counter and the layout of the screens and windows. A word at a time with a
   32-bit multiply: byte by byte with a 64-bit one took ~15 ms a frame on the PSP (a 32-bit
   CPU) for the quick menu's few thousand triangles, more than drawing them. Each step is
   invertible, so a frame that differs in one word always hashes differently. */
static uint32_t frame_hash_bytes(uint32_t h, const void *data, size_t size)
{
	const unsigned char *p = data;
	size_t i = 0;
	for (; i + 4 <= size; i += 4) {
		uint32_t word;
		memcpy(&word, p + i, 4);
		h = (h ^ word) * 16777619u;
	}
	for (; i < size; ++i) h = (h ^ p[i]) * 16777619u;
	return h;
}

static int redraw_needed;   /* the screens may not show the last frame drawn any more */

/* Whether this frame would look exactly like the last one drawn (and so need not be). */
static int frame_same(void)
{
	static uint32_t last_hash;
	static int frames_since_drawn;
	uint32_t h = 2166136261u;
	for (int i = 0; i < 2; ++i) {
		const DrawQueue *q = &queues[i];
		h = frame_hash_bytes(h, &q->count, sizeof(q->count));
		for (int k = 0; k < q->count; ++k) {
			DrawCmd cmd = q->items[k];   /* commands are zeroed when made: padding is stable */
			cmd.seq = 0;
			char *text = cmd.text;
			cmd.text = NULL;
			h = frame_hash_bytes(h, &cmd, sizeof(cmd));
			if (text != NULL) h = frame_hash_bytes(h, text, strlen(text));
		}
		const C3D_RenderTarget *t = &targets[i];
		h = frame_hash_bytes(h, &t->clear, sizeof(t->clear));
		h = frame_hash_bytes(h, &t->place, sizeof(t->place));
		h = frame_hash_bytes(h, &t->logical_w, sizeof(t->logical_w));
		h = frame_hash_bytes(h, &t->logical_h, sizeof(t->logical_h));
		h = frame_hash_bytes(h, &t->scale, sizeof(t->scale));
		h = frame_hash_bytes(h, &t->texture, sizeof(t->texture));
	}
	for (int o = 0; o < output_count; ++o) {
		h = frame_hash_bytes(h, &outputs[o].width, sizeof(outputs[o].width));
		h = frame_hash_bytes(h, &outputs[o].height, sizeof(outputs[o].height));
	}
	h = frame_hash_bytes(h, &tex_changes, sizeof(tex_changes));
	h = frame_hash_bytes(h, &sharp_generation, sizeof(sharp_generation));
	h = frame_hash_bytes(h, &overlay_visible, sizeof(overlay_visible));
	h = frame_hash_bytes(h, &top_crop_x0, sizeof(top_crop_x0));
	h = frame_hash_bytes(h, &top_crop_x1, sizeof(top_crop_x1));
	/* drawn anyway: a screenshot asked for, back from the background (the Wii U's HOME menu
	   had the screens), and once a second (a lost surface, a missed change) */
	int same = h == last_hash && pending_shot == NULL && !redraw_needed && frames_since_drawn < 60;
	redraw_needed = 0;
	if (same) ++frames_since_drawn;
	else frames_since_drawn = 0;
	last_hash = h;
	return same;
}

static void audio_idle_check(void);
/* When the last frame ended, drawn or not: the 60 per second pace and the slow-frame check
   count from it (counting from the last drawn frame made every second of an unchanged screen,
   drawn once a second, look like one slow frame). */
static Uint64 frame_last, frame_resumed;   /* frame_resumed: performance counter, after the pause */

#ifdef VN_DEBUG
/* Frame timing for boot.log, every 2 s while something is drawn: frames, frames drawn, and the
   time per frame making the picture (game, layout, queue) and drawing it (replay, present).
   drawn: 1 drawn, 0 unchanged (skipped), -1 drawn with a screenshot (left out: saving is slow). */
static void frame_stats(int drawn, Uint64 start)
{
	static Uint64 window_start;
	static unsigned loops, draws, work_max, draw_max, logged;
	static Uint64 work_sum, draw_sum, skip_sum;
	Uint64 freq = SDL_GetPerformanceFrequency(), end = SDL_GetPerformanceCounter();
	unsigned work = frame_resumed != 0 ? (unsigned)((start - frame_resumed) * 1000000 / freq) : 0;
	unsigned draw = (unsigned)((end - start) * 1000000 / freq);
	if (window_start == 0) window_start = end;
	++loops;
	work_sum += work;
	if (work > work_max && drawn >= 0) work_max = work;
	if (drawn < 0) work_sum -= work;   /* a screenshot's frame (saving it is slow): not counted */
	if (drawn == 0) skip_sum += draw;
	if (drawn > 0) {
		++draws;
		draw_sum += draw;
		if (draw > draw_max) draw_max = draw;
	}
	if ((end - window_start) * 1000 / freq < 2000) return;
#ifdef __PSP__
	const unsigned log_limit = 400;
#else
	const unsigned log_limit = 2000;
#endif
	if (draws > 1 && logged < log_limit) {
		++logged;
		boot_log("%u ms: fps %u/%u drawn; make %u/%u us, draw %u/%u us (avg/max), unchanged %u us (%s)",
			(unsigned)SDL_GetTicks(), loops / 2, draws / 2, (unsigned)(work_sum / loops), work_max,
			(unsigned)(draw_sum / draws), draw_max, loops > draws ? (unsigned)(skip_sum / (loops - draws)) : 0u, frame_note);
	}
	window_start = end;
	loops = draws = work_max = draw_max = 0;
	work_sum = draw_sum = skip_sum = 0;
}
#else
#define frame_stats(drawn, start) ((void)0)
#endif

void C3D_FrameEnd(u8 flags)
{
	(void)flags;
	audio_idle_check();
	Uint64 frame_start = SDL_GetPerformanceCounter();
	(void)frame_start;
#if !defined(__WIIU__) && !defined(__PSP__)
	/* every frame: turned back sideways, the lower screen must be 240 tall again (otherwise the
	   menus over the scene showed the tall portrait screen squeezed) */
	size_bottom_target();
	place_targets();
	fit_targets_to_places();
#endif
	/* Nothing changed since the last frame (same drawing, same pictures, same layout): skip
	   the drawing and presenting, the costly part (a phone's GPU and battery, a 4K TV). The
	   loop keeps its pace (timing in frames is unchanged); only the picture is not redone. */
	if (frame_same()) {
		for (int i = 0; i < 2; ++i) {
			DrawQueue *q = &queues[i];
			for (int k = 0; k < q->count; ++k) free(q->items[k].text);
			q->count = 0;
		}
		current_target = NULL;
		frame_stats(0, frame_start);
		Uint64 idle_now = SDL_GetTicks64();
		if (frame_last != 0 && idle_now - frame_last < 16) SDL_Delay((Uint32)(16 - (idle_now - frame_last)));
		frame_last = SDL_GetTicks64();   /* the slow-frame check below counts from here too */
		frame_resumed = SDL_GetPerformanceCounter();
		return;
	}
	for (int i = 0; i < 2; ++i) {
		replay(&targets[i]);
	}
	for (int o = 0; o < output_count; ++o) {
		SDL_Renderer *r = outputs[o].renderer;
		SDL_SetRenderTarget(r, NULL);
		SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
		SDL_RenderClear(r);
		if (desktop) {
			place_targets();
			SDL_RenderCopy(r, targets[GFX_TOP].texture, NULL, &targets[GFX_TOP].place);
			if (overlay_visible == 1) {
				SDL_SetRenderDrawColor(r, 0, 0, 0, 150);
				SDL_RenderFillRect(r, &targets[GFX_TOP].place);
				SDL_Rect frame = targets[GFX_BOTTOM].place;
				frame.x -= 2; frame.y -= 2; frame.w += 4; frame.h += 4;
				SDL_SetRenderDrawColor(r, 90, 90, 90, 255);
				SDL_RenderFillRect(r, &frame);
				SDL_RenderCopy(r, targets[GFX_BOTTOM].texture, NULL, &targets[GFX_BOTTOM].place);
			}
			continue;
		}
		if (phone_portrait()) place_targets();
		for (int i = 0; i < 2; ++i) {
			if (targets[i].output != o) continue;
			if (i == GFX_TOP && phone_portrait() && top_shown_w() < (float)targets[GFX_TOP].logical_w) {
				SDL_Rect crop = {(int)lroundf(top_crop_x0 * targets[i].scale), 0,
					(int)lroundf(top_shown_w() * targets[i].scale), (int)lroundf(TOP_H * targets[i].scale)};
				if (crop.x + crop.w > targets[i].tex_w) crop.x = targets[i].tex_w - crop.w;
				if (crop.x < 0) crop.x = 0;
				if (crop.h > targets[i].tex_h) crop.h = targets[i].tex_h;
				SDL_RenderCopy(r, targets[i].texture, &crop, &targets[i].place);
			} else {
				SDL_Rect at = targets[i].place;
#ifdef __WIIU__
				at.y -= shot_shift(o);
#endif
				SDL_RenderCopy(r, targets[i].texture, NULL, &at);
			}
		}
#ifdef __WIIU__
		shot_marker(o);
#endif
	}
	int shot = pending_shot != NULL;
#ifdef __WIIU__
	for (int o = 0; o < output_count; ++o) {
		SDL_RenderPresent(outputs[o].renderer);
	}
	if (pending_shot != NULL) wiiu_shot_part();
#else
	if (shot) {
		save_screenshot(pending_shot);
		pending_shot = NULL;
	}
	for (int o = 0; o < output_count; ++o) {
		SDL_RenderPresent(outputs[o].renderer);
	}
#endif
	current_target = NULL;
	frame_stats(shot ? -1 : 1, frame_start);
	/* Hold to 60 frames per second when the renderer has no vsync (e.g. off-screen tests). */
	Uint64 now = SDL_GetTicks64();
	Uint64 last = frame_last;
#ifdef VN_DEBUG
	static int slow_logged;
#ifdef __PSP__
	const int slow_log_limit = 40;   /* each boot.log line is a memory stick write here */
#else
	const int slow_log_limit = 300;
#endif
	if (last != 0 && now - last > 50 && !shot && slow_logged < slow_log_limit) {   /* diagnosing hitches on console */
		++slow_logged;
		boot_log("%u ms: slow frame %u ms (%s)", (unsigned)now, (unsigned)(now - last), frame_note);
	}
#endif
	if (last != 0 && now - last < 16) SDL_Delay((Uint32)(16 - (now - last)));
	frame_last = SDL_GetTicks64();
	frame_resumed = SDL_GetPerformanceCounter();
}

/* ---------------------------------------------------------------- input */

static u32 keys_held, keys_prev, keys_down, keys_repeat;
static u32 repeat_delay = 18, repeat_interval = 4, repeat_frames[32];
static touchPosition touch_pos;
static int touch_held;

/* Scripted input for unattended tests (VN_SCRIPT=file, VN_SHOTS=dir); PC builds only. */
/* The test script reader: PC builds (the test scripts use it) and VN_DEBUG builds. Left out
   of console and phone releases, where a stray autotest.txt would press buttons. */
#if defined(VN_DEBUG) || !(defined(__WIIU__) || defined(__ANDROID__) || defined(__PSP__))
#define VN_TEST_SCRIPT 1
#else
#define VN_TEST_SCRIPT 0
#endif
static FILE *script_file;
static int script_wait, script_hold_frames;
static u32 script_keys;
static int script_tap_frames, script_tap_x, script_tap_y;
static char shot_name[256];

static u32 key_named(const char *name)
{
	static const struct { const char *name; u32 key; } names[] = {
		{"A", KEY_A}, {"B", KEY_B}, {"X", KEY_X}, {"Y", KEY_Y}, {"L", KEY_L}, {"R", KEY_R},
		{"START", KEY_START}, {"SELECT", KEY_SELECT}, {"UP", KEY_DUP}, {"DOWN", KEY_DDOWN},
		{"LEFT", KEY_DLEFT}, {"RIGHT", KEY_DRIGHT}};
	u32 keys = 0;
	char copy[64];
	snprintf(copy, sizeof(copy), "%s", name);
	for (char *part = strtok(copy, "+"); part != NULL; part = strtok(NULL, "+")) {
		for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); ++i) {
			if (!strcmp(part, names[i].name)) keys |= names[i].key;
		}
	}
	return keys;
}

/* Advances the test script by one frame; returns the keys it holds. */
static int desktop_event(const SDL_Event *e);
static SDL_Event script_release;
static int script_release_frames;

static u32 script_step(void)
{
	if (script_release_frames > 0 && --script_release_frames == 0) SDL_PushEvent(&script_release);
	static int no_script, frames;
	if (++frames == 60) boot_debug("60 frames rendered");
	if (!VN_TEST_SCRIPT) return 0;
	if (script_file == NULL) {
		if (no_script) return 0;
		/* VN_SCRIPT, or <ROOT_DIR>/autotest.txt (lets a console or emulator run a test). */
		const char *path = getenv("VN_SCRIPT");
		script_file = fopen(path != NULL ? path : ROOT_DIR "/autotest.txt", "r");
		if (script_file == NULL) {
			no_script = 1;
			return 0;
		}
	}
#ifdef __WIIU__
	if (pending_shot != NULL) return 0;   /* a screenshot takes frames here: the script waits */
#endif
	if (script_tap_frames > 0) {
		touch_held = --script_tap_frames > 3;
		touch_pos.px = (u16)script_tap_x;
		touch_pos.py = (u16)script_tap_y;
		return 0;
	}
	if (script_hold_frames > 0) {
		--script_hold_frames;
		return script_keys;
	}
	if (script_wait > 0) {
		--script_wait;
		return 0;
	}
	char line[256], cmd[32], arg1[64], arg2[64];
	while (fgets(line, sizeof(line), script_file) != NULL) {
		int n = sscanf(line, "%31s %63s %63s", cmd, arg1, arg2);
		if (n < 1 || cmd[0] == '#') continue;
		if (!strcmp(cmd, "wait") && n >= 2) { script_wait = atoi(arg1); return 0; }
		if (!strcmp(cmd, "press") && n >= 2) {
			script_keys = key_named(arg1);
			script_hold_frames = n >= 3 ? atoi(arg2) : 6;
			script_wait = 6;
			return script_keys;
		}
		if (!strcmp(cmd, "hold") && n >= 3) { script_keys = key_named(arg1); script_hold_frames = atoi(arg2); return script_keys; }
		if (!strcmp(cmd, "tap") && n >= 3) {
			script_tap_x = atoi(arg1);
			script_tap_y = atoi(arg2);
			script_tap_frames = 10;
			return 0;
		}
		/* real mouse events in window pixels (desktop mode): click X Y, rclick, wheel up|down */
		if ((!strcmp(cmd, "click") && n >= 3) || !strcmp(cmd, "rclick")) {
			SDL_Event down = {0}, up = {0};
			down.type = SDL_MOUSEBUTTONDOWN;
			down.button.button = !strcmp(cmd, "rclick") ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
			down.button.windowID = SDL_GetWindowID(outputs[0].window);
			down.button.x = n >= 3 ? atoi(arg1) : 10;
			down.button.y = n >= 3 ? atoi(arg2) : 10;
			up = down;
			up.type = SDL_MOUSEBUTTONUP;
			SDL_PushEvent(&down);
			script_release = up;          /* let go a few frames later, like a real click */
			script_release_frames = 6;
			return 0;
		}
		if (!strcmp(cmd, "wheel") && n >= 2) {
			SDL_Event wheel;
			memset(&wheel, 0, sizeof(wheel));   /* = {0} would set only the union's first member */
			wheel.type = SDL_MOUSEWHEEL;
			wheel.wheel.y = !strcmp(arg1, "up") ? 1 : -1;
			wheel.wheel.preciseY = (float)wheel.wheel.y;
			/* handed to the desktop handler directly: SDL2-on-SDL3 garbles pushed wheel events */
			if (desktop) desktop_event(&wheel);
			return 0;
		}
		if (!strcmp(cmd, "shot") && n >= 2) {
			snprintf(shot_name, sizeof(shot_name), "%s", arg1);
			pending_shot = shot_name;
			return 0;
		}
		if (!strcmp(cmd, "quit")) { running = 0; return 0; }
	}
	running = 0;   /* end of script */
	return 0;
}

/* Saves each output window as <VN_SHOTS or ROOT_DIR/shots>/<name>[_tv|_gamepad].bmp. */
static void save_screenshot(const char *name)
{
	const char *dir = getenv("VN_SHOTS");
	char folder[400];
	if (dir == NULL) {
		snprintf(folder, sizeof(folder), "%s/shots", ROOT_DIR);
		mkdir(folder, 0777);
		dir = folder;
	}
#ifdef __PSP__
	/* SDL's PSP renderer cannot read pixels back: copy the frame being shown from VRAM */
	{
		void *top = NULL;
		int stride = 0, format = 0;
		sceDisplayGetFrameBuf(&top, &stride, &format, PSP_DISPLAY_SETBUF_NEXTFRAME);
		SDL_Surface *surface = top != NULL ? SDL_CreateRGBSurfaceWithFormat(0, 480, 272, 32, SDL_PIXELFORMAT_RGBA32) : NULL;
		if (surface == NULL) return;
		const u8 *vram = (const u8 *)((uintptr_t)top | 0x40000000u);   /* uncached */
		for (int y = 0; y < 272; ++y) {
			u8 *out = (u8 *)surface->pixels + (size_t)y * surface->pitch;
			for (int x = 0; x < 480; ++x, out += 4) {
				if (format == PSP_DISPLAY_PIXEL_FORMAT_8888) {
					const u8 *p = vram + ((size_t)y * stride + x) * 4;
					out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
				} else {
					u16 v = ((const u16 *)vram)[(size_t)y * stride + x];
					if (format == PSP_DISPLAY_PIXEL_FORMAT_565) {
						out[0] = (u8)((v & 31) << 3); out[1] = (u8)(((v >> 5) & 63) << 2); out[2] = (u8)(((v >> 11) & 31) << 3);
					} else if (format == PSP_DISPLAY_PIXEL_FORMAT_5551) {
						out[0] = (u8)((v & 31) << 3); out[1] = (u8)(((v >> 5) & 31) << 3); out[2] = (u8)(((v >> 10) & 31) << 3);
					} else {
						out[0] = (u8)((v & 15) << 4); out[1] = (u8)(((v >> 4) & 15) << 4); out[2] = (u8)(((v >> 8) & 15) << 4);
					}
				}
				out[3] = 255;
			}
		}
		char path[512];
		snprintf(path, sizeof(path), "%s/%s.bmp", dir, name);
		SDL_SaveBMP(surface, path);
		SDL_FreeSurface(surface);
		return;
	}
#endif
#ifdef __WIIU__
	for (int o = 0; o < output_count; ++o) {
		if (shot_surfaces[o] == NULL) continue;
		char path[512];
		snprintf(path, sizeof(path), "%s/%s%s.bmp", dir, name, o == 0 ? "_tv" : "_gamepad");
		SDL_SaveBMP(shot_surfaces[o], path);
		SDL_FreeSurface(shot_surfaces[o]);
		shot_surfaces[o] = NULL;
	}
	return;
#endif
	for (int o = 0; o < output_count; ++o) {
		SDL_Renderer *r = outputs[o].renderer;
		int w = outputs[o].width, h = outputs[o].height;
		SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_RGBA32);
		if (surface == NULL) return;
		SDL_RenderReadPixels(r, NULL, SDL_PIXELFORMAT_RGBA32, surface->pixels, surface->pitch);
		char path[512];
		snprintf(path, sizeof(path), "%s/%s%s.bmp", dir, name,
			output_count == 1 ? "" : o == 0 ? "_tv" : "_gamepad");
		SDL_SaveBMP(surface, path);
		SDL_FreeSurface(surface);
	}
}

/* Converts a window position to bottom-screen coordinates; 1 if it is on the bottom screen. */
static int to_bottom(int output, float x, float y, touchPosition *pos)
{
	C3D_RenderTarget *t = &targets[GFX_BOTTOM];
	if (t->output != output) return 0;
	if (t->place.w <= 0 || t->place.h <= 0) return 0;
	/* window pixels -> bottom-screen pixels, by how large the screen is shown (in desktop
	   mode that differs from its render scale) */
	float bx = (x - t->place.x) * (float)t->logical_w / (float)t->place.w;
	float by = (y - t->place.y) * (float)t->logical_h / (float)t->place.h;
	if (bx < 0 || by < 0 || bx >= BOTTOM_W || by >= t->logical_h) return 0;
	pos->px = (u16)bx;
	pos->py = (u16)by;
	return 1;
}

static int output_of_window(Uint32 id)
{
	for (int i = 0; i < output_count; ++i) {
		if (SDL_GetWindowID(outputs[i].window) == id) return i;
	}
	return 0;
}

#ifdef __WIIU__
#include <coreinit/dynload.h>
#include <sysapp/launch.h>

/* Homebrew Launcher locations, relative to the SD card root (Aroma installs the .wuhb). */
static const char *const hbl_paths[] = {
	"wiiu/apps/homebrew_launcher/homebrew_launcher.wuhb",
	"wiiu/apps/homebrew_launcher.wuhb",
	"wiiu/apps/homebrew_launcher/homebrew_launcher.rpx",
};

typedef int32_t (*RLLaunchHomebrew)(const char *bundle_path);

/* Aroma's RPXLoader module (homebrew_rpx_loader), looked up at run time so no library is needed. */
static RLLaunchHomebrew rpx_loader_launch(void)
{
	static int looked_up;
	static RLLaunchHomebrew launch;
	if (!looked_up) {
		looked_up = 1;
		OSDynLoad_Module module;
		void *address = NULL;
		if (OSDynLoad_Acquire("homebrew_rpx_loader", &module) == OS_DYNLOAD_OK
			&& OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "RL_LaunchHomebrew", &address) == OS_DYNLOAD_OK) {
			launch = (RLLaunchHomebrew)address;
		}
	}
	return launch;
}

static const char *hbl_path(void)
{
	for (size_t i = 0; i < sizeof(hbl_paths) / sizeof(hbl_paths[0]); ++i) {
		char full[160];
		snprintf(full, sizeof(full), "fs:/vol/external01/%s", hbl_paths[i]);
		FILE *f = fopen(full, "rb");
		if (f != NULL) {
			fclose(f);
			return hbl_paths[i];
		}
	}
	return NULL;
}

/* Without Aroma's RPXLoader the app was started by the classic Homebrew Launcher
   (Haxchi / CBHC / Mii Maker). Like wut's WHBProc, relaunch the title it runs in, which
   brings the launcher back; simply ending the app goes to the Wii U Menu instead. */
int vn_wiiu_can_exit_to_hbl(void)
{
	return rpx_loader_launch() == NULL || hbl_path() != NULL;
}

int vn_wiiu_exit_to_hbl(void)
{
	if (rpx_loader_launch() == NULL) {
		SYSRelaunchTitle(0, NULL);
		return 1;
	}
	RLLaunchHomebrew launch = rpx_loader_launch();
	const char *path = hbl_path();
	return launch != NULL && path != NULL && launch(path) == 0 ? 1 : 0;
}

int vn_wiiu_set_tv_wide(int on)
{
	int width = on ? 427 : TOP_W;   /* 427 x 240 is 16:9 */
	C3D_RenderTarget *t = &targets[GFX_TOP];
	if (t->logical_w != width && outputs[0].renderer != NULL) {
		SDL_Texture *texture = SDL_CreateTexture(outputs[t->output].renderer, SDL_PIXELFORMAT_RGBA32,
			SDL_TEXTUREACCESS_TARGET, (int)(width * t->scale), (int)(t->logical_h * t->scale));
		if (texture != NULL) {
			SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
			SDL_DestroyTexture(t->texture);
			t->texture = texture;
			t->logical_w = width;
			place_targets();
		}
	}
	return t->logical_w;
}

void vn_wiiu_exit_to_menu(void)
{
	SYSLaunchMenu();
}
#endif

/* Keyboard layouts and function keys (PC) */
static int keyboard_mages;   /* the MAGES. games' layout (game.3vc keyboard_mages 1) */
static int fkey_pending;     /* F1, F4, F5, F6, F9, F10, F12 pressed, for main.c */
static char shot_request[48];

void vn_set_keyboard_mages(int on) { keyboard_mages = on; }

int vn_take_fkey(void)
{
	int key = fkey_pending;
	fkey_pending = 0;
	return key;
}

/* F12: a screenshot of the window into <root>/shots (or VN_SHOTS) on the next frame */
void vn_screenshot(void)
{
	time_t now = time(NULL);
	strftime(shot_request, sizeof(shot_request), "shot-%Y%m%d-%H%M%S", localtime(&now));
	pending_shot = shot_request;
}

int vn_desktop_mode(void)
{
	return desktop;
}

#if !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
/* PC: hide the windows while another program (the KiriKiri engine) runs, show them after. */
void vn_hide_windows(int hidden)
{
	for (int i = 0; i < 2; ++i) {
		if (outputs[i].window == NULL) continue;
		if (hidden) {
			SDL_HideWindow(outputs[i].window);
		} else {
			SDL_ShowWindow(outputs[i].window);
			SDL_RaiseWindow(outputs[i].window);
		}
	}
	if (!hidden) touch_held = 0;
}
#endif

int vn_layout_changed(void)
{
	int changed = layout_changed;
	layout_changed = 0;
	return changed;
}

/* Battery charge in percent, or -1 when there is none or it is unknown. */
int vn_battery_percent(void)
{
	int percent = -1;
	SDL_PowerState state = SDL_GetPowerInfo(NULL, &percent);
	return state == SDL_POWERSTATE_NO_BATTERY || state == SDL_POWERSTATE_UNKNOWN ? -1 : percent;
}

/* One window showing the scene, the lower screen only as an overlay (PSP, Android, the PC's
   desktop mode), rather than two screens. */
int vn_single_screen(void)
{
	return desktop;
}

/* Keys that went down since the last frame (key_taps): a press shorter than a frame (a quick
   tap on a keyboard or remote, or a key sent by adb) is otherwise missed, as the keyboard's
   state is read once a frame. As the mapping in the key reading below (Esc aside). */
static u32 key_taps;
/* The sound device paused while nothing plays (audio_idle_check): no mixing of silence every
   few milliseconds, which kept the CPU awake. Any sound queued resumes it at once. */
static int audio_idle_paused;
static Uint64 audio_silent_since;
static int input_seen;   /* an input event since the last frame (a quick tap is over by then) */
static u32 key_of_scancode(SDL_Scancode code)
{
	switch (code) {
	case SDL_SCANCODE_Z: case SDL_SCANCODE_RETURN: case SDL_SCANCODE_SPACE: case SDL_SCANCODE_SELECT:
	case SDL_SCANCODE_KP_ENTER: return KEY_A;
	case SDL_SCANCODE_MENU: case SDL_SCANCODE_APPLICATION: case SDL_SCANCODE_S: return KEY_X;
	case SDL_SCANCODE_AUDIOPLAY: case SDL_SCANCODE_A: return KEY_Y;
	case SDL_SCANCODE_AUDIOFASTFORWARD: case SDL_SCANCODE_W: case SDL_SCANCODE_TAB: return KEY_R;
	case SDL_SCANCODE_AUDIOREWIND: case SDL_SCANCODE_Q: return KEY_L;
	case SDL_SCANCODE_X: case SDL_SCANCODE_BACKSPACE: return KEY_B;
	case SDL_SCANCODE_UP: return KEY_DUP;
	case SDL_SCANCODE_DOWN: return KEY_DDOWN;
	case SDL_SCANCODE_LEFT: return KEY_DLEFT;
	case SDL_SCANCODE_RIGHT: return KEY_DRIGHT;
	default: return 0;
	}
}

static float wheel_notches;
static int mouse_x, mouse_y, mouse_moved, mouse_clicked;   /* window pixels; desktop mode 3 */

int vn_mouse_top(float *x, float *y, int *moved, int *clicked)
{
	*moved = mouse_moved;
	*clicked = mouse_clicked;
	mouse_moved = mouse_clicked = 0;
	if (!desktop || (overlay_visible != 3 && overlay_visible != 2)) return 0;   /* a menu or the guide on the main screen */
	int ww, wh, ow, oh;   /* window pixels to drawing pixels (they differ on high-DPI screens) */
	SDL_GetWindowSize(outputs[0].window, &ww, &wh);
	SDL_GetRendererOutputSize(outputs[0].renderer, &ow, &oh);
	float px = (float)mouse_x * (ww > 0 ? (float)ow / (float)ww : 1.0f);
	float py = (float)mouse_y * (wh > 0 ? (float)oh / (float)wh : 1.0f);
	SDL_Rect place = targets[GFX_TOP].place;
	if (place.w <= 0 || place.h <= 0 || px < place.x || py < place.y || px >= place.x + place.w || py >= place.y + place.h)
		return 0;
	*x = (px - (float)place.x) * (float)targets[GFX_TOP].logical_w / (float)place.w;
	*y = (py - (float)place.y) * (float)TOP_H / (float)place.h;
	return 1;
}

void vn_desktop_overlay(int visible)
{
	if (visible != 2) wheel_notches = 0.0f;
	overlay_visible = visible;
}

float vn_wheel_take(void)
{
	float notches = wheel_notches;
	wheel_notches = 0.0f;
	return notches;
}

/* Desktop mode mouse and keys. Returns 1 if the event was handled here.
   Reading: left click / wheel down = next line (A), right click = menu (X), wheel up = backlog
   (L). With the overlay up: clicks on it are touches, right click = back (B), the wheel moves
   through lists (D-pad). F11 or Alt+Enter: fullscreen. */
#ifdef __ANDROID__
static int edge_press, edge_x0, edge_swipe;   /* a touch from the right edge, sideways */
#endif

int vn_take_edge_swipe(void)
{
#ifdef __ANDROID__
	int swiped = edge_swipe;
	edge_swipe = 0;
	return swiped;
#else
	return 0;
#endif
}

static int desktop_event(const SDL_Event *e)
{
#ifdef __ANDROID__
	if (edge_press && e->type == SDL_MOUSEMOTION && edge_x0 - e->motion.x > outputs[0].width / 14) {
		edge_press = 0;   /* swiped in far enough */
		edge_swipe = 1;
		return 1;
	}
	if (edge_press && e->type == SDL_MOUSEBUTTONUP && e->button.button == SDL_BUTTON_LEFT) {
		edge_press = 0;   /* no swipe: an ordinary tap, the next line */
		mouse_keys |= KEY_A;
		return 1;
	}
#endif
	if (e->type == SDL_KEYDOWN && !e->key.repeat && (e->key.keysym.sym == SDLK_F11
		|| (e->key.keysym.sym == SDLK_RETURN && (e->key.keysym.mod & KMOD_ALT)))) {
		fullscreen = !fullscreen;
		SDL_SetWindowFullscreen(outputs[0].window, fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
		return 1;
	}
	if (e->type == SDL_MOUSEMOTION) {
		mouse_x = e->motion.x;
		mouse_y = e->motion.y;
		mouse_moved = 1;
		last_mouse_move = SDL_GetTicks();
		SDL_ShowCursor(SDL_ENABLE);
	}
	if (e->type == SDL_MOUSEWHEEL) {
		if (overlay_visible == 2) {   /* the PC guide: scrolled smoothly, as far as the wheel turned */
			float y = e->wheel.preciseY != 0.0f ? e->wheel.preciseY : (float)e->wheel.y;
			wheel_notches -= e->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -y : y;
		} else if (overlay_visible) mouse_keys |= e->wheel.y > 0 ? KEY_DUP : KEY_DDOWN;   /* lists */
		else mouse_keys |= e->wheel.y > 0 ? KEY_L : KEY_A;
		return 1;
	}
	if (e->type == SDL_MOUSEBUTTONDOWN) {
		if (e->button.button == SDL_BUTTON_RIGHT) {
			mouse_keys |= overlay_visible ? KEY_B : KEY_X;
			return 1;
		}
		if (e->button.button == SDL_BUTTON_LEFT) {
			if (!overlay_visible) {
#ifdef __ANDROID__
				if (e->button.x > outputs[0].width - outputs[0].width / 16) {
					edge_press = 1;   /* at the right edge: a swipe (side panel) or a tap, decided below */
					edge_x0 = e->button.x;
					return 1;
				}
#endif
				mouse_keys |= KEY_A;
				return 1;
			}
			if (overlay_visible == 2 || overlay_visible == 3) {   /* a menu on the main screen */
				mouse_x = e->button.x;
				mouse_y = e->button.y;
				mouse_clicked = 1;
				return 1;
			}
			return 0;   /* a touch on the overlay (or nothing, outside it) */
		}
	}
	return 0;
}

void (*vn_background_hook)(void);

/* A tap whose press and release arrive in the same frame (quick taps on a phone) is still
   seen: the release waits one frame. */
static int touch_pressed_now, touch_release_later;
/* Finger events are the Wii U GamePad's touches; Android also turns every touch into a
   mouse click (handled above), so there they would count each touch twice. */
#ifdef __ANDROID__
#define finger_input 0
#else
#define finger_input (!desktop)
#endif

static SDL_AudioDeviceID audio_device;   /* opened in ndspInit, below */

bool aptMainLoop(void)
{
	SDL_Event e;
	if (touch_release_later) {
		touch_held = 0;
		touch_release_later = 0;
	}
	touch_pressed_now = 0;
#ifdef __ANDROID__
	{   /* upright: two screens stacked (as on a 3DS); sideways: one screen */
		int w = 0, h = 0;
		SDL_GetRendererOutputSize(outputs[0].renderer, &w, &h);
		int want_desktop = !(h > w);
		if (w > 0 && h > 0 && want_desktop != desktop) {
			desktop = want_desktop;
			touch_held = 0;
			layout_changed = 1;
		}
	}
#endif
#ifdef __PSP__
	/* The HOME menu: the system's picture replaces the game's, which sceDisplayIsForeground()
	   reports. Pause only after the game's own picture was seen on screen, and only while it
	   then is not, so a call that always answers the same never holds the game. */
	if (psp_resumed) {   /* awake again: the archive's file handle is dead */
		psp_resumed = 0;
		int reopened = pack_reopen();
		if (reopened) vn_debug("resumed: archive reopened");
		else vn_log("resumed: the game archive could not be reopened");
	}
	static int seen_foreground;
	int foreground = sceDisplayIsForeground();
	if (foreground == 1) seen_foreground = 1;
	if (seen_foreground && foreground == 0) {   /* hold still until the menu closes */
		u64 from = SDL_GetTicks64();
		SDL_PauseAudioDevice(audio_device, 1);
		while (sceDisplayIsForeground() == 0 && running) {
			SDL_PumpEvents();
			if (SDL_HasEvent(SDL_QUIT)) running = 0;
			SDL_Delay(50);
		}
		SDL_PauseAudioDevice(audio_device, 0);
		audio_idle_paused = 0;
		paused_ms += SDL_GetTicks64() - from;
		vn_debug("HOME menu: paused %u ms", (unsigned)(SDL_GetTicks64() - from));
	}
#endif
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_KEYDOWN && !e.key.repeat) {
			static const SDL_Keycode fkeys[] = {SDLK_F1, SDLK_F4, SDLK_F5, SDLK_F6, SDLK_F9, SDLK_F10, SDLK_F12};
			static const int numbers[] = {1, 4, 5, 6, 9, 10, 12};
			for (size_t f = 0; f < sizeof(fkeys) / sizeof(fkeys[0]); ++f) {
				if (e.key.keysym.sym == fkeys[f]) fkey_pending = numbers[f];
			}
			if (keyboard_mages && e.key.keysym.sym == SDLK_e) fkey_pending = 100;   /* skip mode */
		}
		if (e.type == SDL_QUIT) running = 0;
		if (e.type == SDL_KEYDOWN && !e.key.repeat) key_taps |= key_of_scancode(e.key.keysym.scancode);
		if (e.type == SDL_KEYDOWN || e.type == SDL_FINGERDOWN || e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEWHEEL
			|| e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERAXISMOTION || e.type == SDL_JOYBUTTONDOWN)
			input_seen = 1;   /* the screen stays awake (screen_awake_update) */
		if (e.type == SDL_RENDER_TARGETS_RESET || e.type == SDL_RENDER_DEVICE_RESET) ++sharp_generation;
		/* Wii U HOME (and phones): the app goes to the background */
		if (e.type == SDL_APP_WILLENTERBACKGROUND && vn_background_hook != NULL) vn_background_hook();
		/* back from the background (the Wii U's scan buffers are made anew, blank): drawn
		   again at once, not after up to a second of skipped frames */
		if (e.type == SDL_APP_DIDENTERFOREGROUND || (e.type == SDL_WINDOWEVENT
			&& (e.window.event == SDL_WINDOWEVENT_SHOWN || e.window.event == SDL_WINDOWEVENT_EXPOSED))) redraw_needed = 1;
#ifdef __ANDROID__
		if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_AC_BACK && !e.key.repeat) {
			mouse_keys |= overlay_visible ? KEY_B : KEY_X;   /* Back: the menu, or back out of it */
			continue;
		}
#endif
		if (desktop && desktop_event(&e)) continue;
		if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
			touch_held = to_bottom(output_of_window(e.button.windowID), (float)e.button.x, (float)e.button.y, &touch_pos);
			touch_pressed_now = touch_held;
			if (!touch_held && phone_portrait()) {   /* a tap on the scene = next line (A) */
				mouse_keys |= KEY_A;
				note_top_tap(output_of_window(e.button.windowID), (float)e.button.x, (float)e.button.y);
			}
		} else if (e.type == SDL_MOUSEMOTION && touch_held) {
			to_bottom(output_of_window(e.motion.windowID), (float)e.motion.x, (float)e.motion.y, &touch_pos);
		} else if (e.type == SDL_MOUSEBUTTONUP && e.button.button == SDL_BUTTON_LEFT) {
			if (touch_pressed_now) touch_release_later = 1;   /* let this frame see the tap */
			else touch_held = 0;
		} else if (finger_input && (e.type == SDL_FINGERDOWN || e.type == SDL_FINGERMOTION)) {
			/* (phones and the single-screen layout: touches arrive as mouse clicks, above) */
			/* Wii U GamePad touchscreen: the GamePad window is output 1. */
			int output = output_count > 1 ? 1 : 0;
			touch_held = to_bottom(output, e.tfinger.x * outputs[output].width,
				e.tfinger.y * outputs[output].height, &touch_pos);
		} else if (finger_input && e.type == SDL_FINGERUP) {
			touch_held = 0;
		} else if (e.type == SDL_CONTROLLERDEVICEADDED) {
			SDL_GameControllerOpen(e.cdevice.which);
		}
	}
	return running;
}

static u32 read_keys(void)
{
	u32 keys = 0;
#ifdef __PSP__
	/* The system's confirm button (X, or O in Japan) is A, the other one B; triangle = X
	   (menu), square = Y (auto), L = backlog, R = fast-forward, START = menu (main.c,
	   START_OPENS_MENU), SELECT = quit panel; the D-pad or the analog stick move. */
	SceCtrlData pad;
	if (sceCtrlPeekBufferPositive(&pad, 1) > 0) {
		unsigned b = pad.Buttons;
		unsigned enter = psp_enter_cross ? PSP_CTRL_CROSS : PSP_CTRL_CIRCLE;
		unsigned back = psp_enter_cross ? PSP_CTRL_CIRCLE : PSP_CTRL_CROSS;
		if (b & enter) keys |= KEY_A;
		if (b & back) keys |= KEY_B;
		if (b & PSP_CTRL_TRIANGLE) keys |= KEY_X;
		if (b & PSP_CTRL_SQUARE) keys |= KEY_Y;
		if (b & PSP_CTRL_LTRIGGER) keys |= KEY_L;
		if (b & PSP_CTRL_RTRIGGER) keys |= KEY_R;
		if (b & PSP_CTRL_START) keys |= KEY_START;
		if (b & PSP_CTRL_SELECT) keys |= KEY_SELECT;
		if ((b & PSP_CTRL_UP) || pad.Ly < 48) keys |= KEY_DUP;
		if ((b & PSP_CTRL_DOWN) || pad.Ly > 208) keys |= KEY_DDOWN;
		if ((b & PSP_CTRL_LEFT) || pad.Lx < 48) keys |= KEY_DLEFT;
		if ((b & PSP_CTRL_RIGHT) || pad.Lx > 208) keys |= KEY_DRIGHT;
	}
	return keys;
#endif
	const Uint8 *k = SDL_GetKeyboardState(NULL);
	keys |= key_taps;   /* pressed and let go again since the last frame: still a press */
	key_taps = 0;
	/* PC keyboard: Z/Enter = A, X/Backspace = B, S = X, A = Y, Q = L, W/Tab = R,
	   Esc = START, Shift = SELECT, arrows = D-pad. */
	/* SELECT, MENU, AUDIOPLAY, AUDIOFASTFORWARD, AUDIOREWIND: an Android TV remote (Shield)
	   or a media keyboard: its centre button, Menu, play/pause (auto), fast-forward, rewind */
	if ((k[SDL_SCANCODE_Z] && !keyboard_mages) || k[SDL_SCANCODE_RETURN] || k[SDL_SCANCODE_SPACE]
		|| k[SDL_SCANCODE_SELECT] || k[SDL_SCANCODE_KP_ENTER]) keys |= KEY_A;
	/* every game: Ctrl held = skip, Insert / F2 = backlog, Delete / F3 = auto (as in the MAGES.
	   games; these keys were free) */
	if (k[SDL_SCANCODE_LCTRL] || k[SDL_SCANCODE_RCTRL]) keys |= KEY_R;
	if (k[SDL_SCANCODE_INSERT] || k[SDL_SCANCODE_F2]) keys |= KEY_L;
	if (k[SDL_SCANCODE_DELETE] || k[SDL_SCANCODE_F3]) keys |= KEY_Y;
	/* keyboard_mages (STEINS;GATE's own keys): Tab = the menu, Shift = hide the text, Z / C =
	   the phone; elsewhere Tab skips, Shift quits, Z advances */
	if (keyboard_mages && (k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_C])) keys |= KEY_DRIGHT;
	if (k[SDL_SCANCODE_MENU] || k[SDL_SCANCODE_APPLICATION]) keys |= KEY_X;
	if (k[SDL_SCANCODE_AUDIOPLAY]) keys |= KEY_Y;
	if (k[SDL_SCANCODE_AUDIOFASTFORWARD]) keys |= KEY_R;
	if (k[SDL_SCANCODE_AUDIOREWIND]) keys |= KEY_L;   /* the backlog */
	if (k[SDL_SCANCODE_X] || k[SDL_SCANCODE_BACKSPACE]) keys |= KEY_B;
	if (k[SDL_SCANCODE_S]) keys |= KEY_X;
	if (k[SDL_SCANCODE_A]) keys |= KEY_Y;
	if (k[SDL_SCANCODE_Q]) keys |= KEY_L;
	if (k[SDL_SCANCODE_W] || (k[SDL_SCANCODE_TAB] && !keyboard_mages)) keys |= KEY_R;
	if (k[SDL_SCANCODE_TAB] && keyboard_mages) keys |= KEY_X;
	/* Esc: START (exit) in the two-screen layout; in desktop mode menu / back instead, and the
	   window's close button (or the game list's Exit) quits */
	{   /* Esc: the menu (desktop, nothing open), back (a panel open), or START. Decided when it
		   goes down and kept while held: re-deciding each frame flipped a held Esc between
		   opening the menu and backing out of it. */
		static u32 esc_means;
		if (!k[SDL_SCANCODE_ESCAPE]) esc_means = 0;
		else if (esc_means == 0) esc_means = desktop ? (overlay_visible ? KEY_B : KEY_X) : KEY_START;
		keys |= esc_means;
	}
	if (k[SDL_SCANCODE_LSHIFT] || k[SDL_SCANCODE_RSHIFT]) keys |= keyboard_mages ? KEY_B : KEY_SELECT;
	if (k[SDL_SCANCODE_UP]) keys |= KEY_DUP;
	if (k[SDL_SCANCODE_DOWN]) keys |= KEY_DDOWN;
	if (k[SDL_SCANCODE_LEFT]) keys |= KEY_DLEFT;
	if (k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_P]) keys |= KEY_DRIGHT;   /* P: the phone */
	/* Controllers. On Wii U, SDL reports the GamePad buttons by their printed labels
	   (A = A). Elsewhere SDL names buttons by position (A = bottom, Xbox style). Android
	   (phones, Android TV: the Shield controller and other Xbox-style pads) keeps the
	   labels, A = confirm as everywhere on Android; the PC maps by position to the
	   Nintendo layout: right = A, bottom = B, top = X, left = Y. */
#if defined(__WIIU__) || defined(__ANDROID__)
	const SDL_GameControllerButton pad_a = SDL_CONTROLLER_BUTTON_A, pad_b = SDL_CONTROLLER_BUTTON_B,
		pad_x = SDL_CONTROLLER_BUTTON_X, pad_y = SDL_CONTROLLER_BUTTON_Y;
#else
	const SDL_GameControllerButton pad_a = SDL_CONTROLLER_BUTTON_B, pad_b = SDL_CONTROLLER_BUTTON_A,
		pad_x = SDL_CONTROLLER_BUTTON_Y, pad_y = SDL_CONTROLLER_BUTTON_X;
#endif
	for (int i = 0; i < SDL_NumJoysticks(); ++i) {
		SDL_GameController *c = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i));
		if (c == NULL) continue;
		if (SDL_GameControllerGetButton(c, pad_a)) keys |= KEY_A;
		if (SDL_GameControllerGetButton(c, pad_b)) keys |= KEY_B;
		if (SDL_GameControllerGetButton(c, pad_x)) keys |= KEY_X;
		if (SDL_GameControllerGetButton(c, pad_y)) keys |= KEY_Y;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) keys |= KEY_L;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)
			|| SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) keys |= KEY_R;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_START)) keys |= KEY_START;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_BACK)) keys |= KEY_SELECT;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_UP)
			|| SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY) < -20000) keys |= KEY_DUP;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_DOWN)
			|| SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTY) > 20000) keys |= KEY_DDOWN;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_LEFT)
			|| SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX) < -20000) keys |= KEY_DLEFT;
		if (SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)
			|| SDL_GameControllerGetAxis(c, SDL_CONTROLLER_AXIS_LEFTX) > 20000) keys |= KEY_DRIGHT;
	}
	return keys;
}

/* The screen stays on while someone is reading (input in the last five minutes) or while
   the game plays by itself (auto, skip, a video: vn_keep_awake); otherwise the system may
   turn it off as usual, instead of never (a phone put down mid-chapter). */
#define AWAKE_AFTER_INPUT_MS (5u * 60u * 1000u)
static int keep_awake_busy;
void vn_keep_awake(int busy) { keep_awake_busy = busy; }

static void screen_awake_update(u32 keys)
{
#if !defined(__WIIU__) && !defined(__PSP__)
	static Uint64 last_input;
	static int kept_on = -1;
	Uint64 now = SDL_GetTicks64();
	if (keys != 0 || input_seen || last_input == 0) last_input = now;
	input_seen = 0;
	int want = keep_awake_busy || now - last_input < AWAKE_AFTER_INPUT_MS;
	if (want != kept_on) {
		if (want) SDL_DisableScreenSaver();
		else SDL_EnableScreenSaver();
		kept_on = want;
	}
#else
	(void)keys;
#endif
}

void hidScanInput(void)
{
	u32 keys = read_keys() | script_step() | mouse_keys;
	screen_awake_update(keys);
	mouse_keys = 0;
	if (touch_held) keys |= KEY_TOUCH;
	if (desktop && fullscreen && SDL_GetTicks() - last_mouse_move > 3000) SDL_ShowCursor(SDL_DISABLE);
	keys_prev = keys_held;
	keys_held = keys;
	keys_down = keys_held & ~keys_prev;
	keys_repeat = keys_down;
	for (int bit = 0; bit < 32; ++bit) {
		if (keys_held & (1u << bit)) {
			++repeat_frames[bit];
			if (repeat_frames[bit] > repeat_delay && (repeat_frames[bit] - repeat_delay) % repeat_interval == 0) {
				keys_repeat |= 1u << bit;
			}
		} else {
			repeat_frames[bit] = 0;
		}
	}
}

u32 hidKeysDown(void) { return keys_down; }
u32 hidKeysHeld(void) { return keys_held; }
u32 hidKeysDownRepeat(void) { return keys_repeat; }
void hidSetRepeatParameters(u32 delay, u32 interval) { repeat_delay = delay; repeat_interval = interval ? interval : 1; }
void hidTouchRead(touchPosition *pos) { *pos = touch_pos; }

/* ---------------------------------------------------------------- audio (ndsp) */

#define CHANNELS 24
typedef struct {
	ndspWaveBuf *head, *tail;
	double pos;
	float rate, left, right;
	u16 format;
} Channel;

static Channel channels[CHANNELS];
static SDL_AudioDeviceID audio_device;
static int music_flowing, music_underruns;   /* channel 0 ran dry while playing (diagnostics) */

int vn_audio_music_underruns(void)
{
	return music_underruns;
}
static int output_rate = 48000;

static float sample_at(const ndspWaveBuf *buf, u16 format, u32 index, int right)
{
	switch (format) {
	case NDSP_FORMAT_MONO_PCM16: return ((const s16 *)buf->data_vaddr)[index];
	case NDSP_FORMAT_STEREO_PCM16: return ((const s16 *)buf->data_vaddr)[index * 2 + right];
	case NDSP_FORMAT_MONO_PCM8: return ((const int8_t *)buf->data_vaddr)[index] * 256.0f;
	case NDSP_FORMAT_STEREO_PCM8: return ((const int8_t *)buf->data_vaddr)[index * 2 + right] * 256.0f;
	}
	return 0.0f;
}

static void audio_callback(void *user, Uint8 *stream, int bytes)
{
	(void)user;
	int frames = bytes / 4;
	static float *mix;   /* kept between calls (no allocation 50 times a second) */
	static int mix_frames;
	if (frames > mix_frames) {
		float *bigger = realloc(mix, (size_t)frames * 2 * sizeof(float));
		if (bigger == NULL) { memset(stream, 0, (size_t)bytes); return; }
		mix = bigger;
		mix_frames = frames;
	}
	memset(mix, 0, (size_t)frames * 2 * sizeof(float));
	for (int c = 0; c < CHANNELS; ++c) {
		Channel *ch = &channels[c];
		double step = ch->rate > 0 ? ch->rate / output_rate : 1.0;
		int f;
		for (f = 0; f < frames && ch->head != NULL; ++f) {
			ndspWaveBuf *buf = ch->head;
			buf->status = NDSP_WBUF_PLAYING;
			u32 index = (u32)ch->pos;
			if (index >= buf->nsamples) {
				buf->status = NDSP_WBUF_DONE;
				ch->head = buf->next;
				if (ch->head == NULL) ch->tail = NULL;
				ch->pos = 0.0;
				--f;
				continue;
			}
			mix[f * 2] += sample_at(buf, ch->format, index, 0) * ch->left;
			mix[f * 2 + 1] += sample_at(buf, ch->format, index, 1) * ch->right;
			ch->pos += step;
		}
		if (c == 0) {
			if (f < frames && music_flowing) {
				++music_underruns;
				music_flowing = 0;
			} else if (f > 0) {
				music_flowing = 1;
			}
		}
	}
	s16 *out = (s16 *)stream;
	for (int i = 0; i < frames * 2; ++i) {
		float v = mix[i];
		out[i] = (s16)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : v);
	}
}

Result ndspInit(void)
{
	SDL_AudioSpec want = {0}, have;
#ifdef __PSP__
	want.freq = 44100;   /* the PSP's own output rate (ONScripter's PSP build uses it too) */
#else
	want.freq = 48000;
#endif
	want.format = AUDIO_S16SYS;
	want.channels = 2;
	want.samples = 1024;
	want.callback = audio_callback;
	for (int c = 0; c < CHANNELS; ++c) channels[c].left = channels[c].right = 1.0f;
	audio_device = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
	if (audio_device == 0) return -1;
	output_rate = have.freq;
	SDL_PauseAudioDevice(audio_device, 0);
	return 0;
}

void ndspExit(void)
{
	if (audio_device != 0) SDL_CloseAudioDevice(audio_device);
	audio_device = 0;
}

void ndspSetOutputMode(int mode) { (void)mode; }
void ndspChnSetInterp(int channel, int type) { (void)channel; (void)type; }

void ndspChnReset(int channel)
{
	if (channel < 0 || channel >= CHANNELS) return;
	SDL_LockAudioDevice(audio_device);
	if (channel == 0) music_flowing = 0;   /* stopped on purpose: not an underrun */
	for (ndspWaveBuf *buf = channels[channel].head; buf != NULL; buf = buf->next) buf->status = NDSP_WBUF_DONE;
	memset(&channels[channel], 0, sizeof(Channel));
	channels[channel].left = channels[channel].right = 1.0f;
	SDL_UnlockAudioDevice(audio_device);
}

void ndspChnSetRate(int channel, float rate)
{
	if (channel >= 0 && channel < CHANNELS) channels[channel].rate = rate;
}

void ndspChnSetFormat(int channel, u16 format)
{
	if (channel >= 0 && channel < CHANNELS) channels[channel].format = format;
}

void ndspChnSetMix(int channel, float mix[12])
{
	if (channel < 0 || channel >= CHANNELS) return;
	SDL_LockAudioDevice(audio_device);
	channels[channel].left = mix[0];
	channels[channel].right = mix[1];
	SDL_UnlockAudioDevice(audio_device);
}

void ndspChnWaveBufAdd(int channel, ndspWaveBuf *buf)
{
	if (channel < 0 || channel >= CHANNELS || buf == NULL) return;
	SDL_LockAudioDevice(audio_device);
	buf->status = NDSP_WBUF_QUEUED;
	buf->next = NULL;
	Channel *ch = &channels[channel];
	if (ch->tail != NULL) ch->tail->next = buf; else ch->head = buf;
	ch->tail = buf;
	SDL_UnlockAudioDevice(audio_device);
	audio_silent_since = 0;
	if (audio_idle_paused) {   /* a sound after a silence: the device runs again */
		audio_idle_paused = 0;
		SDL_PauseAudioDevice(audio_device, 0);
	}
}

/* Once a frame: after three seconds with every channel empty, pause the device. */
static void audio_idle_check(void)
{
	if (audio_device == 0 || audio_idle_paused) return;
	int empty = 1;
	SDL_LockAudioDevice(audio_device);
	for (int c = 0; c < CHANNELS && empty; ++c) empty = channels[c].head == NULL;
	SDL_UnlockAudioDevice(audio_device);
	Uint64 now = SDL_GetTicks64();
	if (!empty) {
		audio_silent_since = 0;
	} else if (audio_silent_since == 0) {
		audio_silent_since = now;
	} else if (now - audio_silent_since > 3000) {
		audio_idle_paused = 1;
		SDL_PauseAudioDevice(audio_device, 1);
	}
}

bool ndspChnIsPlaying(int channel)
{
	return channel >= 0 && channel < CHANNELS && channels[channel].head != NULL;
}

/* ---------------------------------------------------------------- threads */

struct VnThread {
	SDL_Thread *thread;
	ThreadFunc entry;
	void *arg;
	int prio;
};

static int thread_main(void *data)
{
	struct VnThread *t = data;
#ifdef __PSP__
	/* libctru priorities: larger is lower, the main thread is 0x30. The PSP does not share
	   time between threads, so a background thread must be lower than the main one: it then
	   runs whenever the main thread waits (for the next frame, for a file). */
	if (t->prio > 0x30) SDL_SetThreadPriority(SDL_THREAD_PRIORITY_LOW);
#endif
	t->entry(t->arg);
	return 0;
}

Thread threadCreate(ThreadFunc entry, void *arg, size_t stack_size, int prio, int core_id, bool detached)
{
	(void)core_id; (void)detached;
	struct VnThread *t = calloc(1, sizeof(*t));
	if (t == NULL) return NULL;
	t->entry = entry;
	t->arg = arg;
	t->prio = prio;
	/* the size asked for: SDL's default is only 32 KB on the PSP, where the network
	   library runs on the calling thread's stack */
	t->thread = SDL_CreateThreadWithStackSize(thread_main, "3dvn-worker", stack_size, t);
	if (t->thread == NULL) {
		vn_log("thread: create (%u KB stack) failed: %s", (unsigned)(stack_size / 1024), SDL_GetError());
		free(t);
		return NULL;
	}
	return t;
}

Result threadJoin(Thread thread, u64 timeout_ns)
{
	(void)timeout_ns;
	if (thread != NULL && thread->thread != NULL) {
		SDL_WaitThread(thread->thread, NULL);
		thread->thread = NULL;
	}
	return 0;
}

void threadFree(Thread thread)
{
	free(thread);
}

/* ---------------------------------------------------------------- locks */

void LightLock_Init(LightLock *lock)
{
	*lock = SDL_CreateMutex();
}

void LightLock_Lock(LightLock *lock)
{
	if (*lock != NULL) SDL_LockMutex(*lock);
}

void LightLock_Unlock(LightLock *lock)
{
	if (*lock != NULL) SDL_UnlockMutex(*lock);
}

void svcSleepThread(s64 nanoseconds)
{
	Uint32 ms = (Uint32)(nanoseconds / 1000000);
	SDL_Delay(ms > 0 ? ms : 1);
}
