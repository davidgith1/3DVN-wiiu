/* Options: applying and changing the display options, the Options list on two screens and
   Options laid out with Clay. */

#include "app.h"

void apply_screen_options(void)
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

void load_display_options(void)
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
int *volume_field(DisplayOptions *options, int row)
{
	return row == 6 ? &options->master_volume : row == 7 ? &options->music_volume
		: row == 8 ? &options->voice_volume : NULL;
}

void toggle_display_option_ex(int step, int wrap)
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

/* Change option `id` by step (the quick menu's sliders): as Options does for its row. */
void quick_set_option(int id, int step)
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

void toggle_display_option(int step)
{
	toggle_display_option_ex(step, 1);
}
int option_visible(void)
{
	int fit = (int)((lower_h() - 36.0f - TALL_LIFT - 8.0f - (ui_tall() ? 80.0f : 34.0f) + 5.0f) / 35.0f);   /* as LIST_EXTRA_Y */
	if (fit > option_rows()) fit = option_rows();
	return fit < 6 ? 6 : fit;
}
int option_top;   /* first Options row shown; follows the cursor */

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

int option_rows(void)
{
	return OPTION_ROWS - (single_screen_options() ? 1 : 0);
}

int option_id(int row)
{
	return single_screen_options() && row >= 2 ? row + 1 : row;
}

int option_first(void)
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

