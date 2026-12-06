/* The library (game list): the games and their resume thumbnails, drawn and chosen on every layout. */

#include "app.h"
#include "stb_image.h"   /* declarations; images.c compiles it */

static void scan_games_in(const char *base);

/* ---------- the library: resume info and scene thumbnails ---------- */
#define THUMBS_KEPT 12   /* thumbnails held as textures at once (the 3DS has little memory) */

/* Each game's resume save header: when it was left and its last line (for the library). */
static void library_scan(void)
{
	for (int i = 0; i < MAX_GAMES; ++i) {
		if (game_thumb[i] != NULL) free_picture(game_thumb[i]);
		game_thumb[i] = NULL;
		game_thumb_state[i] = 0;
		if (game_cover[i] != NULL) free_picture(game_cover[i]);
		game_cover[i] = NULL;
		game_cover_state[i] = 0;
		game_played_at[i] = 0;
		game_last_line[i][0] = '\0';
	}
	for (int i = 0; i < game_count; ++i) {
		char path[200];
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume" SAVE_EXT, game_names[i]);
		FILE *file = fopen(path, "rb");
		if (file == NULL) continue;
		unsigned char header[SAVE_HEADER_SIZE];
		if (fread(header, 1, sizeof(header), file) == sizeof(header)) {
			unsigned magic = header[0] | header[1] << 8 | header[2] << 16 | (unsigned)header[3] << 24;
			if (magic == SAVE_MAGIC) {
				long long at = 0;
				for (int b = 7; b >= 0; --b) at = at << 8 | header[8 + b];
				game_played_at[i] = at > 0 ? at : 1;
				memcpy(game_last_line[i], header + 16, sizeof(game_last_line[0]) - 1);
				game_last_line[i][sizeof(game_last_line[0]) - 1] = '\0';
			}
		}
		fclose(file);
	}
	int latest = -1;   /* the list opens on the game played last */
	for (int i = 0; i < game_count; ++i) {
		if (game_played_at[i] > 0 && (latest < 0 || game_played_at[i] > game_played_at[latest])) latest = i;
	}
	if (latest >= 0) select_cursor = latest;
}

/* Too many library pictures held as textures: let all but game i's load again when shown. */
static void library_make_room(int i)
{
	int kept = 0;
	for (int k = 0; k < game_count; ++k) kept += (game_thumb_state[k] == 1) + (game_cover_state[k] == 1);
	if (kept < THUMBS_KEPT) return;
	for (int k = 0; k < game_count; ++k) {
		if (k == i) continue;
		if (game_thumb_state[k] == 1) { free_picture(game_thumb[k]); game_thumb[k] = NULL; game_thumb_state[k] = 0; }
		if (game_cover_state[k] == 1) { free_picture(game_cover[k]); game_cover[k] = NULL; game_cover_state[k] = 0; }
	}
}

/* Game i's cover art (games/<game>.cover.jpg or .png), loaded when first asked for; NULL if none. */
static Picture *library_cover(int i)
{
	if (i < 0 || i >= game_count) return NULL;
	if (game_cover_state[i] == 0) {
		library_make_room(i);
		static const char *extensions[] = {".cover.jpg", ".cover.png"};
		game_cover[i] = NULL;
		for (int e = 0; e < 2 && game_cover[i] == NULL; ++e) {
			char path[320];
			snprintf(path, sizeof(path), "%s/%s%s", game_bases[i], game_names[i], extensions[e]);
			if (vn_exists(path)) game_cover[i] = load_picture(path);
		}
		game_cover_state[i] = game_cover[i] != NULL ? 1 : -1;
	}
	return game_cover[i];
}

/* Game i's scene thumbnail, loaded the first time it is asked for; NULL if it has none. */
static Picture *library_thumb(int i)
{
	if (i < 0 || i >= game_count) return NULL;
	if (game_thumb_state[i] == 0) {
		library_make_room(i);
		static const char *extensions[] = {".jpg", ".bmp"};   /* .bmp: written by older versions */
		game_thumb[i] = NULL;
		for (int e = 0; e < 2 && game_thumb[i] == NULL; ++e) {
			char path[200];
			snprintf(path, sizeof(path), SAVES_DIR "/%s_resume%s", game_names[i], extensions[e]);
			if (vn_exists(path)) game_thumb[i] = load_picture(path);
		}
		game_thumb_state[i] = game_thumb[i] != NULL ? 1 : -1;
	}
	return game_thumb[i];
}

/* With the resume save: a THUMB_W x THUMB_H picture of the scene's background (its middle
   16:9) as a JPEG next to the saves (source/thumb.c), so the library can show every game's
   last scene without opening its files (packs included). */
