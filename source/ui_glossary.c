/* The glossary (a game's TIPS) laid out with Clay: on the tall lower page of a phone upright
   (the scene stays above) and on the main screen of one picture (TV, the PC's window). The
   list of terms in a card; a term opened shows its whole text, wrapped, scrolled by dragging or
   Up / Down. Two screens (3DS, Wii U) keep draw_glossary's own screen (play.c). */

#include "app.h"

static float gloss_y;                   /* the list's or the text's scroll, in pixels */
static int gloss_dragging, gloss_drag_moved;
static float gloss_drag_x, gloss_drag_y, gloss_drag_start;
static int gloss_followed = -1;         /* the row the list last scrolled to (the D-pad's) */
static UiTargets gloss_targets;         /* the rows (0..) and Back (-1), as last drawn */
#define GLOSS_BACK (-1)

typedef struct { int wide; } GlossPage;

static void gloss_layout_chrome(UiScroll *s)
{
	const GlossPage *p = s->user;
	static char note[48];
	if (gloss_detail) snprintf(note, sizeof(note), "%d of %d", panel_cursor + 1, gloss_visible_count);
	else snprintf(note, sizeof(note), "%d %s", gloss_visible_count, gloss_visible_count == 1 ? "term" : "terms");
	const char *title = gloss_detail && gloss_visible_count > 0
		? glossary.terms[gloss_indices[panel_cursor]].name : config.labels[LABEL_GLOSSARY];
	CLAY(ui_screen(s->width, s->height)) {
		ui_page_head(title, p->wide, note, LIB_DIM);
		ui_band();
		CLAY(ui_page_foot(p->wide, 0, 0)) {
			if (p->wide) {
				ui_text(gloss_detail ? "Up / Down scroll   B list" : "A open   B back", 10, LIB_DIM);
				ui_spacer();
			}
			ui_button((UiButton){.id = CLAY_ID("gback"), .label = gloss_detail ? "Back to the list" : "Back",
				.width = p->wide ? 120 : 0, .height = p->wide ? 26 : 40, .font = p->wide ? 12 : 15});
		}
	}
}

static void gloss_layout_content(UiScroll *s)
{
	const GlossPage *p = s->user;
	CLAY({.id = CLAY_ID("gcontent"), .layout = {.sizing = {CLAY_SIZING_FIXED(s->width), CLAY_SIZING_FIT(0)},
		.padding = {LIB_PAD, LIB_PAD, 4, 10}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		if (gloss_visible_count == 0) {
			ui_text("No terms unlocked yet.", p->wide ? 12 : 15, LIB_DIM);
		} else if (gloss_detail) {
			CLAY(ui_card((Clay_ElementId){0}, p->wide ? 10 : 14, 0, UI_RADIUS)) {
				ui_text(glossary.terms[gloss_indices[panel_cursor]].text, p->wide ? 12 : 15, LIB_TEXT);
			}
		} else {
			CLAY(ui_card((Clay_ElementId){0}, 6, 2, UI_RADIUS)) {
				for (int k = 0; k < gloss_visible_count; ++k) {
					CLAY({.id = CLAY_IDI("grow", k), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(p->wide ? 24 : 40)},
						.padding = {10, 10, 0, 0}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}},
						.backgroundColor = k == panel_cursor ? CC(UI_FOCUS_FILL) : (Clay_Color){0},
						.cornerRadius = CLAY_CORNER_RADIUS(9)}) {
						ui_text_line(glossary.terms[gloss_indices[k]].name, p->wide ? 12 : 15, LIB_TEXT);
					}
				}
			}
		}
	}
}

/* The content laid out: keep the cursor's row in view when it has just moved; clamp. */
static void gloss_placed(UiScroll *s)
{
	Clay_ElementData all = Clay_GetElementData(CLAY_ID("gcontent"));
	float room = s->bottom - s->top, full = all.found ? all.boundingBox.height : room;
	float most = full > room ? full - room : 0.0f;
	if (!gloss_detail && !gloss_dragging && panel_cursor != gloss_followed) {
		Clay_ElementData row = Clay_GetElementData(CLAY_IDI("grow", panel_cursor));
		if (row.found) {
			float y = row.boundingBox.y - gloss_y, h = row.boundingBox.height;
			if (y < 4.0f) gloss_y += y - 4.0f;
			else if (y + h > room - 4.0f) gloss_y += y + h - room + 4.0f;
		}
		gloss_followed = panel_cursor;
	}
	if (gloss_y > most) gloss_y = most;
	if (gloss_y < 0.0f) gloss_y = 0.0f;
	s->scroll = gloss_y;
}

static void gloss_drawn(UiScroll *s)
{
	const GlossPage *p = s->user;
	/* what scrolled out of the band stays hidden under the heading and the foot */
	float cover = (s->z_text + s->chrome_z_box) / 2.0f;
	rect(0, 0, s->width, s->top, LIB_BG, cover);
	rect(0, s->bottom, s->width, s->height - s->bottom, LIB_BG, cover);
	gloss_targets = ui_targets_begin();
	if (!gloss_detail) {
		for (int k = 0; k < gloss_visible_count; ++k) {
			int t = ui_target_from(CLAY_IDI("grow", k), s->dy, k, UI_TAP);
			if (t < 0) continue;
			Clay_BoundingBox b = ui_targets[t].box;
			ui_targets[t].clip0 = s->top;   /* not under the heading or the foot */
			ui_targets[t].clip1 = s->bottom;
			if (p->wide && b.y >= s->top && b.y + b.height <= s->bottom) {
				ui_targets[t].flags |= UI_POINT;   /* the mouse moves the cursor */
				ui_targets[t].cursor = &panel_cursor;
			}
		}
	}
}

