/* Pieces shared by 3DVN's own screens: the targets (taps, the mouse, the D-pad), backdrops,
   list rows and list navigation, touch buttons and lists, scroll bars. */

#include "app.h"

/* ---------- targets ----------
   Each frame, while its screens are drawn, what can be chosen on them is noted here: a box
   and what it is (the screen's own number), and what it answers (taps, the mouse, the
   D-pad). Until the next frame is drawn, input looks them up: a screen keeps the span of
   targets it noted (UiTargets) and asks which is at a tap or under the mouse, or which is
   next in a direction. */
UiTarget ui_targets[UI_TARGETS_MAX];
int ui_target_count;
int ui_target_frame;
int ui_pointed = -1;

void ui_targets_clear(void)
{
	ui_target_count = 0;
	++ui_target_frame;
	ui_pointed = -1;
}

int ui_target(Clay_BoundingBox box, int what, int *cursor, unsigned flags)
{
	if (ui_target_count >= UI_TARGETS_MAX) return -1;
	ui_targets[ui_target_count] = (UiTarget){box, -1e9f, 1e9f, what, cursor, (unsigned char)flags};
	return ui_target_count++;
}

int ui_target_from(Clay_ElementId id, float dy, int what, unsigned flags)
{
	Clay_ElementData data = Clay_GetElementData(id);
	if (!data.found) return -1;
	data.boundingBox.y += dy;
	return ui_target(data.boundingBox, what, NULL, flags);
}

/* A menu row on the main screen: the mouse over it moves *cursor to index (a click is A). */
void hot_add(float x, float y, float w, float h, int *cursor, int index)
{
	ui_target((Clay_BoundingBox){x, y, w, h}, index, cursor, UI_POINT);
}

UiTargets ui_targets_begin(void)
{
	return (UiTargets){ui_target_count, 0, ui_target_frame};
}

void ui_targets_end(UiTargets *span)
{
	span->count = ui_target_count - span->first;
}

/* Whether the span's targets are this frame's (an older span has none left). */
int ui_targets_live(UiTargets span)
{
	return span.frame == ui_target_frame && span.first + span.count <= ui_target_count;
}

static int target_has(const UiTarget *t, float x, float y, float slack)
{
	const Clay_BoundingBox *b = &t->box;
	return x >= b->x && x < b->x + b->width && y >= b->y - slack && y < b->y + b->height + slack
		&& y >= t->clip0 && y < t->clip1;
}

/* The first of the span's targets that answers taps at (x, y) (slack: pixels more above and
   below), or -1. */
int ui_target_at(UiTargets span, float x, float y, float slack)
{
	if (!ui_targets_live(span)) return -1;
	for (int i = span.first; i < span.first + span.count; ++i)
		if ((ui_targets[i].flags & UI_TAP) && target_has(&ui_targets[i], x, y, slack)) return i;
	return -1;
}

/* The span's target that is `what`, or -1. */
int ui_target_find(UiTargets span, int what)
{
	if (!ui_targets_live(span)) return -1;
	for (int i = span.first; i < span.first + span.count; ++i)
		if (ui_targets[i].what == what) return i;
	return -1;
}

/* The target the mouse points at this frame if it is one of the span's, or -1. */
int ui_pointed_in(UiTargets span)
{
	return ui_targets_live(span) && ui_pointed >= span.first && ui_pointed < span.first + span.count ? ui_pointed : -1;
}

/* The first target the mouse answers at (x, y) on the main screen, or -1. */
int ui_target_under(float x, float y)
{
	for (int i = 0; i < ui_target_count; ++i)
		if ((ui_targets[i].flags & UI_POINT) && target_has(&ui_targets[i], x, y, 0.0f)) return i;
	return -1;
}

/* The mouse at (x, y) on the main screen (PC, a TV, a phone sideways): moved over a target or
   clicking it, that target is pointed at (ui_pointed) and moves its cursor there. Returns 1
   for a click on one (it acts as A). */
int ui_mouse(float x, float y, int moved, int clicked)
{
	int i = ui_target_under(x, y);
	if (i < 0) return 0;
	if (moved || clicked) {
		ui_pointed = i;
		if (ui_targets[i].cursor != NULL) *ui_targets[i].cursor = ui_targets[i].what;
	}
	return clicked;
}

