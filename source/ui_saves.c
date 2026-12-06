/* Saves: the slot list (two screens, touch) and Saves laid out with Clay; saving over, loading
   and deleting slots. */

#include "app.h"

/* "N   YYYY-MM-DD HH:MM   preview" for a save slot, or "N   - empty -". */
static void slot_label(int slot, char *label, size_t size, size_t preview_chars)
{
	if (slots[slot].used) {
		char when[24] = "";
		time_t saved = (time_t)slots[slot].saved_at;
		struct tm *parts = localtime(&saved);
		if (parts != NULL) {
			strftime(when, sizeof(when), "%Y-%m-%d %H:%M", parts);
		}
		char preview[96];
		size_t length = utf8_prefix(slots[slot].preview, preview_chars);
		if (length >= sizeof(preview)) length = sizeof(preview) - 1;
		memcpy(preview, slots[slot].preview, length);
		preview[length] = '\0';
		snprintf(label, size, "%d   %s   %s", slot + 1, when, preview);
	} else {
		snprintf(label, size, "%d   - empty -", slot + 1);
	}
}

static const char *slot_panel_header(void);

static void draw_saves_clay(float width, float height, int wide);

void draw_slot_list(void)
{
	if (mode == MODE_PLAY && ui_tall()) return;   /* a phone upright: on the page below; the scene stays */
	if (ui_one_picture()) {   /* one picture (TV, the PC's window): the Clay layout */
		draw_saves_clay(TOP_W, TOP_H, 1);
		return;
	}
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line(slot_panel_header(), 40, 6, 0.55f,
		theme_accent(), Z_OVERLAY_TEXT, TOP_W - 80);
	int first = list_first(panel_cursor, SAVE_SLOTS);
	for (int slot = first; slot < first + LIST_ROWS; ++slot) {
		char label[160];
		slot_label(slot, label, sizeof(label), 30);
		draw_list_row(30.0f + (float)(slot - first) * 25.0f, label, slot == panel_cursor);
		hot_add(40, 30.0f + (float)(slot - first) * 25.0f, TOP_W - 80, 22, &panel_cursor, slot);
	}
	char footer[48];
	snprintf(footer, sizeof(footer), HINT("A select   Y delete   B back   %d/%d"), panel_cursor + 1, SAVE_SLOTS);
	draw_line(footer, 40, 224, 0.4f, C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

/* Save slots shown on the lower screen: 6, or as many as fit a taller one (Reader). */
int slot_visible(void)
{
	int fit = ui_tall() ? (int)((LIST_EXTRA_Y - 8.0f - 70.0f + 5.0f) / 62.0f)   /* cards (a phone upright) */
		: (int)((LIST_EXTRA_Y - 8.0f - 34.0f + 5.0f) / 35.0f);   /* rows of 30 px and more */
	int least = ui_tall() ? 4 : 6;
	return fit < least ? least : fit > SAVE_SLOTS ? SAVE_SLOTS : fit;
}
int slot_top;   /* first save slot shown on the bottom screen; follows the cursor */

int slot_first(void)
{
	if (panel_cursor < slot_top) slot_top = panel_cursor;
	if (panel_cursor >= slot_top + SLOT_VISIBLE) slot_top = panel_cursor - SLOT_VISIBLE + 1;
	if (slot_top > SAVE_SLOTS - SLOT_VISIBLE) slot_top = SAVE_SLOTS - SLOT_VISIBLE;
	if (slot_top < 0) slot_top = 0;
	return slot_top;
}

/* Bottom-screen buttons for the save slots in view. */
static int slot_touch_labels(const char **labels)
{
	static char rows[SAVE_SLOTS][160];
	int first = slot_first();
	for (int i = 0; i < SLOT_VISIBLE; ++i) {
		slot_label(first + i, rows[i], sizeof(rows[i]), 18);
		labels[i] = rows[i];
	}
	return SLOT_VISIBLE;
}

/* Deleting a save: Delete (touch) then the save, or Y on it; then a confirmation. */
int slot_delete_mode;   /* the next save tapped is the one to delete */
int slot_deleting = -1; /* this save waits for "Delete" / "Cancel" */

/* The save / load list's buttons: the slots in view, then Delete and Back side by side; while
   a deletion waits: "Delete save N" (0) and "Cancel" (1). Returns how many. */
int slot_panel_buttons(Button *out, const char **labels, int *slot_count)
{
	if (slot_deleting >= 0) {
		static char ask[48];
		snprintf(ask, sizeof(ask), "Delete save %d", slot_deleting + 1);
		labels[0] = ask;
		*slot_count = 0;
		return touch_list_buttons(out, labels, 1, "Cancel");
	}
	int count = slot_touch_labels(labels);
	touch_list_buttons(out, labels, count, "Back");
	Button back = out[count];
	float half = (back.w - 6.0f) / 2.0f;
	out[count] = (Button){back.x, back.y, half, back.h, slot_delete_mode ? "Delete: tap a save" : "Delete"};
	out[count + 1] = (Button){back.x + half + 6.0f, back.y, half, back.h, "Back"};
	*slot_count = count;
	return count + 2;
}

static const char *slot_panel_header(void)
{
	if (slot_deleting >= 0) return "Delete this save? It can't be undone.";
	if (slot_delete_mode) return "Tap the save to delete";
	if (notice[0] != '\0') return notice;
	return panel == PANEL_SAVE ? "Save to which slot?" : "Load which slot?";
}

/* "Today 14:02", "Yesterday 22:40", "3 Dec 22:40" */
static void slot_when(long long at, char *out, size_t size)
{
	time_t saved = (time_t)at, now = VN_NOW();
	struct tm then_parts, now_parts, *p = localtime(&saved);
	if (p == NULL) { snprintf(out, size, "?"); return; }
	then_parts = *p;
	p = localtime(&now);
	if (p == NULL) { snprintf(out, size, "?"); return; }
	now_parts = *p;
	char clock[8];
	strftime(clock, sizeof(clock), "%H:%M", &then_parts);
	long days = (long)((now - saved) / 86400);
	if (then_parts.tm_yday == now_parts.tm_yday && then_parts.tm_year == now_parts.tm_year) snprintf(out, size, "Today %s", clock);
	else if (days < 2 && (now_parts.tm_yday - then_parts.tm_yday == 1 || (now_parts.tm_yday == 0 && days < 2)))
		snprintf(out, size, "Yesterday %s", clock);
	else {
		char date[16];
		strftime(date, sizeof(date), "%d %b", &then_parts);
		snprintf(out, size, "%s %s", date[0] == '0' ? date + 1 : date, clock);
	}
}

void draw_slot_panel(void)
{
	if (ui_tall()) {   /* a phone upright: the Clay layout */
		draw_saves_clay(BOTTOM_W, lower_h(), 0);
		return;
	}
	const char *labels[SAVE_SLOTS];
	Button buttons[SAVE_SLOTS + 2];
	int slot_count;
	int total = slot_panel_buttons(buttons, labels, &slot_count);
	draw_touch_buttons(slot_panel_header(), buttons, total,
		slot_deleting >= 0 ? -1 : list_extra_focus ? slot_count + 1 : panel_cursor - slot_first());
	if (slot_deleting < 0) draw_touch_scrollbar(slot_first(), SLOT_VISIBLE, SAVE_SLOTS);
}

void delete_slot(int slot)
{
	char path[200], backup[210];
	save_path(slot, path, sizeof(path));
	snprintf(backup, sizeof(backup), "%s.bak", path);
	remove(path);
	remove(backup);
	refresh_slots();
	snprintf(notice, sizeof(notice), "Save %d deleted", slot + 1);
}

/* ---------- Saves, laid out with Clay ----------
   One description for a phone held upright (the lower screen) and a TV or the PC's window
   (the main screen): "Saves" and the game, Save here | Load tabs (in a game), the autosave,
   the slots as a grid of cards (the scene's picture on top) and the big "Save in slot N" /
   "Load slot N" button with a delete button. On a phone all of it is stacked and the grid
   has two columns; on a wide screen the heading, tabs, autosave and buttons are a column at
   the left and the grid takes as many columns as fit. A slot is chosen first (a tap, a click,
   the D-pad), then the big button acts (or a second tap, or A). Pictures are drawn after the
   layout into the boxes Clay gave them. */
enum { SV_TAB_SAVE = 100, SV_TAB_LOAD, SV_AUTO, SV_ACTION, SV_DELETE, SV_YES, SV_NO };   /* below 100: a slot */
static UiTargets sv_targets;        /* the slots and buttons as last drawn; what: a slot or SV_... */
static int sv_wide;                 /* drawn on one picture's main screen (the mouse) */
static int sv_columns = 2;          /* the grid's columns, as last laid out (the D-pad follows them) */
static float sv_top, sv_bottom;     /* the band the grid shows in */
static float saves_scroll;          /* pixels of the grid scrolled away */
int saves_place;             /* just opened: the cursor's row second */
static int saves_follow;            /* the cursor moved: bring it into view */
static int saves_dragging, saves_drag_moved;
static float saves_drag_y, saves_drag_x, saves_drag_start;
enum { SV_FOCUS_GRID, SV_FOCUS_ACTION, SV_FOCUS_DELETE, SV_FOCUS_AUTO };   /* list_extra_focus */
#define SV_SIDE_W 160   /* a wide screen: the column at the left */
#define SV_RED C2D_Color32(214, 84, 84, 255)

static int saves_tabs(void) { return mode == MODE_PLAY; }   /* the title screen only loads */

/* A save's picture in a box: the saved scene's background, or a + for an empty slot. */
static void saves_picture(const SlotInfo *info, float x, float y, float w, float h, float z)
{
	Picture *picture = info->used && info->bg[0] ? get_picture("bg", info->bg) : NULL;
	if (picture != NULL) draw_picture_cover(picture, x, y, w, h, z);
	else {
		rect(x, y, w, h, C2D_Color32(17, 28, 36, 255), z);
		if (!info->used) draw_centered("+", x, y, w, h, 0.7f, C2D_Color32(90, 110, 122, 255), z + 0.002f);
	}
}

/* A line of text in a box: a little too wide, shrunk to fit; much too wide, cut with "...".
   align: 0 left, 1 right, 2 centred. */
static void sv_text_box(Clay_BoundingBox b, const char *text, float size, u32 color, float z, int align)
{
	if (text[0] == '\0' || b.width <= 0.0f) return;
	char line[160];
	snprintf(line, sizeof(line), "%s", text);
	float previous = measure_scale, scale = size / 30.0f;
	measure_scale = scale;
	float width = measure_text(line, strlen(line), NULL);
	if (width > b.width * 1.15f) {   /* cut at a character, "..." after it */
		size_t length = strlen(line);
		while (length > 0) {
			do --length; while (length > 0 && ((unsigned char)line[length] & 0xC0) == 0x80);
			snprintf(line + length, sizeof(line) - length, "...");
			width = measure_text(line, strlen(line), NULL);
			if (width <= b.width) break;
		}
	}
	measure_scale = previous;
	if (width > b.width) { scale *= b.width / width; width = b.width; }
	float x = align == 1 ? b.x + b.width - width : align == 2 ? b.x + (b.width - width) / 2.0f : b.x;
	draw_line(line, x, b.y + (b.height - 30.0f * scale) / 2.0f, scale, color, z, 0.0f);
}

static void sv_text_in(Clay_ElementId id, const char *text, float size, u32 color, float z, int align)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (data.found) sv_text_box(data.boundingBox, text, size, color, z, align);
}

/* A target: taps, the mouse on one picture; a slot's card also the D-pad's, and only its part
   in view (between the bands) answers taps and the mouse. While "Delete save N?" waits, only
   its buttons answer. */
static void sv_add_target(Clay_ElementId id, int what, float dy)
{
	if (slot_deleting >= 0 && what != SV_YES && what != SV_NO) return;
	int slot = what < SV_TAB_SAVE;
	int t = ui_target_from(id, dy, what, UI_TAP | (sv_wide ? UI_POINT : 0) | (slot ? UI_FOCUS : 0));
	if (t >= 0 && slot) {
		ui_targets[t].clip0 = sv_top;
		ui_targets[t].clip1 = sv_bottom;
	}
}

/* What draw_saves_clay hands its steps (ui_scroll_screen). */
typedef struct { int wide; const char *used_line, *action, *auto_line, *auto_when; } SavesPage;

/* The big "Save in slot N" / "Load slot N" button (its label is drawn into it) and the bin. */
static void saves_layout_buttons(int wide, int can, int focus)
{
	const float bar_h = wide ? 28 : 44;
	ui_button((UiButton){.id = CLAY_ID("svaction"), .height = bar_h, .fill = can ? LIB_ACCENT : LIB_CARD,
		.ring = 1, .focused = focus == SV_FOCUS_ACTION});
	ui_button((UiButton){.id = CLAY_ID("svdelete"), .width = bar_h, .height = bar_h,
		.fill = focus == SV_FOCUS_DELETE ? LIB_ACCENT : LIB_CARD, .ring = 1});
}

/* Heading, tabs, autosave, "Slots" and the buttons; ui_band() is where the grid shows. */
static void saves_layout_chrome(UiScroll *s)
{
	const SavesPage *p = s->user;
	const float width = s->width, height = s->height;
	const int wide = p->wide;
	const char *used_line = p->used_line;
	const Clay_Color bg = CC(LIB_BG), card = CC(LIB_CARD), text = CC(LIB_TEXT), dim = CC(LIB_DIM),
		accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), none = {0};
	const uint16_t small = wide ? 10 : 11;
	int saving = panel == PANEL_SAVE, focus = list_extra_focus;
	int can = saving || slots[panel_cursor].used;
	const float tabs_h = wide ? 22 : 34;
	CLAY({.id = CLAY_ID("screen"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
		/* phone: the top band; wide: the column at the left (with the buttons at its foot) */
		CLAY({.id = CLAY_ID("svside"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(SV_SIDE_W) : CLAY_SIZING_GROW(0),
			wide ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIT(0)}, .padding = {wide ? 10 : LIB_PAD, wide ? 0 : LIB_PAD, 8, wide ? 10 : 6},
			.childGap = wide ? 6 : 8, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = bg}) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = wide ? 0 : 12,
				.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}, .layoutDirection = wide ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}}) {
				ui_heading("Saves", wide ? 18 : 24);
				CLAY({.id = CLAY_ID("svgame"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
			}
			if (saves_tabs()) {   /* Save here | Load */
				CLAY({.id = CLAY_ID("svtabs"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(tabs_h)}, .padding = CLAY_PADDING_ALL(3)},
					.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(tabs_h / 2.0f)}) {
					for (int t = 0; t < 2; ++t) {
						int on = (t == 0) == saving;
						CLAY({.id = CLAY_IDI("svtab", t), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)},
							.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
							.backgroundColor = on ? text : none, .cornerRadius = CLAY_CORNER_RADIUS((tabs_h - 6.0f) / 2.0f)}) {
							CLAY_TEXT(t == 0 ? CLAY_STRING("Save here") : CLAY_STRING("Load"), CLAY_TEXT_CONFIG({
								.textColor = on ? on_accent : dim, .fontSize = wide ? 11 : 13, .wrapMode = CLAY_TEXT_WRAP_NONE}));
						}
					}
				}
			}
			if (resume_info.used) {   /* the autosave */
				ui_text("Automatic", small, LIB_DIM);
				CLAY({.id = CLAY_ID("svautoring"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
					.backgroundColor = focus == SV_FOCUS_AUTO ? accent : none, .cornerRadius = CLAY_CORNER_RADIUS(14)}) {
					CLAY({.id = CLAY_ID("svauto"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
						.padding = CLAY_PADDING_ALL(wide ? 5 : 8), .childGap = wide ? 4 : 10,
						.layoutDirection = wide ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = wide ? 6 : 10,
							.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
							CLAY({.id = CLAY_ID("svautopic"), .layout = {.sizing = {CLAY_SIZING_FIXED(wide ? 56 : 82), CLAY_SIZING_FIXED(wide ? 32 : 46)}}}) {}
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
								CLAY({.id = CLAY_ID("svautoline"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 13 : 16)}}}) {}
								CLAY({.id = wide ? CLAY_ID("svautowhen") : CLAY_ID("svautoprev"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
							}
						}
						if (wide) CLAY({.id = CLAY_ID("svautoprev"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(small + 2)}}}) {}
					}
				}
			}
			if (wide) CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
			else CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {0, 0, 6, 0}}}) {
				ui_text("Slots", small, LIB_DIM);
				ui_spacer();
				ui_text(used_line, small, LIB_DIM);
			}
			if (wide) {   /* the buttons, at the column's foot */
				CLAY({.id = CLAY_ID("svbar"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4,
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
					saves_layout_buttons(wide, can, focus);
				}
			}
		}
		/* wide: the grid's column ("Slots" over it); phone: the grid's band */
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}, .padding = {wide ? 10 : 0, wide ? 10 : 0, 0, 0},
			.layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			if (wide) CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {2, 2, 12, 6},
				.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
				ui_text("Slots", small, LIB_DIM);
				ui_spacer();
				ui_text(used_line, small, LIB_DIM);
			}
			ui_band();
		}
		if (!wide) {   /* phone: the bar at the bottom */
			CLAY({.id = CLAY_ID("svbar"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
				.padding = {LIB_PAD - 2, LIB_PAD - 2, 8, 10}, .childGap = 6, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = bg}) {
				saves_layout_buttons(wide, can, focus);
			}
		}
	}
}

