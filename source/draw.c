/* Drawing helpers: colours, boxes, pictures, and text (wrapped, revealed, shadowed). */

#include "app.h"

/* ---------- drawing ---------- */

const u32 COLOR_ACCENT = UI_ACCENT;  /* Ocean slate cyan (ui_style.h, as LIB_* there) */

u32 rgb_color(unsigned rgb, u8 alpha)
{
	return C2D_Color32((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, alpha);
}

/* The game's own colours (game.3vc): its text box, choices and backdrops keep them. */
u32 game_accent(void)
{
	return config.has_accent ? rgb_color(config.accent, 255) : COLOR_ACCENT;
}

u32 game_panel(u8 alpha)
{
	return config.has_panel ? rgb_color(config.panel, alpha) : UI_BG_A(alpha);
}

u32 game_text(void)
{
	return config.has_text ? rgb_color(config.text, 255) : UI_TEXT;
}

/* 3DVN's own screens (menus, saves, options, backlog, guide, sync...): Ocean slate in every
   game, so they look and read the same everywhere. */
u32 theme_accent(void)
{
	return COLOR_ACCENT;
}

u32 theme_panel(u8 alpha)
{
	return UI_BG_A(alpha);
}

/* Buttons and list rows on the bottom screen. */
u32 theme_item(void)
{
	return UI_ITEM;
}

u32 theme_text(void)
{
	return UI_TEXT;
}

u32 theme_dark_text(void)
{
	return UI_ON_ACCENT;
}

void rect(float x, float y, float w, float h, u32 color, float z)
{
	C2D_DrawRectangle(x, y, z, w, h, color, color, color, color);
}

/* An opaque colour lightened towards white by amount / 255 (a tint without layering). */
u32 lighten(u32 color, int amount)
{
	u32 out = color & 0xFF000000u;
	for (int shift = 0; shift < 24; shift += 8) {
		int c = (int)((color >> shift) & 0xFF);
		out |= (u32)(c + (255 - c) * amount / 255) << shift;
	}
	return out;
}

/* A rectangle with rounded corners (radius r; quarter circles of up to 8 triangles each). */
void round_rect(float x, float y, float w, float h, float r, u32 color, float z)
{
	if (r > w / 2.0f) r = w / 2.0f;
	if (r > h / 2.0f) r = h / 2.0f;
	if (r < 1.0f) {
		rect(x, y, w, h, color, z);
		return;
	}
	/* opaque: overlapping a little hides seams; see-through: an overlap would show darker */
	float overlap = (color >> 24) == 0xFF ? 1.0f : 0.0f;
	rect(x + r - overlap, y, w - 2.0f * r + 2.0f * overlap, h, color, z);
	if (h > 2.0f * r) {
		rect(x, y + r - overlap, r, h - 2.0f * r + 2.0f * overlap, color, z);
		rect(x + w - r, y + r - overlap, r, h - 2.0f * r + 2.0f * overlap, color, z);
	}
	/* the corners as fans of (up to) 8 triangles, and round the whole outline a band one screen pixel
	   wide that fades from the colour to transparent (fringe anti-aliasing, as NanoVG does):
	   smooth edges at any scale without textures or shaders */
#ifdef VN_SDL
	const float f = vn_logical_per_pixel();
#else
	const float f = 1.0f;
#endif
	const u32 clear = color & 0x00FFFFFFu;
	static const float cs[9] = {1.0f, 0.98079f, 0.92388f, 0.83147f, 0.70711f, 0.55557f, 0.38268f, 0.19509f, 0.0f};
	const float cx[4] = {x + r, x + w - r, x + w - r, x + r}, cy[4] = {y + r, y + r, y + h - r, y + h - r};
	const float sx[4] = {-1, 1, 1, -1}, sy[4] = {-1, -1, 1, 1};
	const float ro = r + f;
	/* fewer, longer sides for small corners (a few screen pixels: 8 sides look no rounder
	   than 4, and on the PSP every triangle costs: the quick menu is ~30 boxes) */
	const float pixels = r / f;
	const int step = pixels <= 3.0f ? 4 : pixels <= 10.0f ? 2 : 1;
	for (int c = 0; c < 4; ++c) {
		for (int k = 0; k < 8; k += step) {
			float ax = sx[c] * cs[k], ay = sy[c] * cs[8 - k], bx = sx[c] * cs[k + step], by = sy[c] * cs[8 - k - step];
			C2D_DrawTriangle(cx[c], cy[c], color, cx[c] + ax * r, cy[c] + ay * r, color, cx[c] + bx * r, cy[c] + by * r, color, z);
			C2D_DrawTriangle(cx[c] + ax * r, cy[c] + ay * r, color, cx[c] + ax * ro, cy[c] + ay * ro, clear,
				cx[c] + bx * ro, cy[c] + by * ro, clear, z);
			C2D_DrawTriangle(cx[c] + ax * r, cy[c] + ay * r, color, cx[c] + bx * ro, cy[c] + by * ro, clear,
				cx[c] + bx * r, cy[c] + by * r, color, z);
		}
	}
	/* the straight edges' bands */
	const float x0 = x + r, x1 = x + w - r, y0 = y + r, y1 = y + h - r;
	if (x1 > x0) {
		C2D_DrawTriangle(x0, y, color, x1, y, color, x1, y - f, clear, z);
		C2D_DrawTriangle(x0, y, color, x1, y - f, clear, x0, y - f, clear, z);
		C2D_DrawTriangle(x0, y + h, color, x1, y + h, color, x1, y + h + f, clear, z);
		C2D_DrawTriangle(x0, y + h, color, x1, y + h + f, clear, x0, y + h + f, clear, z);
	}
	if (y1 > y0) {
		C2D_DrawTriangle(x, y0, color, x, y1, color, x - f, y1, clear, z);
		C2D_DrawTriangle(x, y0, color, x - f, y1, clear, x - f, y0, clear, z);
		C2D_DrawTriangle(x + w, y0, color, x + w, y1, color, x + w + f, y1, clear, z);
		C2D_DrawTriangle(x + w, y0, color, x + w + f, y1, clear, x + w + f, y0, clear, z);
	}
}

static void cam_apply(float *x, float *y, float width, float height, float *scale)
{
	*scale = cam_zoom;
	*x = 200.0f + (*x - 200.0f) * cam_zoom + cam_pan_x;
	*y = 120.0f + (*y - 120.0f) * cam_zoom + cam_pan_y;
	(void)width; (void)height;
}

void draw_picture_z(const Picture *picture, float x, float y, float alpha, float z)
{
	float scale;
	y += cur_hop;
	cam_apply(&x, &y, (float)picture->width, (float)picture->height, &scale);
	C2D_ImageTint camtint;
	C2D_AlphaImageTint(&camtint, alpha);
	C2D_DrawImageAt(picture->image, x + fx_x, y + fx_y, z, &camtint, scale, scale);
}

void draw_picture(const Picture *picture, float x, float y, float alpha)
{
	draw_picture_z(picture, x, y, alpha, Z_SPRITE);
}

void draw_bg_layer(const char *name, float alpha, float z, const float *view)
{
	if (name[0] == '\0') {
		return;
	}
	Picture *picture = get_picture("bg", name);
	if (picture != NULL) {
		draw_bg_picture(picture, alpha, z, view);
		return;
	}
	u32 shade = strcmp(name, "white") == 0 ? 255 : strcmp(name, "black") == 0 ? 0 : 70;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32((u8)shade, (u8)shade, (u8)shade, (u8)(alpha * 255)), z);
}

