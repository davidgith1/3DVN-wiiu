/* The in-game menu: the menu on two screens, the quick menu laid out with Clay (a phone upright,
   one picture) with its icons, and the quit question. */

#include "app.h"

void draw_game_menu(void)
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

void draw_quit_confirm(void)
{
	if (ui_one_picture()) {   /* one picture: a Clay card over the scene */
		const char *labels[4];
		int actions[4];
		int count = quit_choices(labels, actions);
		clay_choice_panel("Quit?", "Unsaved progress will be lost.", labels, count, &panel_cursor,
			HINT("Up / Down choose   A confirm   B keep playing"));
		return;
	}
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

/* The in-game Quit choices: the game list, and on the Wii U also the Homebrew Launcher and
   the Wii U Menu (as START offers); elsewhere closing the app. */
enum { QUIT_LIST, QUIT_HBL, QUIT_SYSTEM, QUIT_APP };
int quit_app;   /* set when a Quit choice closes the app; the main loop ends */

int quit_choices(const char **labels, int *actions)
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

#ifdef __PSP__
/* PSP: quitting is asked in the system's own dialog (Close 3DVN is the game list's Exit). 1 if
   the question was asked (answered either way), 0 to use 3DVN's own list instead. */
int psp_ask_quit(void)
{
	int answer = vn_psp_ask("Quit to the game list?\nUnsaved progress is lost.");
	if (answer < 0) return 0;
	if (answer == 1) choose_quit(QUIT_LIST);
	return 1;
}
#endif
void choose_quit(int action)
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

/* ---------- the quick menu on a tall lower screen (a phone upright) ----------
   "Paused", the game and playtime; the menu's items as a grid of tiles with icons; a wide
   "Back to the story" button. */

/* A small line icon for a menu item, centred at (cx, cy), about 20 px. */
void draw_menu_icon(int item, float cx, float cy, u32 color, float z)
{
	const float t = 1.8f;
#define L(a, b, c, d) draw_stroke(cx + (a), cy + (b), cx + (c), cy + (d), t, color, z)
	switch (item) {
	case LABEL_SAVE:   /* a floppy disk */
		L(-8, -9, 5, -9); L(5, -9, 8, -6); L(8, -6, 8, 9); L(8, 9, -8, 9); L(-8, 9, -8, -9);
		L(-4, -9, -4, -4); L(-4, -4, 4, -4); L(4, -4, 4, -9); L(-4, 9, -4, 3); L(-4, 3, 4, 3); L(4, 3, 4, 9);
		break;
	case LABEL_LOAD:   /* an arrow into a bar */
		L(-9, 0, 4, 0); L(4, 0, -1, -5); L(4, 0, -1, 5); L(8, -9, 8, 9);
		break;
	case LABEL_BACKLOG:   /* lines of text */
		L(-9, -6, 9, -6); L(-9, 0, 9, 0); L(-9, 6, 3, 6);
		break;
	case LABEL_GLOSSARY:   /* a book */
		L(-9, -7, 0, -5); L(0, -5, 9, -7); L(9, -7, 9, 8); L(9, 8, 0, 9); L(0, 9, -9, 8); L(-9, 8, -9, -7); L(0, -5, 0, 9);
		break;
	case LABEL_ENDINGS:   /* a star-ish flag */
		L(-7, -9, -7, 9); L(-7, -9, 8, -5); L(8, -5, -7, 1);
		break;
	case LABEL_GUIDE:   /* a bookmark */
		L(-6, -9, 6, -9); L(6, -9, 6, 9); L(6, 9, 0, 4); L(0, 4, -6, 9); L(-6, 9, -6, -9);
		break;
	case LABEL_SYNC:   /* two arrows */
		L(-8, -3, 6, -3); L(6, -3, 2, -7); L(8, 3, -6, 3); L(-6, 3, -2, 7);
		break;
	case LABEL_OPTIONS:   /* sliders */
		L(-9, -6, 9, -6); L(-9, 0, 9, 0); L(-9, 6, 9, 6);
		L(-3, -9, -3, -3); L(4, -3, 4, 3); L(-5, 3, -5, 9);
		break;
	case LABEL_QUIT:   /* a door with an arrow out */
		L(-2, -9, -9, -9); L(-9, -9, -9, 9); L(-9, 9, -2, 9); L(-4, 0, 9, 0); L(9, 0, 5, -4); L(9, 0, 5, 4);
		break;
	case ICON_SKIP:   /* two triangles */
		L(-9, -7, -1, 0); L(-1, 0, -9, 7); L(-9, 7, -9, -7); L(0, -7, 8, 0); L(8, 0, 0, 7); L(0, 7, 0, -7);
		break;
	case ICON_AUTO:   /* a play triangle */
		L(-5, -8, 7, 0); L(7, 0, -5, 8); L(-5, 8, -5, -8);
		break;
	case ICON_MENU:   /* three bars */
		L(-8, -6, 8, -6); L(-8, 0, 8, 0); L(-8, 6, 8, 6);
		break;
	default:
		L(-6, 0, 6, 0);
		break;
	}
#undef L
}

/* ---------- the quick menu, laid out with Clay ----------
   One description for both: a phone held upright (the lower page: the line on screen in a
   card, then a sheet) and one picture (TV, the PC's window: a panel at the right of the
   scene). The sheet: Paused and playtime; Auto / Skip; the menu's items as tiles of four
   (Quit is the round button by Back to the story); text speed and voice sliders. The D-pad
   moves to the nearest control in its direction (the boxes Clay reports). */
enum { QK_AUTO, QK_SKIP, QK_TILE, QK_SPEED, QK_VOICE, QK_BACK, QK_QUIT };
typedef struct { float x, y, w, h; int kind, item; float tx, tw; } QuickItem;   /* item: the menu's index; tx, tw: a slider's track */
int quick_focus;   /* which of the items has the D-pad focus */

static const char *quick_tile_label(int label)
{
	switch (label) {
	case LABEL_SAVE: return "Save";
	case LABEL_LOAD: return "Load";
	case LABEL_BACKLOG: return "Backlog";
	case LABEL_GLOSSARY: return "Tips";
	case LABEL_ENDINGS: return "Endings";
	case LABEL_GUIDE: return "Guide";
	case LABEL_SYNC: return "Sync";
	case LABEL_OPTIONS: return "Options";
	default: return config.labels[label];
	}
}

/* One picture in landscape (TV, the PC's window, PSP): the quick menu is a panel at the right
   of the main screen, the scene left of it. */
#define QW_W 250.0f

static QuickItem quick_items[LABEL_COUNT + 8];
static int quick_count;

static void quick_item_from(Clay_ElementId id, int kind, int item, Clay_ElementId track)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (!data.found || quick_count >= (int)(sizeof(quick_items) / sizeof(quick_items[0]))) return;
	Clay_BoundingBox b = data.boundingBox;
	QuickItem it = {b.x, b.y, b.width, b.height, kind, item, 0.0f, 0.0f};
	if (track.id != 0) {
		Clay_ElementData t = Clay_GetElementData(track);
		if (t.found) { it.tx = t.boundingBox.x; it.tw = t.boundingBox.width; }
	}
	quick_items[quick_count++] = it;
}

