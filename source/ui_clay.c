/* Clay (third_party/clay) for 3DVN's own screens: setup, measuring text, drawing its commands,
   and the choice card. */

#include "app.h"

/* ---------- Clay (third_party/clay): the layout of 3DVN's own screens ----------
   Screens are described as nested boxes; Clay places them for the screen they are on, and
   clay_draw draws its list of rectangles and texts with round_rect and draw_line (pictures,
   icons and knobs are drawn afterwards into boxes it left room for). A layout's commands
   live only until the next Clay_BeginLayout. */

int clay_ready;
static void clay_error(Clay_ErrorData error)
{
	if (getenv("VN_CLAY_DEBUG")) fprintf(stderr, "clay error %d: %.*s\n", (int)error.errorType, (int)error.errorText.length, error.errorText.chars);
}

static Clay_Dimensions clay_measure(Clay_StringSlice text, Clay_TextElementConfig *config, void *user)
{
	(void)user;
	char buffer[256];
	size_t length = text.length < (int32_t)sizeof(buffer) - 1 ? (size_t)text.length : sizeof(buffer) - 1;
	memcpy(buffer, text.chars, length);
	buffer[length] = '\0';
	float previous = measure_scale;
	measure_scale = (float)config->fontSize / 30.0f;
	float width = measure_text(buffer, length, NULL);
	measure_scale = previous;
	return (Clay_Dimensions){width + (config->fontId == 1 ? 1.0f : 0.0f), (float)config->fontSize};
}

void clay_setup(float width, float height)
{
	if (!clay_ready) {
		Clay_SetMaxElementCount(1024);
		Clay_SetMaxMeasureTextCacheWordCount(2048);
		uint32_t size = Clay_MinMemorySize();
		void *memory = malloc(size);
		if (memory == NULL) return;
		Clay_Initialize(Clay_CreateArenaWithCapacityAndMemory(size, memory), (Clay_Dimensions){width, height},
			(Clay_ErrorHandler){clay_error, 0});
		Clay_SetMeasureTextFunction(clay_measure, NULL);
		clay_ready = 1;
	}
	Clay_SetLayoutDimensions((Clay_Dimensions){width, height});
}

static u32 clay_color(Clay_Color c)
{
	return C2D_Color32((u8)c.r, (u8)c.g, (u8)c.b, (u8)c.a);
}

/* Draws Clay's commands: rectangles as (rounded) boxes, texts as lines; z from z_box / z_text
   in drawing order. */
void clay_draw(Clay_RenderCommandArray commands, float z_box, float z_text)
{
	for (int32_t i = 0; i < commands.length; ++i) {
		Clay_RenderCommand *c = Clay_RenderCommandArray_Get(&commands, i);
		Clay_BoundingBox b = c->boundingBox;
		float order = (float)i * 0.00002f;
		if (c->commandType == CLAY_RENDER_COMMAND_TYPE_RECTANGLE) {
			Clay_RectangleRenderData *r = &c->renderData.rectangle;
			if (r->backgroundColor.a <= 0.0f) continue;
			round_rect(b.x, b.y, b.width, b.height, r->cornerRadius.topLeft, clay_color(r->backgroundColor), z_box + order);
			if (r->cornerRadius.topLeft > 0.0f && r->cornerRadius.bottomLeft <= 0.0f && b.height > 2.0f * r->cornerRadius.topLeft)
				rect(b.x, b.y + b.height / 2.0f, b.width, b.height / 2.0f, clay_color(r->backgroundColor), z_box + order);   /* top corners only (a sheet) */
		} else if (c->commandType == CLAY_RENDER_COMMAND_TYPE_TEXT) {
			Clay_TextRenderData *t = &c->renderData.text;
			char buffer[256];
			size_t length = t->stringContents.length < (int32_t)sizeof(buffer) - 1 ? (size_t)t->stringContents.length : sizeof(buffer) - 1;
			memcpy(buffer, t->stringContents.chars, length);
			buffer[length] = '\0';
			float scale = (float)t->fontSize / 30.0f, y = b.y + (b.height - 30.0f * scale) / 2.0f;
			if (t->fontId == 1) draw_heading(buffer, b.x, y, scale, clay_color(t->textColor), z_text + order, 0.0f);
			else draw_line(buffer, b.x, y, scale, clay_color(t->textColor), z_text + order, 0.0f);
		}
	}
}

Clay_String clay_str(const char *text)
{
	return (Clay_String){.isStaticallyAllocated = false, .length = (int32_t)strlen(text), .chars = text};
}