/* The D-pad between the span's targets (those that take the focus): from target `from`, the
   nearest in the pressed direction. One in line (sharing a row when moving across, a column
   when moving up or down) wins over a nearer one off to the side: Right from the quick menu's
   Back goes to Quit, not to the slider. in_line_only: only those in line. Returns the target,
   or -1 when there is none that way. */
int ui_nearest(UiTargets span, int from, u32 keys, int in_line_only)
{
	if (!ui_targets_live(span) || from < span.first || from >= span.first + span.count) return -1;
	const Clay_BoundingBox *at = &ui_targets[from].box;
	float dx = (keys & KEY_DRIGHT) ? 1.0f : (keys & KEY_DLEFT) ? -1.0f : 0.0f;
	float dy = (keys & KEY_DDOWN) ? 1.0f : (keys & KEY_DUP) ? -1.0f : 0.0f;
	float cx = at->x + at->width / 2.0f, cy = at->y + at->height / 2.0f, best = 1e9f;
	int pick = -1;
	for (int i = span.first; i < span.first + span.count; ++i) {
		if (i == from || !(ui_targets[i].flags & UI_FOCUS)) continue;
		const Clay_BoundingBox *it = &ui_targets[i].box;
		float ox = it->x + it->width / 2.0f - cx, oy = it->y + it->height / 2.0f - cy;
		float along = ox * dx + oy * dy, across = dx != 0.0f ? fabsf(oy) : fabsf(ox);
		if (along <= 1.0f) continue;
		int in_line = dx != 0.0f ? it->y < at->y + at->height && it->y + it->height > at->y
			: it->x < at->x + at->width && it->x + it->width > at->x;
		if (in_line_only && !in_line) continue;
		float score = along + (in_line ? 0.0f : 1000.0f + across * 2.5f);
		if (score < best) { best = score; pick = i; }
	}
	return pick;
}

/* The game's full-screen image if it has one, otherwise a dark tint over the scene. */
void draw_backdrop(int image, u8 tint_alpha)
{
	Picture *picture = ui_image(image);
	if (picture != NULL) {
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, 255), Z_BOX);
		C2D_DrawImageAt(picture->image, (TOP_W - (float)picture->width) / 2.0f,
			(TOP_H - (float)picture->height) / 2.0f, Z_BOX + 0.01f, NULL, 1.0f, 1.0f);
	} else {
		rect(0, 0, TOP_W, TOP_H, config.has_panel ? theme_panel(tint_alpha)
			: C2D_Color32(6, 10, 14, tint_alpha), Z_BOX);
	}
}

int list_first(int cursor, int total)
{
	int first = cursor - LIST_ROWS / 2;
	if (first > total - LIST_ROWS) {
		first = total - LIST_ROWS;
	}
	return first < 0 ? 0 : first;
}

void draw_list_row(float y, const char *label, int selected)
{
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, 40, y, TOP_W - 80, 22,
		selected ? theme_accent() : theme_panel(215), Z_OVERLAY);
	draw_line(label, 48, y + 3, 0.45f, selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(),
		Z_OVERLAY_TEXT, TOP_W - 96);
}

/* Menus as touch buttons on the bottom screen (title menu, in-game menu): `count` item
   rows under a header, plus one `extra` button (Game list / Close) at the bottom edge. */

/* With VN_DPAD_EXTRA_BUTTON (PSP: no touch screen) the D-pad also stops on a list's bottom
   button (Back, Close, Game list, Exit) and A presses it. A flag rather than a cursor value,
   so the cursor stays a valid slot / option / item index.
   Android does the same (VN_ANDROID_LISTS, at the top). */
int list_extra_focus;
int lower_screen_shown = 1;   /* PC / PSP: whether the lower screen's overlay is up */

void list_nav(int *cursor, int count, u32 keys)
{
	if (count <= 0) return;
#ifdef VN_DPAD_EXTRA_BUTTON
	if (!lower_screen_shown) {   /* the button is not on screen: plain wrap-around */
		list_extra_focus = 0;
		if (keys & KEY_DDOWN) *cursor = (*cursor + 1) % count;
		if (keys & KEY_DUP) *cursor = (*cursor + count - 1) % count;
		return;
	}
	if (keys & KEY_DDOWN) {
		if (list_extra_focus) {
			list_extra_focus = 0;
			*cursor = 0;
		} else if (*cursor >= count - 1) {
			list_extra_focus = 1;
		} else {
			++*cursor;
		}
	}
	if (keys & KEY_DUP) {
		if (list_extra_focus) {
			list_extra_focus = 0;
			*cursor = count - 1;
		} else if (*cursor <= 0) {
			list_extra_focus = 1;
		} else {
			--*cursor;
		}
	}
#else
	if (keys & KEY_DDOWN) *cursor = (*cursor + 1) % count;
	if (keys & KEY_DUP) *cursor = (*cursor + count - 1) % count;
#endif
}