/* Lays the quick menu out (and draws it when draw is set); fills quick_items. */
static void quick_clay(int draw)
{
	const int wide = ui_one_picture();
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	const Clay_Color sheet = CC(UI_SHEET), card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT),
		on_accent = CC(LIB_ON_ACCENT), on_fill = CC(UI_ON_FILL), track = CC(UI_TRACK), handle = CC(UI_HANDLE);
	const uint16_t pad = wide ? 12 : LIB_PAD, gap = wide ? 5 : 8;
	const float tile_h = wide ? 38.0f : 54.0f, toggle_h = wide ? 26.0f : 40.0f, back_h = wide ? 28.0f : 44.0f;
	const uint16_t f_small = wide ? 10 : 12, f_tile = wide ? 9 : 11, f_toggle = wide ? 11 : 14, f_back = wide ? 12 : 15;
	int tiles = 0, tile_items[LABEL_COUNT];
	for (int i = 0; i < menu_count; ++i) if (menu_items[i] != LABEL_QUIT) tile_items[tiles++] = i;
	/* the line on screen (a phone upright): wrapped by wrap.c (Clay breaks only at spaces) */
	static char line_text[4][GS_TEXT_LEN];
	int line_count = 0;
	const BacklogEntry *entry = !wide && backlog.count > 0 ? &backlog.entries[backlog_slot(0)] : NULL;
	if (entry != NULL) {
		char shown[GS_TEXT_LEN];
		const char *source = entry->text;
		while (*source == '\n' || *source == ' ') ++source;
		snprintf(shown, sizeof(shown), "%s", source);
		for (char *c = shown; *c; ++c) if (*c == '\n') *c = ' ';
		unsigned short starts[16], ends[16];
		float previous = measure_scale;
		measure_scale = 15.0f / 30.0f;
		int count = wrap_text_lines(shown, W - 2.0f * LIB_PAD - 24.0f, measure_text, NULL, starts, ends, 16);
		measure_scale = previous;
		for (int l = 0; l < count && l < 3; ++l) {
			size_t length = (size_t)(ends[l] - starts[l]);
			if (length >= sizeof(line_text[l])) length = sizeof(line_text[l]) - 1;
			memcpy(line_text[l], shown + starts[l], length);
			line_text[l][length] = '\0';
			if (l == 2 && count > 3 && length > 3) strcpy(line_text[l] + length - 3, "...");
			++line_count;
		}
	}
	static char status[96];
	if (notice[0] != '\0') snprintf(status, sizeof(status), "%s", notice);
	else status_text(status, sizeof(status));
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	CLAY({.id = CLAY_ID("qroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)},
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM,
		.childAlignment = {.x = CLAY_ALIGN_X_RIGHT, .y = CLAY_ALIGN_Y_BOTTOM}}}) {
		if (!wide) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {LIB_PAD, LIB_PAD, 10, 12},
				.childAlignment = {.y = CLAY_ALIGN_Y_BOTTOM}}}) {
				if (line_count > 0) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(60)}, .padding = CLAY_PADDING_ALL(12),
						.childGap = 3, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_CARD)}) {
						if (entry->speaker[0]) CLAY_TEXT(clay_str(entry->speaker), CLAY_TEXT_CONFIG({.textColor = accent, .fontSize = 12, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						for (int l = 0; l < line_count; ++l)
							CLAY_TEXT(clay_str(line_text[l]), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 15, .wrapMode = CLAY_TEXT_WRAP_NONE}));
					}
				}
			}
		}
		CLAY({.id = CLAY_ID("qsheet"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(QW_W) : CLAY_SIZING_GROW(0), wide ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0)},
			.padding = {pad, pad, wide ? 8 : 7, wide ? 8 : 14}, .childGap = wide ? 6 : 10, .layoutDirection = CLAY_TOP_TO_BOTTOM,
			.childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
			.backgroundColor = sheet, .cornerRadius = {wide ? 0 : UI_RADIUS_SHEET, wide ? 0 : UI_RADIUS_SHEET, 0, 0}}) {
			if (!wide) CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(36), CLAY_SIZING_FIXED(4)}}, .backgroundColor = handle, .cornerRadius = CLAY_CORNER_RADIUS(2)}) {}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				CLAY_TEXT(CLAY_STRING("Paused"), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 16 : 19, .fontId = 1}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(status), CLAY_TEXT_CONFIG({.textColor = notice[0] ? accent : dim, .fontSize = f_small, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap}}) {
				for (int k = 0; k < 2; ++k) {
					int index = k, on = k == 0 ? auto_mode : reader_skip, focused = quick_focus == index;
					static char toggle_label[2][24];
					snprintf(toggle_label[k], sizeof(toggle_label[k]), "%s  %s", k == 0 ? "Auto" : "Skip", on ? "on" : "off");
					CLAY({.id = CLAY_IDI("qtoggle", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(toggle_h)},
						.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = focused ? accent : on ? on_fill : card, .cornerRadius = CLAY_CORNER_RADIUS(toggle_h / 2.0f)}) {
						CLAY_TEXT(clay_str(toggle_label[k]), CLAY_TEXT_CONFIG({.textColor = focused ? on_accent : text, .fontSize = f_toggle}));
					}
				}
			}
			for (int row = 0; row * 4 < tiles; ++row) {
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap}}) {
					for (int column = 0; column < 4; ++column) {
						int t = row * 4 + column;
						if (t >= tiles) {   /* keeps the last row's tiles as wide as the others */
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tile_h)}}}) {}
							continue;
						}
						int focused = quick_focus == 2 + t;
						CLAY({.id = CLAY_IDI("qtile", t), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tile_h)},
							.padding = {0, 0, wide ? 4 : 8, 0}, .childGap = wide ? 2 : 4, .layoutDirection = CLAY_TOP_TO_BOTTOM,
							.childAlignment = {.x = CLAY_ALIGN_X_CENTER}},
							.backgroundColor = focused ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 9 : 12)}) {
							CLAY({.id = CLAY_IDI("qicon", t), .layout = {.sizing = {CLAY_SIZING_FIXED(20), CLAY_SIZING_FIXED(wide ? 18 : 20)}}}) {}
							CLAY_TEXT(clay_str(quick_tile_label(menu_items[tile_items[t]])), CLAY_TEXT_CONFIG({.textColor = focused ? on_accent : text,
								.fontSize = f_tile, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						}
					}
				}
			}
			for (int k = 0; k < 2; ++k) {
				int index = 2 + tiles + k, focused = quick_focus == index;
				int value = k == 0 ? display_options.text_speed : display_options.voice_volume, steps = k == 0 ? 3 : 10;
				CLAY({.id = CLAY_IDI("qslider", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 18 : 24)},
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .childGap = 10}}) {
					CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(wide ? 80 : 86), CLAY_SIZING_FIT(0)}}}) {
						CLAY_TEXT(k == 0 ? CLAY_STRING("Text speed") : CLAY_STRING("Voice"), CLAY_TEXT_CONFIG({.textColor = focused ? text : dim, .fontSize = f_small}));
					}
					CLAY({.id = CLAY_IDI("qtrack", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(5)}},
						.backgroundColor = track, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT((float)value / (float)steps), CLAY_SIZING_GROW(0)}},
							.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {}
					}
					CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(4), CLAY_SIZING_FIT(0)}}}) {}
				}
			}
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = gap, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				int back = 2 + tiles + 2, focused = quick_focus == back;
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
					.backgroundColor = focused ? text : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f + 2.0f)}) {
					CLAY({.id = CLAY_ID("qback"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(back_h)},
						.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f)}) {
						CLAY_TEXT(CLAY_STRING("Back to the story"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = f_back}));
					}
				}
				CLAY({.id = CLAY_ID("qquit"), .layout = {.sizing = {CLAY_SIZING_FIXED(back_h), CLAY_SIZING_FIXED(back_h)}},
					.backgroundColor = quick_focus == back + 1 ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(back_h / 2.0f)}) {}
			}
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	quick_count = 0;
	quick_item_from(CLAY_IDI("qtoggle", 0), QK_AUTO, -1, (Clay_ElementId){0});
	quick_item_from(CLAY_IDI("qtoggle", 1), QK_SKIP, -1, (Clay_ElementId){0});
	for (int t = 0; t < tiles; ++t) quick_item_from(CLAY_IDI("qtile", t), QK_TILE, tile_items[t], (Clay_ElementId){0});
	quick_item_from(CLAY_IDI("qslider", 0), QK_SPEED, -1, CLAY_IDI("qtrack", 0));
	quick_item_from(CLAY_IDI("qslider", 1), QK_VOICE, -1, CLAY_IDI("qtrack", 1));
	quick_item_from(CLAY_ID("qback"), QK_BACK, -1, (Clay_ElementId){0});
	quick_item_from(CLAY_ID("qquit"), QK_QUIT, -1, (Clay_ElementId){0});
	if (quick_focus >= quick_count) quick_focus = quick_count - 1;
	if (!draw) return;
	const float zb = wide ? Z_OVERLAY : Z_BOX, zt = wide ? Z_OVERLAY_TEXT : Z_TEXT;
	if (wide) rect(0, 0, W - QW_W, H, UI_BG_A(110), Z_OVERLAY - 0.02f);   /* the scene, a little dimmed */
	else rect(0, 0, W, H, LIB_BG, Z_BG);
	clay_draw(commands, zb, zt);
	/* what Clay leaves room for: icons, knobs; and the mouse (hot rows) */
	for (int i = 0; i < quick_count; ++i) {
		const QuickItem *it = &quick_items[i];
		int focused = i == quick_focus;
		if (wide) hot_add(it->x, it->y, it->w, it->h, &quick_focus, i);
		if (it->kind == QK_TILE) {
			Clay_ElementData icon = Clay_GetElementData(CLAY_IDI("qicon", i - 2));
			if (icon.found) draw_menu_icon(menu_items[it->item], icon.boundingBox.x + icon.boundingBox.width / 2.0f,
				icon.boundingBox.y + icon.boundingBox.height / 2.0f, focused ? LIB_ON_ACCENT : LIB_TEXT, zt + 0.01f);
		} else if (it->kind == QK_QUIT) {
			draw_menu_icon(LABEL_QUIT, it->x + it->w / 2.0f, it->y + it->h / 2.0f, focused ? LIB_ON_ACCENT : LIB_TEXT, zt + 0.01f);
		} else if (it->kind == QK_SPEED || it->kind == QK_VOICE) {
			int value = it->kind == QK_SPEED ? display_options.text_speed : display_options.voice_volume;
			float x = it->tx + it->tw * (float)value / (it->kind == QK_SPEED ? 3.0f : 10.0f), mid = it->y + it->h / 2.0f, r = wide ? 5.0f : 6.0f;
			if (focused) round_rect(x - r - 3.0f, mid - r - 3.0f, 2.0f * r + 6.0f, 2.0f * r + 6.0f, r + 3.0f, UI_ACCENT_HALO, zt + 0.008f);
			round_rect(x - r, mid - r, 2.0f * r, 2.0f * r, r, LIB_TEXT, zt + 0.009f);
		}
	}
}