/* The slots: rows of `columns` cards, `card_w` wide, from x = left. */
static void saves_layout_grid(float width, float left, int columns, float card_w, float gap, int wide)
{
	const Clay_Color card = CC(LIB_CARD), accent = CC(LIB_ACCENT), none = {0};
	static char lines[SAVE_SLOTS][2][40];
	const float pic_h = (card_w - 4.0f - 8.0f) * 9.0f / 16.0f;
	CLAY({.id = CLAY_ID("svgrid"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIT(0)},
		.padding = {(uint16_t)left, 0, 4, 12}, .childGap = (uint16_t)gap, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		for (int first = 0; first < SAVE_SLOTS; first += columns) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap}}) {
				for (int slot = first; slot < first + columns && slot < SAVE_SLOTS; ++slot) {
					const SlotInfo *info = &slots[slot];
					if (info->used) {
						snprintf(lines[slot][0], sizeof(lines[slot][0]), "Slot %d", slot + 1);
						slot_when(info->saved_at, lines[slot][1], sizeof(lines[slot][1]));
					} else {
						snprintf(lines[slot][0], sizeof(lines[slot][0]), wide ? "Slot %d" : "Slot %d  \xc2\xb7  empty", slot + 1);
						snprintf(lines[slot][1], sizeof(lines[slot][1]), "%s", wide ? "Empty"
							: panel == PANEL_SAVE ? "Tap to choose" : "Nothing saved");
					}
					int chosen = slot == panel_cursor;
					CLAY({.id = CLAY_IDI("svring", slot), .layout = {.sizing = {CLAY_SIZING_FIXED(card_w), CLAY_SIZING_FIT(0)},
						.padding = CLAY_PADDING_ALL(2)}, .backgroundColor = chosen ? accent : none, .cornerRadius = CLAY_CORNER_RADIUS(14)}) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {4, 4, 4, wide ? 5 : 6},
							.childGap = wide ? 3 : 4, .layoutDirection = CLAY_TOP_TO_BOTTOM},
							.backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(12)}) {
							CLAY({.id = CLAY_IDI("svpic", slot), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(pic_h)}}}) {}
							CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {wide ? 3 : 6, 0, 0, 0},
								.childGap = 1, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
								ui_text_line(lines[slot][0], wide ? 11 : 13, LIB_TEXT);
								ui_text_line(lines[slot][1], wide ? 10 : 11, LIB_DIM);
							}
						}
					}
				}
			}
		}
	}
}