/* A background picture centred, through the background's view (camera bg) and the camera. */
void draw_bg_picture(Picture *picture, float alpha, float z, const float *view)
{
	{
		float x = (TOP_W - (float)picture->width) / 2.0f;
		float y = (TOP_H - (float)picture->height) / 2.0f;
		C2D_ImageTint tint;
		C2D_AlphaImageTint(&tint, alpha);
		float scale, zoom = 1.0f;
		if (view != NULL && view[2] > 1.0f && view[3] > 1.0f) {
			/* camera bg: the rectangle view (scene units about 200,120) fills the screen */
			zoom = TOP_H / view[3];
			float mid = TOP_W / 2.0f, cx = view[0] + view[2] / 2.0f + (mid - 200.0f), cy = view[1] + view[3] / 2.0f;
			x = mid + (x - cx) * zoom;
			y = TOP_H / 2.0f + (y - cy) * zoom;
		}
		cam_apply(&x, &y, (float)picture->width, (float)picture->height, &scale);
		scale *= zoom;
		C2D_DrawImageAt(picture->image, x + fx_x, y + fx_y, z, &tint, scale, scale);
	}
}

Picture *ui_image(int which)
{
	/* 3DVN's own buttons and rows look the same in every game (rounded, in the game's colours):
	   a game's button images are not used for them */
	if (which == IMG_ITEM || which == IMG_ITEM_SEL) return NULL;
	return config.images[which][0] != '\0' ? get_picture("ui", config.images[which]) : NULL;
}

