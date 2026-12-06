/* Endings: the checklist of a game's endings, on two screens and laid out with Clay, and its input. */

#include "app.h"

/* Endings laid out with Clay (a phone upright, one picture): a heading with how many are seen,
   the endings as a checklist in a card, and Back. Up / Down and drags scroll a row at a time. */
static int endings_fit = 8;   /* rows the screen shows (set when drawn) */
static int endings_pick = -1;   /* the mouse over Back */
static Clay_BoundingBox endings_back_box;

typedef struct { int wide, seen; float row_h; } EndingsPage;

static void endings_layout_chrome(UiScroll *s)
{
	const EndingsPage *p = s->user;
	const int wide = p->wide;
	static char count[48];
	snprintf(count, sizeof(count), "%d of %d seen", p->seen, ending_count);
	CLAY(ui_screen(s->width, s->height)) {
		ui_page_head(config.labels[LABEL_ENDINGS], wide, count, LIB_DIM);
		ui_band();
		CLAY(ui_page_foot(wide, 0, 0)) {
			if (wide) {
				ui_text("Up / Down scroll   B back", 10, LIB_DIM);
				ui_spacer();
			}
			ui_button((UiButton){.id = CLAY_ID("eback"), .label = "Back", .width = wide ? 90 : 0,
				.height = wide ? 26 : 40, .font = wide ? 12 : 15});
		}
	}
}

/* The endings in view (as many as the band fits, from ending_top) in a card. */
static void endings_layout_list(UiScroll *s)
{
	const EndingsPage *p = s->user;
	endings_fit = (int)((s->bottom - s->top - 12.0f) / p->row_h);
	if (endings_fit < 1) endings_fit = 1;
	int last_top = ending_count > endings_fit ? ending_count - endings_fit : 0;
	if (ending_top > last_top) ending_top = last_top;
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(s->width), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 4, 0}}}) {
		CLAY(ui_card((Clay_ElementId){0}, 6, 0, UI_RADIUS)) {
			for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {
				const Ending *ending = &endings[ending_top + k];
				int done = ending_seen(ending);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(p->row_h)}, .padding = {8, 8, 0, 0}, .childGap = 10,
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
					CLAY({.id = CLAY_IDI("echeck", k), .layout = {.sizing = {CLAY_SIZING_FIXED(14), CLAY_SIZING_FIXED(14)}}}) {}
					ui_text_line(ending->name, p->wide ? 12 : 14, done ? LIB_TEXT : LIB_DIM);
				}
			}
		}
	}
}

