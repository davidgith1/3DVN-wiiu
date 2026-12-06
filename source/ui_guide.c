/* The guide (games/<game>.txt): loaded and wrapped, drawn on the bottom screen, the PC's main
   screen or with Clay, and scrolled. */

#include "app.h"

/* ---- Guide: games/<game>.txt, read on the bottom screen ---- */
char guide_file[256];
static char *guide_text;          /* the file as UTF-8 */
static int *guide_starts, *guide_ends, guide_lines, guide_capacity;
static float guide_scroll, guide_velocity;   /* pixels from the top; swipe momentum */
static float guide_glide;   /* PC mouse wheel: distance still to scroll, eased over a few frames */
int guide_drag, guide_drag_moved;
static float guide_drag_y;
/* The guide's text: on the lower screen (320 wide), or on PC on the whole main screen, at
   its full width and the window's resolution, in smaller type (guide_on_main) */
static float guide_scale = 0.42f, guide_width = BOTTOM_W;
int guide_on_main;
#define GUIDE_SCALE guide_scale
#define GUIDE_TOP (guide_on_main ? 30.0f : 48.0f)   /* below the heading */
#define GUIDE_BOTTOM (guide_on_main ? TOP_H - 28.0f : lower_h() - 56.0f)   /* above the hint and Back */
#define GUIDE_LINE_H (LINE_UNITS_MAIN * GUIDE_SCALE)
#define LINE_UNITS_MAIN 30.0f

void guide_find(void)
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
int guide_load(void)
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

static void draw_guide_clay(void);

void draw_guide(void)
{
	if (!ui_two_screens() || guide_on_main) {   /* a phone upright, one picture: the Clay layout */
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

void draw_guide_top(void)
{
	if (guide_on_main) {   /* PC: the guide itself, across the main screen */
		draw_guide();
		return;
	}
	rect(SCENE_X, 0, 400, 17, theme_panel(255), Z_HEADER);
	draw_line(HINT("Guide open on the touch screen"), SCENE_X + 8, 1, 0.42f, theme_accent(), Z_HEADER_TEXT, 0.0f);
}

/* ---------- the guide as a screen (screens[PANEL_GUIDE]) ---------- */

void guide_open(void)
{
	guide_drag = 0;
	if (!guide_load()) {
		panel = panel_return;
		panel_return = PANEL_NONE;
	}
}

void guide_draw_main(void)
{
	/* a phone upright, while playing: the guide is on the page below; the scene stays as it is */
	if (mode == MODE_PLAY && ui_tall()) return;
	draw_guide_top();
}

static void close_guide(void)
{
	guide_save_position();
	guide_free();
}

static int guide_pick;
static Clay_BoundingBox guide_back_box;

void guide_input(u32 down, u32 repeat)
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
		if (!ui_two_screens() ? touch.px >= guide_back_box.x && touch.py >= guide_back_box.y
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
