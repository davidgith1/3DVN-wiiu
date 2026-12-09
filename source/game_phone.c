/* game_phone.c: the phone of games like STEINS;GATE (phonemail / phonecall / dmail / phone in
   the script, game.3vc phone_*), the mouths that move with a voice, the date plate, and the
   glossary's "new term" notice. */

#include "app.h"

char talking[16];                 /* whose voice plays: its file's prefix ("may") */
unsigned char talk_levels[1024];  /* its loudness every 50 ms (audio_envelope) */
int talk_level_count;
u32 talk_started;
static unsigned char gloss_shown[CFG_MAX_TERMS];   /* glossary_watch: terms visible so far */
int gloss_watch_ready;
/* ---------- the phone (phonemail / phonecall / dmail / phone) ----------
   Steins;Gate's phone trigger: mails arrive while the story runs (a notice, no wait); the
   player opens the phone any time (D-pad right; P on a PC keyboard), reads them, and may
   reply with one of a mail's [[reply words]] (sets the mail's reply variable). Calls ring
   until answered or ignored; a D-mail picks one of a few messages to send. The inbox is
   kept in script variables (_phn, _ph<k>f/s/b/v/r/a), so saves carry it. */
enum { PHONE_LIST, PHONE_READ, PHONE_CALL, PHONE_DMAIL, PHONE_MENU };
static int phone_menu_cursor;   /* the menu's icon (0 mail, 1 contacts, 2 web, 3 settings) */
static int phone_via_menu;      /* the player came to the inbox from the menu (B goes back) */

/* One cell of a picture laid out as a grid (cols x rows), drawn w wide and h high. */
static void draw_grid_cell(Picture *picture, int cols, int rows, int col, int row, float x, float y,
	float w, float h, float z)
{
	Tex3DS_SubTexture sub = *picture->image.subtex;
	float u0 = sub.left, u1 = sub.right, v0 = sub.top, v1 = sub.bottom;   /* top > bottom */
	sub.left = u0 + (u1 - u0) * col / cols;
	sub.right = u0 + (u1 - u0) * (col + 1) / cols;
	sub.top = v0 + (v1 - v0) * row / rows;
	sub.bottom = v0 + (v1 - v0) * (row + 1) / rows;
	sub.width = (u16)(picture->width / cols);
	sub.height = (u16)(picture->height / rows);
	C2D_Image image = { picture->image.tex, &sub };
	C2D_DrawImageAt(image, x, y, z, NULL, w / (float)sub.width, h / (float)sub.height);
}
#define PHONE_MAX_WORDS 8
static int phone_mode, phone_cursor, phone_reading, phone_word, phone_choice;
Wait phone_prev_wait;
int phone_by_script;          /* opened by the script ("phone", a call, a D-mail) */
static float phone_ring_total, phone_ring_left, phone_clock;
static char phone_var[GS_NAME_LEN], phone_caller[GS_NAME_LEN];
static int phone_dmail_count;
static char phone_dmail[GS_MAX_CHOICES][GS_STR_LEN];
static char phone_toast[96];
static float phone_toast_left, phone_note_left;
static char phone_note[64];
static float phone_anim;             /* 0 = put away, 1 = up: the phone slides between them */

static int phone_mail_count(void) { return (int)gs_variable_number(&state, "_phn"); }

static const char *phone_field(int k, char field)
{
	char name[GS_NAME_LEN];
	snprintf(name, sizeof(name), "_ph%d%c", k, field);
	const char *text = gs_variable_text(&state, name);
	return text != NULL ? text : "";
}

/* A mail's body: the text itself, or "file:PATH" for a long one kept in the game folder. */
#define PHONE_BODY_MAX 16384   /* a long mail with its attachment */
static void phone_body(int k, char *out, size_t size)
{
	const char *body = phone_field(k, 'b');
	out[0] = '\0';
	if (strncmp(body, "file:", 5) != 0) {
		snprintf(out, size, "%s", body);
		return;
	}
	char path[600];
	size_t length = 0;
	snprintf(path, sizeof(path), "%s/%s", game_dir, body + 5);
	unsigned char *text = strstr(body, "..") == NULL ? read_file(path, &length) : NULL;
	if (text == NULL) return;
	if (length >= size) length = size - 1;
	memcpy(out, text, length);
	out[length] = '\0';
	free(text);
}

static int phone_scroll;   /* the first line shown of the mail being read */
static int phone_body_lines, phone_body_shown;   /* its lines, and how many fit (last drawn) */

static int phone_unread(void)
{
	int unread = 0;
	for (int k = 1; k <= phone_mail_count(); ++k) {
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", k);
		if (gs_variable_number(&state, name) == 0) ++unread;
	}
	return unread;
}

/* The body without the [[ ]] marks, and its reply words. */
static int phone_parse_body(const char *body, char *plain, size_t plain_size,
	char words[PHONE_MAX_WORDS][GS_NAME_LEN])
{
	int count = 0;
	size_t length = 0;
	while (*body != '\0' && length + 1 < plain_size) {
		if (body[0] == '[' && body[1] == '[') {
			const char *end = strstr(body + 2, "]]");
			if (end != NULL) {
				size_t word = (size_t)(end - body - 2);
				if (count < PHONE_MAX_WORDS) {
					size_t copy = word < GS_NAME_LEN - 1 ? word : GS_NAME_LEN - 1;
					memcpy(words[count], body + 2, copy);
					words[count][copy] = '\0';
					++count;
				}
				for (size_t i = 0; i < word && length + 1 < plain_size; ++i) plain[length++] = body[2 + i];
				body = end + 2;
				continue;
			}
		}
		plain[length++] = *body++;
	}
	plain[length] = '\0';
	return count;
}

/* A sound from audio/ when the game has it (phone_mail, phone_ring, phone_send); else none. */
static void phone_sound(const char *name, int loop)
{
	char path[400];
	int found = 0;
	static const char *extensions[] = {".ogg", ".wav", ".flac"};
	for (int i = 0; i < 3 && !found; ++i) {
		snprintf(path, sizeof(path), "%s/audio/%s%s", game_dir, name, extensions[i]);
		found = vn_exists(path);
	}
	if (!found) return;
	GsEvent sound;
	memset(&sound, 0, sizeof(sound));
	sound.type = GS_EV_SFX;
	snprintf(sound.asset, sizeof(sound.asset), "%s", name);
	if (loop) snprintf(sound.pos, sizeof(sound.pos), "loop");
	play_audio_event(&sound, 0);
}

static void phone_open(int mode, int by_script)
{
	phone_prev_wait = waiting;
	phone_by_script = by_script;
	phone_mode = mode;
	phone_cursor = phone_mail_count() > 0 ? phone_mail_count() - 1 : 0;   /* the newest */
	phone_word = phone_choice = 0;
	waiting = PLAY_PHONE;
	ui_hidden = 0;
	fast_forward = 0;
}

static void phone_close(void)
{
	waiting = phone_by_script ? PLAY_NONE : phone_prev_wait;
	phone_by_script = 0;
}

/* GS_EV_PHONE from the script; returns 1 when the story waits for the phone. */
int phone_event(const GsEvent *e)
{
	if (!strcmp(e->asset, "mail")) {
		snprintf(phone_toast, sizeof(phone_toast), e->seconds > 0.0f ? "Mail sent: %s" : "New mail: %s",
			e->seconds > 0.0f && !strncmp(e->name, "To: ", 4) ? e->name + 4 : e->name);
		phone_toast_left = 3.0f;
		phone_sound(e->seconds > 0.0f ? "phone_send" : "phone_mail", 0);
		return 0;
	}
	if (!strcmp(e->asset, "call")) {
		snprintf(phone_caller, sizeof(phone_caller), "%s", e->name);
		snprintf(phone_var, sizeof(phone_var), "%s", e->text);
		phone_ring_total = phone_ring_left = e->seconds;
		phone_open(PHONE_CALL, 1);
		phone_sound("phone_ring", 1);
		return 1;
	}
	if (!strcmp(e->asset, "dmail")) {
		snprintf(phone_var, sizeof(phone_var), "%s", e->text);
		phone_dmail_count = e->choice_count;
		for (int i = 0; i < e->choice_count; ++i) {
			snprintf(phone_dmail[i], sizeof(phone_dmail[i]), "%s", e->choices[i]);
		}
		phone_open(PHONE_DMAIL, 1);
		return 1;
	}
	if (!strcmp(e->asset, "up") || !strcmp(e->asset, "down")) {
		return 0;   /* the picture follows _phup (it slides in drawing) */
	}
	phone_open(PHONE_LIST, 1);   /* "phone" */
	return 1;
}