/* The game's image stretched over the rectangle, or the flat color if it has none. */
void draw_panel(int image, float x, float y, float w, float h, u32 color, float z)
{
	Picture *picture = ui_image(image);
	if (picture != NULL) {
		C2D_DrawImageAt(picture->image, x, y, z, NULL, w / (float)picture->width, h / (float)picture->height);
	} else if (w < TOP_W - 1.0f || h < 200.0f) {   /* buttons, rows, boxes: rounded */
		round_rect(x, y, w, h, h < 40.0f ? UI_RADIUS_SMALL : UI_RADIUS, color, z);
	} else {   /* a whole screen's backdrop */
		rect(x, y, w, h, color, z);
	}
}

/* A heading: the line drawn twice, a little apart (the font has one weight: a bold look). */
void draw_heading(const char *text, float x, float y, float scale, u32 color, float z, float max_width)
{
	draw_line(text, x, y, scale, color, z, max_width);
	draw_line(text, x + 0.45f + 0.35f * scale, y, scale, color, z + 0.0001f, max_width);
}

/* A label centred in a box (buttons): across, and down on the line's height. */
void draw_centered(const char *text, float x, float y, float w, float h, float scale, u32 color, float z)
{
	if (text[0] == '\0') return;
	C2D_Text parsed;
	float width, height;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextGetDimensions(&parsed, scale, scale, &width, &height);
	float room = w - 16.0f;
	if (width > room && room > 0.0f) {
		scale *= room / width;
		width = room;
	}
	draw_line(text, x + (w - width) / 2.0f, y + (h - 30.0f * scale) / 2.0f, scale, color, z, room);
}

/* The first `visible` bytes of `full`, with a line break wherever the whole text wraps, so a
   word being typed out does not start at the end of one line and jump to the next once it no
   longer fits. Lines are measured with 2 px to spare so the renderer keeps these breaks. */

/* For draw_text_reveal: how many characters of the text each line break of the last
   reveal_with_breaks replaced (a space or a '\n'; none between Japanese characters). */
static unsigned char reveal_break_chars[64];

