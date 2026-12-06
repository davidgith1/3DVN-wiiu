/* Endings: the checklist of a game's endings, on two screens and laid out with Clay, and its input. */

#include "app.h"

/* Endings laid out with Clay (a phone upright, one picture): a heading with how many are seen,
   the endings as a checklist in a card, and Back. Up / Down and drags scroll a row at a time. */
static int endings_fit = 8;   /* rows the screen shows (set when drawn) */
static int endings_pick = -1;   /* the mouse over Back */
static Clay_BoundingBox endings_back_box;

static void endings_layout_chrome(float W, float H, int wide, int seen)
{
	const Clay_Color bg = CC(LIB_BG), text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	static char count[48];
	snprintf(count, sizeof(count), "%d of %d seen", seen, ending_count);
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, wide ? 8 : 12, 8},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			CLAY_TEXT(clay_str(config.labels[LABEL_ENDINGS]), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = wide ? 18 : 24, .fontId = 1}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11, .wrapMode = CLAY_TEXT_WRAP_NONE}));
		}
		CLAY({.id = CLAY_ID("emid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 6, wide ? 6 : 12},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = bg}) {
			if (wide) {
				CLAY_TEXT(CLAY_STRING("Up / Down scroll   B back"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			}
			CLAY({.id = CLAY_ID("eback"), .layout = {.sizing = {wide ? CLAY_SIZING_FIXED(90) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(wide ? 26 : 40)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = accent, .cornerRadius = CLAY_CORNER_RADIUS(wide ? 13 : 20)}) {
				CLAY_TEXT(CLAY_STRING("Back"), CLAY_TEXT_CONFIG({.textColor = on_accent, .fontSize = wide ? 12 : 15}));
			}
		}
	}
}

void draw_endings_clay(int wide)
{
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	const float row_h = wide ? 22.0f : 30.0f;
	int seen = 0;
	for (int index = 0; index < ending_count; ++index) seen += ending_seen(&endings[index]);
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	endings_layout_chrome(W, H, wide, seen);
	Clay_EndLayout();
	Clay_ElementData mid = Clay_GetElementData(CLAY_ID("emid"));
	float top = mid.found ? mid.boundingBox.y : 40.0f, band = mid.found ? mid.boundingBox.height : H - 90.0f;
	endings_fit = (int)((band - 12.0f) / row_h);
	if (endings_fit < 1) endings_fit = 1;
	int last_top = ending_count > endings_fit ? ending_count - endings_fit : 0;
	if (ending_top > last_top) ending_top = last_top;
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 0, 0}}}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(6), .layoutDirection = CLAY_TOP_TO_BOTTOM},
			.backgroundColor = CC(LIB_CARD), .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS)}) {
			for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {
				const Ending *ending = &endings[ending_top + k];
				int done = ending_seen(ending);
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(row_h)}, .padding = {8, 8, 0, 0}, .childGap = 10,
					.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
					CLAY({.id = CLAY_IDI("echeck", k), .layout = {.sizing = {CLAY_SIZING_FIXED(14), CLAY_SIZING_FIXED(14)}}}) {}
					CLAY_TEXT(clay_str(ending->name), CLAY_TEXT_CONFIG({.textColor = done ? CC(LIB_TEXT) : CC(LIB_DIM),
						.fontSize = wide ? 12 : 14, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			}
		}
	}
	Clay_RenderCommandArray list = Clay_EndLayout();
	for (int32_t i = 0; i < list.length; ++i) Clay_RenderCommandArray_Get(&list, i)->boundingBox.y += top + 4.0f;
	if (wide) rect(0, 0, W, H, LIB_BG, Z_SPRITE + 0.05f);
	else rect(0, 0, W, H, LIB_BG, Z_BG + 0.02f);
	const float zb = wide ? Z_OVERLAY : Z_BOX, zt = wide ? Z_OVERLAY_TEXT : Z_TEXT;
	clay_draw(list, zb, zt);
	for (int k = 0; k < endings_fit && ending_top + k < ending_count; ++k) {   /* the check boxes */
		Clay_ElementData box = Clay_GetElementData(CLAY_IDI("echeck", k));
		if (!box.found) continue;
		float x = box.boundingBox.x, y = box.boundingBox.y + top + 4.0f;
		int done = ending_seen(&endings[ending_top + k]);
		round_rect(x, y, 14.0f, 14.0f, 4.0f, done ? LIB_ACCENT : UI_TRACK, zt + 0.001f);
		if (!done) round_rect(x + 2.0f, y + 2.0f, 10.0f, 10.0f, 3.0f, LIB_CARD, zt + 0.002f);
		else {
			draw_stroke(x + 3.0f, y + 7.5f, x + 6.0f, y + 10.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
			draw_stroke(x + 6.0f, y + 10.5f, x + 11.0f, y + 3.5f, 1.9f, LIB_ON_ACCENT, zt + 0.003f);
		}
	}
	Clay_BeginLayout();
	endings_layout_chrome(W, H, wide, seen);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	Clay_ElementData back = Clay_GetElementData(CLAY_ID("eback"));
	endings_back_box = back.found ? back.boundingBox : (Clay_BoundingBox){0};
	clay_draw(chrome, wide ? Z_HEADER : Z_OVERLAY, wide ? Z_HEADER_TEXT : Z_OVERLAY_TEXT);
	if (ending_count > endings_fit) {   /* where in the list: a thin bar at the right */
		float bar = band * (float)endings_fit / (float)ending_count, pos = band * (float)ending_top / (float)ending_count;
		rect(W - 5.0f, top + pos, 3.0f, bar, UI_TRACK, wide ? Z_HEADER : Z_OVERLAY);
	}
	if (wide) hot_add(endings_back_box.x, endings_back_box.y, endings_back_box.width, endings_back_box.height, &endings_pick, 1);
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