static void phone_answer(int answered)
{
	audio_stop_sfx();
	gs_variable_set_number(&state, phone_var, answered);
	char entry[GS_STR_LEN];
	snprintf(entry, sizeof(entry), answered ? "(Answered %s's call)" : "(Ignored %s's call)", phone_caller);
	backlog_push("", 0, entry);
	phone_close();
}

/* A glossary term that becomes visible while reading (its @unlock variable set, e.g. a TIP the
   story adds) says so with a notice, as the game's own "New TIP" does; starting a game or
   loading a save only notes what is visible (gloss_watch_ready = 0 there). */

void glossary_watch(void)
{
	if (glossary.count == 0) return;
	int indices[CFG_MAX_TERMS];
	unsigned char now[CFG_MAX_TERMS];
	memset(now, 0, sizeof(now));
	int visible = glossary_visible_indices(&glossary, &state, indices);
	for (int i = 0; i < visible; ++i) now[indices[i]] = 1;
	for (int t = 0; gloss_watch_ready && t < glossary.count; ++t) {
		if (now[t] && !gloss_shown[t]) {
			snprintf(phone_toast, sizeof(phone_toast), "New in %s: %s", config.labels[LABEL_GLOSSARY],
				glossary.terms[t].name);
			phone_toast_left = 3.0f;
		}
	}
	memcpy(gloss_shown, now, sizeof(gloss_shown));
	gloss_watch_ready = 1;
}
/* Mouths: a sprite IMG with frames sprites/IMG_m1 and IMG_m2 moves its mouth (IMG, _m1, _m2,
   _m1 ...) while a voice of the same name plays (voice may_0001 and sprite may_ama: "may"). */
const char *talking_frame(const char *asset)
{
	static char cache_asset[8][GS_STR_LEN];
	static signed char cache_has[8];
	static int cache_next;
	static char frame[GS_STR_LEN + 4];
	size_t prefix = strcspn(asset, "_");
	if (talking[0] == '\0' || prefix != strlen(talking) || strncasecmp(asset, talking, prefix) != 0
		|| !audio_sfx_playing()) {
		return asset;
	}
	int has = -1;
	for (int i = 0; i < 8; ++i) {
		if (!strcmp(cache_asset[i], asset)) has = cache_has[i];
	}
	if (has < 0) {
		char path[600];
		snprintf(path, sizeof(path), "%s/sprites/%s_m1.png", game_dir, asset);
		has = vn_exists(path) ? 1 : 0;
		snprintf(cache_asset[cache_next], sizeof(cache_asset[0]), "%s", asset);
		cache_has[cache_next] = (signed char)has;
		cache_next = (cache_next + 1) % 8;
	}
	if (!has) return asset;
	int step;
	if (talk_level_count > 0) {   /* as open as the voice is loud (the game's way) */
		u32 at = (now_ms() - talk_started) / 50u;
		int level = at < (u32)talk_level_count ? talk_levels[at] : 0;
		step = level < 70 ? 0 : level < 150 ? 1 : 2;
	} else {
		static const int order[6] = {0, 1, 2, 1, 0, 0};
		step = order[(now_ms() / 120u) % 6u];
	}
	if (step == 0) return asset;
	snprintf(frame, sizeof(frame), "%s_m%d", asset, step);
	return frame;
}

/* The status plate ("phone date IMG"; IMGm when mail is unread), or NULL. */
Picture *date_plate_picture(void)
{
	const char *date = gs_variable_text(&state, "_phdate");
	if (date == NULL || !date[0]) return NULL;
	Picture *plate = NULL;
	if (phone_unread() > 0) {
		char with_mail[GS_STR_LEN + 2];
		snprintf(with_mail, sizeof(with_mail), "%sm", date);
		plate = get_picture("ui", with_mail);
	}
	return plate != NULL ? plate : get_picture("ui", date);
}
/* The left edge of the phone's picture when it is up (TOP_W if none is drawn there). */
float phone_left_edge(void)
{
	const int *n = config.num;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin == NULL) return (TOP_W - 172.0f) / 2.0f;
	float k = (float)n[NUM_PHONE_SIZE] / (float)n[NUM_PHONE_SCREEN_H];
	float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
	return centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k;
}
/* ---------- the phone: drawing ---------- */
static float phone_text_width(const char *text, float scale)
{
	float previous = swap_measure_scale(scale);
	float width = measure_text(text, strlen(text), NULL);
	swap_measure_scale(previous);
	return width;
}

/* Where the phone is drawn across the scene (x0..x1, scene units), as draw_phone_at places it
   in use: a phone upright shows only this part, larger (Reader). */
void phone_extent(float *x0, float *x1)
{
	const int *n = config.num;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin != NULL) {
		float k = (float)n[NUM_PHONE_SIZE] / (float)n[NUM_PHONE_SCREEN_H];
		float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
		*x0 = centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k;
		*x1 = *x0 + (float)skin->width * k;
	} else {
		*x0 = (TOP_W - 172.0f) / 2.0f;
		*x1 = *x0 + 172.0f;
	}
	*x0 = fmaxf(*x0 - 4.0f, 0.0f);
	*x1 = fminf(*x1 + 4.0f, TOP_W);
}

/* Hints on the phone's own screen: a controller's buttons; none on a phone upright,
   where the page below has touch buttons and says what to tap */
#define PHONE_HINT(text) (phone_bar_active() ? "" : HINT(text))

/* The mail being read can be answered: reply words, not answered yet */
static int phone_can_reply(void)
{
	static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
	char words[PHONE_MAX_WORDS][GS_NAME_LEN];
	phone_body(phone_reading, body, sizeof(body));
	int word_count = phone_parse_body(body, plain, sizeof(plain), words);
	return phone_field(phone_reading, 'v')[0] != '\0' && word_count > 0 && phone_field(phone_reading, 'a')[0] == '\0';
}

static void draw_phone_at(int blank);
void draw_phone(void)
{
	draw_phone_at(0);
}

/* The phone shown without input ("phone up"), or sliding away: the game's phone, blank screen. */
void draw_phone_shown(void)
{
	if (phone_anim > 0.001f) draw_phone_at(1);
}

/* "phone screen page TEXT": a page read on the phone (STEINS;GATE's @channel threads), TEXT or
   "file:PATH" in the game folder, wrapped on a white sheet and scrolled down slowly from two
   seconds after it appears, as the game scrolls its browser. */
