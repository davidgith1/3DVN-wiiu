/*
 * PSP text in the system's own fonts (flash0:/font/ltn*.pgf, the fonts of the PSP's menus,
 * drawn for its screen), through intraFont. Only intraFont's glyph decoding is used: each
 * glyph's bitmap is copied from intraFont's cache texture into an SDL surface, so text goes
 * through the same text cache and draw queue as everywhere else (sdl_compat.c), and nothing
 * else on the GPU changes.
 *
 * Sizes: the PSP fonts come in two pixel sizes (ltn0-7, capitals 15 px, and the smaller
 * ltn8-15, 11 px). A size near one of them is drawn at that size, unscaled (what makes them
 * sharp; the box's text is a little larger than with TrueType); others are scaled. Measuring uses the same glyphs, so wrapping matches drawing.
 * Text with a character the fonts lack (symbols, Japanese) is left to the TrueType path.
 */
#ifdef __PSP__
#include <SDL.h>
#include <intraFont.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "psp_pgf.h"

/* intraFont internals (exported, not in intraFont.h) */
unsigned short intraFontGetID(intraFont *font, cccUCS2 ucs);
int intraFontGetBMP(intraFont *font, unsigned short id, unsigned char glyphtype);
void vn_log(const char *format, ...);
#ifdef VN_DEBUG
#define vn_debug(...) vn_log(__VA_ARGS__)
#else
#define vn_debug(...) ((void)0)
#endif

enum { STYLE_REGULAR, STYLE_ITALIC, STYLES };
enum { SIZE_LARGE, SIZE_SMALL, SIZES };
static intraFont *fonts[SIZES][STYLES];
static float cap_height[SIZES];   /* pixels of 'H' at the font's own size */
static int ascent[SIZES], descent[SIZES];
static int ready = -1;
/* The PSP's button symbols, which the Latin fonts lack, are drawn here (the Japanese font
   that has them is megabytes: too much for the 24 MB that keeps "Pause Game" possible). */
static int is_symbol(unsigned code)
{
	return code == 0x25CB || code == 0x00D7 || code == 0x25B3 || code == 0x25A1;   /* circle x triangle square */
}

static const char *const files[SIZES][STYLES] = {
	{"ltn0.pgf", "ltn2.pgf"},    /* sans, sans italic */
	{"ltn8.pgf", "ltn10.pgf"},   /* the same, small */
};

/* The PSP's own font, or one in pgf/ next to the app (other PGF fonts can go there; PPSSPP's
   headless runner also refuses the library's flash0: reads). */
static intraFont *load_font(const char *name, unsigned cache)
{
	static const char *const folders[] = {"flash0:/font/", "pgf/"};
	for (int i = 0; i < 2; ++i) {
		char path[64];
		snprintf(path, sizeof(path), "%s%s", folders[i], name);
		intraFont *font = intraFontLoad(path, cache | INTRAFONT_STRING_UTF8);
		if (font != NULL) return font;
	}
	return NULL;
}

static const Glyph *glyph_of(intraFont *font, unsigned code, unsigned short *id_out)
{
	if (font == NULL || code == 0 || code > 0xFFFF) return NULL;
	unsigned short id = intraFontGetID(font, (cccUCS2)code);
	if (id >= font->n_chars) return NULL;
	if (id_out != NULL) *id_out = id;
	return &font->glyph[id];
}

typedef struct {
	intraFont *font;
	unsigned short id;
	const Glyph *glyph;
	float scale;
} Resolved;
static int resolve(unsigned code, int size, int italic, float scale, Resolved *out);

int pgf_init(void)
{
	if (ready >= 0) return ready;
	ready = 0;
	intraFontInit();
	for (int size = 0; size < SIZES; ++size) {
		for (int style = 0; style < STYLES; ++style) {
			fonts[size][style] = load_font(files[size][style], INTRAFONT_CACHE_LARGE);
		}
		if (fonts[size][STYLE_REGULAR] == NULL) {
			vn_log("pgf: %s not found", files[size][STYLE_REGULAR]);
			continue;
		}
		const Glyph *h = glyph_of(fonts[size][STYLE_REGULAR], 'H', NULL);
		cap_height[size] = h != NULL && h->height > 0 ? (float)h->height : 0.0f;
		int up = 0, down = 0;
		for (const char *c = "HdlbkfAEgjpqy([|"; *c; ++c) {
			const Glyph *g = glyph_of(fonts[size][STYLE_REGULAR], (unsigned char)*c, NULL);
			if (g == NULL) continue;
			if (g->top > up) up = g->top;
			if (g->height - g->top > down) down = g->height - g->top;
		}
		ascent[size] = up;
		descent[size] = down;
		vn_debug("pgf: %s: %u chars, H %.0f px, ascent %d, descent %d, texture %ux%u", files[size][STYLE_REGULAR],
			fonts[size][STYLE_REGULAR]->n_chars, cap_height[size], up, down,
			fonts[size][STYLE_REGULAR]->texWidth, fonts[size][STYLE_REGULAR]->texHeight);
	}
	ready = cap_height[SIZE_LARGE] > 0.0f;
	return ready;
}