/* "Delete save N?" over the screen: Delete (red) and Cancel. */
static void saves_layout_dialog(float width, float height, int wide, const char *title)
{
	float w = width - 2.0f * LIB_PAD;
	if (w > 300.0f) w = 300.0f;
	const float button_h = wide ? 30 : 40;
	CLAY({.id = CLAY_ID("svdim"), .layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}, .backgroundColor = CC(C2D_Color32(4, 10, 14, 190))}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(w), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(14),
			.childGap = 6, .layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = CC(C2D_Color32(24, 38, 48, 255)),
			.cornerRadius = CLAY_CORNER_RADIUS(18)}) {
			ui_heading(title, wide ? 16 : 18);
			ui_text("It can't be undone.", wide ? 12 : 13, LIB_DIM);
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {0, 0, wide ? 8 : 14, 0}, .childGap = 10}}) {
				ui_button((UiButton){.id = CLAY_ID("svyes"), .label = "Delete", .height = button_h, .fill = SV_RED, .ink = LIB_TEXT,
					.font = wide ? 13 : 14});
				ui_button((UiButton){.id = CLAY_ID("svno"), .label = "Cancel", .height = button_h, .fill = C2D_Color32(40, 58, 70, 255),
					.ink = LIB_TEXT, .font = wide ? 13 : 14});
			}
		}
	}
}