static void draw_phone_page(const char *source, float sx, float top, float sw, float bottom, float tz)
{
	static char cached_source[GS_STR_LEN], text[PHONE_BODY_MAX];
	static u32 since;
	if (strcmp(cached_source, source) != 0) {   /* a new page: loaded once, timed from now */
		snprintf(cached_source, sizeof(cached_source), "%s", source);
		since = now_ms();
		text[0] = '\0';
		if (!strncmp(source, "file:", 5) && strstr(source, "..") == NULL) {
			char path[600];
			size_t length = 0;
			snprintf(path, sizeof(path), "%s/%s", game_dir, source + 5);
			unsigned char *data = read_file(path, &length);
			if (data != NULL) {
				if (length >= sizeof(text)) length = sizeof(text) - 1;
				memcpy(text, data, length);
				text[length] = '\0';
				free(data);
			}
		} else {
			snprintf(text, sizeof(text), "%s", source);
		}
	}
	const u32 ink = C2D_Color32(20, 20, 30, 255);
	const float scale = 0.3f, line_h = 9.5f, width = sw - 10;
	rect(sx + 2, top + 2, sw - 4, bottom - top - 4, C2D_Color32(250, 250, 250, 255), tz - 0.0005f);
	int shown = (int)((bottom - top - 8) / line_h);
	if (shown < 1) shown = 1;
	/* the lines, wrapped at spaces (a word too long for a line is cut) */
	static const char *starts[1024];
	static int lengths[1024];
	int count = 0;
	for (const char *p = text; *p && count < 1024; ) {
		const char *q = p, *good_end = NULL;
		char row[512];
		size_t len = 0;
		while (*q && *q != '\n' && len + 1 < sizeof(row)) {
			row[len++] = *q++;
			row[len] = '\0';
			if (phone_text_width(row, scale) > width) { --q; --len; break; }
			if (*q == ' ' || *q == '\0' || *q == '\n') good_end = q;
		}
		if (*q && *q != '\n' && good_end != NULL) q = good_end;
		if (q == p && *q != '\n') ++q;   /* never stuck (a blank line stays empty) */
		starts[count] = p;
		lengths[count++] = (int)(q - p);
		p = q;
		while (*p == ' ') ++p;
		if (*p == '\n') ++p;
	}
	float elapsed = (float)(now_ms() - since) / 1000.0f;
	int scroll = elapsed > 2.0f ? (int)((elapsed - 2.0f) / 0.45f) : 0;
	if (scroll > count - shown) scroll = count - shown > 0 ? count - shown : 0;
	for (int i = 0; i < shown && scroll + i < count; ++i) {
		char row[512];
		snprintf(row, sizeof(row), "%.*s", lengths[scroll + i], starts[scroll + i]);
		draw_line(row, sx + 6, top + 5 + (float)i * line_h, scale, ink, tz, width);
	}
}

/* The shown phone's screen ("phone screen KIND A B C"): dark, receiving, calling NAME NUMBER,
   gotmail, mail WHEN, attach WHEN, video, address NAMES SELECTED POPUP, outgoing, sent. */
static void draw_phone_screen(float sx, float sy, float sw, float sh)
{
	const float z = Z_BOX - 0.03f, tz = Z_BOX - 0.02f;
	const u32 black = C2D_Color32(6, 8, 10, 255), white = C2D_Color32(250, 250, 250, 255);
	const u32 ink = C2D_Color32(20, 20, 30, 255), head = C2D_Color32(30, 80, 200, 255);
	const u32 red = C2D_Color32(220, 30, 30, 255), dim = C2D_Color32(120, 120, 130, 255);
	const char *spec = gs_variable_text(&state, "_phscr");
	char kind[24] = "dark", arg[3][GS_STR_LEN] = {"", "", ""};
	if (spec != NULL && spec[0]) {   /* KIND, then up to three arguments, byte 31 between */
		const char *p = spec;
		for (int part = 0; part < 4; ++part) {
			const char *end = strchr(p, 31);
			size_t length = end ? (size_t)(end - p) : strlen(p);
			char *out = part == 0 ? kind : arg[part - 1];
			size_t size = part == 0 ? sizeof(kind) : sizeof(arg[0]);
			snprintf(out, size, "%.*s", (int)(length < size ? length : size - 1), p);
			if (!end) break;
			p = end + 1;
		}
	}
	rect(sx, sy, sw, sh, black, z);
	if (!strcmp(kind, "dark")) return;
	Picture *bar = config.images[IMG_PHONE_BAR][0] ? ui_image(IMG_PHONE_BAR) : NULL;
	float top = sy;
	if (bar != NULL) {   /* the status bar, as on every screen of the game's phone */
		float hb = sw * (float)bar->height / (float)bar->width;
		C2D_DrawImageAt(bar->image, sx, sy, z + 0.002f, NULL, sw / (float)bar->width, hb / (float)bar->height);
		top += hb;
	}
	float h = sy + sh - top, cx = sx + sw / 2;
	float clock = (float)(now_ms() % 100000u) / 1000.0f;
	if (!strcmp(kind, "receiving") || !strcmp(kind, "calling") || !strcmp(kind, "sent")) {
		const char *title = kind[0] == 'r' ? "Receiving" : kind[0] == 'c' ? "Calling" : "Mail sent";
		float w = phone_text_width(title, 0.36f);
		float by = top + (kind[0] == 'c' ? h * 0.18f : h * 0.38f);
		draw_line(title, cx - w / 2, by, 0.36f, white, tz, sw);
		if (kind[0] != 's') {   /* a ring of dots going round */
			int lit = (int)(clock * 12.0f) % 16;
			for (int i = 0; i < 16; ++i) {
				int side = i / 4, step = i % 4;
				float bx = side == 0 ? cx - w / 2 - 4 + step * (w + 8) / 4 : side == 1 ? cx + w / 2 + 4
					: side == 2 ? cx + w / 2 + 4 - step * (w + 8) / 4 : cx - w / 2 - 4;
				float dy = side == 1 ? -3 + step * 4.5f : side == 3 ? 15 - step * 4.5f : side == 0 ? -3 : 15;
				u32 col = ((i - lit + 16) % 16) < 4 ? white : C2D_Color32(90, 90, 100, 255);
				rect(bx, by + dy, 1.6f, 1.6f, col, tz);
			}
		}
		if (kind[0] == 'c') {
			draw_line(arg[0], sx + 8, top + h * 0.56f, 0.33f, white, tz, sw - 12);
			draw_line(arg[1], sx + 8, top + h * 0.56f + 11, 0.45f, white, tz, sw - 12);
		}
		return;
	}
	if (!strcmp(kind, "page")) {   /* a page being read (held up close, as a video) */
		draw_phone_page(arg[0], sx, top, sw, sy + sh, tz);
		return;
	}
	if (!strcmp(kind, "video")) {   /* a video playing: static */
		unsigned seed = now_ms() / 50u;
		for (int i = 0; i < 2600; ++i) {   /* fine grain, as the game's */
			seed = seed * 1103515245u + 12345u;
			float x = sx + (float)((seed >> 8) % 1000u) / 1000.0f * sw;
			seed = seed * 1103515245u + 12345u;
			float y = top + (float)((seed >> 8) % 1000u) / 1000.0f * h;
			u8 v = (u8)(60 + (seed >> 20) % 140u);
			rect(x, y, 0.7f, 0.7f, C2D_Color32(v, v, v, 200), tz);
		}
		return;
	}
	Picture *wall = config.images[IMG_PHONE_BG][0] ? ui_image(IMG_PHONE_BG) : NULL;
	if (!strcmp(kind, "gotmail")) {
		if (wall != NULL) C2D_DrawImageAt(wall->image, sx, top, z + 0.001f, NULL, sw / (float)wall->width, h / (float)wall->height);
		rect(sx + 3, top + h * 0.3f, sw - 6, h * 0.36f, white, tz - 0.001f);
		const char *got = "You've got mail.";
		float w = phone_text_width(got, 0.36f);
		Picture *icon = config.images[IMG_PHONE_MAIL_ICON][0] ? ui_image(IMG_PHONE_MAIL_ICON) : NULL;
		if (icon != NULL) C2D_DrawImageAt(icon->image, cx - 6, top + h * 0.34f, tz, NULL, 12.0f / icon->width, 8.0f / icon->height);
		draw_line(got, cx - w / 2, top + h * 0.47f, 0.36f, red, tz, sw);
		return;
	}
	/* the rest: a blue title strip and a white sheet, as the game's mail screens */
	const char *title = !strcmp(kind, "address") ? "Address book" : !strcmp(kind, "outgoing") ? "Outgoing" : "Receive mail";
	rect(sx, top, sw, 11, head, tz - 0.001f);
	draw_line(title, sx + 4, top, 0.32f, white, tz, sw - 6);
	rect(sx, top + 11, sw, h - 11, white, z + 0.001f);
	float y = top + 13;
	if (!strcmp(kind, "address")) {   /* NAMES (| between), SELECTED, POPUP (Call / Mail) */
		int selected = atoi(arg[1]), row = 0;
		const char *p = arg[0];
		while (*p && y < top + h - 9) {
			const char *end = strchr(p, '|');
			char name[64];
			size_t length = end ? (size_t)(end - p) : strlen(p);
			snprintf(name, sizeof(name), "%.*s", (int)(length < sizeof(name) ? length : sizeof(name) - 1), p);
			if (row == selected) rect(sx + 1, y, sw - 2, 10, C2D_Color32(250, 160, 120, 255), tz - 0.0005f);
			draw_line(name, sx + 4, y, 0.32f, ink, tz, sw - 8);
			y += 10;
			++row;
			if (!end) break;
			p = end + 1;
		}
		if (arg[2][0]) {   /* the small menu over the list */
			float py = top + h * 0.45f;
			rect(sx + 6, py, sw - 12, h * 0.4f, C2D_Color32(230, 90, 60, 255), tz + 0.001f);
			rect(sx + 7, py + 1, sw - 14, h * 0.4f - 2, white, tz + 0.002f);
			char line[48];
			snprintf(line, sizeof(line), "> %s", arg[2]);
			draw_line(line, sx + 10, py + 2, 0.32f, red, tz + 0.003f, sw - 16);
		}
		return;
	}
	int k = phone_mail_count();   /* mail / attach / outgoing: the newest mail */
	if (k < 1) return;
	if (!strcmp(kind, "outgoing")) {
		char line[GS_STR_LEN + 8];
		draw_line(phone_field(k, 'f'), sx + 4, y, 0.32f, ink, tz, sw - 8);
		snprintf(line, sizeof(line), "%s", phone_field(k, 's'));
		draw_line(line, sx + 4, y + 10, 0.32f, ink, tz, sw - 8);
		static char body[PHONE_BODY_MAX];
		phone_body(k, body, sizeof(body));
		draw_wrapped(body, sx + 4, y + 21, sw - 8, 0.3f, ink, tz);
		return;
	}
	if (arg[0][0]) draw_line(arg[0], sx + 4, y, 0.32f, ink, tz, sw - 8);   /* when it came */
	draw_line(phone_field(k, 'f'), sx + 4, y + 10, 0.32f, ink, tz, sw - 8);
	if (!strcmp(kind, "attach")) {
		float by = y + 24;
		rect(sx + 5, by, sw - 10, h * 0.4f, C2D_Color32(230, 90, 60, 255), tz - 0.0005f);
		rect(sx + 6, by + 1, sw - 12, h * 0.4f - 2, white, tz - 0.0004f);
		draw_line("> Attachments", sx + 9, by + 2, 0.3f, red, tz, sw - 16);
	} else {
		rect(sx + 3, y + 21, sw - 6, 0.6f, dim, tz);
		static char body[PHONE_BODY_MAX];
		phone_body(k, body, sizeof(body));
		char *mark = strstr(body, "[Attachment]");   /* the attachment is a separate screen */
		if (mark) *mark = '\0';
		draw_wrapped(body, sx + 4, y + 23, sw - 8, 0.3f, ink, tz);
	}
}