/* The same for a list the lower screen draws as a grid (touch_list_buttons: two columns
   past 6 items, filled row by row): Left / Right change column, Up / Down change row. */
static void list_nav_columns(int *cursor, int count, u32 keys, int columns);

void list_nav_grid(int *cursor, int count, u32 keys)
{
#if defined(VN_SDL) && !defined(__WIIU__)
	int columns = lower_screen_shown && count > 6 ? 2 : 1;   /* PC / PSP: the grid is what is seen */
#else
	int columns = 1;   /* 3DS, Wii U: the main screen shows these as a vertical list */
#endif
	list_nav_columns(cursor, count, keys, columns);
}

/* D-pad in a grid of `columns` (1: a list). */
static void list_nav_columns(int *cursor, int count, u32 keys, int columns)
{
	if (columns == 1 || list_extra_focus || count <= 0) {
		list_nav(cursor, count, keys);
		return;
	}
	if ((keys & KEY_DRIGHT) && *cursor % columns < columns - 1 && *cursor + 1 < count) ++*cursor;
	if ((keys & KEY_DLEFT) && *cursor % columns > 0) --*cursor;
	if (keys & KEY_DDOWN) {
		if (*cursor + columns < count) {
			*cursor += columns;
		} else {   /* past the last row: as from the list's end (bottom button, or the top) */
			*cursor = count - 1;
			list_nav(cursor, count, KEY_DDOWN);
		}
	}
	if (keys & KEY_DUP) {
		if (*cursor - columns >= 0) {
			*cursor -= columns;
		} else {
			*cursor = 0;
			list_nav(cursor, count, KEY_DUP);
		}
	}
}

/* A pressed with the bottom button selected (clears the selection). */
int list_extra_chosen(u32 down)
{
	if (list_extra_focus && (down & KEY_A)) {
		list_extra_focus = 0;
		return 1;
	}
	return 0;
}
/* A phone upright: where a menu's block of choices ends. Not at the screen's bottom edge but about
   two thirds down (still near the thumb), so its heading, drawn right above the choices,
   stays with them; a long menu takes the room down to the bottom button. `needed`: the block's
   height. */
float tall_block_bottom(float top, float needed, float bottom_limit)
{
	float bottom = lower_h() * 0.68f;
	if (bottom < top + needed) bottom = top + needed;
	return bottom > bottom_limit ? bottom_limit : bottom;
}

/* The heading of a tall menu: right above its first choice (the top on short screens). */
float menu_header_y(float first_y)
{
	return ui_tall() && first_y - 36.0f > 6.0f ? first_y - 36.0f : 6.0f;
}

float touch_list_top = 34.0f;   /* where a list's first button may start (below a heading) */

int touch_list_buttons(Button *out, const char *const *labels, int count, const char *extra)
{
	const float top = touch_list_top, gap = 5.0f;
	float bottom = LIST_EXTRA_Y - 8.0f;
	/* long menus in two columns, so the buttons stay big enough to tap; a tall screen (Reader)
	   fits them in one, with room for their text */
	int columns = count > 6 && (bottom - top - gap * (float)(count - 1)) / (float)count < 28.0f ? 2 : 1;
	int rows = (count + columns - 1) / columns;
	int tall = ui_tall();   /* a phone upright: bigger buttons, near the thumb */
	if (tall) bottom = tall_block_bottom(top, (float)rows * 52.0f + gap * (float)(rows - 1), bottom);
	float h = rows > 0 ? fminf(tall ? 52.0f : 34.0f, (bottom - top - gap * (float)(rows - 1)) / (float)rows) : 0.0f;
	float w = (BOTTOM_W - 40.0f - gap * (float)(columns - 1)) / (float)columns;
	float first_y = tall ? bottom - ((float)rows * h + gap * (float)(rows - 1)) : top;
	for (int index = 0; index < count; ++index) {
		int column = index % columns, row = index / columns;
		out[index] = (Button){20.0f + (float)column * (w + gap), first_y + (float)row * (h + gap), w, h, labels[index]};
	}
	out[count] = (Button){20.0f, LIST_EXTRA_Y, BOTTOM_W - 40.0f, 30.0f, extra};
	return count + 1;
}

