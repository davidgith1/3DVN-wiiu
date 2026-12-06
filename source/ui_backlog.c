/* The backlog: lines kept and measured, drawn (two screens, touch, Clay) and scrolled. */

#include "app.h"

#define LOG_WIDTH 372.0f
#define LOG_LINE_H 14.0f
#define LOG_SPEAKER_H 14.0f
#define LOG_GAP 7.0f

/* ---------- backlog ---------- */

float measure_scale = LOG_SCALE;

float swap_measure_scale(float scale)
{
	float previous = measure_scale;
	measure_scale = scale;
	return previous;
}

float measure_text(const char *text, size_t length, void *user)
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

int backlog_slot(int age)
{
	return (backlog.start + backlog.count - 1 - age) % BACKLOG_MAX;
}

void backlog_push(const char *speaker, unsigned color, const char *text)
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

static void draw_backlog_clay(void);

void draw_backlog(void)
{
	if (ui_one_picture()) {   /* one picture (TV, the PC's window): the Clay layout */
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
static float log_row_h(void) { return ui_tall() ? 62.0f : 36.0f; }   /* a phone upright: two lines */
static float log_top(void) { return ui_tall() ? 70.0f : 24.0f; }
static int log_drag, log_drag_moved;   /* touch drag state */
static float log_drag_y, log_drag_x, log_drag_start;

static int log_rows(void)   /* 5 on a 240-tall screen, more on a taller one (Reader) */
{
	float bottom = ui_tall() ? lower_h() - 64.0f : lower_h() - 36.0f;
	int fit = (int)((bottom - LOG_TOP) / LOG_ROW_H);
	return fit < 5 ? 5 : fit;
}
/* The Close button beside the hint along the bottom edge. */
static Button log_close_button(void)
{
	if (ui_tall()) return (Button){LIB_PAD, lower_h() - 54.0f, BOTTOM_W - 2.0f * LIB_PAD, 40.0f, "Back to the story"};
	return (Button){BOTTOM_W - 86.0f, lower_h() - 32.0f, 72.0f, 28.0f, "Close"};
}

static int backlog_row_age(int row)   /* row 0 is the top one */
{
	return backlog_view + (LOG_ROWS - 1 - row);
}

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

void draw_backlog_touch(void)
{
	if (ui_tall()) {   /* a phone upright: the Clay layout */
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

void backlog_touch_input(u32 down, u32 held)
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
	const int wide = ui_one_picture();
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
void backlog_clay_input(u32 down, u32 held)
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

void scroll_backlog(int direction)
{
	int target = backlog_view + direction;
	if (target >= 0 && target < backlog.count) {
		backlog_view = target;
	}
}

/* ---------- the backlog as a screen (screens[PANEL_BACKLOG]) ---------- */

void backlog_open(void)
{
	backlog_view = 0;
}

void backlog_draw_main(void)
{
	if (ui_tall()) return;   /* a phone upright: on the page below; the scene above stays as it is */
	draw_backlog();
}

void backlog_input(u32 down, u32 repeat)
{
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
}