static void draw_phone_at(int blank)
{
	{   /* the status plate ("phone date IMG"): top left while the phone is up, fading with it */
		const char *date = gs_variable_text(&state, "_phdate");
		/* shown while the player uses the phone, or while the story has something on its screen
		   (not on a dark one, as during the opening call) */
		const char *scr = gs_variable_text(&state, "_phscr");
		int on_screen = !blank || (scr != NULL && scr[0] && strncmp(scr, "dark", 4) != 0);
		(void)date;
		/* with "phone plate on" the scene draws it already */
		Picture *plate = on_screen && !gs_variable_number(&state, "_phplate") ? date_plate_picture() : NULL;
		if (plate != NULL) {
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, phone_anim);
			C2D_DrawImageAt(plate->image, (float)SCENE_X + (float)config.num[NUM_PHONE_DATE_X],
				(float)config.num[NUM_PHONE_DATE_Y], Z_OVERLAY, &tint, 1.0f, 1.0f);
		}
	}
	const u32 frame = C2D_Color32(34, 36, 42, 255), edge = C2D_Color32(70, 74, 84, 255);
	const u32 screen = C2D_Color32(14, 20, 26, 255), bar = C2D_Color32(28, 44, 56, 255);
	const u32 text = C2D_Color32(225, 232, 236, 255), dim = C2D_Color32(140, 156, 165, 255);
	const u32 accent = theme_accent(), unread = C2D_Color32(90, 190, 255, 255);
	float shake = 0.0f;
	if (phone_mode == PHONE_CALL && fmodf(phone_clock, 1.2f) < 0.6f) {
		shake = sinf(phone_clock * 60.0f) * 2.0f;   /* ringing: the phone buzzes */
	}
	const int *n = config.num;
	float slide = 1.0f - phone_anim;
	slide = slide * slide * 260.0f;   /* slides up from below the screen */
	/* in use: the scene dimmed behind it (not with the game's own phone: it keeps the scene) */
	if (!blank && !(config.images[IMG_PHONE][0] && n[NUM_PHONE_SCREEN_W] > 0))
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)(120 * phone_anim)), Z_OVERLAY - 0.02f);
	float sx, sy, sw, sh;
	Picture *skin = config.images[IMG_PHONE][0] != '\0' && n[NUM_PHONE_SCREEN_W] > 0 && n[NUM_PHONE_SCREEN_H] > 0
		? get_picture("ui", config.images[IMG_PHONE]) : NULL;
	if (skin != NULL) {
		/* the game's own phone: scaled so its screen is 200 high, the screen near the top (the
		   rest of the phone, a keypad, may go off the bottom) */
		float size = (float)n[NUM_PHONE_SIZE], top = (float)n[NUM_PHONE_Y] + slide;
		float centre = n[NUM_PHONE_X] > 0 ? (float)SCENE_X + (float)n[NUM_PHONE_X] : TOP_W / 2.0f;
		const char *screen_kind = gs_variable_text(&state, "_phscr");
		if (blank && screen_kind != NULL && (!strncmp(screen_kind, "video", 5) || !strncmp(screen_kind, "page", 4))) {
			/* a video on it: held up close, the screen filling the view, the scene in a white haze */
			rect(0, 0, TOP_W, TOP_H, C2D_Color32(235, 235, 235, (u8)(210 * phone_anim)), Z_BOX - 0.05f);
			size = TOP_H * 1.12f;
			top = -TOP_H * 0.04f + slide;
			centre = TOP_W * 0.43f;
		}
		float k = size / (float)n[NUM_PHONE_SCREEN_H];
		float px = centre - ((float)n[NUM_PHONE_SCREEN_X] + (float)n[NUM_PHONE_SCREEN_W] / 2.0f) * k + shake;
		float py = top - (float)n[NUM_PHONE_SCREEN_Y] * k;
		/* behind the text box, over the characters, as in the game (its screen stays above the
		   box; the keypad goes under it) */
		C2D_DrawImageAt(skin->image, px, py, Z_BOX - 0.04f, NULL, k, k);
		sx = px + (float)n[NUM_PHONE_SCREEN_X] * k + 1.0f;   /* inside the screen's own edge */
		sy = top + 1.0f;
		sw = (float)n[NUM_PHONE_SCREEN_W] * k - 2.0f;
		sh = size - 2.0f;
		if (blank) {   /* shown, not in use: what the story puts on its screen ("phone screen") */
			draw_phone_screen(sx, sy, sw, sh);
			return;
		}
	} else {
		const float w = 172.0f, h = 234.0f, x = (TOP_W - w) / 2.0f + shake, y = 3.0f + slide;
		rect(x - 1, y - 1, w + 2, h + 2, edge, Z_OVERLAY - 0.01f);
		rect(x, y, w, h, frame, Z_OVERLAY);
		rect(x + w / 2 - 16, y + 7, 32, 3, edge, Z_OVERLAY + 0.01f);   /* the speaker */
		rect(x + w / 2 - 12, y + h - 13, 24, 9, edge, Z_OVERLAY + 0.01f);   /* the button */
		sx = x + 7;
		sy = y + 18;
		sw = w - 14;
		sh = h - 34;
		if (blank) {
			rect(sx, sy, sw, sh, C2D_Color32(6, 8, 10, 255), Z_OVERLAY + 0.01f);
			return;
		}
	}
	/* the game's own screen graphics, when it has them: a status bar, a wallpaper, the inbox's
	   title strip and a sheet for reading mail (phone_bar_img, _bg_img, _title_img, _paper_img) */
	Picture *bar_img = skin && config.images[IMG_PHONE_BAR][0] ? get_picture("ui", config.images[IMG_PHONE_BAR]) : NULL;
	Picture *bg_img = skin && config.images[IMG_PHONE_BG][0] ? get_picture("ui", config.images[IMG_PHONE_BG]) : NULL;
	Picture *title_img = skin && config.images[IMG_PHONE_TITLE][0] ? get_picture("ui", config.images[IMG_PHONE_TITLE]) : NULL;
	Picture *paper_img = skin && config.images[IMG_PHONE_PAPER][0] ? get_picture("ui", config.images[IMG_PHONE_PAPER]) : NULL;
	if (bar_img != NULL) {
		float hb = sw * (float)bar_img->height / (float)bar_img->width;
		C2D_DrawImageAt(bar_img->image, sx, sy, Z_OVERLAY + 0.02f, NULL, sw / (float)bar_img->width,
			hb / (float)bar_img->height);
		Picture *icon = config.images[IMG_PHONE_MAIL_ICON][0] ? ui_image(IMG_PHONE_MAIL_ICON) : NULL;
		if (icon != NULL && phone_unread() > 0) {   /* unread mail: an envelope left of the battery */
			float ih = hb * 0.62f, iw = ih * (float)icon->width / (float)icon->height;
			C2D_DrawImageAt(icon->image, sx + sw * 0.74f - iw, sy + (hb - ih) / 2, Z_OVERLAY + 0.03f, NULL,
				iw / (float)icon->width, ih / (float)icon->height);
		}
		sy += hb;
		sh -= hb;
	}
	if (bg_img != NULL) {
		C2D_DrawImageAt(bg_img->image, sx, sy, Z_OVERLAY + 0.01f, NULL, sw / (float)bg_img->width,
			sh / (float)bg_img->height);
	} else {
		rect(sx, sy, sw, sh, screen, Z_OVERLAY + 0.01f);
	}
	float head = 14.0f;   /* the header's height (the inbox's title strip may be taller) */
	if (title_img != NULL && phone_mode == PHONE_LIST) {
		head = sw * (float)title_img->height / (float)title_img->width;
		C2D_DrawImageAt(title_img->image, sx, sy, Z_OVERLAY + 0.02f, NULL, sw / (float)title_img->width,
			head / (float)title_img->height);
	} else if ((bg_img == NULL || phone_mode != PHONE_LIST) && phone_mode != PHONE_MENU) {
		rect(sx, sy, sw, 14, bar, Z_OVERLAY + 0.02f);
	}
	const float tz = Z_OVERLAY_TEXT;
	int count = phone_mail_count();

	if (phone_mode == PHONE_MENU) {   /* the game's menu icons, 2 x 2; the cursor's one lit */
		Picture *icons = ui_image(IMG_PHONE_MENU);
		if (icons != NULL) {
			float size = fminf(sw * 0.3f, sh * 0.28f);
			for (int i = 0; i < 4; ++i) {
				float cx = sx + sw * (i % 2 ? 0.7f : 0.3f), cy = sy + sh * (i / 2 ? 0.66f : 0.36f);
				draw_grid_cell(icons, 4, 2, i, i == phone_menu_cursor, cx - size / 2, cy - size / 2,
					size, size, tz);
				hot_add(cx - size / 2, cy - size / 2, size, size, &phone_menu_cursor, i);
			}
		}
		draw_line(PHONE_HINT("A open   B close"), sx + 6, sy + sh - 13, 0.33f, dim, tz, sw - 12);
		return;
	}

	if (phone_mode == PHONE_CALL) {
		draw_line("Incoming call", sx + 4, sy + 1, 0.36f, dim, tz, sw - 8);
		float scale = 0.62f, width = phone_text_width(phone_caller, scale);
		if (width > sw - 10) { scale *= (sw - 10) / width; width = sw - 10; }
		draw_line(phone_caller, sx + (sw - width) / 2, sy + 52, scale, text, tz, sw - 10);
		if (fmodf(phone_clock, 1.2f) < 0.6f) {
			draw_line("((( ringing )))", sx + 40, sy + 84, 0.4f, accent, tz, sw - 20);
		}
		if (phone_ring_total > 0.0f) {   /* how long it keeps ringing */
			float left = phone_ring_left / phone_ring_total;
			rect(sx + 10, sy + 108, (sw - 20) * (left > 0 ? left : 0), 3, accent, tz);
		}
		const char *labels[2] = {phone_bar_active() ? "Answer" : HINT("A Answer"), phone_bar_active() ? "Ignore" : HINT("B Ignore")};
		const u32 colors[2] = {C2D_Color32(40, 150, 80, 255), C2D_Color32(170, 50, 50, 255)};
		for (int i = 0; i < 2; ++i) {
			float bx = sx + 6 + (float)i * (sw / 2), bw = sw / 2 - 12, by = sy + sh - 44;
			if (phone_choice == i) rect(bx - 2, by - 2, bw + 4, 30, text, tz - 0.005f);
			rect(bx, by, bw, 26, colors[i], tz - 0.004f);
			draw_line(labels[i], bx + 6, by + 6, 0.4f, text, tz, bw - 12);
			hot_add(bx, by, bw, 26, &phone_choice, i);
		}
		return;
	}

	if (phone_mode == PHONE_DMAIL) {
		draw_line("TO THE PAST", sx + 4, sy + 1, 0.38f, C2D_Color32(255, 110, 110, 255), tz, sw - 8);
		draw_line("Send to the past:", sx + 6, sy + 20, 0.38f, dim, tz, sw - 12);
		float row_y = sy + 38;
		for (int i = 0; i < phone_dmail_count; ++i, row_y += 30) {
			if (i == phone_choice) rect(sx + 3, row_y - 2, sw - 6, 28, C2D_Color32(80, 40, 46, 255), tz - 0.005f);
			draw_wrapped(phone_dmail[i], sx + 7, row_y, sw - 14, 0.36f, i == phone_choice ? text : dim, tz);
			hot_add(sx + 3, row_y - 2, sw - 6, 28, &phone_choice, i);
		}
		draw_line(PHONE_HINT("A send   B don't send"), sx + 6, sy + sh - 14, 0.34f, dim, tz, sw - 12);
		return;
	}

	if (phone_mode == PHONE_READ && phone_reading >= 1 && phone_reading <= count) {
		int k = phone_reading;
		static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
		char words[PHONE_MAX_WORDS][GS_NAME_LEN];
		phone_body(k, body, sizeof(body));
		int word_count = phone_parse_body(body, plain, sizeof(plain), words);
		const char *reply_var = phone_field(k, 'v'), *sent = phone_field(k, 'a');
		draw_line("Mail", sx + 4, sy + 1, 0.36f, dim, tz, sw - 8);
		/* the sheet reaches the hint line, or the reply words when there are some */
		int replying = reply_var[0] != '\0' && word_count > 0 && sent[0] == '\0';
		int word_rows = 1;   /* rows the reply words take (as they are laid out below) */
		if (replying) {
			float cx = sx + 5;
			for (int i = 0; i < word_count; ++i) {
				float cw = phone_text_width(words[i], 0.34f) + 8;
				if (cx + cw > sx + sw - 4) { cx = sx + 5; ++word_rows; }
				cx += cw + 4;
			}
		}
		/* words that would take more than one row: one at a time, < word >, so the body keeps
		   the room (the small phones of the games' own skins) */
		int word_chip = word_rows > 1;
		if (word_chip) word_rows = 1;
		/* the chip stands where the hint was (its arrows say Left/Right) */
		float base = sy + sh - (replying ? (word_chip ? 16.0f : 16.0f + 15.0f * word_rows)
			: sent[0] != '\0' ? 30.0f : 16.0f);
		const float body_top = 44.0f;   /* below From, the subject and the rule */
		u32 ink = text, ink_head = accent;
		if (paper_img != NULL) {   /* the mail on the game's white sheet, in dark ink */
			C2D_DrawImageAt(paper_img->image, sx + 2, sy + 15, Z_OVERLAY + 0.02f, NULL,
				(sw - 4) / (float)paper_img->width, (base - sy - 18) / (float)paper_img->height);
			ink = C2D_Color32(30, 30, 40, 255);
			ink_head = C2D_Color32(30, 70, 150, 255);
		}
		char header[GS_STR_LEN + 8];
		/* a sent mail's sender field already says "To: ..." */
		snprintf(header, sizeof(header), strncmp(phone_field(k, 'f'), "To: ", 4) ? "From: %s" : "%s", phone_field(k, 'f'));
		draw_line(header, sx + 7, sy + 17, 0.35f, ink_head, tz, sw - 14);
		draw_line(phone_field(k, 's'), sx + 7, sy + 28, 0.35f, ink, tz, sw - 14);
		rect(sx + 6, sy + 41, sw - 12, 1, paper_img ? C2D_Color32(170, 170, 180, 255) : C2D_Color32(60, 80, 92, 255), tz);
		{   /* the body, wrapped, from phone_scroll on, as many lines as the sheet holds; the
			   reply words ([[word]]) in blue as in the game */
			const float scale = 0.34f, line_h = 11.0f, width = sw - 14;
			const u32 word_ink = C2D_Color32(40, 90, 200, 255);
			int shown_lines = (int)((base - 4 - (sy + body_top)) / line_h);
			if (shown_lines < 1) shown_lines = 1;
			static char marked[PHONE_BODY_MAX];
			size_t mlen = 0;   /* the body with [[ and ]] as single bytes 1 and 2 */
			for (const char *b = body; *b && mlen + 1 < sizeof(marked); ++b) {
				if (b[0] == '[' && b[1] == '[') { marked[mlen++] = 1; ++b; }
				else if (b[0] == ']' && b[1] == ']') { marked[mlen++] = 2; ++b; }
				else marked[mlen++] = *b;
			}
			marked[mlen] = '\0';
			int line = 0, in_word = 0;
			const char *p = marked;
			while (*p) {
				/* one line: as many words as fit (a word too long for a line is cut) */
				char row[512], bare[512];
				size_t len = 0, blen = 0, good = 0;
				const char *q = p, *good_end = p;
				while (*q && *q != '\n' && len + 1 < sizeof(row)) {
					char ch = *q++;
					row[len++] = ch;
					if (ch != 1 && ch != 2) bare[blen++] = ch;
					bare[blen] = '\0';
					if (blen > 0 && phone_text_width(bare, scale) > width) { --q; --len; break; }
					if (*q == ' ' || *q == '\0' || *q == '\n') { good = len; good_end = q; }
				}
				if (*q && *q != '\n' && good > 0) { len = good; q = good_end; }
				if (len == 0 && *q && *q != '\n') { row[0] = *q++; len = 1; }   /* never stuck */
				row[len] = '\0';
				int visible_row = line >= phone_scroll && line < phone_scroll + shown_lines;
				float x = sx + 7, y = sy + body_top + (line - phone_scroll) * line_h;
				char piece[512];
				size_t plen = 0;
				for (size_t c = 0; c <= len; ++c) {   /* pieces between the word marks */
					char ch = row[c];
					if (ch == 1 || ch == 2 || ch == '\0') {
						piece[plen] = '\0';
						if (plen > 0 && visible_row) {
							draw_line(piece, x, y, scale, in_word ? word_ink : ink, tz, width);
							if (in_word) rect(x, y + 9.5f, phone_text_width(piece, scale), 0.6f, word_ink, tz);
						}
						if (plen > 0) x += phone_text_width(piece, scale);
						plen = 0;
						if (ch == 1) in_word = 1;
						if (ch == 2) in_word = 0;
					} else if (plen + 1 < sizeof(piece)) {
						piece[plen++] = ch;
					}
				}
				++line;
				while (*q == ' ') ++q;
				if (*q == '\n') ++q;
				p = q;
			}
			phone_body_lines = line;
			phone_body_shown = shown_lines;
			if (line > shown_lines) {   /* more above / below: a small bar at the right */
				float track = base - 4 - (sy + body_top), bar = track * shown_lines / line;
				rect(sx + sw - 4, sy + body_top + track * phone_scroll / line, 2, bar, C2D_Color32(120, 130, 150, 255), tz);
			}
		}
		if (reply_var[0] != '\0' && word_count > 0 && sent[0] == '\0') {
			float cx = sx + 5, cy = base + 1;   /* one row of words above the hint */
			if (word_chip) {
				cy = sy + sh - 15;
				char chip[GS_NAME_LEN + 16];
				snprintf(chip, sizeof(chip), "< %s >", words[phone_word]);
				float cw = fminf(phone_text_width(chip, 0.34f) + 8, sw - 10);
				rect(sx + (sw - cw) / 2, cy, cw, 13, C2D_Color32(40, 120, 200, 255), tz - 0.005f);
				draw_line(chip, sx + (sw - cw) / 2 + 4, cy + 1, 0.34f, text, tz, cw - 4);
				hot_add(sx + (sw - cw) / 2, cy, cw, 13, &phone_word, phone_word);
			}
			for (int i = 0; i < word_count && !word_chip; ++i) {
				float cw = phone_text_width(words[i], 0.34f) + 8;
				if (cx + cw > sx + sw - 4) { cx = sx + 5; cy += 15; }
				rect(cx, cy, cw, 13, i == phone_word ? C2D_Color32(40, 120, 200, 255)
					: C2D_Color32(30, 50, 66, 255), tz - 0.005f);
				draw_line(words[i], cx + 4, cy + 1, 0.34f, i == phone_word ? text : unread, tz, cw);
				hot_add(cx, cy, cw, 13, &phone_word, i);
				cx += cw + 4;
			}
			if (!word_chip) draw_line(PHONE_HINT("Left/Right word  A reply"), sx + 5, sy + sh - 13, 0.31f, dim, tz,
				sw - 10);
		} else {
			if (sent[0] != '\0') {
				char line[GS_STR_LEN];
				snprintf(line, sizeof(line), "Replied: %s", sent);
				draw_line(line, sx + 5, base + 1, 0.34f, unread, tz, sw - 10);
			}
			draw_line(PHONE_HINT("B back"), sx + 5, sy + sh - 13, 0.31f, dim, tz, sw - 10);
		}
		return;
	}

	/* the inbox */
	if (phone_note_left > 0.0f) {
		rect(sx + 4, sy + sh - 32, sw - 8, 15, C2D_Color32(30, 70, 40, 255), tz - 0.005f);
		draw_line(phone_note, sx + 8, sy + sh - 31, 0.34f, C2D_Color32(220, 255, 220, 255), tz, sw - 16);
	}
	char title[32];
	int unread_count = phone_unread();
	if (title_img != NULL) {   /* the strip is the title: the count goes small, at its right */
		snprintf(title, sizeof(title), unread_count ? "%d new" : "", unread_count);
		draw_line(title, sx + sw - 4 - phone_text_width(title, 0.34f), sy + head - 12, 0.34f, text, tz, sw - 8);
	} else {
		snprintf(title, sizeof(title), unread_count ? "Inbox (%d new)" : "Inbox", unread_count);
		draw_line(title, sx + 4, sy + 1, 0.36f, text, tz, sw - 8);
	}
	if (count == 0) {
		draw_line("No mail", sx + sw / 2.0f - 18.0f, sy + sh / 2.0f - 8.0f, 0.42f, dim, tz, sw - 8);
	}
	const int visible = (int)((sh - head - 18.0f) / 33.0f);
	int at = count - 1 - phone_cursor;   /* the cursor's row, newest mail at the top */
	int scroll = at >= visible ? at - visible + 1 : 0;
	float row_y = sy + head + 3;
	for (int row = 0; row < visible; ++row) {
		int index = count - 1 - (scroll + row);   /* 0-based mail index */
		if (index < 0) break;
		int k = index + 1;
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", k);
		int is_new = gs_variable_number(&state, name) == 0;
		if (index == phone_cursor) {
			rect(sx + 2, row_y - 1, sw - 4, 31, bg_img != NULL ? C2D_Color32(70, 110, 190, 200)
				: C2D_Color32(36, 62, 80, 255), tz - 0.005f);
			rect(sx + 2, row_y - 1, 2, 31, C2D_Color32(235, 245, 255, 255), tz);   /* the cursor's edge */
		} else if (bg_img != NULL) {
			rect(sx + 2, row_y - 1, sw - 4, 31, C2D_Color32(10, 20, 50, 140), tz - 0.006f);
		}
		if (is_new) rect(sx + 5, row_y + 5, 5, 5, unread, tz);
		draw_line(phone_field(k, 'f'), sx + 14, row_y + 1, 0.37f, is_new ? text : dim, tz, sw - 20);
		draw_line(phone_field(k, 's'), sx + 14, row_y + 14, 0.33f, dim, tz, sw - 20);
		hot_add(sx + 2, row_y - 1, sw - 4, 31, &phone_cursor, index);
		row_y += 33;
	}
	draw_line(PHONE_HINT("A read   B close"), sx + 6, sy + sh - 13, 0.33f, dim, tz, sw - 12);
}