/* A bin, centred in a box. */
static void draw_bin(Clay_BoundingBox d, u32 ink, float z)
{
	float cx = d.x + d.width / 2.0f, cy = d.y + d.height / 2.0f, s = d.height < 40.0f ? 0.75f : 1.0f;
#define B(a, b, c, e) draw_stroke(cx + (a) * s, cy + (b) * s, cx + (c) * s, cy + (e) * s, 1.8f, ink, z)
	B(-8, -6, 8, -6); B(-3, -6, -3, -9); B(-3, -9, 3, -9); B(3, -9, 3, -6);
	B(-6, -6, -5, 9); B(-5, 9, 5, 9); B(5, 9, 6, -6);
#undef B
}

/* The grid: as many columns as fit the band, `gap` apart. */
static void saves_layout_slots(UiScroll *s)
{
	const SavesPage *p = s->user;
	const int wide = p->wide;
	float left = wide ? s->band.x : LIB_PAD;
	float grid_w = wide ? s->band.width : s->width - 2.0f * LIB_PAD;
	const float gap = wide ? 6.0f : 10.0f, min_card = wide ? 76.0f : 120.0f;
	int columns = (int)((grid_w + gap) / (min_card + gap));
	if (columns < 1) columns = 1;
	if (columns > SAVE_SLOTS) columns = SAVE_SLOTS;
	sv_columns = columns;
	float card_w = (grid_w - gap * (float)(columns - 1)) / (float)columns;
	sv_top = s->top;
	sv_bottom = s->bottom;
	saves_layout_grid(s->width, left, columns, card_w, gap, wide);
}