static int quick_layout(QuickItem *out, float *sheet_top)
{
	quick_clay(0);
	memcpy(out, quick_items, sizeof(QuickItem) * (size_t)quick_count);
	*sheet_top = 0.0f;
	return quick_count;
}

void draw_quick_menu(int cursor)
{
	(void)cursor;
	quick_clay(1);
}

void draw_quick_menu_wide(void)
{
	quick_clay(1);
}

/* Does what a control does (A or a tap); step: -1 / +1 for a slider (0: a tap at slider_x). */
static void quick_activate(const QuickItem *it, int step, float slider_x)
{
	switch (it->kind) {
	case QK_AUTO: auto_mode = !auto_mode; auto_wait = 0.0f; break;
	case QK_SKIP: reader_skip = !reader_skip; break;
	case QK_TILE: menu_cursor_item = it->item; choose_menu_item(it->item); break;
	case QK_BACK: close_panel(); break;
	case QK_QUIT:
		for (int i = 0; i < menu_count; ++i) if (menu_items[i] == LABEL_QUIT) { choose_menu_item(i); break; }
		break;
	case QK_SPEED:
	case QK_VOICE: {
		int steps = it->kind == QK_SPEED ? 3 : 10;
		int now = it->kind == QK_SPEED ? display_options.text_speed : display_options.voice_volume;
		int want = now + step;
		if (step == 0 && it->tw > 0.0f) want = (int)lroundf((slider_x - it->tx) / it->tw * (float)steps);
		if (want < 0) want = 0;
		if (want > steps) want = steps;
		if (want != now) quick_set_option(it->kind == QK_SPEED ? 3 : 8, want - now);
		break;
	}
	}
}