/* A notice when mail arrives, and the unread count while playing. */
void draw_phone_status(void)
{
	if (phone_toast_left > 0.0f) {
		float alpha = phone_toast_left < 0.5f ? phone_toast_left / 0.5f : 1.0f;
		float width = phone_text_width(phone_toast, 0.42f) + 14;
		rect((TOP_W - width) / 2, 6, width, 18, C2D_Color32(20, 40, 60, (u8)(220 * alpha)), Z_HEADER);
		draw_line(phone_toast, (TOP_W - width) / 2 + 7, 8, 0.42f,
			C2D_Color32(220, 240, 255, (u8)(255 * alpha)), Z_HEADER_TEXT, width);
	}
	if (phone_note_left > 0.0f) {
		float width = phone_text_width(phone_note, 0.42f) + 14;
		rect((TOP_W - width) / 2, 26, width, 18, C2D_Color32(30, 60, 30, 220), Z_HEADER);
		draw_line(phone_note, (TOP_W - width) / 2 + 7, 28, 0.42f, C2D_Color32(220, 255, 220, 255),
			Z_HEADER_TEXT, width);
	}
	int unread = phone_unread();
	/* a game with its own phone (phone_img) says so with the "New mail" notice only */
	if (unread > 0 && (waiting == PLAY_TEXT || waiting == PLAY_MENU) && !config.images[IMG_PHONE][0]) {
		char badge[32];
		snprintf(badge, sizeof(badge), HINT("Mail %d (Right)"), unread);   /* D-pad right opens the phone */
		rect(4, 4, phone_text_width(badge, 0.4f) + 10, 16, C2D_Color32(20, 80, 140, 220), Z_HEADER);
		draw_line(badge, 9, 6, 0.4f, C2D_Color32(235, 245, 255, 255), Z_HEADER_TEXT, 0.0f);
	}
}
static void phone_input(u32 down, float dt)
{
	int count = phone_mail_count();
	if (phone_mode == PHONE_CALL) {
		if (phone_ring_total > 0.0f) {
			phone_ring_left -= dt;
			if (phone_ring_left <= 0.0f) {
				phone_answer(0);
				return;
			}
		}
		if (down & (KEY_DLEFT | KEY_DRIGHT)) phone_choice = !phone_choice;
		if (down & KEY_B) phone_answer(0);
		else if (down & KEY_A) phone_answer(phone_choice == 0);
		return;
	}
	if (phone_mode == PHONE_DMAIL) {
		if ((down & KEY_DDOWN) && phone_dmail_count > 0) phone_choice = (phone_choice + 1) % phone_dmail_count;
		if ((down & KEY_DUP) && phone_dmail_count > 0)
			phone_choice = (phone_choice + phone_dmail_count - 1) % phone_dmail_count;
		if (down & KEY_B) {
			gs_variable_set_number(&state, phone_var, 0);
			backlog_push("", 0, "(No D-mail sent)");
			phone_close();
		} else if ((down & KEY_A) && phone_choice < phone_dmail_count) {
			gs_variable_set_number(&state, phone_var, phone_choice + 1);
			char entry[GS_STR_LEN + 24];
			snprintf(entry, sizeof(entry), "(D-mail sent: %s)", phone_dmail[phone_choice]);
			backlog_push("", 0, entry);
			phone_sound("phone_send", 0);
			GsEvent flash;
			memset(&flash, 0, sizeof(flash));
			snprintf(flash.asset, sizeof(flash.asset), "flash");
			snprintf(flash.pos, sizeof(flash.pos), "white");
			flash.seconds = 1.2f;
			start_effect(&flash);
			phone_close();
		}
		return;
	}
	if (phone_mode == PHONE_READ) {
		static char body[PHONE_BODY_MAX], plain[PHONE_BODY_MAX];
		char words[PHONE_MAX_WORDS][GS_NAME_LEN];
		phone_body(phone_reading, body, sizeof(body));
		int word_count = phone_parse_body(body, plain, sizeof(plain), words);
		/* up / down (or the wheel) scroll a long mail, two lines a press */
		if (down & KEY_DDOWN) phone_scroll = phone_scroll + 2 + phone_body_shown <= phone_body_lines
			? phone_scroll + 2 : (phone_body_lines > phone_body_shown ? phone_body_lines - phone_body_shown : 0);
		if (down & KEY_DUP) phone_scroll = phone_scroll > 2 ? phone_scroll - 2 : 0;
		const char *reply_var = phone_field(phone_reading, 'v');
		int can_reply = reply_var[0] != '\0' && word_count > 0 && phone_field(phone_reading, 'a')[0] == '\0';
		if (down & (KEY_B | KEY_START | KEY_SELECT)) {
			phone_mode = PHONE_LIST;
		} else if (!can_reply && (down & (KEY_DLEFT | KEY_DRIGHT))) {
			phone_mode = PHONE_LIST;
		} else if (can_reply && (down & KEY_DRIGHT)) {
			phone_word = (phone_word + 1) % word_count;
		} else if (can_reply && (down & KEY_DLEFT)) {
			phone_word = (phone_word + word_count - 1) % word_count;
		} else if (can_reply && (down & KEY_A) && phone_word < word_count) {
			char name[GS_NAME_LEN];
			char reply_var_copy[GS_NAME_LEN];
			snprintf(reply_var_copy, sizeof(reply_var_copy), "%s", reply_var);
			snprintf(name, sizeof(name), "_ph%da", phone_reading);
			gs_variable_set_text(&state, name, words[phone_word]);
			gs_variable_set_text(&state, reply_var_copy, words[phone_word]);
			{   /* the reply's own mail, when the script gave one (VAR_Nf / _Ns / _Nb for word N):
				   filed at once as the player's sent mail */
				char key[GS_NAME_LEN + 8], from[GS_STR_LEN], subject[GS_STR_LEN], text[GS_STR_LEN];
				snprintf(key, sizeof(key), "%s_%df", reply_var_copy, phone_word + 1);
				const char *f = gs_variable_text(&state, key);
				if (f != NULL) {
					snprintf(from, sizeof(from), "%s", f);
					snprintf(key, sizeof(key), "%s_%ds", reply_var_copy, phone_word + 1);
					snprintf(subject, sizeof(subject), "%s", gs_variable_text(&state, key) ? gs_variable_text(&state, key) : "");
					snprintf(key, sizeof(key), "%s_%db", reply_var_copy, phone_word + 1);
					snprintf(text, sizeof(text), "%s", gs_variable_text(&state, key) ? gs_variable_text(&state, key) : "");
					int was_full = phone_mail_count() >= GS_PHONE_MAX_MAILS;
					long k = gs_phone_new_mail(&state);
					if (was_full && phone_reading > 1) --phone_reading;   /* every mail moved down one */
					if (k > 0) {
						char field[GS_NAME_LEN];
						snprintf(field, sizeof(field), "_ph%ldf", k); gs_variable_set_text(&state, field, from);
						snprintf(field, sizeof(field), "_ph%lds", k); gs_variable_set_text(&state, field, subject);
						snprintf(field, sizeof(field), "_ph%ldb", k); gs_variable_set_text(&state, field, text);
						snprintf(field, sizeof(field), "_ph%ldv", k); gs_variable_set_text(&state, field, "");
						snprintf(field, sizeof(field), "_ph%ldr", k); gs_variable_set_number(&state, field, 1);
						snprintf(field, sizeof(field), "_ph%lda", k); gs_variable_set_text(&state, field, "");
						snprintf(field, sizeof(field), "_ph%ldw", k); gs_variable_set_text(&state, field, "");
					}
				}
			}
			char entry[GS_STR_LEN];
			snprintf(entry, sizeof(entry), "(Replied to %s: %s)", phone_field(phone_reading, 'f'), words[phone_word]);
			backlog_push("", 0, entry);
			snprintf(phone_note, sizeof(phone_note), "Reply sent: %s", words[phone_word]);
			phone_note_left = 2.0f;
			phone_sound("phone_send", 0);
			phone_mode = PHONE_LIST;
		}
		return;
	}
	/* the inbox: index 0 = the oldest; the list shows the newest at the top */
	if (count > 0) {
		if (down & KEY_DUP) phone_cursor = phone_cursor + 1 < count ? phone_cursor + 1 : phone_cursor;
		if (down & KEY_DDOWN) phone_cursor = phone_cursor > 0 ? phone_cursor - 1 : 0;
		if (phone_cursor >= count) phone_cursor = count - 1;
	}
	if (phone_mode == PHONE_MENU) {   /* the menu: a 2 x 2 grid of icons */
		if (down & (KEY_DLEFT | KEY_DRIGHT)) phone_menu_cursor ^= 1;
		if (down & (KEY_DUP | KEY_DDOWN)) phone_menu_cursor ^= 2;
		if (down & (KEY_B | KEY_START | KEY_SELECT)) {
			phone_close();
		} else if (down & KEY_A) {
			if (phone_menu_cursor == 0) {
				phone_mode = PHONE_LIST;
				phone_cursor = count > 0 ? count - 1 : 0;
			} else {
				snprintf(phone_note, sizeof(phone_note), "Not available");
				phone_note_left = 1.5f;
			}
		}
		return;
	}
	if (phone_via_menu && (down & (KEY_B | KEY_DLEFT))) {   /* back to the menu */
		phone_mode = PHONE_MENU;
	} else if (down & (KEY_B | KEY_START | KEY_SELECT | KEY_DLEFT | KEY_DRIGHT)) {   /* right / P again: put it away */
		phone_close();
	} else if ((down & KEY_A) && count > 0) {
		phone_reading = phone_cursor + 1;
		phone_scroll = 0;
		char name[GS_NAME_LEN];
		snprintf(name, sizeof(name), "_ph%dr", phone_reading);
		gs_variable_set_number(&state, name, 1);
		const char *read_var = phone_field(phone_reading, 'w');   /* "read VAR" */
		if (read_var[0] != '\0') {
			char var[GS_NAME_LEN];
			snprintf(var, sizeof(var), "%s", read_var);
			gs_variable_set_number(&state, var, 1);
		}
		phone_word = 0;
		phone_mode = PHONE_READ;
	}
}

