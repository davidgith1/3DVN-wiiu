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
		/* no culling: screens scroll their content themselves (moving Clay's boxes after the
		   layout), so what Clay thinks is off screen may be in view: rows lost their text */
		Clay_SetCullingEnabled(false);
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