void write_resume_thumb(void)
{
#ifndef __PSP__
	if (scene.bg[0] == '\0' || !strcmp(scene.bg, "black") || !strcmp(scene.bg, "white")) return;
	static const char *extensions[] = {".png", ".jpg", ""};
	unsigned char *data = NULL;
	size_t size = 0;
	for (int e = 0; e < 3 && data == NULL; ++e) {
		char path[400];
		snprintf(path, sizeof(path), "%s/bg/%s%s", game_dir, scene.bg, extensions[e]);
		data = read_file(path, &size);
	}
	if (data == NULL) return;
	int w, h, channels;
	unsigned char *pixels = stbi_load_from_memory(data, (int)size, &w, &h, &channels, 3);
	free(data);
	if (pixels == NULL) return;
	char path[200];
	snprintf(path, sizeof(path), SAVES_DIR "/%s_resume.jpg", game_name);
	if (thumb_write(path, pixels, w, h)) {
		snprintf(path, sizeof(path), SAVES_DIR "/%s_resume.bmp", game_name);   /* the older versions' */
		remove(path);
	}
	stbi_image_free(pixels);
#endif
}

void scan_games(void)
{
	game_count = 0;
	scan_games_in(GAMES_DIR);
	const char *extra = getenv("VN_GAMES_DIRS");
	while (extra != NULL && *extra) {
		const char *end = strchr(extra, ';');
		size_t length = end != NULL ? (size_t)(end - extra) : strlen(extra);
		char base[200];
		if (length > 0 && length < sizeof(base)) {
			memcpy(base, extra, length);
			base[length] = '\0';
			scan_games_in(base);
		}
		extra = end != NULL ? end + 1 : NULL;
	}
	/* Titles for the list: game.3vc in the folder, else in the archive. */
	for (int i = 0; i < game_count; ++i) {
		char config_text[2048], path[320];
		int length = -1;
		if (game_is_kirikiri[i]) {   /* its title (or folder name), marked as played in KiriKiri */
			char title[48];
			if (!kirikiri_setting(game_bases[i], game_names[i], "title", title, sizeof(title))) {
				snprintf(title, sizeof(title), "%s", game_names[i]);
			}
			snprintf(game_titles[i], sizeof(game_titles[0]), "%s (KiriKiri)", title);
			continue;
		}
		if (game_is_onscripter[i]) {   /* the same, played in ONScripter */
			char title[48];
			if (!onscripter_setting(game_bases[i], game_names[i], "title", title, sizeof(title))) {
				snprintf(title, sizeof(title), "%s", game_names[i]);
			}
			snprintf(game_titles[i], sizeof(game_titles[0]), "%s (ONScripter)", title);
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/game.3vc", game_bases[i], game_names[i]);
		FILE *file = fopen(path, "rb");
		if (file != NULL) {
			length = (int)fread(config_text, 1, sizeof(config_text) - 1, file);
			config_text[length > 0 ? length : 0] = '\0';
			fclose(file);
		} else {
			snprintf(path, sizeof(path), "%s/%s" PACK_SUFFIX, game_bases[i], game_names[i]);
			length = pack_peek_member(path, "game.3vc", config_text, sizeof(config_text));
		}
		game_titles[i][0] = '\0';
		for (char *line = length > 0 ? config_text : NULL; line != NULL && *line; ) {
			char *next = strchr(line, '\n');
			if (next != NULL) *next++ = '\0';
			if (!strncmp(line, "title", 5) && (line[5] == ' ' || line[5] == '\t')) {
				char *value = line + 6;
				while (*value == ' ' || *value == '\t') ++value;
				size_t end = strlen(value);
				while (end > 0 && (value[end - 1] == '\r' || value[end - 1] == ' ')) value[--end] = '\0';
				snprintf(game_titles[i], sizeof(game_titles[0]), "%s", value);
				break;
			}
			line = next;
		}
	}
	library_scan();
}

/* Adds the games in one folder; a name already listed (from an earlier folder) is skipped. */
static void scan_games_in(const char *base)
{
	DIR *dir = opendir(base);
	if (dir == NULL) {
		return;
	}
	struct dirent *entry;
	while ((entry = readdir(dir)) != NULL && game_count < MAX_GAMES) {
		if (entry->d_name[0] == '.') {
			continue;
		}
		char path[320];
		struct stat info;
		size_t length = strlen(entry->d_name);
		if (length > 4 && !strcasecmp(entry->d_name + length - 4, PACK_SUFFIX)) {
			/* <name>.3vp game archive (skip it if a folder of the same name is also listed) */
			char name[sizeof(game_names[0])];
			snprintf(name, sizeof(name), "%.*s", (int)(length - 4), entry->d_name);
			/* a short FAT name can be listed in capitals ("EVER17.3VP"): the game's name is
			   in its save files' names, which must match the other consoles' (sync) */
			int lower = 0;
			for (const char *c = name; *c; ++c) lower |= *c >= 'a' && *c <= 'z';
			for (char *c = name; !lower && *c; ++c) *c = (char)tolower((unsigned char)*c);
			int listed = 0;
			for (int i = 0; i < game_count; ++i) listed |= !strcmp(game_names[i], name);
			if (!listed) {
				game_is_kirikiri[game_count] = 0;
				game_is_onscripter[game_count] = 0;
				snprintf(game_bases[game_count], sizeof(game_bases[0]), "%s", base);
				snprintf(game_names[game_count++], sizeof(game_names[0]), "%s", name);
			}
			continue;
		}
		snprintf(path, sizeof(path), "%s/%s/" SCRIPT_FILE, base, entry->d_name);
		int kirikiri = 0, onscripter = 0;
		if (stat(path, &info) != 0) {
#ifdef VN_KIRIKIRI
			char target[400];
			snprintf(path, sizeof(path), "%s/%s", base, entry->d_name);
			kirikiri = kirikiri_game_target(path, target, sizeof(target));
#endif
#ifdef VN_ONSCRIPTER
			snprintf(path, sizeof(path), "%s/%s", base, entry->d_name);
			if (!kirikiri) onscripter = onscripter_game_target(path);
#endif
			if (!kirikiri && !onscripter) continue;
		}
		{
			int listed = 0;
			for (int i = 0; i < game_count; ++i) listed |= !strcmp(game_names[i], entry->d_name);
			if (!listed) {
				game_is_kirikiri[game_count] = (unsigned char)kirikiri;
				game_is_onscripter[game_count] = (unsigned char)onscripter;
				snprintf(game_bases[game_count], sizeof(game_bases[0]), "%s", base);
				snprintf(game_names[game_count++], sizeof(game_names[0]), "%s", entry->d_name);
			}
		}
	}
	closedir(dir);
}

/* ---------- the library (game list) ----------
   Tall lower screen (Android portrait, VN_PORTRAIT on PC): a Continue / Play button and a grid
   of games; the main screen shows the chosen game's last scene, title and last line. Shorter
   lower screens keep the plain list; the main screen shows the chosen game there too. */
#define LIB_COLUMNS 3

/* One picture (TV, PC desktop mode, PSP, Android landscape): the whole library on the main
   screen, a row of covers under the chosen game, no lower-screen overlay. */

static int wide_pick = -1;   /* the mouse / a tap: the tile (or -2 Exit, -3 Play) under it */

/* The game's name for the library: its title without the engine note. */
static void library_title(int i, char *out, size_t size)
{
	snprintf(out, size, "%s", game_titles[i][0] ? game_titles[i] : game_names[i]);
	char *note = strstr(out, " (KiriKiri)");
	if (note == NULL) note = strstr(out, " (ONScripter)");
	if (note != NULL) *note = '\0';
}

/* "today", "yesterday", "3 days ago" ... */
static void library_when(long long at, char *out, size_t size)
{
	long long days = ((long long)VN_NOW() - at) / 86400;
	if (days <= 0) snprintf(out, size, "today");
	else if (days == 1) snprintf(out, size, "yesterday");
	else if (days < 60) snprintf(out, size, "%lld days ago", days);
	else snprintf(out, size, "%lld months ago", days / 30);
}

/* A picture scaled to cover the box, its middle kept (the rest cropped). */
void draw_picture_cover(Picture *thumb, float x, float y, float w, float h, float z)
{
	float scale = w / (float)thumb->width;
	if ((float)thumb->height * scale < h) scale = h / (float)thumb->height;
	Tex3DS_SubTexture sub = thumb->sub;   /* crop to the box (texture coordinates: top > bottom) */
	float shown_w = w / scale / (float)thumb->width, shown_h = h / scale / (float)thumb->height;
	float u0 = thumb->sub.left, u1 = thumb->sub.right, v0 = thumb->sub.top, v1 = thumb->sub.bottom;
	float du = (u1 - u0) * (1.0f - shown_w) / 2.0f, dv = (v1 - v0) * (1.0f - shown_h) / 2.0f;
	sub.left = u0 + du; sub.right = u1 - du; sub.top = v0 + dv; sub.bottom = v1 - dv;
	sub.width = (u16)(w / scale); sub.height = (u16)(h / scale);
	C2D_Image image = { thumb->image.tex, &sub };
	C2D_DrawImageAt(image, x, y, z, NULL, scale, scale);
}

/* A picture fitted to cover the box (its middle kept), or a colour tile with the initials.
   cover_first: the game's cover art before its last scene (the grid); else the scene first
   (the big card, where a cover is shown whole beside the title instead of cropped). */
static void library_picture(int i, float x, float y, float w, float h, float z, int cover_first)
{
	Picture *cover = library_cover(i), *scene_pic = library_thumb(i);
	Picture *thumb = cover_first ? (cover != NULL ? cover : scene_pic) : scene_pic;
	if (!cover_first && thumb == NULL && cover != NULL) {   /* a cover in a wide box: whole, at the left */
		float scale = h / (float)cover->height;
		rect(x, y, w, h, UI_CARD, z);
		C2D_DrawImageAt(cover->image, x, y, z + 0.001f, NULL, scale, scale);
		return;
	}
	if (thumb != NULL) {
		draw_picture_cover(thumb, x, y, w, h, z);
		return;
	}
	if (0) {
		float scale = w / (float)thumb->width;
		if ((float)thumb->height * scale < h) scale = h / (float)thumb->height;
		Tex3DS_SubTexture sub = thumb->sub;   /* crop to the box (texture coordinates: top > bottom) */
		float shown_w = w / scale / (float)thumb->width, shown_h = h / scale / (float)thumb->height;
		float u0 = thumb->sub.left, u1 = thumb->sub.right, v0 = thumb->sub.top, v1 = thumb->sub.bottom;
		float du = (u1 - u0) * (1.0f - shown_w) / 2.0f, dv = (v1 - v0) * (1.0f - shown_h) / 2.0f;
		sub.left = u0 + du; sub.right = u1 - du; sub.top = v0 + dv; sub.bottom = v1 - dv;
		sub.width = (u16)(w / scale); sub.height = (u16)(h / scale);
		C2D_Image image = { thumb->image.tex, &sub };
		C2D_DrawImageAt(image, x, y, z, NULL, scale, scale);
		return;
	}
	const u32 tones[] = {
		C2D_Color32(31, 53, 66, 255), C2D_Color32(36, 64, 77, 255), C2D_Color32(29, 47, 61, 255),
		C2D_Color32(41, 64, 74, 255), C2D_Color32(32, 56, 69, 255), C2D_Color32(39, 58, 68, 255) };
	unsigned hash = 0;
	for (const char *c = game_names[i]; *c; ++c) hash = hash * 31u + (unsigned char)*c;
	rect(x, y, w, h, tones[hash % 6], z);
	if (!cover_first) return;   /* the big card: its title is written on it already */
	char title[64], initials[4] = "";
	library_title(i, title, sizeof(title));
	int n = 0;
	for (const char *c = title; *c && n < 2; ++c) {
		if ((c == title || c[-1] == ' ' || c[-1] == '-') && ((*c >= 'A' && *c <= 'Z') || (*c >= 'a' && *c <= 'z') || (*c >= '0' && *c <= '9')))
			initials[n++] = (char)(*c >= 'a' && *c <= 'z' ? *c - 32 : *c);
	}
	initials[n] = '\0';
	float scale = h > 60.0f ? 0.9f : 0.55f, previous = measure_scale;
	measure_scale = scale;
	float text_w = measure_text(initials, strlen(initials), NULL);
	measure_scale = previous;
	draw_line(initials, x + (w - text_w) / 2.0f, y + h / 2.0f - 15.0f * scale, scale,
		C2D_Color32(236, 237, 239, 200), z + 0.001f, w);
}

/* The chosen game in a box: its last scene, and over the bottom its title, when it was
   played and the last line read (the main screen; the top of the tall lower screen). */
static void draw_library_hero(float x, float y, float w, float h, float text_scale)
{
	int i = select_cursor < game_count ? select_cursor : 0;
	library_picture(i, x, y, w, h, Z_BG + 0.01f, 0);
	float band = 86.0f * text_scale, pad = 16.0f * text_scale;
	Picture *cover = library_thumb(i) == NULL ? library_cover(i) : NULL;
	if (cover != NULL) {   /* only a cover (whole, at the left): the text beside it, no band over it */
		float beside = h * (float)cover->width / (float)cover->height;
		if (beside > w / 2.0f) beside = w / 2.0f;
		x += beside;
		w -= beside;
	} else {
		rect(x, y + h - band, w, band, C2D_Color32(8, 16, 22, 200), Z_BOX);
	}
	char title[64], line[96], when[32];
	library_title(i, title, sizeof(title));
	draw_heading(title, x + pad, y + h - band + 6.0f * text_scale, 0.8f * text_scale, LIB_TEXT, Z_TEXT, w - 2 * pad);
	if (game_played_at[i] > 0) {
		library_when(game_played_at[i], when, sizeof(when));
		snprintf(line, sizeof(line), "Played %s", when);
		draw_line(line, x + pad, y + h - band + 40.0f * text_scale, 0.45f * text_scale, LIB_ACCENT, Z_TEXT, w - 2 * pad);
		draw_line(game_last_line[i], x + pad, y + h - band + 60.0f * text_scale, 0.4f * text_scale, LIB_DIM, Z_TEXT, w - 2 * pad);
	} else {
		draw_line(game_is_kirikiri[i] ? "Not started \xc2\xb7 runs in KiriKiri"
			: game_is_onscripter[i] ? "Not started \xc2\xb7 runs in ONScripter" : "Not started yet",
			x + pad, y + h - band + 40.0f * text_scale, 0.45f * text_scale, LIB_DIM, Z_TEXT, w - 2 * pad);
	}
}

static void draw_library_wide(void);

/* The main screen while choosing: the chosen game, large. */
void draw_library_top(void)
{
	if (ui_one_picture()) {
		draw_library_wide();
		return;
	}
	rect(0, 0, TOP_W, TOP_H, LIB_BG, Z_BG);
	if (game_count == 0) {
		draw_line("3DVN", 20, 20, 0.7f, LIB_ACCENT, Z_TEXT, 0.0f);
		return;
	}
	draw_library_hero(0, 0, TOP_W, TOP_H, 1.0f);
	draw_line("3DVN", 16, 10, 0.45f, C2D_Color32(236, 237, 239, 170), Z_TEXT, 0.0f);
}

static void library_frame(float x, float y, float w, float h, float t, float z);

/* The library laid out with Clay: on a tall lower screen (a phone upright) the heading, the
   chosen game large, its Continue / Play button, the grid of games and Exit; on one picture
   (TV, the PC's window) the chosen game across the top, a row of covers and Exit. Pictures,
   engine chips, progress bars and the frame round the chosen game are drawn into the boxes
   Clay leaves for them; taps and clicks use the same boxes. */
Clay_BoundingBox lib_hero_box, lib_play_box, lib_exit_box, lib_tile_box[MAX_GAMES];
static int lib_tile_shown[MAX_GAMES];
static float lib_scroll;   /* the grid (down) or the row (across), in pixels */

int lib_in(Clay_BoundingBox b, float x, float y)
{
	return b.width > 0.0f && x >= b.x && y >= b.y && x < b.x + b.width && y < b.y + b.height;
}

static Clay_BoundingBox lib_box(Clay_ElementId id)
{
	Clay_ElementData data = Clay_GetElementData(id);
	return data.found ? data.boundingBox : (Clay_BoundingBox){0};
}

static void lib_layout_chrome(float W, float H, int wide)
{
	const Clay_Color text = CC(LIB_TEXT), dim = CC(LIB_DIM), accent = CC(LIB_ACCENT), on_accent = CC(LIB_ON_ACCENT), card = CC(LIB_CARD);
	static char count[32], label[96];
	snprintf(count, sizeof(count), game_count == 1 ? "1 game" : "%d games", game_count);
	int i = select_cursor < game_count ? select_cursor : 0;
	if (game_count > 0) {
		char title[64];
		library_title(i, title, sizeof(title));
		int resume = game_played_at[i] > 0 && !game_is_kirikiri[i] && !game_is_onscripter[i];
		snprintf(label, sizeof(label), "%s  %s", resume ? "Continue" : "Play", title);
	}
	const char *heading = notice[0] != '\0' ? notice : "Library";
	const char *empty = "No games yet. Add a folder with games from the menu, or put each game in 3dvn/games/NAME/.";
	if (!wide) {
		CLAY({.id = CLAY_ID("libroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .padding = {LIB_PAD, LIB_PAD, 10, 10},
			.childGap = 10, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
				CLAY_TEXT(clay_str(heading), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 21, .fontId = 1, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
				CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 12}));
			}
			if (game_count > 0) {
				CLAY({.id = CLAY_ID("lhero"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED((W - 2.0f * LIB_PAD) * 9.0f / 16.0f)}}}) {}
				int on = !list_extra_focus;
				CLAY({.id = CLAY_ID("lplay"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(44)},
					.padding = {12, 12, 0, 0}, .childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
					.backgroundColor = on ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS_CARD)}) {
					CLAY_TEXT(clay_str(label), CLAY_TEXT_CONFIG({.textColor = on ? on_accent : text, .fontSize = 16, .wrapMode = CLAY_TEXT_WRAP_NONE}));
				}
			} else {
				CLAY_TEXT(clay_str(empty), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 13}));
			}
			CLAY({.id = CLAY_ID("lmid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
			CLAY({.id = CLAY_ID("lexit"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(34)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = list_extra_focus ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(UI_RADIUS)}) {
				CLAY_TEXT(CLAY_STRING("Exit"), CLAY_TEXT_CONFIG({.textColor = list_extra_focus ? on_accent : text, .fontSize = 15}));
			}
		}
		return;
	}
	CLAY({.id = CLAY_ID("libroot"), .layout = {.sizing = {CLAY_SIZING_FIXED(W), CLAY_SIZING_FIXED(H)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
		if (game_count > 0) {
			CLAY({.id = CLAY_ID("lhero"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIXED(132)}}}) {}
		} else {
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 40, 0}}}) {
				CLAY_TEXT(clay_str(empty), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 13}));
			}
		}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 6, 4},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
			CLAY_TEXT(clay_str(heading), CLAY_TEXT_CONFIG({.textColor = text, .fontSize = 15, .fontId = 1, .wrapMode = CLAY_TEXT_WRAP_NONE}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY_TEXT(clay_str(count), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 11}));
		}
		CLAY({.id = CLAY_ID("lmid"), .layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_GROW(0)}}}) {}
		CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}, .padding = {LIB_PAD, LIB_PAD, 2, 4},
			.childAlignment = {.y = CLAY_ALIGN_Y_CENTER}}}) {
			if (game_count > 0) CLAY_TEXT(CLAY_STRING("Left / Right  choose      Down  Exit"), CLAY_TEXT_CONFIG({.textColor = dim, .fontSize = 10}));
			CLAY({.layout = {.sizing = {CLAY_SIZING_GROW(0), CLAY_SIZING_FIT(0)}}}) {}
			CLAY({.id = CLAY_ID("lexit"), .layout = {.sizing = {CLAY_SIZING_FIXED(52), CLAY_SIZING_FIXED(16)},
				.childAlignment = {CLAY_ALIGN_X_CENTER, CLAY_ALIGN_Y_CENTER}},
				.backgroundColor = list_extra_focus ? accent : card, .cornerRadius = CLAY_CORNER_RADIUS(8)}) {
				CLAY_TEXT(CLAY_STRING("Exit"), CLAY_TEXT_CONFIG({.textColor = list_extra_focus ? on_accent : text, .fontSize = 11}));
			}
		}
	}
}