/* The D-pad between the controls: the nearest one in the pressed direction. */
void quick_menu_input(u32 down, u32 repeat)
{
	QuickItem items[LABEL_COUNT + 8];
	float sheet_top;
	int count = quick_layout(items, &sheet_top);
	if (quick_focus < 0 || quick_focus >= count) quick_focus = 0;
	const QuickItem *at = &items[quick_focus];
	int slider = at->kind == QK_SPEED || at->kind == QK_VOICE;
	if (slider && (repeat & (KEY_DLEFT | KEY_DRIGHT))) {
		quick_activate(at, (repeat & KEY_DRIGHT) ? 1 : -1, 0.0f);
		return;
	}
	if (repeat & (KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT)) {
		float dx = (repeat & KEY_DRIGHT) ? 1.0f : (repeat & KEY_DLEFT) ? -1.0f : 0.0f;
		float dy = (repeat & KEY_DDOWN) ? 1.0f : (repeat & KEY_DUP) ? -1.0f : 0.0f;
		float cx = at->x + at->w / 2.0f, cy = at->y + at->h / 2.0f, best = 1e9f;
		int pick = -1;
		for (int i = 0; i < count; ++i) {
			if (i == quick_focus) continue;
			const QuickItem *it = &items[i];
			float ox = it->x + it->w / 2.0f - cx, oy = it->y + it->h / 2.0f - cy;
			float along = ox * dx + oy * dy, across = dx != 0.0f ? fabsf(oy) : fabsf(ox);
			if (along <= 1.0f) continue;
			/* in line (sharing a row when moving across, a column when moving up / down) wins
			   over nearer but off to the side: Right from Back goes to Quit, not the slider */
			int in_line = dx != 0.0f ? it->y < at->y + at->h && it->y + it->h > at->y
				: it->x < at->x + at->w && it->x + it->w > at->x;
			float score = along + (in_line ? 0.0f : 1000.0f + across * 2.5f);
			if (score < best) { best = score; pick = i; }
		}
		if (pick >= 0) quick_focus = pick;
		return;
	}
	if (down & KEY_A) {
		quick_activate(at, 1, 0.0f);
		return;
	}
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		for (int i = 0; i < count; ++i) {
			const QuickItem *it = &items[i];
			if (touch.px < it->x || touch.py < it->y - 6.0f || touch.px >= it->x + it->w || touch.py >= it->y + it->h + 6.0f) continue;
			quick_focus = i;
			quick_activate(it, 0, (float)touch.px);
			return;
		}
	}
}