/* The font size and glyph scale for a TrueType size of `pixels` (its em; a cap height of
   about 0.72 em). Near one of the PSP fonts' own sizes (-25% to +30%): that size, unscaled. */
static void pick(int pixels, int *size, float *scale)
{
	float want = 0.72f * (float)pixels;
	int best = SIZE_LARGE;
	if (cap_height[SIZE_SMALL] > 0.0f
		&& fabsf(want - cap_height[SIZE_SMALL]) < fabsf(want - cap_height[SIZE_LARGE])) {
		best = SIZE_SMALL;
	}
	float s = want / cap_height[best];
	if (s > 0.75f && s < 1.3f) s = 1.0f;   /* scaled, these fonts lose what makes them sharp */
	*size = best;
	*scale = s;
}

static unsigned next_code(const char **p)
{
	const unsigned char *s = (const unsigned char *)*p;
	unsigned c = s[0];
	int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
	if (extra) c &= 0x3F >> extra;
	++s;
	while (extra-- > 0 && (*s & 0xC0) == 0x80) c = (c << 6) | (*s++ & 0x3F);
	*p = (const char *)s;
	return c;
}

int pgf_supports(const char *text)
{
	if (pgf_init() <= 0) return 0;
	for (const char *p = text; *p;) {
		unsigned c = next_code(&p);
		if (c == '\n' || c == '\r' || c == VN_PGF_ITALIC_ON || c == VN_PGF_ITALIC_OFF) continue;
		Resolved r;
		if (!is_symbol(c) && !resolve(c, SIZE_LARGE, 0, 1.0f, &r)) return 0;
	}
	return 1;
}

static intraFont *font_for(int size, int italic)
{
	intraFont *font = fonts[size][italic ? STYLE_ITALIC : STYLE_REGULAR];
	return font != NULL ? font : fonts[size][STYLE_REGULAR];
}

/* A character's glyph: from the Latin font, else from the Japanese one (scaled to match). */
static int resolve(unsigned code, int size, int italic, float scale, Resolved *out)
{
	out->font = font_for(size, italic);
	out->glyph = glyph_of(out->font, code, &out->id);
	out->scale = scale;
	return out->glyph != NULL;
}

/* Advance of text[0..length) in pixels (italic markers switch style, '\n' ends nothing). */
static float advance_of(const char *text, size_t length, int size, float scale, int *italic)
{
	float x = 0.0f;
	const char *p = text, *end = text + length;
	while (p < end) {
		unsigned c = next_code(&p);
		if (c == VN_PGF_ITALIC_ON) { *italic = 1; continue; }
		if (c == VN_PGF_ITALIC_OFF) { *italic = 0; continue; }
		Resolved r;
		if (is_symbol(c)) x += cap_height[size] * scale * 1.25f;
		else if (resolve(c, size, *italic, scale, &r)) x += (float)r.glyph->advance * 0.25f * r.scale;
	}
	return x;
}

float pgf_measure(const char *text, size_t length, int pixels)
{
	if (pgf_init() <= 0) return 0.0f;
	int size, italic = 0;
	float scale;
	pick(pixels, &size, &scale);
	return advance_of(text, length, size, scale, &italic);
}

int pgf_line_skip(int pixels)
{
	if (pgf_init() <= 0) return pixels;
	int size;
	float scale;
	pick(pixels, &size, &scale);
	return (int)ceilf((float)(ascent[size] + descent[size]) * scale) + 1;
}

/* One glyph's 4-bit bitmap from intraFont's cache texture, added (max) into the white RGBA
   surface with its pen at (x, baseline). */