/* The grid laid out: scrolled to keep the chosen slot in view. */
static void saves_placed(UiScroll *s)
{
	const SavesPage *p = s->user;
	const float gap = p->wide ? 6.0f : 10.0f;
	Clay_ElementData all = Clay_GetElementData(CLAY_ID("svgrid")), cursor = Clay_GetElementData(CLAY_IDI("svring", panel_cursor));
	float room = sv_bottom - sv_top, full = all.found ? all.boundingBox.height : room;
	float max_scroll = full > room ? full - room : 0.0f;
	if (cursor.found && (saves_place || saves_follow) && !saves_dragging) {
		float cy = cursor.boundingBox.y, ch = cursor.boundingBox.height;
		if (saves_place) saves_scroll = cy - ch - gap - 4.0f;   /* the row before it shows above */
		else if (cy - saves_scroll < 4.0f) saves_scroll = cy - 4.0f;
		else if (cy + ch - saves_scroll > room - 4.0f) saves_scroll = cy + ch - room + 4.0f;
	}
	saves_place = saves_follow = 0;
	if (saves_scroll > max_scroll) saves_scroll = max_scroll;
	if (saves_scroll < 0.0f) saves_scroll = 0.0f;
	s->scroll = saves_scroll;
}

/* The grid drawn: the saves' pictures, the slots as targets, a thin scrollbar. */
static void saves_grid_drawn(UiScroll *s)
{
	for (int slot = 0; slot < SAVE_SLOTS; ++slot) {
		Clay_ElementData pic = Clay_GetElementData(CLAY_IDI("svpic", slot));
		if (!pic.found) continue;
		Clay_BoundingBox b = pic.boundingBox;
		b.y += s->dy;
		if (b.y + b.height > sv_top && b.y < sv_bottom)
			saves_picture(&slots[slot], b.x, b.y, b.width, b.height, Z_BOX + 0.05f);
		sv_add_target(CLAY_IDI("svring", slot), slot, s->dy);
	}
	Clay_ElementData all = Clay_GetElementData(CLAY_ID("svgrid"));
	float room = sv_bottom - sv_top, full = all.found ? all.boundingBox.height : room;
	if (full > room) {   /* a thin scrollbar */
		float bar = room * room / full, at = room * saves_scroll / full;
		rect(s->width - 5.0f, sv_top + at, 3.0f, bar, C2D_Color32(90, 110, 122, 255), Z_TEXT + 0.01f);
	}
}