/* The player looks at the phone (D-pad right, P, the Reader strip's Phone): its menu first
   when the game has one. */
void player_open_phone(void)
{
	phone_via_menu = config.images[IMG_PHONE_MENU][0] && ui_image(IMG_PHONE_MENU) != NULL;
	phone_open(phone_via_menu ? PHONE_MENU : PHONE_LIST, 0);
}

/* Reader (a phone upright), the phone in use: touch buttons on the page below it instead of a
   controller's. Actions: 0 back (B), 1 close, 2 up, 3 down, 4 yes (A), 5 no (B). */
static int phone_page_buttons(Button *out, int *actions)
{
	int count = 0;
	if (phone_mode == PHONE_CALL) {
		out[count] = (Button){0, 0, 0, 0, "Answer"}; actions[count++] = 4;
		out[count] = (Button){0, 0, 0, 0, "Ignore"}; actions[count++] = 5;
	} else if (phone_mode == PHONE_DMAIL) {
		out[count] = (Button){0, 0, 0, 0, "Send"}; actions[count++] = 4;
		out[count] = (Button){0, 0, 0, 0, "Don't send"}; actions[count++] = 5;
	} else {
		if (phone_mode == PHONE_READ) {
			out[count] = (Button){0, 0, 0, 0, "Up"}; actions[count++] = 2;
			out[count] = (Button){0, 0, 0, 0, "Down"}; actions[count++] = 3;
		}
		if (phone_mode != PHONE_MENU) {
			out[count] = (Button){0, 0, 0, 0, "Back"}; actions[count++] = 0;
		}
		out[count] = (Button){0, 0, 0, 0, "Close"}; actions[count++] = 1;
	}
	const float y = 14.0f, w = (BOTTOM_W - 4.0f) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = 4.0f + (float)i * w;
		out[i].y = y;
		out[i].w = w - 4.0f;
		out[i].h = 40.0f;
	}
	return count;
}