void reveal_with_breaks(const char *full, size_t visible, float width, float scale,
	char *out, size_t size)
{
	/* The layout of a line does not change while it is typed out: measure it once
	   (measuring is slow on Wii U, and this runs every frame). */
	static unsigned short starts[64], ends[64];
	static char cached_text[GS_TEXT_LEN];
	static float cached_width = -1.0f, cached_scale;
	static int count;
	if (cached_width != width || cached_scale != scale || strncmp(cached_text, full, sizeof(cached_text))) {
		float previous_scale = measure_scale;
		measure_scale = scale;
		count = wrap_text_lines(full, width - 2.0f, measure_text, NULL, starts, ends, 64);
		measure_scale = previous_scale;
		snprintf(cached_text, sizeof(cached_text), "%s", full);
		cached_width = width;
		cached_scale = scale;
	}
	size_t used = 0;
	if (count <= 0 || count >= 64) {   /* fall back to the plain prefix */
		memset(reveal_break_chars, 1, sizeof(reveal_break_chars));   /* its own '\n's */
		used = visible < size - 1 ? visible : size - 1;
		memcpy(out, full, used);
		out[used] = '\0';
		return;
	}
	for (int i = 0; i < count && starts[i] < visible; ++i) {
		if (i > 0) {
			unsigned replaced = 0;
			for (size_t b = ends[i - 1]; b < starts[i]; ++b) replaced += ((unsigned char)full[b] & 0xC0) != 0x80;
			reveal_break_chars[i - 1] = (unsigned char)(replaced < 255 ? replaced : 255);
		}
		if (i > 0 && used + 1 < size) out[used++] = '\n';
		size_t end = ends[i] < visible ? ends[i] : visible;
		size_t n = end > starts[i] ? end - starts[i] : 0;
		if (used + n >= size) n = size - 1 - used;
		memcpy(out + used, full + starts[i], n);
		used += n;
	}
	out[used] = '\0';
}

/* game.3vc text_shadow: dialogue and names in the box get a soft dark shadow (as the KID
   engine's), drawn first, about one original 800x600 pixel down and right. */
int text_shadow;
static float pending_clip;   /* draw_text_reveal: the clip for the next draw_line (both copies) */
#define SHADOW_OFFSET 0.5f

static u32 shadow_color(u32 color)
{
	return C2D_Color32(0, 0, 0, (u8)((float)(color >> 24) * 0.7f));
}

void draw_wrapped(const char *text, float x, float y, float width, float scale, u32 color, float z)
{
	if (text[0] == '\0') {
		return;
	}
	C2D_Text parsed;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextOptimize(&parsed);
	if (text_shadow) {
		C2D_DrawText(&parsed, C2D_WithColor | C2D_WordWrap, x + SHADOW_OFFSET, y + SHADOW_OFFSET, z - 0.001f,
			scale, scale, shadow_color(color), width);
	}
	C2D_DrawText(&parsed, C2D_WithColor | C2D_WordWrap, x, y, z, scale, scale, color, width);
}

/* Shrinks the text if needed so it fits on one line. */
void draw_line(const char *text, float x, float y, float scale, u32 color, float z, float max_width)
{
	if (text[0] == '\0') {
		return;
	}
	C2D_Text parsed;
	float width, height;
	C2D_TextFontParse(&parsed, font, text_buf, text);
	C2D_TextOptimize(&parsed);
	C2D_TextGetDimensions(&parsed, scale, scale, &width, &height);
	if (max_width > 0.0f && width > max_width) {
		scale *= max_width / width;
	}
	float clip = pending_clip;
	pending_clip = 0.0f;
	if (text_shadow) {
#ifdef VN_SDL
		if (clip > 0.0f) vn_clip_next_text(clip);
#endif
		C2D_DrawText(&parsed, C2D_WithColor, x + SHADOW_OFFSET, y + SHADOW_OFFSET, z - 0.001f, scale, scale,
			shadow_color(color));
	}
#ifdef VN_SDL
	if (clip > 0.0f) vn_clip_next_text(clip);
#else
	(void)clip;
#endif
	C2D_DrawText(&parsed, C2D_WithColor, x, y, z, scale, scale, color);
}

/* Largest scale (at most `scale`, at least 60% of it) at which the whole text wraps
   into `height` pixels, so long lines never run off the bottom of the text box. */