static void draw_library_clay(int wide)
{
	const float W = wide ? TOP_W : BOTTOM_W, H = wide ? TOP_H : lower_h();
	rect(0, 0, W, H, LIB_BG, Z_BG);
	clay_setup(W, H);
	if (!clay_ready) return;
	Clay_BeginLayout();
	lib_layout_chrome(W, H, wide);
	Clay_RenderCommandArray chrome = Clay_EndLayout();
	lib_hero_box = lib_box(CLAY_ID("lhero"));
	lib_play_box = lib_box(CLAY_ID("lplay"));
	lib_exit_box = lib_box(CLAY_ID("lexit"));
	Clay_BoundingBox band = lib_box(CLAY_ID("lmid"));
	clay_draw(chrome, Z_BOX, Z_TEXT);
	if (wide) hot_add(lib_exit_box.x, lib_exit_box.y, lib_exit_box.width, lib_exit_box.height, &wide_pick, -2);
	memset(lib_tile_shown, 0, sizeof(lib_tile_shown));
	if (game_count == 0) return;
	int i = select_cursor < game_count ? select_cursor : 0;
	draw_library_hero(lib_hero_box.x, lib_hero_box.y, lib_hero_box.width, lib_hero_box.height, wide ? 0.8f : 0.72f);
	if (wide) {   /* the Play / Continue pill on the card, at the right */
		int resume = game_played_at[i] > 0 && !game_is_kirikiri[i] && !game_is_onscripter[i];
		float pill_w = resume ? 92.0f : 64.0f, px = lib_hero_box.x + lib_hero_box.width - LIB_PAD - pill_w;
		float py = lib_hero_box.y + lib_hero_box.height - 34.0f;
		round_rect(px, py, pill_w, 24.0f, 12.0f, list_extra_focus ? lighten(LIB_CARD, 22) : LIB_ACCENT, Z_TEXT - 0.01f);
		draw_centered(resume ? HINT("A  Continue") : HINT("A  Play"), px, py, pill_w, 24.0f, 0.45f, list_extra_focus ? LIB_TEXT : LIB_ON_ACCENT, Z_TEXT);
		lib_play_box = (Clay_BoundingBox){px, py, pill_w, 24.0f};
		hot_add(px, py, pill_w, 24.0f, &wide_pick, -3);
	}
	/* the games: a grid of three (down) or one row (across) */
	const float gap = wide ? 8.0f : LIB_GAP;
	const float tile_w = wide ? 46.5f : (W - 2.0f * LIB_PAD - 2.0f * LIB_GAP) / 3.0f, tile_h = tile_w * 4.0f / 3.0f;
	const float title_h = wide ? 0.0f : 22.0f;
	Clay_BeginLayout();
	CLAY({.id = CLAY_ID("ltiles"), .layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap,
		.layoutDirection = wide ? CLAY_LEFT_TO_RIGHT : CLAY_TOP_TO_BOTTOM}}) {
		if (wide) {
			for (int g = 0; g < game_count; ++g)
				CLAY({.id = CLAY_IDI("ltile", g), .layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h)}}}) {}
		} else {
			for (int row = 0; row * LIB_COLUMNS < game_count; ++row) {
				CLAY({.layout = {.sizing = {CLAY_SIZING_FIT(0), CLAY_SIZING_FIT(0)}, .childGap = (uint16_t)gap}}) {
					for (int g = row * LIB_COLUMNS; g < game_count && g < (row + 1) * LIB_COLUMNS; ++g) {
						CLAY({.layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h + title_h)}, .layoutDirection = CLAY_TOP_TO_BOTTOM}}) {
							CLAY({.id = CLAY_IDI("ltile", g), .layout = {.sizing = {CLAY_SIZING_FIXED(tile_w), CLAY_SIZING_FIXED(tile_h)}}}) {}
						}
					}
				}
			}
		}
	}
	Clay_EndLayout();
	Clay_BoundingBox all = lib_box(CLAY_ID("ltiles")), chosen = lib_box(CLAY_IDI("ltile", i));
	/* scrolled so the chosen game is in view */
	float room = wide ? band.width - 2.0f * LIB_PAD : band.height, full = wide ? all.width : all.height;
	float at = wide ? chosen.x : chosen.y, size = wide ? tile_w : tile_h + title_h;
	if (at - lib_scroll < 0.0f) lib_scroll = at;
	if (at + size - lib_scroll > room) lib_scroll = at + size - room;
	if (lib_scroll > full - room) lib_scroll = full - room;
	if (lib_scroll < 0.0f) lib_scroll = 0.0f;
	float ox = wide ? band.x + LIB_PAD - lib_scroll : LIB_PAD, oy = wide ? band.y + 2.0f : band.y - lib_scroll;
	for (int g = 0; g < game_count; ++g) {
		Clay_BoundingBox b = lib_box(CLAY_IDI("ltile", g));
		b.x += ox;
		b.y += oy;
		if (wide ? (b.x < band.x + LIB_PAD - 0.5f || b.x + b.width > band.x + band.width - LIB_PAD + 0.5f)
			: (b.y < band.y - 0.5f || b.y + b.height + title_h > band.y + band.height + 0.5f)) continue;
		lib_tile_box[g] = b;
		lib_tile_shown[g] = 1;
		library_picture(g, b.x, b.y, b.width, b.height, Z_BOX, 1);
		if (!wide && (game_is_kirikiri[g] || game_is_onscripter[g])) {
			rect(b.x + 3, b.y + 3, game_is_kirikiri[g] ? 38.0f : 24.0f, 11, C2D_Color32(0, 0, 0, 150), Z_BOX + 0.01f);
			draw_line(game_is_kirikiri[g] ? "KiriKiri" : "ONS", b.x + 5, b.y + 3, 0.3f, LIB_TEXT, Z_TEXT, 0.0f);
		}
		if (game_played_at[g] > 0) rect(b.x, b.y + b.height - 2.5f, b.width, 2.5f, LIB_ACCENT, Z_BOX + 0.01f);
		if (g == select_cursor && !list_extra_focus) library_frame(b.x, b.y, b.width, b.height, wide ? 2.0f : 2.5f, Z_TEXT);
		if (!wide) {
			char name[64];
			library_title(g, name, sizeof(name));
			draw_line(name, b.x, b.y + b.height + 5.0f, 0.38f, g == select_cursor ? LIB_TEXT : LIB_DIM, Z_TEXT, b.width);
		} else {
			hot_add(b.x, b.y, b.width, b.height, &wide_pick, g);
		}
	}
	if (full > room) {   /* more than fits: a thin bar (down) or arrows (across) */
		if (wide) {
			if (lib_scroll > 0.5f) draw_line("<", 3, band.y + tile_h / 2.0f - 8.0f, 0.6f, LIB_DIM, Z_TEXT, 0.0f);
			if (lib_scroll < full - room - 0.5f) draw_line(">", W - 10.0f, band.y + tile_h / 2.0f - 8.0f, 0.6f, LIB_DIM, Z_TEXT, 0.0f);
		} else {
			float bar = room * room / full, pos = room * lib_scroll / full;
			rect(W - 5.0f, band.y + pos, 3.0f, bar, C2D_Color32(90, 96, 106, 255), Z_TEXT);
		}
	}
}