/* Heading, autosave and buttons drawn: the texts and the picture in their boxes, the targets. */
static void saves_chrome_drawn(UiScroll *s)
{
	const SavesPage *p = s->user;
	const int wide = p->wide;
	const int can = panel == PANEL_SAVE || slots[panel_cursor].used;
	const float small = wide ? 10.0f : 11.0f;
	sv_text_in(CLAY_ID("svgame"), config.title[0] != '\0' ? config.title : game_name, small, LIB_DIM, Z_OVERLAY_TEXT, wide ? 0 : 1);
	if (resume_info.used) {
		Clay_ElementData pic = Clay_GetElementData(CLAY_ID("svautopic"));
		if (pic.found) saves_picture(&resume_info, pic.boundingBox.x, pic.boundingBox.y, pic.boundingBox.width, pic.boundingBox.height, Z_OVERLAY + 0.05f);
		sv_text_in(CLAY_ID("svautoline"), p->auto_line, wide ? 12.0f : 13.0f, LIB_TEXT, Z_OVERLAY_TEXT, 0);
		if (wide) sv_text_in(CLAY_ID("svautowhen"), p->auto_when, small, LIB_DIM, Z_OVERLAY_TEXT, 0);
		sv_text_in(CLAY_ID("svautoprev"), resume_info.preview, small, LIB_DIM, Z_OVERLAY_TEXT, 0);
	}
	Clay_ElementData box = Clay_GetElementData(CLAY_ID("svaction"));
	if (box.found) {   /* the big button's label */
		Clay_BoundingBox b = box.boundingBox;
		b.x += 10.0f;
		b.width -= 20.0f;
		sv_text_box(b, p->action, wide ? 12.0f : 15.0f, can ? LIB_ON_ACCENT : LIB_DIM, Z_OVERLAY_TEXT, 2);
	}
	box = Clay_GetElementData(CLAY_ID("svdelete"));
	if (box.found) draw_bin(box.boundingBox, !slots[panel_cursor].used ? C2D_Color32(80, 98, 110, 255)
		: list_extra_focus == SV_FOCUS_DELETE ? LIB_ON_ACCENT : LIB_TEXT, Z_OVERLAY_TEXT);
	if (saves_tabs()) {
		sv_add_target(CLAY_IDI("svtab", 0), SV_TAB_SAVE, 0.0f);
		sv_add_target(CLAY_IDI("svtab", 1), SV_TAB_LOAD, 0.0f);
	}
	if (resume_info.used) sv_add_target(CLAY_ID("svauto"), SV_AUTO, 0.0f);
	sv_add_target(CLAY_ID("svaction"), SV_ACTION, 0.0f);
	sv_add_target(CLAY_ID("svdelete"), SV_DELETE, 0.0f);
}