static void gloss_chrome_drawn(UiScroll *s)
{
	const GlossPage *p = s->user;
	ui_target_from(CLAY_ID("gback"), 0.0f, GLOSS_BACK, UI_TAP | (p->wide ? UI_POINT : 0));
	ui_targets_end(&gloss_targets);
}

void draw_glossary_clay(int wide)
{
	GlossPage page = {wide};
	UiScroll s = {.width = wide ? TOP_W : BOTTOM_W, .height = wide ? TOP_H : lower_h(), .chrome = gloss_layout_chrome,
		.content = gloss_layout_content, .placed = gloss_placed, .drawn = gloss_drawn, .chrome_drawn = gloss_chrome_drawn,
		.whole = 1,
		.bg_z = wide ? Z_SPRITE + 0.05f : Z_BG + 0.02f, .z_box = wide ? Z_OVERLAY : Z_BOX, .z_text = wide ? Z_OVERLAY_TEXT : Z_TEXT,
		.chrome_z_box = wide ? Z_HEADER : Z_OVERLAY, .chrome_z_text = wide ? Z_HEADER_TEXT : Z_OVERLAY_TEXT, .user = &page};
	ui_scroll_screen(&s);
}

/* The lower screen: the page on a phone upright; on two screens, where the glossary is. */
void glossary_draw_lower(void)
{
	if (ui_tall()) {
		draw_glossary_clay(0);
		return;
	}
	draw_line(config.labels[LABEL_GLOSSARY], 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
	draw_line("On the top screen", 14, 40, 0.45f, C2D_Color32(150, 170, 165, 255), Z_TEXT, 0.0f);
}

void glossary_reset_scroll(void)
{
	gloss_y = 0.0f;
	gloss_followed = -1;
	gloss_dragging = 0;
}

static void gloss_choose(int what)
{
	if (what == GLOSS_BACK) {
		if (gloss_detail) {
			gloss_detail = 0;
			gloss_y = 0.0f;
			gloss_followed = -1;   /* back at the term that was open */
		} else {
			close_panel();
		}
	} else if (what >= 0 && what < gloss_visible_count) {
		panel_cursor = what;
		gloss_detail = 1;
		gloss_y = 0.0f;
	}
}

/* Input on the Clay page (a phone upright, one picture). Returns 1 when it took it. */
int glossary_clay_input(u32 down, u32 repeat)
{
	if (ui_two_screens()) return 0;
	if (ui_pointed_in(gloss_targets) >= 0 && (down & KEY_A)) {   /* a click (one picture) */
		gloss_choose(ui_targets[ui_pointed_in(gloss_targets)].what);
		return 1;
	}
	if (down & (KEY_B | KEY_X)) {
		gloss_choose(GLOSS_BACK);
		return 1;
	}
	if (gloss_detail) {
		if (repeat & KEY_DUP) gloss_y -= 24.0f;
		if (repeat & KEY_DDOWN) gloss_y += 24.0f;
		if (repeat & KEY_DLEFT && panel_cursor > 0) { --panel_cursor; gloss_y = 0.0f; }
		if (repeat & KEY_DRIGHT && panel_cursor + 1 < gloss_visible_count) { ++panel_cursor; gloss_y = 0.0f; }
	} else if (gloss_visible_count > 0) {
		if (repeat & KEY_DDOWN) panel_cursor = (panel_cursor + 1) % gloss_visible_count;
		if (repeat & KEY_DUP) panel_cursor = (panel_cursor + gloss_visible_count - 1) % gloss_visible_count;
		if (down & KEY_A) gloss_choose(panel_cursor);
	}
	/* touch: a drag scrolls, a tap chooses (a term, Back) */
	touchPosition touch;
	if (down & KEY_TOUCH) {
		hidTouchRead(&touch);
		gloss_dragging = 1;
		gloss_drag_moved = 0;
		gloss_drag_y = gloss_drag_start = (float)touch.py;
		gloss_drag_x = (float)touch.px;
	} else if (gloss_dragging && (hidKeysHeld() & KEY_TOUCH)) {
		hidTouchRead(&touch);
		if (fabsf((float)touch.py - gloss_drag_start) > 8.0f) gloss_drag_moved = 1;
		if (gloss_drag_moved) gloss_y -= (float)touch.py - gloss_drag_y;
		gloss_drag_y = (float)touch.py;
	} else if (gloss_dragging) {   /* lifted */
		gloss_dragging = 0;
		if (!gloss_drag_moved) {
			int t = ui_target_at(gloss_targets, gloss_drag_x, gloss_drag_start, 3.0f);
			if (t >= 0) gloss_choose(ui_targets[t].what);
		}
	}
	return 1;
}