/* The check boxes, in the boxes the list left for them. */
static void endings_list_drawn(UiScroll *s)
{
	const float zt = s->z_text;
	for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {
		Clay_ElementData box = Clay_GetElementData(CLAY_IDI("echeck", k));
		if (!box.found) continue;
		float x = box.boundingBox.x, y = box.boundingBox.y + s->dy;
		int done = ending_seen(&endings[ending_top + k]);
		round_rect(x, y, 14.0f, 14.0f, 4.0f, done ? LIB_ACCENT : UI_TRACK, zt + 0.001f);
		if (!done) round_rect(x + 2.0f, y + 2.0f, 10.0f, 10.0f, 3.0f, LIB_CARD, zt + 0.002f);
		else {
			draw_stroke(x + 3.0f, y + 7.5f, x + 6.0f, y + 10.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
			draw_stroke(x + 6.0f, y + 10.5f, x + 11.0f, y + 3.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
		}
	}
}

/* Back; where in the list (a thin bar at the right); the mouse over Back. */
static void endings_chrome_drawn(UiScroll *s)
{
	const EndingsPage *p = s->user;
	Clay_ElementData back = Clay_GetElementData(CLAY_ID("eback"));
	endings_back_box = back.found ? back.boundingBox : (Clay_BoundingBox){0};
	if (ending_count > endings_fit) {
		float band = s->bottom - s->top;
		float bar = band * (float)endings_fit / (float)ending_count, pos = band * (float)ending_top / (float)ending_count;
		rect(s->width - 5.0f, s->top + pos, 3.0f, bar, UI_TRACK, p->wide ? Z_HEADER : Z_OVERLAY);
	}
	if (p->wide) hot_add(endings_back_box.x, endings_back_box.y, endings_back_box.width, endings_back_box.height, &endings_pick, 1);
}

void draw_endings_clay(int wide)
{
	EndingsPage page = {wide, 0, wide ? 22.0f : 30.0f};
	for (int index = 0; index < ending_count; ++index) page.seen += ending_seen(&endings[index]);
	UiScroll s = {.width = wide ? TOP_W : BOTTOM_W, .height = wide ? TOP_H : lower_h(), .chrome = endings_layout_chrome,
		.content = endings_layout_list, .drawn = endings_list_drawn, .chrome_drawn = endings_chrome_drawn,
		.bg_z = wide ? Z_SPRITE + 0.05f : Z_BG + 0.02f, .z_box = wide ? Z_OVERLAY : Z_BOX, .z_text = wide ? Z_OVERLAY_TEXT : Z_TEXT,
		.chrome_z_box = wide ? Z_HEADER : Z_OVERLAY, .chrome_z_text = wide ? Z_HEADER_TEXT : Z_OVERLAY_TEXT, .user = &page};
	ui_scroll_screen(&s);
}

/* Endings checklist; the same list on both screens (`width` wide from `x`). */
/* endings in view: 8 on a 240-tall screen, as many as fit a taller one */
#define ENDING_ROWS ((int)((LIST_EXTRA_Y - 44.0f) / 20.0f))
void draw_endings_list(float x, float width, int touch)
{
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	int seen = 0;
	for (int index = 0; index < ending_count; ++index) seen += ending_seen(&endings[index]);
	draw_line(config.labels[LABEL_ENDINGS], x + 12, 6, 0.6f, theme_accent(), Z_OVERLAY_TEXT, width - 110);
	char count[32];
	snprintf(count, sizeof(count), "%d / %d", seen, ending_count);
	draw_line(count, x + width - 70, 10, 0.45f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
	for (int row = 0; row < ENDING_ROWS && ending_top + row < ending_count; ++row) {
		const Ending *ending = &endings[ending_top + row];
		int done = ending_seen(ending);
		float y = 36.0f + (float)row * 20.0f;
		/* a check box: outline, filled with a tick when seen */
		const u32 edge = done ? theme_accent() : dim;
		rect(x + 14, y + 2, 13, 13, edge, Z_OVERLAY);
		rect(x + 16, y + 4, 9, 9, done ? theme_accent() : C2D_Color32(12, 18, 22, 255), Z_OVERLAY + 0.01f);
		if (done) {
			const u32 tick = C2D_Color32(12, 18, 22, 255);
			draw_stroke(x + 16.5f, y + 8.5f, x + 19.5f, y + 11.5f, 1.9f, tick, Z_OVERLAY + 0.02f);
			draw_stroke(x + 19.5f, y + 11.5f, x + 25.0f, y + 4.5f, 1.9f, tick, Z_OVERLAY + 0.02f);
		}
		draw_line(ending->name, x + 34, y, 0.46f, done ? theme_text() : dim, Z_OVERLAY_TEXT, width - 56);
	}
	if (ending_count > ENDING_ROWS) {
		char more[48];
		snprintf(more, sizeof(more), HINT("%d-%d of %d   D-pad / swipe to scroll"), ending_top + 1,
			ending_top + ENDING_ROWS < ending_count ? ending_top + ENDING_ROWS : ending_count, ending_count);
		draw_line(more, x + 14, 36.0f + ENDING_ROWS * 20.0f + 2.0f, 0.38f, dim, Z_OVERLAY_TEXT, width - 28);
	}
	if (touch) {
		draw_panel(IMG_ITEM, 20, LIST_EXTRA_Y, BOTTOM_W - 40, 30, theme_item(), Z_BOX);
		draw_centered("Back", 20, LIST_EXTRA_Y, BOTTOM_W - 40, 30, 0.5f, theme_text(), Z_TEXT);
	} else {
		draw_line(HINT("B back"), x + 14, 224, 0.4f, dim, Z_OVERLAY_TEXT, 0.0f);
	}
}

void draw_endings_top(void)
{
	if (ui_one_picture()) {   /* one picture: the Clay checklist */
		draw_endings_clay(1);
		return;
	}
	draw_backdrop(IMG_MENU_BG, 235);
	rect(SCENE_X + 20.0f, 0, 360.0f, TOP_H, theme_panel(225), Z_OVERLAY - 0.01f);   /* calm behind the list */
	draw_endings_list(SCENE_X + 30.0f, 340.0f, 0);
}

/* ---------- Endings as a screen (screens[PANEL_ENDINGS]) ---------- */

void endings_open(void)
{
	ending_top = 0;
}

void endings_draw_lower(void)
{
	if (ui_tall()) draw_endings_clay(0);   /* a phone upright: the Clay checklist */
	else draw_endings_list(0.0f, BOTTOM_W, 1);
}

static int ending_drag;
static float ending_drag_y;

static int endings_fit, endings_pick;
static Clay_BoundingBox endings_back_box;

void endings_input(u32 down, u32 repeat)
{
	int clay = !ui_two_screens();
	int shown = clay ? endings_fit : ENDING_ROWS;
	int last_top = ending_count > shown ? ending_count - shown : 0;
	touchPosition touch;
	if (clay && endings_pick >= 0) {   /* the mouse over Back (one picture) */
		endings_pick = -1;
		if (down & KEY_A) { close_panel(); return; }
	}
	if (down & (KEY_B | KEY_X)) {
		close_panel();
		return;
	}
	if ((repeat & KEY_DUP) && ending_top > 0) --ending_top;
	if ((repeat & KEY_DDOWN) && ending_top < last_top) ++ending_top;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		if (clay ? (touch.px >= endings_back_box.x && touch.py >= endings_back_box.y && touch.px < endings_back_box.x + endings_back_box.width
				&& touch.py < endings_back_box.y + endings_back_box.height)
			: (touch.py >= LIST_EXTRA_Y && touch.py < LIST_EXTRA_Y + 34.0f)) {
			close_panel();
			return;
		}
		ending_drag = 1;
		ending_drag_y = touch.py;
	} else if (ending_drag && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		while ((float)touch.py - ending_drag_y >= 20.0f && ending_top > 0) { --ending_top; ending_drag_y += 20.0f; }
		while ((float)touch.py - ending_drag_y <= -20.0f && ending_top < last_top) { ++ending_top; ending_drag_y -= 20.0f; }
	} else {
		ending_drag = 0;
	}
}