/* the player may open the phone: once a mail came, or any time in a game with its own phone */
int phone_available(void)
{
	return phone_mail_count() > 0 || config.images[IMG_PHONE][0] != '\0';
}

/* The lower screen while the phone is in use: Reader's touch buttons, or the controls. */
void draw_phone_lower(void)
{
	if (phone_bar_active()) {
		Button buttons[6];
		int actions[6];
		int count = phone_page_buttons(buttons, actions);
		for (int i = 0; i < count; ++i) {
			draw_panel(IMG_ITEM, buttons[i].x, buttons[i].y, buttons[i].w, buttons[i].h, theme_item(), Z_TEXT - 0.01f);
			float lw = phone_text_width(buttons[i].label, 0.5f);
			draw_line(buttons[i].label, buttons[i].x + (buttons[i].w - fminf(lw, buttons[i].w - 8.0f)) / 2.0f,
				buttons[i].y + buttons[i].h / 2.0f - 9.0f, 0.5f, theme_text(), Z_TEXT, buttons[i].w - 8.0f);
		}
		draw_line(phone_mode == PHONE_READ ? (phone_can_reply() ? "Tap a highlighted word to reply" : "")
			: phone_mode == PHONE_LIST ? "Tap a mail to read it" : phone_mode == PHONE_MENU ? "Tap an icon"
			: "", 14, 66, 0.42f, C2D_Color32(140, 156, 165, 255), Z_TEXT, BOTTOM_W - 28);
		return;
	}
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	draw_line("Phone", 14, 6, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 28);
	draw_line(phone_mode == PHONE_CALL ? HINT("A answer   B ignore")
		: phone_mode == PHONE_DMAIL ? HINT("D-pad choose   A send   B don't send")
		: phone_mode == PHONE_READ ? HINT("Left/Right reply word   A reply   B back")
		: HINT("D-pad choose   A read   B close"), 14, 40, 0.44f, dim, Z_TEXT, BOTTOM_W - 28);
}