static void put_glyph(SDL_Surface *surface, intraFont *font, unsigned short id, float x, int baseline, float scale)
{
	Glyph *g = &font->glyph[id];
	if (!(g->flags & PGF_CACHED) && intraFontGetBMP(font, id, PGF_CHARGLYPH) == 0) return;
	if (g->width == 0 || g->height == 0) return;
	const unsigned char *tex = font->texture;
	unsigned pitch = font->texWidth;   /* in pixels, two per byte */
	Uint8 *pixels = surface->pixels;
	int w = (int)ceilf((float)g->width * scale), h = (int)ceilf((float)g->height * scale);
	int left = (int)lroundf(x + (float)g->left * scale), top = baseline - (int)lroundf((float)g->top * scale);
	for (int dy = 0; dy < h; ++dy) {
		int y = top + dy;
		if (y < 0 || y >= surface->h) continue;
		for (int dx = 0; dx < w; ++dx) {
			int px = left + dx;
			if (px < 0 || px >= surface->w) continue;
			float a;
			if (scale == 1.0f) {
				unsigned sx = g->x + (unsigned)dx, sy = g->y + (unsigned)dy;
				unsigned byte = tex[(sx + sy * pitch) >> 1];
				a = (float)((sx & 1) ? byte >> 4 : byte & 15) / 15.0f;
			} else {   /* bilinear from the glyph's own pixels */
				float fx = ((float)dx + 0.5f) / scale - 0.5f, fy = ((float)dy + 0.5f) / scale - 0.5f;
				int x0 = (int)floorf(fx), y0 = (int)floorf(fy);
				float tx = fx - (float)x0, ty = fy - (float)y0;
				a = 0.0f;
				for (int k = 0; k < 4; ++k) {
					int sx = x0 + (k & 1), sy = y0 + (k >> 1);
					if (sx < 0 || sy < 0 || sx >= g->width || sy >= g->height) continue;
					unsigned ux = g->x + (unsigned)sx, uy = g->y + (unsigned)sy;
					unsigned byte = tex[(ux + uy * pitch) >> 1];
					float v = (float)((ux & 1) ? byte >> 4 : byte & 15) / 15.0f;
					a += v * ((k & 1) ? tx : 1.0f - tx) * ((k >> 1) ? ty : 1.0f - ty);
				}
			}
			Uint8 *out = pixels + y * surface->pitch + px * 4 + 3;   /* RGBA32: alpha last */
			Uint8 value = (Uint8)lroundf(a * 255.0f);
			if (value > *out) *out = value;
		}
	}
}

/* Distance from (px, py) to the segment a-b. */
static float segment_distance(float px, float py, float ax, float ay, float bx, float by)
{
	float dx = bx - ax, dy = by - ay, t = ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy);
	if (t < 0.0f) t = 0.0f;
	if (t > 1.0f) t = 1.0f;
	float ex = ax + t * dx - px, ey = ay + t * dy - py;
	return sqrtf(ex * ex + ey * ey);
}

/* A button symbol `side` pixels square, sitting on the baseline at x: outlines about
   1.3 px wide, anti-aliased by distance. */
static void put_symbol(SDL_Surface *surface, unsigned code, float x, float baseline, float side)
{
	float half = side / 2.0f, cx = x + half, cy = baseline - half, stroke = side < 12.0f ? 0.65f : 0.8f;
	float corners[3][2] = {{cx, baseline - side}, {x + side, baseline}, {x, baseline}};   /* triangle */
	for (int py = (int)floorf(baseline - side) - 1; py <= (int)ceilf(baseline) + 1; ++py) {
		if (py < 0 || py >= surface->h) continue;
		for (int px = (int)floorf(x) - 1; px <= (int)ceilf(x + side) + 1; ++px) {
			if (px < 0 || px >= surface->w) continue;
			float fx = (float)px + 0.5f, fy = (float)py + 0.5f, d;
			if (code == 0x25CB) {   /* circle */
				d = fabsf(sqrtf((fx - cx) * (fx - cx) + (fy - cy) * (fy - cy)) - (half - stroke));
			} else if (code == 0x00D7) {   /* cross */
				float in = side * 0.12f;
				d = fminf(segment_distance(fx, fy, x + in, baseline - side + in, x + side - in, baseline - in),
					segment_distance(fx, fy, x + side - in, baseline - side + in, x + in, baseline - in));
			} else if (code == 0x25B3) {   /* triangle */
				d = 1e9f;
				for (int k = 0; k < 3; ++k) {
					d = fminf(d, segment_distance(fx, fy, corners[k][0], corners[k][1], corners[(k + 1) % 3][0],
						corners[(k + 1) % 3][1]));
				}
			} else {   /* square */
				float in = side * 0.08f;
				float l = x + in, r = x + side - in, t = baseline - side + in, b = baseline - in;
				d = fminf(fminf(segment_distance(fx, fy, l, t, r, t), segment_distance(fx, fy, r, t, r, b)),
					fminf(segment_distance(fx, fy, r, b, l, b), segment_distance(fx, fy, l, b, l, t)));
			}
			float a = stroke + 0.5f - d;
			if (a <= 0.0f) continue;
			if (a > 1.0f) a = 1.0f;
			Uint8 *out = (Uint8 *)surface->pixels + py * surface->pitch + px * 4 + 3;
			Uint8 value = (Uint8)lroundf(a * 255.0f);
			if (value > *out) *out = value;
		}
	}
}