/* ---------- the widget kit: the pieces 3DVN's Clay screens are made of ----------
   Colours, sizes and spacing come from ui_style.h and the callers; these only say how the
   pieces are put together, so every screen builds a heading, a button or a slider alike.
   The containers (ui_screen, ui_card, ui_page_foot) return a declaration for CLAY():
   CLAY(ui_card(...)) { children }. */

/* Grows: pushes what follows to the far end of its row. */
void ui_spacer(void)
{
	CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
}

/* A heading (the heading font, in the text colour). */
void ui_heading(const char *text, uint16_t size)
{
	CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.textColor = CC(LIB_TEXT), .fontSize = size, .fontId = 1}));
}

/* Text that wraps at spaces. */
void ui_text(const char *text, uint16_t size, u32 color)
{
	CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.textColor = CC(color), .fontSize = size}));
}

/* Text on one line (never wrapped). */
void ui_text_line(const char *text, uint16_t size, u32 color)
{
	CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.textColor = CC(color), .fontSize = size, .wrapMode = CLAY_TEXT_WRAP_NONE}));
}

/* A whole screen, its parts stacked from the top. */
Clay_ElementDeclaration ui_screen(float width, float height)
{
	return (Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_FIXED(width), CLAY_SIZING_FIXED(height)},
		.layoutDirection = CLAY_TOP_TO_BOTTOM}};
}

/* A page's heading row: the title at the left, a short note at the right (how many, where you
   are, a notice), on the screen's background so content can scroll under it. */
void ui_page_head(const char *title, int wide, const char *note, u32 note_color)
{
	CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, wide ? 8 : 12, 8},
		.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}, .backgroundColor = CC(LIB_BG)}) {
		ui_heading(title, wide ? 18 : 24);
		ui_spacer();
		ui_text_line(note, 11, note_color);
	}
}

/* A page's foot row (a hint, Back), on the screen's background; column: its parts stacked. */
Clay_ElementDeclaration ui_page_foot(int wide, uint16_t gap, int column)
{
	return (Clay_ElementDeclaration){.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
		.padding = {LIB_PAD, LIB_PAD, 6, wide ? 6 : 12}, .childGap = gap, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER},
		.layoutDirection = column ? CLAY_TOP_TO_BOTTOM : CLAY_LEFT_TO_RIGHT}, .backgroundColor = CC(LIB_BG)};
}

/* Where a page's content shows, between its heading and foot (see ui_scroll_screen). */
void ui_band(void)
{
	CLAY({.id = CLAY_ID("ui_band"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
}

/* A card: the card colour, round corners, its children stacked. */
Clay_ElementDeclaration ui_card(Clay_ElementId id, uint16_t pad, uint16_t gap, float radius)
{
	return (Clay_ElementDeclaration){.id = id, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)},
		.padding = CLAY_PADDING_ALL(pad), .childGap = gap, .layoutDirection = CLAY_TOP_TO_BOTTOM},
		.backgroundColor = CC(LIB_CARD), .cornerRadius = CLAY_CORNER_RADIUS(radius)};
}

/* A button: a filled box with its label (or none: an icon or a label is drawn into it after
   the layout, from its id's box); in a 2-pixel ring when b.ring, white while focused. */
void ui_button(UiButton b)
{
	float radius = b.radius > 0.0f ? b.radius : b.height / 2.0f;
	Clay_SizingAxis width = b.width > 0.0f ? CLAY_SIZING_FIXED(b.width) : CLAY_SIZING_GROW(0);
	Clay_ElementDeclaration face = {.id = b.id, .layout = {.sizing = {width, CLAY_SIZING_FIXED(b.height)},
		.padding = {b.pad_x, b.pad_x, 0, 0}, .childAlignment = {b.left ? CLAY_ALIGN_X_LEFT : CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
		.backgroundColor = CC(b.fill ? b.fill : LIB_ACCENT), .cornerRadius = CLAY_CORNER_RADIUS(radius)};
	if (b.ring) {
		CLAY({.layout = {.sizing = {b.width > 0.0f ? CLAY_SIZING_FIT(0) : CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = CLAY_PADDING_ALL(2)},
			.backgroundColor = b.focused ? CC(LIB_TEXT) : (Clay_Color){0}, .cornerRadius = CLAY_CORNER_RADIUS(radius + 2.0f)}) {
			b.ring = 0;
			ui_button(b);
		}
		return;
	}
	CLAY(face) {
		if (b.label != NULL) CLAY_TEXT(clay_str(b.label), CLAY_TEXT_CONFIG({.textColor = CC(b.ink ? b.ink : LIB_ON_ACCENT),
			.fontSize = b.font, .wrapMode = b.wrap}));
	}
}

/* Choices side by side, the chosen one in the accent colour: each a button with the id
   (id, first + its index). */
void ui_segmented(Clay_String id, uint32_t first, const char *const *labels, int count, int chosen, float height,
	float radius, uint16_t font)
{
	CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childGap = 4}}) {
		for (int v = 0; v < count; ++v) {
			int on = v == chosen;
			ui_button((UiButton){.id = CLAY_SIDI(id, first + (uint32_t)v), .label = labels[v], .height = height, .radius = radius,
				.fill = on ? LIB_ACCENT : UI_CHIP, .ink = on ? LIB_ON_ACCENT : LIB_TEXT, .font = font, .wrap = CLAY_TEXT_WRAP_NONE});
		}
	}
}