void draw_options(void)
{
	if (ui_one_picture()) {   /* one picture (TV, the PC's window): the Clay layout, two columns */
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

/* ---------- Options, laid out with Clay (third_party/clay) ----------
   One description of the screen: a heading, cards for Reading, Sound and Look, and Back.
   Clay places them for the screen it is on: stacked on a phone held upright (labels above
   their controls), two columns on a TV or the PC's window. Values are buttons side by side
   (segmented), volumes are sliders, the custom text box a switch. Drawn with round_rect and
   draw_line from Clay's list of rectangles and texts; taps and clicks find what they hit
   from the boxes Clay reports. */
enum { OK_SEG, OK_SLIDER, OK_SWITCH, OK_BACK };
typedef struct { int id, kind, count, section; const char *name; const char *values[4]; } OptRow;
int opt_focus;
float opt_scroll;
/* The controls as last drawn (targets): each one's what is OPT_TARGET(row, value), value 0-3
   a choice, -1 minus, -2 plus, -3 the switch, -4 a slider's track; the rows themselves
   (OPT_ROW_TARGET + row) take the D-pad's focus only. */
#define OPT_TARGET(row, value) ((row) * 8 + (value) + 4)
#define OPT_TARGET_ROW(what) ((what) / 8)
#define OPT_TARGET_VALUE(what) ((what) % 8 - 4)
#define OPT_ROW_TARGET 1000
static UiTargets opt_targets;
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

/* What draw_options_clay hands its steps (ui_scroll_screen). */
typedef struct { const OptRow *rows; int count, wide; } OptPage;

/* The screen's description. wide: two columns (Reading and Sound | Look). */
static void opt_layout_content(UiScroll *s)
{
	const OptPage *p = s->user;
	const OptRow *rows = p->rows;
	const int count = p->count, wide = p->wide;
	const float width = s->width;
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
					ui_text(sections[section], section_size, LIB_DIM);
					CLAY(ui_card(CLAY_IDI("card", section), 6, 2, 12)) {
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
								.backgroundColor = focused ? CC(UI_FOCUS_FILL) : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(9)}) {
								CLAY({.layout = {.sizing = {row->kind == OK_SWITCH || stacked ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(wide ? 52 : 64), CLAY_SIZING_FIT(0)}}}) {
									ui_text(row->name, label_size, LIB_TEXT);
								}
								if (row->kind == OK_SEG) {
									ui_segmented(CLAY_STRING("chip"), (uint32_t)(r * 16), row->values, row->count, value,
										wide ? 20 : 28, wide ? 7 : 9, chip_size);
								} else if (row->kind == OK_SLIDER) {
									CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 18 : 24)},
										.childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
										CLAY({.id = CLAY_IDI("minus", r), .layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_GROW(0)},
											.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
											ui_text("-", 16, LIB_DIM);
										}
										ui_slider_track(CLAY_IDI("track", r), (float)value / 10.0f);
										CLAY({.id = CLAY_IDI("plus", r), .layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_GROW(0)},
											.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
											ui_text("+", 16, LIB_DIM);
										}
									}
								} else if (row->kind == OK_SWITCH) {
									ui_switch(CLAY_IDI("switch", r), value);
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
static void opt_layout_chrome(UiScroll *s)
{
	const OptPage *p = s->user;
	const int wide = p->wide;
	CLAY(ui_screen(s->width, s->height)) {
		ui_page_head("Options", wide, notice[0] ? notice : "This game", notice[0] ? LIB_ACCENT : LIB_DIM);
		ui_band();
		CLAY(ui_page_foot(wide, 0, 0)) {
			ui_button((UiButton){.id = CLAY_ID("back"), .label = "Back", .height = wide ? 26 : 40, .font = wide ? 13 : 15,
				.ring = 1, .focused = opt_focus == p->count - 1});
		}
	}
}

/* A control as a target: taps; the mouse (one picture) when it is wholly in view, or Back. */
static void opt_add_target(UiScroll *s, Clay_ElementId id, int row, int value, float dy)
{
	const OptPage *p = s->user;
	int t = ui_target_from(id, dy, OPT_TARGET(row, value), UI_TAP);
	if (t < 0) return;
	Clay_BoundingBox b = ui_targets[t].box;
	if (p->wide && (row == p->count - 1 || (b.y >= s->top && b.y + b.height <= s->bottom))) ui_targets[t].flags |= UI_POINT;
}

/* The cards laid out: scrolled so the focused row is in view. */
static void opt_placed(UiScroll *s)
{
	const OptPage *p = s->user;
	Clay_ElementData all = Clay_GetElementData(CLAY_ID("content"));
	float room = s->bottom - s->top, full = all.found ? all.boundingBox.height : room;
	float max_scroll = full > room ? full - room : 0.0f;
	Clay_ElementData focus = Clay_GetElementData(CLAY_IDI("row", opt_focus));
	for (int pass = 0; pass < 2; ++pass) {
		int moved = 0;
		/* follow the focused row only when it has just moved (D-pad, a tap): a drag scrolls
		   freely and stays where it is left */
		static int followed = -1;
		if (focus.found && opt_focus != p->count - 1 && !opt_dragging && opt_focus != followed) {
			float fy = focus.boundingBox.y - opt_scroll, fh = focus.boundingBox.height;
			if (fy < 4.0f) { opt_scroll += fy - 4.0f; moved = 1; }
			else if (fy + fh > room - 4.0f) { opt_scroll += fy + fh - room + 4.0f; moved = 1; }
		}
		if (opt_scroll > max_scroll) opt_scroll = max_scroll;
		if (opt_scroll < 0.0f) opt_scroll = 0.0f;
		if (!moved) followed = opt_focus;
		if (!moved) break;
	}
	s->scroll = opt_scroll;
}

/* The cards drawn: what taps and clicks can choose in them, and the rows for the D-pad. */
static void opt_drawn(UiScroll *s)
{
	const OptPage *p = s->user;
	opt_targets = ui_targets_begin();
	for (int r = 0; r < p->count - 1; ++r) {
		const OptRow *row = &p->rows[r];
		if (row->kind == OK_SEG) for (int v = 0; v < row->count; ++v) opt_add_target(s, CLAY_IDI("chip", r * 16 + v), r, v, s->dy);
		else if (row->kind == OK_SLIDER) {
			opt_add_target(s, CLAY_IDI("minus", r), r, -1, s->dy);
			opt_add_target(s, CLAY_IDI("plus", r), r, -2, s->dy);
			opt_add_target(s, CLAY_IDI("track", r), r, -4, s->dy);
		} else if (row->kind == OK_SWITCH) opt_add_target(s, CLAY_IDI("row", r), r, -3, s->dy);
	}
	for (int r = 0; r < p->count - 1; ++r) ui_target_from(CLAY_IDI("row", r), s->dy, OPT_ROW_TARGET + r, UI_FOCUS);
}

/* Back and the sliders' knobs. */
static void opt_chrome_drawn(UiScroll *s)
{
	const OptPage *p = s->user;
	opt_add_target(s, CLAY_ID("back"), p->count - 1, 0, 0.0f);
	ui_targets_end(&opt_targets);
	for (int t = opt_targets.first; t < opt_targets.first + opt_targets.count; ++t) {
		int what = ui_targets[t].what;
		if (what >= OPT_ROW_TARGET || OPT_TARGET_VALUE(what) != -4) continue;
		Clay_BoundingBox b = ui_targets[t].box;
		if (b.y < s->top - 6.0f || b.y > s->bottom) continue;
		ui_knob(b.x + b.width * (float)opt_value(p->rows[OPT_TARGET_ROW(what)].id) / 10.0f, b.y + b.height / 2.0f, 6.0f,
			OPT_TARGET_ROW(what) == opt_focus, Z_TEXT - 0.002f);
	}
}

/* Options laid out with Clay: on a tall lower screen, or the main screen of one picture. */
void draw_options_clay(float width, float height, int wide)
{
	OptRow rows[16];
	int count = opt_rows(rows);
	if (opt_focus >= count) opt_focus = count - 1;
	OptPage page = {rows, count, wide};
	UiScroll s = {.width = width, .height = height, .chrome = opt_layout_chrome, .content = opt_layout_content,
		.placed = opt_placed, .drawn = opt_drawn, .chrome_drawn = opt_chrome_drawn,
		.bg_z = Z_SPRITE + 0.05f, .z_box = Z_BOX, .z_text = Z_TEXT, .chrome_z_box = Z_OVERLAY, .chrome_z_text = Z_OVERLAY_TEXT,
		.user = &page};
	ui_scroll_screen(&s);
}

/* A target chosen (tap, click): what it does. */
static void opt_choose(const OptRow *rows, int count, const UiTarget *t, float x)
{
	int r = OPT_TARGET_ROW(t->what), value = OPT_TARGET_VALUE(t->what);
	const OptRow *row = &rows[r];
	opt_focus = r;
	if (r == count - 1) { close_panel(); return; }
	if (row->kind == OK_SEG) opt_set(row, value);
	else if (row->kind == OK_SWITCH) opt_set(row, !opt_value(row->id));
	else if (value == -1) opt_set(row, opt_value(row->id) - 1);
	else if (value == -2) opt_set(row, opt_value(row->id) + 1);
	else if (value == -4) opt_set(row, (int)lroundf((x - t->box.x) / t->box.width * 10.0f));
}

/* Up / Down: the row above or below in its column (ui_nearest, in line only); past either
   end of a column, the row before or after in order (the other column, Back). */
static int opt_step(int focus, int count, u32 key)
{
	int from = ui_target_find(opt_targets, OPT_ROW_TARGET + focus);
	int t = from >= 0 ? ui_nearest(opt_targets, from, key, 1) : -1;
	if (t >= 0) return ui_targets[t].what - OPT_ROW_TARGET;
	if (key == KEY_DUP) return focus > 0 ? focus - 1 : focus;
	return focus < count - 1 ? focus + 1 : focus;
}

void options_clay_input(u32 down, u32 repeat)
{
	OptRow rows[16];
	int count = opt_rows(rows);
	if (opt_focus < 0 || opt_focus >= count) opt_focus = 0;
	int pick = ui_pointed_in(opt_targets);
	if (pick >= 0) {   /* the mouse over a control (one picture) */
		const UiTarget *t = &ui_targets[pick];
		opt_focus = OPT_TARGET_ROW(t->what);
		if (down & KEY_A) {
			opt_choose(rows, count, t, t->box.x + t->box.width / 2.0f);
			return;
		}
	}
	if (down & (KEY_B | KEY_X)) { close_panel(); return; }
	if (repeat & KEY_DUP) { opt_focus = opt_step(opt_focus, count, KEY_DUP); notice[0] = '\0'; }
	if (repeat & KEY_DDOWN) { opt_focus = opt_step(opt_focus, count, KEY_DDOWN); notice[0] = '\0'; }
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
		int t = ui_target_at(opt_targets, opt_drag_x, opt_drag_start, 3.0f);
		if (t >= 0) opt_choose(rows, count, &ui_targets[t], opt_drag_x);
	}
}