/* Each frame while playing, before the rest of the input: the phone's slide and notices, and
   the phone's own input while it is in use. Returns 1 when that took the input. */
int phone_play_input(u32 *down_keys, float dt)
{
	u32 down = *down_keys;
	phone_clock += dt;
	{   /* the phone slides up (in use, or "phone up") and away again over a quarter second */
		float target = waiting == PLAY_PHONE || gs_variable_number(&state, "_phup") ? 1.0f : 0.0f;
		float step = dt * 4.0f;
		if (phone_anim < target) phone_anim = phone_anim + step > target ? target : phone_anim + step;
		else if (phone_anim > target) phone_anim = phone_anim - step < target ? target : phone_anim - step;
	}
	if (phone_toast_left > 0.0f) phone_toast_left -= dt;
	if (phone_note_left > 0.0f) phone_note_left -= dt;
	if (waiting != PLAY_PHONE) return 0;
	if (phone_bar_active() && (down & KEY_TOUCH)) {
		touchPosition touch;
		hidTouchRead(&touch);
		Button buttons[6];
		int actions[6];
		int count = phone_page_buttons(buttons, actions);
		int hit = hit_button(buttons, count, &touch);
		down &= ~(u32)KEY_TOUCH;
		if (hit >= 0) {
			static const u32 as_key[] = {KEY_B, 0, KEY_DUP, KEY_DDOWN, KEY_A, KEY_B};
			if (actions[hit] == 1) {   /* close: put the phone away from any of its screens */
				phone_close();
				fast_forward = 0;
				return 1;
			}
			if (actions[hit] == 4 && phone_mode == PHONE_CALL) phone_choice = 0;
			down |= as_key[actions[hit]];
		}
	}
	phone_input(down, dt);
	fast_forward = 0;
	return 1;
}