/* The lower screen (tall) and the wide main screen: the Clay library. */
void draw_library_bottom(void)
{
	draw_library_clay(0);
}

/* A frame in the accent colour around a box. */
static void library_frame(float x, float y, float w, float h, float t, float z)
{
	rect(x - t, y - t, w + 2 * t, t, LIB_ACCENT, z);
	rect(x - t, y + h, w + 2 * t, t, LIB_ACCENT, z);
	rect(x - t, y, t, h, LIB_ACCENT, z);
	rect(x + w, y, t, h, LIB_ACCENT, z);
}

static void draw_library_wide(void)
{
	draw_library_clay(1);
}

/* The wide library's mouse / taps, before the keys are looked at: the tile or Exit under the
   pointer becomes the selection (a click then chooses it, as A). */
u32 library_wide_pointer(u32 down)
{
	if (!ui_one_picture()) return down;
#ifdef __ANDROID__
	float mx, my;
	int moved, clicked;
	if (vn_mouse_top(&mx, &my, &moved, &clicked) && clicked) {
		for (int i = 0; i < hot_count; ++i) {
			const HotRow *row = &hot_rows[i];
			if (mx < row->x || my < row->y || mx >= row->x + row->w || my >= row->y + row->h) continue;
			*row->cursor = row->index;
			down |= KEY_A;
			break;
		}
	}
#endif
	if (wide_pick != -1) {
		if (wide_pick == -2) list_extra_focus = 1;
		else if (wide_pick == -3) list_extra_focus = 0;   /* the Play pill: the chosen game */
		else { select_cursor = wide_pick; list_extra_focus = 0; }
		wide_pick = -1;
	}
	return down;
}