/* A slider's track, filled to `fraction` (0 to 1); its knob is drawn after the layout
   (ui_knob), Clay having no circles. */
void ui_slider_track(Clay_ElementId id, float fraction)
{
	CLAY({.id = id, .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(5)}},
		.backgroundColor = CC(UI_TRACK), .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_PERCENT(fraction), CLAY_SIZING_GROW(0)}},
			.backgroundColor = CC(LIB_ACCENT), .cornerRadius = CLAY_CORNER_RADIUS(2.5f)}) {}
	}
}

/* A slider's round knob of radius r at (x, mid), with a glow round it when focused. */
void ui_knob(float x, float mid, float r, int focused, float z)
{
	if (focused) round_rect(x - r - 3.0f, mid - r - 3.0f, 2.0f * r + 6.0f, 2.0f * r + 6.0f, r + 3.0f, UI_ACCENT_HALO, z);
	round_rect(x - r, mid - r, 2.0f * r, 2.0f * r, r, LIB_TEXT, z + 0.001f);
}

/* An on / off switch: a pill with its knob left (off) or right (on). */
void ui_switch(Clay_ElementId id, int on)
{
	CLAY({.id = id, .layout = {.sizing = {CLAY_SIZING_FIXED(38), CLAY_SIZING_FIXED(22)},
		.padding = CLAY_PADDING_ALL(3), .childAlignment = {.x = on ? CLAY_ALIGN_X_RIGHT : CLAY_ALIGN_X_LEFT}},
		.backgroundColor = CC(on ? LIB_ACCENT : UI_TRACK), .cornerRadius = CLAY_CORNER_RADIUS(11)}) {
		CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(16), CLAY_SIZING_FIXED(16)}},
			.backgroundColor = CC(LIB_TEXT), .cornerRadius = CLAY_CORNER_RADIUS(8)}) {}
	}
}

/* A page with a heading and a foot that stay, and content that scrolls between them (Options,
   Saves, Backlog, Endings). The chrome is laid out first to find the band between (ui_band),
   then the content at y = 0, which is moved down to the band less its scroll and drawn; then
   the chrome is laid out again (a layout's commands last only until the next one) and drawn
   over it. The callbacks say what a screen adds at each step. */
void ui_scroll_screen(UiScroll *s)
{
	clay_setup(s->width, s->height);
	if (!clay_ready) return;
	Clay_BeginLayout();
	s->chrome(s);
	Clay_EndLayout();
	Clay_ElementData band = Clay_GetElementData(CLAY_ID("ui_band"));
	s->band = band.found ? band.boundingBox : (Clay_BoundingBox){0, 0, s->width, s->height};
	s->top = s->band.y;
	s->bottom = s->band.y + s->band.height;
	if (s->whole) Clay_SetCullingEnabled(false);   /* taller than the screen: all of it, moved after */
	Clay_BeginLayout();
	s->content(s);
	Clay_RenderCommandArray content = Clay_EndLayout();
	if (s->whole) Clay_SetCullingEnabled(true);
	if (s->placed) s->placed(s);
	s->dy = s->top - s->scroll;
	for (int32_t i = 0; i < content.length; ++i) Clay_RenderCommandArray_Get(&content, i)->boundingBox.y += s->dy;
	rect(0, 0, s->width, s->height, LIB_BG, s->bg_z);   /* (one picture: over the scene's pictures) */
	clay_draw(content, s->z_box, s->z_text);
	if (s->drawn) s->drawn(s);
	Clay_BeginLayout();
	s->chrome(s);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	clay_draw(chrome, s->chrome_z_box, s->chrome_z_text);
	if (s->chrome_drawn) s->chrome_drawn(s);
}