SDL_Surface *pgf_render(const char *text, int pixels, int wrap)
{
	if (pgf_init() <= 0) return NULL;
	int size;
	float scale;
	pick(pixels, &size, &scale);
	enum { MAX_LINES = 64 };
	const char *starts[MAX_LINES];
	size_t lengths[MAX_LINES];
	int italic_at[MAX_LINES], count = 0, italic = 0;
	float widest = 1.0f;
	const char *p = text;
	/* lines at '\n', and greedy word wrap at `wrap` pixels when given */
	while (*p && count < MAX_LINES) {
		const char *end = strchr(p, '\n');
		if (end == NULL) end = p + strlen(p);
		const char *line = p;
		while (line <= end && count < MAX_LINES) {
			int line_italic = italic;
			size_t take = (size_t)(end - line);
			if (wrap > 0) {
				int probe = line_italic;
				if (advance_of(line, take, size, scale, &probe) > (float)wrap) {
					size_t fit = 0;
					for (size_t i = 1; i <= take; ++i) {
						if (i == take || line[i] == ' ') {
							int test = line_italic;
							if (advance_of(line, i, size, scale, &test) > (float)wrap) break;
							fit = i;
						}
					}
					if (fit == 0) {   /* one long word: as many characters as fit */
						for (size_t i = 1; i <= take; ++i) {
							int test = line_italic;
							if ((line[i] & 0xC0) == 0x80) continue;
							if (advance_of(line, i, size, scale, &test) > (float)wrap) break;
							fit = i;
						}
						if (fit == 0) fit = 1;
					}
					take = fit;
				}
			}
			starts[count] = line;
			lengths[count] = take;
			italic_at[count] = line_italic;
			int after = line_italic;
			float w = advance_of(line, take, size, scale, &after);
			if (w > widest) widest = w;
			italic = after;
			++count;
			line += take;
			while (line < end && *line == ' ') ++line;
			if (line >= end) break;
		}
		p = *end ? end + 1 : end;
		if (!*end) break;
	}
	if (count == 0) return NULL;
	int skip = pgf_line_skip(pixels);
	int baseline0 = (int)ceilf((float)ascent[size] * scale);
	int lean = italic_at[0] || strchr(text, VN_PGF_ITALIC_ON) ? (int)(skip / 4) : 0;
	SDL_Surface *surface = SDL_CreateRGBSurfaceWithFormat(0, (int)ceilf(widest) + 2 + lean, skip * count, 32,
		SDL_PIXELFORMAT_RGBA32);
	if (surface == NULL) return NULL;
	SDL_LockSurface(surface);
	Uint32 *row = surface->pixels;
	for (int i = 0; i < surface->w * surface->h; ++i) row[i] = 0x00FFFFFFu;   /* white, clear */
	for (int line = 0; line < count; ++line) {
		float x = 0.0f;
		int style = italic_at[line];
		const char *q = starts[line], *end = starts[line] + lengths[line];
		while (q < end) {
			unsigned c = next_code(&q);
			if (c == VN_PGF_ITALIC_ON) { style = 1; continue; }
			if (c == VN_PGF_ITALIC_OFF) { style = 0; continue; }
			if (is_symbol(c)) {
				float side = cap_height[size] * scale;
				put_symbol(surface, c, x + side * 0.1f, (float)(baseline0 + line * skip), side);
				x += side * 1.25f;
				continue;
			}
			Resolved r;
			if (!resolve(c, size, style, scale, &r)) continue;
			put_glyph(surface, r.font, r.id, x, baseline0 + line * skip, r.scale);
			x += (float)r.glyph->advance * 0.25f * r.scale;
		}
	}
	SDL_UnlockSurface(surface);
	return surface;
}
#endif
