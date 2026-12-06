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
typedef struct { Clay_BoundingBox box; int row, value; } OptTarget;   /* value -1: -, -2: +, -3: switch */
int opt_focus, opt_pick = -1;
float opt_scroll;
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

/* Options laid out with Clay: on a tall lower screen, or the main screen of one picture. */
void draw_options_clay(float width, float height, int wide)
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

void options_clay_input(u32 down, u32 repeat)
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
	if (mode == MODE_PLAY && reader_active()) return;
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