/* Bottom-screen buttons for the Options rows in view (same window as the top screen). */
int option_touch_labels(const char **labels)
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

/* ---------- Options as a screen (screens[PANEL_OPTIONS]) ---------- */

void options_open(void)
{
	panel_cursor = 0;
	opt_focus = 0;
	opt_scroll = 0.0f;
}

void options_draw_main(void)
{
	/* Reader, while playing: Options are below the scene; the scene stays as it is */
	if (mode == MODE_PLAY && (reader_active() || ui_tall())) return;   /* a phone upright: on the page below */
	draw_options();
}

void options_draw_lower(void)
{
	if (ui_tall()) {
		draw_options_clay(BOTTOM_W, lower_h(), 0);
		return;
	}
	const char *labels[OPTION_ROWS];
	int count = option_touch_labels(labels);
	/* The header doubles as the place for "Options saved" etc., so nothing overlaps the rows. */
	draw_touch_list(notice[0] != '\0' ? notice : HINT("Options  (tap to change)"), labels, count,
		panel_cursor - option_first(), "Back");
	draw_touch_scrollbar(option_first(), OPTION_VISIBLE, option_rows());
}

void options_input(u32 down, u32 repeat)
{
	if (!ui_two_screens()) {
		options_clay_input(down, repeat);
		return;
	}
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if (list_extra_chosen(down)) {
		close_panel();
		return;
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
}