/* A question or a short menu on one picture (TV, the PC's window), laid out with Clay: a card
   over the dimmed scene with a heading, a line of text, the choices as buttons (the cursor's
   in the accent colour; the mouse answers them, hot_rows) and a hint. */
static Clay_BoundingBox choice_box[12];   /* the card's buttons as last drawn (taps) */
static int choice_box_count;

/* The card itself: on one picture's main screen (lower 0: over the dimmed scene, the mouse
   moves *cursor) or a phone's tall lower page (lower 1: wider, bigger buttons for fingers).
   shown: the highlighted choice. */
void clay_choice_card(int lower, const char *title, const char *text, const char *const *labels, int count,
	int shown, int *cursor, const char *hint)
{
	const float W = lower ? BOTTOM_W : TOP_W, H = lower ? lower_h() : TOP_H;
	const Clay_Color card = CC(UI_SHEET), item = CC(LIB_CARD), fg = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT);
	const int compact = !lower && count > 4;   /* many choices on 240 lines: smaller and closer */
	const float button_h = lower ? 46.0f : compact ? 20.0f : 26.0f;
	const float zb = lower ? Z_BOX : Z_OVERLAY, zt = lower ? Z_TEXT : Z_OVERLAY_TEXT;
	if (lower) rect(0, 0, W, H, LIB_BG, Z_BG + 0.02f);
	else rect(0, 0, W, H, UI_BG_A(200), Z_OVERLAY - 0.02f);
	choice_box_count = 0;
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = {LIB_PAD, LIB_PAD, 0, 0},
		.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}}}) {
		CLAY({.layout = {.sizing = {lower ? CLAY_SIZING_GROW(0) : CLAY_SIZING_FIXED(W * 0.62f), CLAY_SIZING_FIT(0)},
			.padding = {16, 16, compact ? 10 : 16, compact ? 8 : 14}, .childGap = lower ? 10 : compact ? 4 : 7,
			.layoutDirection = CLAY_TOP_TO_BOTTOM}, .backgroundColor = card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_SHEET)}) {
			if (title != NULL && title[0]) CLAY_TEXT(clay_str(title), CLAY_TEXT_CONFIG({.textColor = fg, .fontSize = lower ? 22 : 18, .fontId = 1}));
			if (text != NULL && text[0]) CLAY_TEXT(clay_str(text), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = lower ? 14 : 12}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(lower ? 4 : 2)}}}) {}
			for (int i = 0; i < count; ++i) {
				int on = i == shown;
				CLAY({.id = CLAY_IDI("dchoice", i), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(button_h)},
					.padding = {14, 14, 0, 0}, .childAlignment = {lower ? CLAY_ALIGN_X_CENTER : CLAY_ALIGN_X_LEFT, CLAY_ALIGN_Y_CENTER}},
					.backgroundColor = on ? accent : item, .cornerRadius = CLAY_CORNER_RADIUS(button_h / 2.0f)}) {
					CLAY_TEXT(clay_str(labels[i]), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : fg, .fontSize = lower ? 16 : compact ? 11 : 13,
						.wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			}
			if (hint != NULL && hint[0]) CLAY_TEXT(clay_str(hint), CLAY_TEXT_CONFIG({.textColor = notice[0] ? accent : dim, .fontSize = 10}));
		}
	}
	Clay_RenderCommandArray commands = Clay_EndLayout();
	clay_draw(commands, zb, zt);
	for (int i = 0; i < count && i < (int)(sizeof(choice_box) / sizeof(choice_box[0])); ++i) {
		Clay_ElementData data = Clay_GetElementData(CLAY_IDI("dchoice", i));
		choice_box[i] = data.found ? data.boundingBox : (Clay_BoundingBox){0};
		choice_box_count = i + 1;
		if (!lower && cursor != NULL && data.found) hot_add(data.boundingBox.x, data.boundingBox.y, data.boundingBox.width, data.boundingBox.height, cursor, i);
	}
}

/* The card on one picture's main screen. */
void clay_choice_panel(const char *title, const char *text, const char *const *labels, int count, int *cursor, const char *hint)
{
	clay_choice_card(0, title, text, labels, count, *cursor, cursor, hint);
}

/* Which of the card's buttons a tap is on, or -1. */
int choice_hit(const touchPosition *touch)
{
	for (int i = 0; i < choice_box_count; ++i) {
		Clay_BoundingBox b = choice_box[i];
		if (touch->px >= b.x && touch->py >= b.y && touch->px < b.x + b.width && touch->py < b.y + b.height) return i;
	}
	return -1;
}