void draw_touch_list(const char *header, const char *const *labels, int count, int cursor,
	const char *extra)
{
	Button buttons[LABEL_COUNT + 2];
	int total = touch_list_buttons(buttons, labels, count, extra);
	if (list_extra_focus) cursor = count;
	draw_touch_buttons(header, buttons, total, cursor);
}

void draw_touch_buttons(const char *header, const Button *buttons, int total, int cursor)
{
	draw_line(header, 20, menu_header_y(total > 1 ? buttons[0].y : 34.0f), 0.6f, theme_accent(), Z_TEXT, BOTTOM_W - 40);
	for (int index = 0; index < total; ++index) {
		const Button *b = &buttons[index];
		int selected = index == cursor;
		draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, b->x, b->y, b->w, b->h,
			selected ? theme_accent() : lighten(theme_item(), 14), Z_BOX);
		float scale = ui_tall() ? fminf(0.66f, b->h / 44.0f) : fminf(0.55f, b->h / 42.0f);
		draw_centered(b->label, b->x, b->y, b->w, b->h, scale,
			selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_TEXT);
	}
}

/* A thin scrollbar along the right edge of a bottom-screen touch list. */
void draw_touch_scrollbar(int first, int visible, int total)
{
	if (total <= visible) return;
	const float top = 34.0f, height = LIST_EXTRA_Y - 8.0f - top;
	rect(BOTTOM_W - 12.0f, top, 3.0f, height, C2D_Color32(255, 255, 255, 40), Z_TEXT);
	rect(BOTTOM_W - 12.0f, top + height * (float)first / (float)total, 3.0f,
		height * (float)visible / (float)total, theme_accent(), Z_TEXT + 0.001f);
}

int hit_button(const Button *buttons, int count, const touchPosition *touch)
{
	for (int index = 0; index < count; ++index) {
		const Button *b = &buttons[index];
		if (touch->px >= b->x && touch->px < b->x + b->w && touch->py >= b->y && touch->py < b->y + b->h) {
			return index;
		}
	}
	return -1;
}

/* Touch lists longer than their screen (Options, saves): dragging scrolls them a row at a time;
   a touch that does not move is a tap, acted on when it lifts. Returns 1 for a tap (at *tap);
   *rows: rows to scroll (a drag upwards shows later rows). */
static int list_drag, list_drag_moved;
static float list_drag_y, list_drag_start;
static touchPosition list_drag_at;

int list_touch(u32 down, float pitch, int *rows, touchPosition *tap)
{
	touchPosition t;
	*rows = 0;
	if (down & KEY_TOUCH) {
		hidTouchRead(&t);
		list_drag = 1;
		list_drag_moved = 0;
		list_drag_y = list_drag_start = (float)t.py;
		list_drag_at = t;
		return 0;
	}
	if (list_drag && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&t);
		if (fabsf((float)t.py - list_drag_start) > 8.0f) list_drag_moved = 1;
		float d = list_drag_y - (float)t.py;
		while (pitch > 0.0f && d >= pitch) { ++*rows; list_drag_y -= pitch; d -= pitch; }
		while (pitch > 0.0f && d <= -pitch) { --*rows; list_drag_y += pitch; d += pitch; }
		return 0;
	}
	if (list_drag) {
		list_drag = 0;
		if (!list_drag_moved) {
			*tap = list_drag_at;
			return 1;
		}
	}
	return 0;
}

/* Moves a list's window by `rows`, keeping the cursor inside it. */
void scroll_list_window(int *top, int *cursor, int visible, int total, int rows)
{
	*top += rows;
	if (*top > total - visible) *top = total - visible;
	if (*top < 0) *top = 0;
	if (*cursor < *top) *cursor = *top;
	if (*cursor >= *top + visible) *cursor = *top + visible - 1;
}

float button_pitch(const Button *buttons, int count)
{
	return count >= 2 && buttons[1].y > buttons[0].y ? buttons[1].y - buttons[0].y : 30.0f;
}