static void draw_saves_clay(float width, float height, int wide)
{
	static char auto_line[64], auto_when[32], used_line[32], action[48], title[48];
	if (panel_cursor < 0 || panel_cursor >= SAVE_SLOTS) panel_cursor = 0;
	if (!saves_tabs() && panel == PANEL_SAVE) panel = PANEL_LOAD;
	int used = 0;
	for (int i = 0; i < SAVE_SLOTS; ++i) used += slots[i].used;
	snprintf(used_line, sizeof(used_line), "%d of %d used", used, SAVE_SLOTS);
	slot_when(resume_info.saved_at, auto_when, sizeof(auto_when));
	snprintf(auto_line, sizeof(auto_line), wide ? "Autosave" : "Autosave  \xc2\xb7  %s", auto_when);
	int can = panel == PANEL_SAVE || slots[panel_cursor].used;
	if (notice[0] != '\0') snprintf(action, sizeof(action), "%s", notice);
	else if (panel == PANEL_SAVE) snprintf(action, sizeof(action), slots[panel_cursor].used ? "Save over slot %d" : "Save in slot %d", panel_cursor + 1);
	else snprintf(action, sizeof(action), can ? "Load slot %d" : "Slot %d is empty", panel_cursor + 1);
	sv_wide = wide;
	sv_targets = ui_targets_begin();
	SavesPage page = {wide, used_line, action, auto_line, auto_when};
	UiScroll s = {.width = width, .height = height, .chrome = saves_layout_chrome, .content = saves_layout_slots,
		.placed = saves_placed, .drawn = saves_grid_drawn, .chrome_drawn = saves_chrome_drawn, .whole = 1,
		.bg_z = wide ? Z_SPRITE + 0.05f : Z_BG, .z_box = Z_BOX, .z_text = Z_TEXT, .chrome_z_box = Z_OVERLAY,
		.chrome_z_text = Z_OVERLAY_TEXT, .user = &page};
	ui_scroll_screen(&s);
	if (clay_ready && slot_deleting >= 0) {   /* the question, over it all; only its buttons answer */
		snprintf(title, sizeof(title), "Delete save %d?", slot_deleting + 1);
		Clay_BeginLayout();
		saves_layout_dialog(width, height, wide, title);
		Clay_RenderCommandArray dialog = Clay_EndLayout();
		clay_draw(dialog, Z_HEADER, Z_HEADER_TEXT);
		sv_add_target(CLAY_ID("svyes"), SV_YES, 0.0f);
		sv_add_target(CLAY_ID("svno"), SV_NO, 0.0f);
	}
	ui_targets_end(&sv_targets);
}

/* A target chosen (a tap, a click). */
static void saves_choose(int what)
{
	notice[0] = '\0';
	if (what == SV_YES) { int slot = slot_deleting; slot_deleting = -1; delete_slot(slot); return; }
	if (what == SV_NO) { slot_deleting = -1; return; }
	if (what == SV_TAB_SAVE || what == SV_TAB_LOAD) {
		panel = what == SV_TAB_SAVE ? PANEL_SAVE : PANEL_LOAD;
		if (panel == PANEL_SAVE && list_extra_focus == SV_FOCUS_AUTO) list_extra_focus = SV_FOCUS_GRID;
		return;
	}
	if (what == SV_AUTO) {
		if (panel == PANEL_LOAD && resume_info.used && load_slot(RESUME_SLOT)) { panel = panel_return = PANEL_NONE; mode = MODE_PLAY; }
		return;
	}
	if (what == SV_ACTION) { list_extra_focus = SV_FOCUS_GRID; confirm_slot(); return; }
	if (what == SV_DELETE) {
		if (slots[panel_cursor].used) slot_deleting = panel_cursor;
		return;
	}
	if (what >= 0 && what < SAVE_SLOTS) {
		int again = what == panel_cursor && list_extra_focus == SV_FOCUS_GRID;
		list_extra_focus = SV_FOCUS_GRID;
		panel_cursor = what;
		saves_follow = 1;
		if (again) confirm_slot();   /* a second tap acts */
	}
}

/* The slot next to the chosen one on the grid as drawn, that way and in line (the same row
   or column; ui_nearest), or -1. */
static int saves_next(u32 key)
{
	int t = ui_nearest(sv_targets, ui_target_find(sv_targets, panel_cursor), key, 1);
	return t >= 0 ? ui_targets[t].what : -1;
}