float fit_text_scale(const char *text, float width, float height, float scale)
{
	static unsigned short starts[GS_TEXT_LEN], ends[GS_TEXT_LEN];
	static char cached_text[GS_TEXT_LEN];
	static float cached_width, cached_height, cached_scale, cached_result;
	if (cached_width == width && cached_height == height && cached_scale == scale
		&& !strncmp(cached_text, text, sizeof(cached_text))) {
		return cached_result;
	}
	float previous_scale = measure_scale;
	float fitted = scale;
	int fits = 0;
	for (int step = 0; step < 10; ++step) {
		measure_scale = fitted;
		int count = wrap_text_lines(text, width, measure_text, NULL, starts, ends, GS_TEXT_LEN);
		C2D_Text metric;
		float line_height;
		C2D_TextBufClear(measure_buf);
		C2D_TextFontParse(&metric, font, measure_buf, "Ag");
		C2D_TextGetDimensions(&metric, fitted, fitted, NULL, &line_height);
		fits = count * line_height <= height;
		if (fits || fitted <= scale * 0.6f) {
			break;
		}
		fitted = fmaxf(scale * 0.6f, fitted * 0.94f);
	}
	measure_scale = previous_scale;
	if (fitted < scale || !fits) {
		TEST_LOG("%s %.0f%% %.70s", fits ? "FIT" : "OVERFLOW", fitted / scale * 100.0f, text);
	}
	snprintf(cached_text, sizeof(cached_text), "%s", text);
	cached_width = width;
	cached_height = height;
	cached_scale = scale;
	cached_result = fitted;
	return fitted;
}

#ifdef VN_SDL
/* Draws dialogue whose lines are already broken ('\n'), line by line, revealing `reveal`
   characters: whole lines as they are, the line being typed clipped at a width that grows
   smoothly through each character (the renderer fades its edge). Each line's text stays
   the same while it types, so it is rendered once instead of every frame. */
void draw_text_reveal(const char *text, float x, float y, float scale, u32 color, float reveal)
{
	float previous_scale = measure_scale;
	measure_scale = scale;
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	int row = 0;
	for (const char *start = text; *start != '\0' && reveal > 0.0f; ++row) {
		const char *end = strchr(start, '\n');
		size_t length = end != NULL ? (size_t)(end - start) : strlen(start);
		if (length >= GS_TEXT_LEN) length = GS_TEXT_LEN - 1;
		size_t chars = 0;
		for (size_t b = 0; b < length; ++b) chars += ((unsigned char)start[b] & 0xC0) != 0x80;
		char line[GS_TEXT_LEN];
		memcpy(line, start, length);
		line[length] = '\0';
		if (reveal < (float)chars) {
			size_t whole = (size_t)reveal;
			size_t at = utf8_prefix(line, whole), next = utf8_prefix(line, whole + 1);
			float left = measure_text(line, at, NULL), right = measure_text(line, next, NULL);
			float clip = left + (right - left) * (reveal - (float)whole);
			if (clip > 0.0f) {
				pending_clip = clip;   /* draw_line clips the text and its shadow */
				draw_line(line, x, y + (float)row * line_height, scale, color, Z_TEXT, 0.0f);
			}
			break;
		}
		draw_line(line, x, y + (float)row * line_height, scale, color, Z_TEXT, 0.0f);
		/* the line break stands for what it replaced: a space, a '\n', or nothing (CJK) */
		reveal -= (float)chars + (row < 64 ? (float)reveal_break_chars[row] : 1.0f);
		if (end == NULL) break;
		start = end + 1;
	}
	measure_scale = previous_scale;
}
#endif

/* A straight stroke `thickness` wide (two triangles). */
void draw_stroke(float x0, float y0, float x1, float y1, float thickness, u32 color, float z)
{
	float dx = x1 - x0, dy = y1 - y0, length = sqrtf(dx * dx + dy * dy);
	if (length <= 0.0f) return;
	float nx = -dy / length * thickness * 0.5f, ny = dx / length * thickness * 0.5f;
	C2D_DrawTriangle(x0 + nx, y0 + ny, color, x1 + nx, y1 + ny, color, x1 - nx, y1 - ny, color, z);
	C2D_DrawTriangle(x0 + nx, y0 + ny, color, x1 - nx, y1 - ny, color, x0 - nx, y0 - ny, color, z);
}