int menu_touch_labels(const char **labels)
{
	for (int index = 0; index < menu_count; ++index) labels[index] = config.labels[menu_items[index]];
	return menu_count;
}

/* ---------- the menu as a screen (screens[PANEL_MENU]) ---------- */

void menu_open(void)
{
	quick_focus = 2;   /* the quick menu: its first tile */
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
}

void menu_draw_main(void)
{
	if (reader_active()) return;   /* Reader: the menu is the buttons below the scene; the scene stays */
	if (ui_one_picture()) draw_quick_menu_wide();   /* one picture: a panel at the right */
	else if (!ui_tall()) draw_game_menu();   /* a phone upright: the menu is the sheet below */
}

void menu_draw_lower(void)
{
	if (ui_tall()) {
		draw_quick_menu(menu_cursor_item);
		return;
	}
	const char *labels[LABEL_COUNT];
	int count = menu_touch_labels(labels);
	draw_touch_list(config.menu_title[0] != '\0' ? config.menu_title : "Menu", labels, count,
		menu_cursor_item, "Close");
}

void menu_input(u32 down, u32 repeat)
{
	if (!ui_two_screens()) {
		quick_menu_input(down, repeat);
		return;
	}
	if (list_extra_chosen(down)) {
		close_panel();
		return;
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
}

/* ---------- the quit question as a screen (screens[PANEL_QUIT]) ---------- */

void quit_open(void)
{
#ifdef __PSP__
	if (mode == MODE_PLAY && psp_ask_quit()) return;
#endif
	panel_cursor = 0;
}

void quit_draw_main(void)
{
	/* Reader: the question is below the scene; a phone upright: on the page below. The scene
	   above stays as it is. */
	if (reader_active() || ui_tall()) return;
	draw_quit_confirm();
}

void quit_draw_lower(void)
{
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
}

void quit_input(u32 down, u32 repeat)
{
	const char *labels[4];
	int actions[4];
	int count = quit_choices(labels, actions);
	if (panel_cursor < 0 || panel_cursor >= count) panel_cursor = 0;
	if (list_extra_chosen(down)) {
		close_panel();   /* No, keep playing */
		return;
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
}