/* Input on the wide library: left / right through the row, down to Exit. */
static u32 library_wide_input(u32 down)
{
	if (list_extra_focus) return down;
	if ((down & KEY_DRIGHT) && select_cursor + 1 < game_count) ++select_cursor;
	if ((down & KEY_DLEFT) && select_cursor > 0) --select_cursor;
	if (down & KEY_DDOWN) list_extra_focus = 1;
	return down & ~(u32)(KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT);
}

/* Input on the tall library: the grid (D-pad / taps), the big button. Returns the keys left. */
u32 library_input(u32 down)
{
	if (ui_one_picture()) return library_wide_input(down);
	if (game_count == 0 || list_extra_focus) return down;
	int col = select_cursor % LIB_COLUMNS;
	if ((down & KEY_DRIGHT) && col < LIB_COLUMNS - 1 && select_cursor + 1 < game_count) ++select_cursor;
	if ((down & KEY_DLEFT) && col > 0) --select_cursor;
	if (down & KEY_DUP) {
		if (select_cursor >= LIB_COLUMNS) select_cursor -= LIB_COLUMNS;
	}
	if (down & KEY_DDOWN) {
		if (select_cursor + LIB_COLUMNS < game_count) select_cursor += LIB_COLUMNS;
		else if (select_cursor / LIB_COLUMNS < (game_count - 1) / LIB_COLUMNS) select_cursor = game_count - 1;
		else list_extra_focus = 1;   /* past the last row: Exit */
	}
	down &= ~(u32)(KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT);
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		float tx = (float)touch.px, ty = (float)touch.py;
		if (lib_in(lib_hero_box, tx, ty) || lib_in(lib_play_box, tx, ty)) {
			down |= KEY_A;   /* the big button: the chosen game */
		} else {
			for (int g = 0; g < game_count; ++g) {
				if (!lib_tile_shown[g] || !lib_in(lib_tile_box[g], tx, ty)) continue;
				if (g == select_cursor) down |= KEY_A;   /* a second tap plays it */
				select_cursor = g;
				break;
			}
		}
		down &= ~(u32)KEY_TOUCH;
	}
	return down;
}

float select_pitch(void)
{
	return ui_tall() ? 52.0f : 28.0f;
}

int select_rows(void)
{
	if (!ui_tall()) return 6;
	int fit = (int)((SELECT_EXIT_Y - 8.0f - 34.0f) / select_pitch());
	return fit < 1 ? 1 : fit;
}

float select_top(void)
{
	if (!ui_tall()) return 30.0f;
	int shown = game_count < SELECT_ROWS ? game_count : SELECT_ROWS;
	float needed = (float)shown * select_pitch();
	return tall_block_bottom(34.0f, needed, SELECT_EXIT_Y - 8.0f) - needed;   /* the heading just above */
}