void saves_clay_input(u32 down, u32 repeat)
{
	int pick = ui_pointed_in(sv_targets);
	if (pick >= 0 && (down & KEY_A)) {   /* a click (one picture) */
		saves_choose(ui_targets[pick].what);
		return;
	}
	if (slot_deleting >= 0) {   /* "Delete save N?": A yes, B / Y no */
		if (down & KEY_A) { saves_choose(SV_YES); return; }
		if (down & (KEY_B | KEY_Y)) { saves_choose(SV_NO); return; }
	} else {
		if (down & KEY_B) { close_panel(); return; }
		if (saves_tabs() && (down & (KEY_L | KEY_R))) {   /* shoulders: the other tab */
			saves_choose(panel == PANEL_SAVE ? SV_TAB_LOAD : SV_TAB_SAVE);
			return;
		}
		if (down & KEY_Y) { saves_choose(SV_DELETE); return; }
		int columns = sv_columns > 0 ? sv_columns : 2, focus = list_extra_focus;
		if (focus == SV_FOCUS_ACTION || focus == SV_FOCUS_DELETE) {   /* the buttons */
			if (repeat & KEY_DUP) { list_extra_focus = SV_FOCUS_GRID; saves_follow = 1; }
			if (repeat & KEY_DRIGHT) list_extra_focus = SV_FOCUS_DELETE;
			if (repeat & KEY_DLEFT) list_extra_focus = SV_FOCUS_ACTION;
			if (down & KEY_A) saves_choose(focus == SV_FOCUS_DELETE ? SV_DELETE : SV_ACTION);
			return;
		}
		if (focus == SV_FOCUS_AUTO) {
			if (repeat & KEY_DDOWN) { list_extra_focus = SV_FOCUS_GRID; saves_follow = 1; }
			if (down & KEY_A) saves_choose(SV_AUTO);
			return;
		}
		/* the grid: the next card in line; past its edges, the autosave above (Load), the last
		   slot (from above a shorter last row) or the buttons below */
		int before = panel_cursor, next;
		if ((repeat & KEY_DRIGHT) && (next = saves_next(KEY_DRIGHT)) >= 0) panel_cursor = next;
		if ((repeat & KEY_DLEFT) && (next = saves_next(KEY_DLEFT)) >= 0) panel_cursor = next;
		if (repeat & KEY_DUP) {
			if ((next = saves_next(KEY_DUP)) >= 0) panel_cursor = next;
			else if (resume_info.used && panel == PANEL_LOAD) list_extra_focus = SV_FOCUS_AUTO;
		}
		if (repeat & KEY_DDOWN) {
			if ((next = saves_next(KEY_DDOWN)) >= 0) panel_cursor = next;
			else if (panel_cursor / columns < (SAVE_SLOTS - 1) / columns) panel_cursor = SAVE_SLOTS - 1;   /* the last, shorter row */
			else list_extra_focus = SV_FOCUS_ACTION;
		}
		if (panel_cursor != before) { notice[0] = '\0'; saves_follow = 1; }
		if (down & KEY_A) { confirm_slot(); return; }
	}
	/* touch (a phone upright): a drag scrolls the grid, a tap chooses */
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		saves_dragging = 1;
		saves_drag_moved = 0;
		saves_drag_y = saves_drag_start = (float)touch.py;
		saves_drag_x = (float)touch.px;
		return;
	}
	if (saves_dragging && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		if (fabsf((float)touch.py - saves_drag_start) > 8.0f) saves_drag_moved = 1;
		if (saves_drag_moved && slot_deleting < 0) saves_scroll -= (float)touch.py - saves_drag_y;
		saves_drag_y = (float)touch.py;
		return;
	}
	if (saves_dragging) {   /* lifted: a tap where it went down */
		saves_dragging = 0;
		if (saves_drag_moved) return;
		int t = ui_target_at(sv_targets, saves_drag_x, saves_drag_start, 0.0f);
		if (t >= 0) saves_choose(ui_targets[t].what);
	}
}

void confirm_slot(void)
{
	if (panel == PANEL_SAVE) {
#ifdef __PSP__
		if (slots[panel_cursor].used) {   /* saving over a save: asked in the system's dialog */
			char question[64];
			snprintf(question, sizeof(question), "Overwrite slot %d?", panel_cursor + 1);
			if (vn_psp_ask(question) == 0) return;
		}
#endif
		save_slot(panel_cursor);
		panel = panel_return = PANEL_NONE;
	} else if (!slots[panel_cursor].used) {
		snprintf(notice, sizeof(notice), "slot %d is empty", panel_cursor + 1);
	} else if (load_slot(panel_cursor)) {
		panel = panel_return = PANEL_NONE;
		mode = MODE_PLAY;
	} else {
		refresh_slots();
	}
}

/* ---------- Saves as a screen (screens[PANEL_SAVE], [PANEL_LOAD]) ---------- */

void saves_open(void)
{
	refresh_slots();
	panel_cursor = last_slot;
	saves_place = 1;   /* Saves with Clay: its row second */
}

void saves_input(u32 down, u32 repeat)
{
	if (!ui_two_screens()) {   /* a phone upright, one picture: the Clay layout */
		saves_clay_input(down, repeat);
		return;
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
		return;
	}
	if (down & KEY_B) {
		if (slot_delete_mode) {
			slot_delete_mode = 0;
			return;
		}
		close_panel();
		return;
	}
	if ((down & KEY_Y) && slots[panel_cursor].used) {
		slot_deleting = panel_cursor;
		return;
	}
	if (list_extra_chosen(down)) {
		close_panel();
		return;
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
}
