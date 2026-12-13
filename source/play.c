/* Reading a game: the scene, the gallery and effects, advancing the script, drawing the text and
   the scene, the play controls (strip, drawer, Reader page) and play input. */

#include "app.h"

#define GALLERY_PAGE_SIZE 6
#define FF_STEP 0.07f
#define AUTO_DELAY_VOICED 0.5f    /* seconds after a voice clip ends */
#define AUTO_DELAY_BASE 1.0f      /* unvoiced lines: base reading time ... */
#define AUTO_DELAY_PER_CHAR 0.04f /* ... plus this per character */
#define AUTO_DELAY_MAX 6.0f
#define Z_BG_LOOP1 0.11f
#define Z_BG_LOOP2 0.12f
static int nvl_break_pending;   /* see nvl_next_fits */
static int nvl_next_fits(const char *prefix, const char *text);

/* ---------- scene ---------- */

static Sprite *find_sprite(const char *name)
{
	for (int index = 0; index < MAX_SPRITES; ++index) {
		if (scene.sprites[index].active && strcmp(scene.sprites[index].name, name) == 0) {
			return &scene.sprites[index];
		}
	}
	return NULL;
}

/* Sprites leaving with the old scene: ones hidden at once in the same script step as a
   background fade go out with the old background, as one picture, instead of vanishing
   before it fades (as G-Senjou's bg / black, which redraw the whole screen). */
static Sprite leaving[MAX_SPRITES];   /* drawn with bg_prev while it fades out */
int leaving_count;
static Sprite hidden_now[MAX_SPRITES];   /* hidden at once since the step began */
int hidden_now_count;

static void remember_hidden(const Sprite *sprite)
{
	/* the speaker portrait belongs to the text box, not the scene */
	if (sprite->alpha <= 0.0f || !strcmp(sprite->pos, "face") || hidden_now_count >= MAX_SPRITES) return;
	hidden_now[hidden_now_count++] = *sprite;
}

void bg_view_reset(void)
{
	static const float all[4] = {0.0f, 0.0f, 400.0f, 240.0f};
	memcpy(bg_view, all, sizeof(all));
	memcpy(bgv_to, all, sizeof(all));
	bgv_t = 1.0f;
}

static void apply_event_to_scene(const GsEvent *e)
{
	if (e->type == GS_EV_BG) {
		leaving_count = 0;
		if (e->seconds > 0.0f && scene.bg[0] != '\0') {
			memcpy(leaving, hidden_now, sizeof(leaving[0]) * (size_t)hidden_now_count);
			leaving_count = hidden_now_count;
		}
		hidden_now_count = 0;
		clear_bgloop();
		snprintf(scene.bg_prev, sizeof(scene.bg_prev), "%s", scene.bg);
		snprintf(scene.bg, sizeof(scene.bg), "%s", e->asset);
		memcpy(bg_view_prev, bg_view, sizeof(bg_view));   /* a new picture: all of it shown */
		bg_view_reset();
		scene.bg_duration = e->seconds;
		scene.bg_elapsed = 0.0f;
		if (e->seconds <= 0.0f) {
			scene.bg_prev[0] = '\0';
		}
		/* bg ... rule MASK: the new picture comes in through the mask (else a crossfade) */
		rule_end();
		if (e->pos[0] != '\0' && e->seconds > 0.0f && scene.bg_prev[0] != '\0') {
			float soft = 16.0f;
			int reverse = 0;
			sscanf(e->text, "%f %d", &soft, &reverse);
			rule_begin(e->asset, e->pos, (int)soft, reverse);
		}
		Picture *picture = get_picture("bg", e->asset);
		if (picture == NULL && strcmp(e->asset, "black") != 0 && strcmp(e->asset, "white") != 0) {
			snprintf(notice, sizeof(notice), "missing bg/%s", e->asset);
		}
	} else if (e->type == GS_EV_BGLOOP) {
		GsBgLoop next = {0};
		next.active = 1;
		next.hold = e->seconds;
		next.fade = strtof(e->pos, NULL);
		snprintf(next.overlays[0], GS_STR_LEN, "%s", e->choices[0]);
		snprintf(next.overlays[1], GS_STR_LEN, "%s", e->choices[1]);
		float transition = strtof(e->text, NULL);
		if (!prepare_bgloop(e->asset, &next)) return;
		memcpy(bg_view_prev, bg_view, sizeof(bg_view));
		bg_view_reset();
		snprintf(scene.bg_prev, sizeof(scene.bg_prev), "%s", scene.bg);
		snprintf(scene.bg, sizeof(scene.bg), "%s", e->asset);
		scene.bg_elapsed = 0.0f;
		scene.bg_duration = transition;
		if (transition <= 0.0f) scene.bg_prev[0] = '\0';
	} else if (e->type == GS_EV_SHOW) {
		Sprite *sprite = find_sprite(e->name);
		if (sprite == NULL) {
			for (int index = 0; index < MAX_SPRITES && sprite == NULL; ++index) {
				if (!scene.sprites[index].active) {
					sprite = &scene.sprites[index];
				}
			}
		}
		if (sprite == NULL) {
			snprintf(notice, sizeof(notice), "too many sprites shown");
			return;
		}
		int was_active = sprite->active;
		sprite->active = 1;
		snprintf(sprite->name, sizeof(sprite->name), "%s", e->name);
		snprintf(sprite->asset, sizeof(sprite->asset), "%s", e->asset);
		snprintf(sprite->pos, sizeof(sprite->pos), "%s", e->pos);
		sprite->from = was_active ? sprite->alpha : 0.0f;
		sprite->to = 1.0f;
		sprite->duration = e->seconds;
		sprite->elapsed = 0.0f;
		if (e->seconds <= 0.0f) {
			sprite->alpha = 1.0f;
		}
		if (get_picture("sprites", e->asset) == NULL) {
			snprintf(notice, sizeof(notice), "missing sprites/%s", e->asset);
		}
	} else if (e->type == GS_EV_HIDE && strcmp(e->name, "*") == 0) {
		/* hide *: every sprite (VNDS clears them all with a new background) */
		for (int i = 0; i < MAX_SPRITES; ++i) {
			Sprite *sprite = &scene.sprites[i];
			if (!sprite->active) continue;
			sprite->from = sprite->alpha;
			sprite->to = 0.0f;
			sprite->duration = e->seconds;
			sprite->elapsed = 0.0f;
			if (e->seconds <= 0.0f) {
				remember_hidden(sprite);
				sprite->active = 0;
			}
		}
	} else if (e->type == GS_EV_HIDE) {
		Sprite *sprite = find_sprite(e->name);
		if (sprite != NULL) {
			sprite->from = sprite->alpha;
			sprite->to = 0.0f;
			sprite->duration = e->seconds;
			sprite->elapsed = 0.0f;
			if (e->seconds <= 0.0f) {
				remember_hidden(sprite);
				sprite->active = 0;
			}
		}
	}
}

void update_scene(float dt)
{
	fx_x = fx_y = 0.0f;
	if (cam_t < 1.0f) {
		cam_t += cam_dur > 0.0f ? dt / cam_dur : 1.0f;
		if (cam_t > 1.0f) cam_t = 1.0f;
		float e = cam_t * cam_t * (3.0f - 2.0f * cam_t);
		cam_pan_x = cam_from[0] + (cam_to[0] - cam_from[0]) * e;
		cam_pan_y = cam_from[1] + (cam_to[1] - cam_from[1]) * e;
		cam_zoom = cam_from[2] + (cam_to[2] - cam_from[2]) * e;
	}
	if (bgv_t < 1.0f) {
		bgv_t += bgv_dur > 0.0f ? dt / bgv_dur : 1.0f;
		if (bgv_t > 1.0f) bgv_t = 1.0f;
		float e = bgv_t * bgv_t * (3.0f - 2.0f * bgv_t);
		for (int i = 0; i < 4; ++i) bg_view[i] = bgv_from[i] + (bgv_to[i] - bgv_from[i]) * e;
	}
	for (int i = 0; i < MAX_SPRITES && i < 16; ++i) {
		if (hop_t[i] > 0.0f) hop_t[i] = hop_t[i] > dt ? hop_t[i] - dt : 0.0f;
	}
	if (shake_left > 0.0f) {
		shake_left -= dt;
		if (shake_left < 0.0f) shake_left = 0.0f;
		float fade = shake_total > 0.0f ? shake_left / shake_total : 0.0f;
		float phase = (shake_total - shake_left) * 55.0f;
		fx_x = shake_amp * fade * sinf(phase);
		fx_y = shake_amp * fade * 0.6f * cosf(phase * 1.3f);
	}
	if (flash_left > 0.0f) {
		flash_left -= dt;
		if (flash_left < 0.0f) flash_left = 0.0f;
	}
	float loop_dt = dt;
	if (scene.bg_prev[0] != '\0') {
		loop_dt = gs_bg_fade_advance(&scene.bg_elapsed, scene.bg_duration, dt);
		if (scene.bg_elapsed >= scene.bg_duration) {
			scene.bg_prev[0] = '\0';
			leaving_count = 0;
		}
	}
	gs_bgloop_update(&bgloop, loop_dt);
	for (int index = 0; index < MAX_SPRITES; ++index) {
		Sprite *sprite = &scene.sprites[index];
		if (!sprite->active || sprite->alpha == sprite->to) {
			continue;
		}
		sprite->elapsed += dt;
		float t = sprite->duration > 0.0f ? sprite->elapsed / sprite->duration : 1.0f;
		if (t >= 1.0f) {
			sprite->alpha = sprite->to;
			if (sprite->to == 0.0f) {
				sprite->active = 0;
			}
		} else {
			sprite->alpha = sprite->from + (sprite->to - sprite->from) * t;
		}
	}
}

/* ---------- games, saving ---------- */

/* audio/NAME's file: the best of the extensions there (as it is played) */
static void audio_file_path(const char *asset, char *path, size_t size)
{
#ifdef VN_FLAC
	static const char *extensions[] = {".flac", ".ogg", ".wav", ""};   /* the best one there */
#else
	static const char *extensions[] = {".ogg", ".wav", ""};
#endif
	const int extension_count = (int)(sizeof(extensions) / sizeof(extensions[0]));
	for (int index = 0; index < extension_count; ++index) {
		snprintf(path, size, "%s/audio/%s%s", game_dir, asset, extensions[index]);
		if (vn_exists(path)) {
			break;
		}
	}
}

void play_audio_event(const GsEvent *e, int is_music)
{
	char err[64];
	if (is_music && e->asset[0] == '\0') {
		scene.music[0] = '\0';
		audio_stop_music(e->seconds);
		return;
	}
	if (!is_music && e->asset[0] == '\0') {
		/* sfx stop [NAME] [fade SECONDS]: NAME's sounds only (in pos), the others play on */
		if (e->pos[0] == '\0' && e->seconds <= 0.0f) {
			audio_stop_sfx();
			return;
		}
		char stop_path[400];
		if (e->pos[0] != '\0') audio_file_path(e->pos, stop_path, sizeof(stop_path));
		audio_stop_sfx_fade(e->pos[0] != '\0' ? stop_path : NULL, e->seconds);
		return;
	}
	if (!is_music && !strncmp(e->asset, "v/", 2)) {
		snprintf(pending_voice, sizeof(pending_voice), "%s", e->asset);   /* for the backlog */
		/* whose voice: the file name up to its first '_' (may_0001: "may"), for the mouths */
		const char *base = strrchr(e->asset, '/') + 1;
		size_t length = strcspn(base, "_");
		snprintf(talking, sizeof(talking), "%.*s", (int)(length < sizeof(talking) ? length : sizeof(talking) - 1), base);
	}
	if (!is_music && fast_forward && !strncmp(e->asset, "v/", 2)) {
		/* Voices are cut by the next line anyway while fast-forwarding; loading each
		   one made fast-forward stutter on Wii U. Other sounds (ambience) still play. */
		return;
	}
	char path[400];
	audio_file_path(e->asset, path, sizeof(path));
#ifdef VN_SDL
	u32 started = now_ms();
#endif
	int ok;
	if (is_music || !strcmp(e->pos, "loop")) {
		/* optional loop points (music, and sounds played with "loop"): audio/NAME.loop holds
		   "start end" in seconds (end 0 = end of file); without it the whole file repeats */
		double loop_start = 0.0, loop_end = 0.0;
		char loop_path[420];
		size_t loop_size;
		snprintf(loop_path, sizeof(loop_path), "%s/audio/%s.loop", game_dir, e->asset);
		char *loop_text = vn_exists(loop_path) ? (char *)read_file(loop_path, &loop_size) : NULL;
		if (loop_text != NULL) {
			if (sscanf(loop_text, "%lf %lf", &loop_start, &loop_end) < 1) loop_start = loop_end = 0.0;
			free(loop_text);
		}
		ok = is_music ? audio_play_music_loop(path, e->seconds, loop_start, loop_end, err, sizeof(err))
			: audio_play_sfx_loop(path, 1, (float)loop_start, (float)loop_end, err, sizeof(err));
	} else {
		ok = audio_play_sfx(path, err, sizeof(err));
		if (ok && !strncmp(e->asset, "v/", 2)) {   /* a voice: the mouths follow its loudness, */
			talk_level_count = 1;                   /* recorded as it plays (audio_voice_level) */
			talk_started = now_ms();
		}
	}
#ifdef VN_SDL
	u32 took = now_ms() - started;
	if (took > 30) vn_debug("audio %u ms: %s", (unsigned)took, e->asset);
#endif
	if (ok) {
		if (is_music) {
			snprintf(scene.music, sizeof(scene.music), "%s", e->asset);
		}
	} else {
		snprintf(notice, sizeof(notice), "audio %.40s: %.40s", e->asset, err);
	}
}

static int gallery_name_compare(const void *left, const void *right)
{
	return strcmp((const char *)left, (const char *)right);
}

static void gallery_found(const char *name, void *ctx)
{
	(void)ctx;
	const char *extension = strrchr(name, '.');
	if (gallery_count >= MAX_GALLERY_ITEMS || extension == NULL
		|| (strcmp(extension, ".png") && strcmp(extension, ".jpg"))) {
		return;
	}
	size_t length = (size_t)(extension - name);
	if (length == 0 || length >= GS_STR_LEN) {
		return;
	}
	for (int i = 0; i < gallery_count; ++i) {
		if (strlen(gallery_items[i]) == length && strncmp(gallery_items[i], name, length) == 0) {
			return;
		}
	}
	memcpy(gallery_items[gallery_count], name, length);
	gallery_items[gallery_count][length] = '\0';
	++gallery_count;
}

static int start_gallery(void)
{
	char directory[320];
	snprintf(directory, sizeof(directory), "%s/gallery/thumbs", game_dir);
	gallery_count = 0;
	if (vn_list(directory, gallery_found, NULL) < 0) {
		snprintf(message, sizeof(message), "Gallery: cannot open gallery/thumbs");
		mode = MODE_ERROR;
		return 0;
	}
	if (gallery_count == 0) {
		snprintf(message, sizeof(message), "Gallery: no thumbnails in gallery/thumbs");
		mode = MODE_ERROR;
		return 0;
	}
	qsort(gallery_items, (size_t)gallery_count, sizeof(gallery_items[0]), gallery_name_compare);
	gallery_cursor = 0;
	gallery_detail = 0;
	return 1;
}

/* The next line: the voice and effects stop (loops go on); with effects_across_lines (and a
   voice_folder), only the voice: the effects play to their end or the script's "sfx stop",
   as STEINS;GATE's do (its playthroughs: se021 heard on past the next line) */
void stop_line_sounds(void)
{
	if (!config.effects_across_lines || config.voice_folder[0] == '\0') {
		audio_stop_sfx_oneshots();
		return;
	}
	char part[48];
	snprintf(part, sizeof(part), "/audio/%s/", config.voice_folder);
	audio_stop_sfx_oneshots_from(part);
}

/* A voice playing, for auto mode: with voice_folder set only sounds from audio/<it>/ (a long
   sound effect does not hold the line, as in STEINS;GATE), otherwise any one-shot sound. */
int voice_playing(void)
{
	if (config.voice_folder[0] == '\0') return audio_sfx_playing();
	char part[48];
	snprintf(part, sizeof(part), "/audio/%s/", config.voice_folder);
	return audio_sfx_playing_from(part);
}

void start_effect(const GsEvent *e)
{
	if (!strcmp(e->asset, "camera") && !strcmp(e->pos, "bg")) {
		/* camera bg X Y W H: that part of the background alone fills the screen, eased there */
		float v[4];
		if (sscanf(e->text, "%f %f %f %f", &v[0], &v[1], &v[2], &v[3]) == 4 && v[2] > 1.0f && v[3] > 1.0f) {
			memcpy(bgv_from, bg_view, sizeof(bg_view));
			memcpy(bgv_to, v, sizeof(v));
			bgv_dur = e->seconds;
			bgv_t = bgv_dur > 0.0f ? 0.0f : 1.0f;
			if (bgv_t >= 1.0f) memcpy(bg_view, v, sizeof(v));
		}
		return;
	}
	if (!strcmp(e->asset, "camera")) {
		int small = !strcmp(e->text, "small");
		float zoom = small ? 1.05f : 1.12f, reach = small ? 10.0f : 24.0f;
		float target[3] = {0.0f, 0.0f, 1.0f};
		float vx, vy, vw, vh;
		if (!strcmp(e->pos, "view") && sscanf(e->text, "%f %f %f %f", &vx, &vy, &vw, &vh) == 4 && vw > 1.0f && vh > 1.0f) {
			/* that rectangle fills the screen: zoomed to its height, its centre to the middle */
			target[2] = 240.0f / vh;
			target[0] = -(vx + vw / 2.0f - 200.0f) * target[2];
			target[1] = -(vy + vh / 2.0f - 120.0f) * target[2];
		} else if (e->pos[0] == 'l') { target[0] = reach; target[2] = zoom; }
		else if (e->pos[0] == 'r') { target[0] = -reach; target[2] = zoom; }
		else if (e->pos[0] == 'd') { target[1] = -reach / 2.0f; target[2] = zoom; }
		cam_from[0] = cam_pan_x; cam_from[1] = cam_pan_y; cam_from[2] = cam_zoom;
		memcpy(cam_to, target, sizeof(target));
		cam_dur = e->seconds;
		cam_t = cam_dur > 0.0f ? 0.0f : 1.0f;
		if (cam_t >= 1.0f) { cam_pan_x = target[0]; cam_pan_y = target[1]; cam_zoom = target[2]; }
	} else if (!strcmp(e->asset, "hop")) {
		for (int i = 0; i < MAX_SPRITES && i < 16; ++i) {
			if (scene.sprites[i].active && !strcmp(scene.sprites[i].name, e->pos)) hop_t[i] = e->seconds;
		}
	} else if (!strcmp(e->asset, "shake")) {
		shake_total = shake_left = e->seconds;
		shake_amp = strtof(e->pos, NULL);
	} else {
		flash_total = flash_left = e->seconds;
		flash_shade = !strcmp(e->pos, "black") ? 0.0f : 255.0f;
	}
}

/* Runs the script until something needs the player's attention. */
void advance(void)
{
	hidden_now_count = 0;   /* a new step: earlier hides were shown on their own */
	for (;;) {
		gs_next(program, &state, &event);
		if (event.type != GS_EV_HIDE && event.type != GS_EV_BG) hidden_now_count = 0;
		if (!extras_mode) globals_sync();
		if (!extras_mode) glossary_watch();
		if (event.type == GS_EV_SAY) {
			apply_italics(event.text);
			held_say = event;
			say_held = 1;
		} else if (event.type != GS_EV_SFX && event.type != GS_EV_MUSIC && event.type != GS_EV_WAIT) {
			say_held = 0;
		}
		switch (event.type) {
		case GS_EV_PAGE:
			if (text_accumulates() && nvl_page.length > 0 && config.default_nvl != 1) {
				/* NVL, Reader: cleared only if the next line does not fit (the page breaks of
				   a game written for ADV would leave one paragraph a page). A game written for
				   NVL (default_display nvl) has real page ends: those clear at once. */
				nvl_break_pending = 1;
				continue;
			}
			nvl_page_clear(&nvl_page);
			nvl_break_pending = 0;
			continue;
		case GS_EV_SCRIPT:
			if (!switch_script(event.asset)) {
				fail_with(notice);
				return;
			}
			resume_due = 1;   /* a new chapter: keep the resume current */
			continue;
		case GS_EV_GALLERY:
			if (start_gallery()) {
				waiting = PLAY_GALLERY;
				ui_hidden = 0;
			}
			return;
		case GS_EV_PHONE:
			if (phone_event(&event)) return;
			continue;
		case GS_EV_BG:
		case GS_EV_BGLOOP:
		case GS_EV_SHOW:
		case GS_EV_HIDE:
			apply_event_to_scene(&event);
			if (mode == MODE_ERROR) return;
			continue;
		case GS_EV_EFFECT:
			start_effect(&event);
			continue;
		case GS_EV_MUSIC:
		case GS_EV_SFX:
			play_audio_event(&event, event.type == GS_EV_MUSIC);
			continue;
		case GS_EV_VIDEO:
			start_video(&event);
			if (waiting == PLAY_VIDEO) {
				return;
			}
			continue;
		case GS_EV_SAY:
			/* the page: always in NVL display; in ADV only for games built from pieces */
			if (config.num[NUM_NVL_ACCUMULATE] || text_accumulates()) {
				/* a game without its own paragraphs (nvl_accumulate 0): each line on a line of
				   its own, a new page when the next one does not fit */
				if (!config.num[NUM_NVL_ACCUMULATE] && nvl_page.length > 0) nvl_break_pending = 1;
				/* a line built from several pieces keeps the name of its first piece (ADV) */
				if (event.text[0] == '\n' || nvl_page.length == 0 || event.speaker[0]) {
					snprintf(paragraph_speaker, sizeof(paragraph_speaker), "%s", event.speaker);
					paragraph_color = event.color;
				}
				char prefix[GS_NAME_LEN + 3] = "";
				/* names on the page, unless the game shows them only in ADV (nvl_names 0) */
				if (event.speaker[0] && config.num[NUM_NVL_NAMES])
					snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
				if (nvl_break_pending) {   /* the script's page break, deferred: room for more? */
					nvl_break_pending = 0;
					const char *text = event.text[0] == '\n' ? event.text + 1 : event.text;
					if (text_accumulates() && nvl_next_fits(prefix, text)) {
						if (event.text[0] != '\n') nvl_page_append_dialogue(&nvl_page, NULL, 0, "\n", 1);
					} else {
						nvl_page_clear(&nvl_page);
					}
				}
				NvlPageResult result = nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix),
					event.text, strlen(event.text));
				if (result == NVL_PAGE_TRIMMED) {
					snprintf(notice, sizeof(notice), "NVL page limit reached; older text removed");
				} else if (result != NVL_PAGE_OK) {
					fail_with("Could not retain NVL page text");
					return;
				}
			}
			backlog_push(event.speaker, event.color, event.text);
			show_event();
			ui_hidden = 0;
			return;
		case GS_EV_MENU:
			show_event();
			ui_hidden = 0;
			return;
		case GS_EV_WAIT:
			timer_left = event.seconds;
			waiting = PLAY_TIMER;
			return;
		case GS_EV_WAITBG:
			if (scene.bg_prev[0] != '\0') {
				waiting = PLAY_WAITBG;
				return;
			}
			continue;
		case GS_EV_END:
			if (extras_mode) {
				return_to_title();
				return;
			}
			record_story_end();
			resume_forget();   /* nothing left to continue */
			waiting = PLAY_END;
			return;
		case GS_EV_ERROR: {
			char text[GS_TEXT_LEN + 32];
			snprintf(text, sizeof(text), "line %d: %s", event.line, event.text);
			fail_with(text);
			return;
		}
		}
	}
}

#define REWRAP_SLACK 1.2f

static void draw_dialogue_with_advance(const char *text, float x, float y, float width,
	float scale, u32 color, Picture *picture, int complete)
{
	unsigned short starts[GS_TEXT_LEN], ends[GS_TEXT_LEN];
	float previous_scale = measure_scale;
	measure_scale = scale;
	int count = wrap_text_lines(text, width, measure_text, NULL, starts, ends, GS_TEXT_LEN);
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	for (int index = 0; index < count; ++index) {
		char line[GS_TEXT_LEN];
		size_t length = ends[index] - starts[index];
		memcpy(line, text + starts[index], length);
		line[length] = '\0';
		draw_line(line, x, y + index * line_height, scale, color, Z_TEXT, 0.0f);
	}
	if (complete && count > 0) {
		int frames = config.num[NUM_ADVANCE_FRAMES];
		int frame_width = picture->width / frames;
		float image_scale = (float)config.num[NUM_ADVANCE_SCALE] / 100.0f;
		float icon_width = frame_width * image_scale;
		float icon_x;
		int icon_line;
		wrap_indicator_position(text, width, icon_width, 2.0f, measure_text, NULL,
			starts, ends, count, &icon_x, &icon_line);
		float px = x + icon_x;
		float py = y + icon_line * line_height + (float)config.num[NUM_ADVANCE_Y];   /* advance_y: down */
		if (!advance_visible) {
			advance_visible = 1;
			advance_started = now_ms();
		}
		unsigned frame = ((now_ms() - advance_started) / (u32)config.num[NUM_ADVANCE_FRAME_MS]) % (unsigned)frames;
		Tex3DS_SubTexture sub = picture->sub;
		float units = picture->sub.right / picture->width;
		sub.width = (u16)frame_width;
		sub.left = frame * frame_width * units;
		sub.right = (frame + 1) * frame_width * units;
		C2D_Image image = { picture->image.tex, &sub };
		C2D_DrawImageAt(image, px, py, Z_TEXT + 0.01f, NULL, image_scale, image_scale);
	}
	measure_scale = previous_scale;
}

/* NVL display: the script's page breaks (written for one paragraph per box in ADV) only
   take effect when the next line would not fit; until then paragraphs go on downwards.
   The box's last drawn size decides (nvl_next_fits). */
static float nvl_box_width, nvl_box_height, nvl_box_scale;
static int nvl_break_pending;

/* Whether the page, a new line and `prefix` + `text` fit the NVL box. */
static int nvl_next_fits(const char *prefix, const char *text)
{
	if (nvl_box_width <= 0.0f || nvl_box_scale <= 0.0f) return 0;
	static char candidate[NVL_PAGE_MAX_BYTES + 1];
	static unsigned short starts[NVL_PAGE_MAX_BYTES + 1], ends[NVL_PAGE_MAX_BYTES + 1];
	int used = snprintf(candidate, sizeof(candidate), "%.*s\n%s%s", (int)nvl_page.length, nvl_page.text, prefix, text);
	if (used < 0 || used >= (int)sizeof(candidate)) return 0;
	float previous_scale = measure_scale;
	measure_scale = nvl_box_scale;
	int count = wrap_text_lines(candidate, nvl_box_width, measure_text, NULL, starts, ends, NVL_PAGE_MAX_BYTES + 1);
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, nvl_box_scale, nvl_box_scale, NULL, &line_height);
	measure_scale = previous_scale;
	return line_height > 0.0f && (float)count * line_height <= nvl_box_height;
}

static void draw_nvl_page(float x, float y, float width, float height, float scale, u32 color)
{
	nvl_box_width = width;
	nvl_box_height = height;
	nvl_box_scale = scale;
	char shown[NVL_PAGE_MAX_BYTES + 1];
	size_t length = nvl_page.length;
	int complete = 0;
	if (waiting == PLAY_TEXT) {
		/* "Name: " is on the page only when the game shows names there (nvl_names) */
		size_t prefix = event.speaker[0] && config.num[NUM_NVL_NAMES] ? strlen(event.speaker) + 2 : 0;
		size_t visible = utf8_prefix(event.text, (size_t)chars_shown);
		size_t end = nvl_page.current_event_offset + prefix + visible;
		if (end <= length) length = end;
		complete = event.text[visible] == '\0';
	}
	/* Wrap the whole page (with the current line complete) and show only the revealed part,
	   so a word being typed out does not start on one line and jump to the next. */
	memcpy(shown, nvl_page.text, nvl_page.length);
	shown[nvl_page.length] = '\0';
	unsigned short starts[NVL_PAGE_MAX_BYTES + 1], ends[NVL_PAGE_MAX_BYTES + 1];
	float previous_scale = measure_scale;
	measure_scale = scale;
	int count = wrap_text_lines(shown, width, measure_text, NULL, starts, ends, NVL_PAGE_MAX_BYTES + 1);
	/* only the lines (or parts) revealed so far; nothing at all at the very start of a page */
	while (count > 0 && starts[count - 1] >= length) --count;
	for (int i = 0; i < count; ++i) {
		if (ends[i] > length) ends[i] = (unsigned short)length;
		if (ends[i] < starts[i]) ends[i] = starts[i];
	}
	shown[length] = '\0';
	C2D_Text metric;
	float line_height;
	C2D_TextBufClear(measure_buf);
	C2D_TextFontParse(&metric, font, measure_buf, "Ag");
	C2D_TextGetDimensions(&metric, scale, scale, NULL, &line_height);
	if (line_height <= 0.0f) {
		measure_scale = previous_scale;
		return;
	}
	Picture *picture = complete && advance_available ? ui_image(IMG_ADVANCE) : NULL;
	float icon_x = 0.0f;
	int icon_line = count > 0 ? count - 1 : 0;
	int frame_width = picture ? picture->width / config.num[NUM_ADVANCE_FRAMES] : 0;
	float image_scale = (float)config.num[NUM_ADVANCE_SCALE] / 100.0f;
	if (picture && count) {
		wrap_indicator_position(shown, width, frame_width * image_scale, 2.0f,
			measure_text, NULL, starts, ends, count, &icon_x, &icon_line);
	}
	int visible_lines = (int)(height / line_height);
	if (visible_lines < 1) visible_lines = 1;
	int last = picture && count && icon_line >= count ? icon_line + 1 : count;
	int first = last > visible_lines ? last - visible_lines : 0;
	for (int i = first; i < count; ++i) {
		char line[NVL_PAGE_MAX_BYTES + 1];
		size_t line_length = ends[i] - starts[i];
		memcpy(line, shown + starts[i], line_length);
		line[line_length] = '\0';
		draw_line(line, x, y + (i - first) * line_height, scale, color, Z_TEXT, 0.0f);
	}
	if (picture && count) {
		if (!advance_visible) {
			advance_visible = 1;
			advance_started = now_ms();
		}
		unsigned frames = (unsigned)config.num[NUM_ADVANCE_FRAMES];
		unsigned frame = ((now_ms() - advance_started) / (u32)config.num[NUM_ADVANCE_FRAME_MS]) % frames;
		Tex3DS_SubTexture sub = picture->sub;
		float units = picture->sub.right / picture->width;
		sub.width = (u16)frame_width;
		sub.left = frame * frame_width * units;
		sub.right = (frame + 1) * frame_width * units;
		C2D_Image image = { picture->image.tex, &sub };
		C2D_DrawImageAt(image, x + icon_x, y + (icon_line - first) * line_height,
			Z_TEXT + 0.01f, NULL, image_scale, image_scale);
	}
	measure_scale = previous_scale;
}

/* Top-left corner of a sprite: "X,Y" is exact pixels on the 400x240 screen, otherwise a named
   position with the sprite centered on it and its bottom on the screen edge. */
static void sprite_origin(const char *pos, float width, float height, float *x, float *y)
{
	if (strchr(pos, ',') != NULL) {
		*x = SCENE_X + (float)atoi(pos);
		*y = (float)atoi(strchr(pos, ',') + 1);
		return;
	}
	*y = TOP_H - height;
	float center = strcmp(pos, "left") == 0 ? 90.0f
		: strcmp(pos, "right") == 0 ? 310.0f
		: strcmp(pos, "farleft") == 0 ? 40.0f
		: strcmp(pos, "farright") == 0 ? 360.0f : 200.0f;
	*x = SCENE_X + center - width / 2.0f;
}

size_t utf8_prefix(const char *text, size_t chars)
{
	size_t index = 0;
	while (text[index] != '\0' && chars > 0) {
		++index;
		while (((unsigned char)text[index] & 0xC0) == 0x80) {
			++index;
		}
		--chars;
	}
	return index;
}

u32 speaker_color(unsigned rgb)
{
	return rgb != 0 ? C2D_Color32((u8)(rgb >> 16), (u8)(rgb >> 8), (u8)rgb, 255) : theme_accent();
}

void draw_scene(void)
{
	if (scene.bg_prev[0] == '\0' && rule_picture() != NULL) rule_end();   /* the wipe is over */
	if (scene.bg_prev[0] != '\0') {
		draw_bg_layer(scene.bg_prev, 1.0f, Z_BG, bg_view_prev);
		float alpha = gs_bg_fade_alpha(scene.bg_elapsed, scene.bg_duration);
		if (bgloop.active && loop_pictures[0] != NULL) {
			Picture *picture = loop_pictures[0];
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, alpha);
			C2D_DrawImageAt(picture->image, (TOP_W - picture->width) / 2.0f,
				(TOP_H - picture->height) / 2.0f, Z_BG_LOOP1, &tint, 1.0f, 1.0f);
		} else if (rule_picture() != NULL) {   /* a wipe: the mask decides each pixel */
			rule_step(alpha);
			draw_bg_picture(rule_picture(), 1.0f, Z_BG_LOOP1, bg_view);
		} else {
			draw_bg_layer(scene.bg, alpha, Z_BG_LOOP1, bg_view);
		}
		/* sprites leaving with the old background: between it and the new one */
		for (int pass = 0; pass < 2; ++pass)
		for (int i = 0; i < leaving_count; ++i) {
			const Sprite *sprite = &leaving[i];
			size_t asset_len = strlen(sprite->asset);
			int close_up = asset_len > 2 && !strcmp(sprite->asset + asset_len - 2, "_b");
			if (close_up != pass) continue;
			Picture *picture = get_picture("sprites", sprite->asset);
			if (picture == NULL) continue;
			float x, y;
			sprite_origin(sprite->pos, (float)picture->width, (float)picture->height, &x, &y);
			draw_picture_z(picture, x, y, sprite->alpha, (Z_BG + Z_BG_LOOP1) / 2.0f + 0.001f * (float)pass);
		}
	} else if (bgloop.active) {
		float alpha1, alpha2;
		gs_bgloop_alpha(&bgloop, &alpha1, &alpha2);
		for (int i = 0; i < 3; ++i) {
			float alpha = i == 0 ? 1.0f : i == 1 ? alpha1 : alpha2;
			Picture *picture = loop_pictures[i];
			if (picture && alpha > 0.0f) {
				C2D_ImageTint tint;
				C2D_AlphaImageTint(&tint, alpha);
				C2D_DrawImageAt(picture->image, (TOP_W - picture->width) / 2.0f,
					(TOP_H - picture->height) / 2.0f,
					i == 0 ? Z_BG : i == 1 ? Z_BG_LOOP1 : Z_BG_LOOP2, &tint, 1.0f, 1.0f);
			} else if (i == 0 && !picture) {
				u8 shade = !strcmp(scene.bg, "white") ? 255 : 0;
				rect(0, 0, TOP_W, TOP_H, C2D_Color32(shade, shade, shade, 255), Z_BG);
			}
		}
	} else {
		draw_bg_layer(scene.bg, 1.0f, Z_BG, bg_view);
	}

	/* Two passes: close-up sprites (asset name ending in "_b") are drawn after the
	   others so they stay in front, as in the original game (index 5000 vs 3000). */
	for (int pass = 0; pass < 2; ++pass)
	for (int index = 0; index < MAX_SPRITES; ++index) {
		const Sprite *sprite = &scene.sprites[index];
		size_t asset_len = strlen(sprite->asset);
		int close_up = asset_len > 2 && !strcmp(sprite->asset + asset_len - 2, "_b");
		if (close_up != pass) continue;
		Picture *picture = sprite->active ? get_picture("sprites", talking_frame(sprite->asset)) : NULL;
		if (picture != NULL && !strcmp(sprite->pos, "face")) {
			/* Speaker portrait: fixed above the text box's left corner, unaffected by camera effects. */
			/* face_box puts portraits inside the text box, the default box included */
			int face_in_box = config.num[NUM_FACE_BOX];
			if (!display_options.nvl && !face_in_box && !bottom_text_active()) {
				C2D_ImageTint tint;
				C2D_AlphaImageTint(&tint, sprite->alpha);
				C2D_DrawImageAt(picture->image, (float)config.num[NUM_TEXTBOX_X],
					(float)config.num[NUM_TEXTBOX_Y] - (float)picture->height - 2.0f, Z_BOX - 0.01f,
					&tint, 1.0f, 1.0f);
			}
		} else if (picture != NULL) {
			float x, y;
			sprite_origin(sprite->pos, (float)picture->width, (float)picture->height, &x, &y);
			cur_hop = index < 16 && hop_t[index] > 0.0f
				? -fabsf(sinf(hop_t[index] / 0.35f * 6.2831853f * 1.0f)) * 14.0f : 0.0f;
			draw_picture(picture, x, y, sprite->alpha);
			cur_hop = 0.0f;
		}
	}
	if (flash_left > 0.0f && flash_total > 0.0f) {
		u8 shade = (u8)flash_shade;
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(shade, shade, shade, (u8)(255.0f * flash_left / flash_total)),
			Z_SPRITE + 0.05f);
	}
	const char *close_up = gs_variable_number(&state, "_phup") ? gs_variable_text(&state, "_phscr") : NULL;
	if (close_up != NULL && strncmp(close_up, "video", 5) && strncmp(close_up, "page", 4)) close_up = NULL;
	/* not over a menu, nor over the phone held up close (a video, a page) */
	if (gs_variable_number(&state, "_phplate") && panel == PANEL_NONE && close_up == NULL) {   /* "phone plate on": the date on every screen (not over a menu) */
		Picture *plate = date_plate_picture();
		if (plate != NULL) {
			C2D_DrawImageAt(plate->image, (float)SCENE_X + (float)config.num[NUM_PHONE_DATE_X],
				(float)config.num[NUM_PHONE_DATE_Y], Z_OVERLAY, NULL, 1.0f, 1.0f);
		}
	}
}

/* Where the text box was drawn this frame (for the Auto indicator); w = 0 if not drawn. */
static float shown_box_x, shown_box_y, shown_box_w;
u32 shown_box_frame, frame_counter;

/* The game's AUTO / SKIP badges (auto_badge_img, skip_badge_img: off above, on below), with
   the text box only. */
void draw_mode_badges(void)
{
	if (shown_box_frame != frame_counter || shown_box_w <= 0.0f) return;
	float x = (float)SCENE_X + (float)config.num[NUM_BADGES_X], y = (float)config.num[NUM_BADGES_Y];
	const int which[2] = {IMG_AUTO_BADGE, IMG_SKIP_BADGE};
	const int on[2] = {auto_mode, fast_forward || reader_skip};
	for (int i = 0; i < 2; ++i) {
		Picture *badge = config.images[which[i]][0] ? ui_image(which[i]) : NULL;
		if (badge == NULL) continue;
		C2D_Image half = badge->image;
		Tex3DS_SubTexture sub = *half.subtex;
		float mid = (sub.top + sub.bottom) / 2.0f;   /* top > bottom, as on the 3DS */
		if (on[i]) sub.top = mid; else sub.bottom = mid;
		sub.height = (u16)(sub.height / 2);
		half.subtex = &sub;
		C2D_DrawImageAt(half, x, y, Z_HEADER, NULL, 1.0f, 1.0f);
		x += (float)badge->width + 1.0f;
	}
}

/* Auto mode: a small play mark inside the text box's top right corner (the screen's top
   right when no box is shown), gently pulsing. */
/* ADV display of an accumulating (NVL) game: the earlier pieces of the current paragraph,
   from the page, so a line spoken in several parts is shown whole (and under its name). */
static size_t paragraph_before(const char **start)
{
	size_t end = nvl_page.current_event_offset;
	if (end > nvl_page.length || event.text[0] == '\n') return 0;
	size_t begin = end;
	while (begin > 0 && nvl_page.text[begin - 1] != '\n') --begin;
	*start = nvl_page.text + begin;
	return end - begin;
}

/* Where the text box's page starts within the paragraph's earlier pieces (`before`, from
   paragraph_before): pieces are packed into pages from the paragraph's start, and a piece
   that would not fit at full size with the page's earlier ones starts a new page (the box
   clears), so a long paragraph is read as pages instead of shrinking ever smaller. The same
   pieces always give the same pages. Returns the bytes of `before` to leave out. */
static size_t paragraph_page_start(const char *before, size_t before_length, const char *current,
	float width, float height, float scale)
{
	static size_t cached_begin = (size_t)-1, cached_length, cached_current_length, cached_result;
	static float cached_width, cached_height, cached_scale;
	size_t begin = (size_t)(before - nvl_page.text), current_length = strlen(current);
	if (begin == cached_begin && before_length == cached_length && current_length == cached_current_length
		&& width == cached_width && height == cached_height && scale == cached_scale) {
		return cached_result;
	}
	static char piece_text[2 * GS_TEXT_LEN];
	size_t page = 0;
	for (size_t at = 1; at <= before_length; ++at) {
		size_t o = begin + at;
		int starts = at == before_length || (nvl_page.event_starts[o / 8u] & (1u << (o % 8u)));
		if (!starts) continue;
		/* the page so far plus the piece starting at `at` (the current one at the end) */
		size_t end = at;
		if (at < before_length) {
			while (end < before_length) {
				size_t e = begin + ++end;
				if (end == before_length || (nvl_page.event_starts[e / 8u] & (1u << (e % 8u)))) break;
			}
		}
		size_t length = end - page;
		if (length > GS_TEXT_LEN) length = GS_TEXT_LEN;
		snprintf(piece_text, sizeof(piece_text), "%.*s%s", (int)length, before + page,
			at == before_length ? current : "");
		if (fit_text_scale(piece_text, width, height, scale) < scale) {
			page = at;
			while (page < before_length && before[page] == ' ') ++page;
		}
	}
	cached_begin = begin;
	cached_length = before_length;
	cached_current_length = current_length;
	cached_width = width;
	cached_height = height;
	cached_scale = scale;
	cached_result = page;
	return page;
}

void draw_auto_indicator(void)
{
	float x = TOP_W - 16.0f, y = 6.0f;
	if (shown_box_frame == frame_counter && shown_box_w > 0.0f) {
		x = shown_box_x + shown_box_w - 15.0f;
		y = shown_box_y + 6.0f;
	}
	float pulse = 0.6f + 0.4f * sinf((float)(now_ms() % 1600u) / 1600.0f * 6.2831853f);
	u32 color = (COLOR_ACCENT & 0x00FFFFFFu) | ((u32)(255.0f * pulse) << 24);
	C2D_DrawTriangle(x, y, color, x, y + 9.0f, color, x + 7.5f, y + 4.5f, color, Z_HEADER_TEXT);
}

static void draw_textbox_contents(void);

void draw_textbox(void)
{
	text_shadow = config.num[NUM_TEXT_SHADOW]
		&& display_options_use_custom(&display_options, current_textbox_available());
	draw_textbox_contents();
	text_shadow = 0;
}

static void draw_textbox_contents(void)
{
	GameConfig defaults;
	config_defaults(&defaults);
	int custom = display_options_use_custom(&display_options, current_textbox_available());
	const int *n = custom ? config.num : defaults.num;
	float bx = display_options.nvl ? 8.0f : (float)n[NUM_TEXTBOX_X];
	const float by = display_options.nvl ? 8.0f : (float)n[NUM_TEXTBOX_Y];
	float bw = display_options.nvl ? TOP_W - 16.0f : (float)n[NUM_TEXTBOX_W];
	if (!display_options.nvl && TOP_W > 400.0f) {
		/* widescreen: a box spanning the screen widens with it; others move with the scene */
		if (bx <= 16.0f && bx + bw >= 384.0f) bw += TOP_W - 400.0f;
		else bx += SCENE_X;
	}
	const float bh = display_options.nvl ? 224.0f : (float)n[NUM_TEXTBOX_H];
	if (top_clip1 > top_clip0 && (bx < top_clip0 - 0.5f || bx + bw > top_clip1 + 0.5f)) {
		bx = top_clip0 + 6.0f;   /* a phone upright: the picture is all that shows */
		bw = top_clip1 - top_clip0 - 12.0f;
	}
	shown_box_x = bx;
	shown_box_y = by;
	shown_box_w = bw;
	shown_box_frame = frame_counter;
	int accumulating = display_options.nvl;   /* NVL display: the page, for every game */
	int paragraphs = !display_options.nvl && config.num[NUM_NVL_ACCUMULATE];
	const char *before = NULL;
	size_t before_length = paragraphs ? paragraph_before(&before) : 0;
	const char *speaker = event.speaker;
	u32 speaker_color_value = event.color;
	if (paragraphs && !speaker[0] && before_length > 0) {   /* a later piece of a line */
		speaker = paragraph_speaker;
		speaker_color_value = paragraph_color;
	}
	int named = !accumulating && speaker[0] != '\0';
	Picture *textbox = custom ? ui_image(display_options.nvl && custom_nvl_available
		? IMG_NVL_TEXTBOX : IMG_TEXTBOX) : NULL;
	u32 fill = custom && config.has_panel ? rgb_color(config.panel, (u8)n[NUM_TEXTBOX_ALPHA])
		: C2D_Color32(8, 14, 20, (u8)n[NUM_TEXTBOX_ALPHA]);
	if (display_options.nvl) {
		rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)n[NUM_NVL_DIM]), Z_BOX);
		if (textbox != NULL) {
			C2D_DrawImageAt(textbox->image, bx, by, Z_BOX + 0.01f, NULL,
				bw / (float)textbox->width, bh / (float)textbox->height);
		}
		if (n[NUM_NVL_BORDER]) {
			u32 border = custom ? game_accent() : COLOR_ACCENT;
			rect(bx, by, bw, 2, border, Z_BOX + 0.02f);
			rect(bx, by + bh - 2, bw, 2, border, Z_BOX + 0.02f);
			rect(bx, by, 2, bh, border, Z_BOX + 0.02f);
			rect(bx + bw - 2, by, 2, bh, border, Z_BOX + 0.02f);
		}
	} else if (textbox != NULL) {
		C2D_DrawImageAt(textbox->image, bx, by, Z_BOX, NULL,
			bw / (float)textbox->width, bh / (float)textbox->height);
	} else {
		rect(bx, by, bw, bh, fill, Z_BOX);
		rect(bx, by, bw, 2, custom ? game_accent() : COLOR_ACCENT, Z_BOX);
	}
	float face_inset = 0.0f;
	if (!display_options.nvl && config.num[NUM_FACE_BOX]) {
		for (int index = 0; index < MAX_SPRITES; ++index) {
			const Sprite *sprite = &scene.sprites[index];
			if (!sprite->active || strcmp(sprite->pos, "face") != 0 || sprite->alpha <= 0.0f) continue;
			Picture *picture = get_picture("sprites", sprite->asset);
			if (picture == NULL) continue;
			float max_width = fmaxf(1.0f, fminf(80.0f, bw - 28.0f));
			float scale = fminf(1.0f, fminf(max_width / (float)picture->width,
				(bh + 8.0f) / (float)picture->height));
			float face_width = (float)picture->width * scale;
			C2D_ImageTint tint;
			C2D_AlphaImageTint(&tint, sprite->alpha);
			C2D_DrawImageAt(picture->image, bx + 4.0f, by + bh - (float)picture->height * scale,
				Z_BOX + 0.03f, &tint, scale, scale);
			face_inset = fmaxf(face_inset, face_width + 12.0f);
		}
		/* a game with portraits keeps the text in the portrait's column for every line, so it
		   does not jump sideways between speakers with and without one (portraits are at
		   most 80 wide, see max_width above) */
		face_inset = fmaxf(face_inset, fmaxf(1.0f, fminf(80.0f, bw - 28.0f)) + 12.0f);
	}
	if (named) {
		Picture *plate = custom && !display_options.nvl ? ui_image(IMG_NAMEBOX) : NULL;
		Picture *plate_right = custom && !display_options.nvl && config.images[IMG_NAMEBOX_RIGHT][0]
			? ui_image(IMG_NAMEBOX_RIGHT) : NULL;
		float name_x = display_options.nvl ? (float)n[NUM_NVL_MARGIN_X] : fmaxf((float)n[NUM_NAME_X], face_inset);
		if (!display_options.nvl && custom && n[NUM_NAME_CENTER]) {
			/* the name centred in the box (name_x moves it), a plate's two halves either side */
			float previous = swap_measure_scale((float)n[NUM_NAME_SIZE] / 100.0f);
			float name_w = measure_text(speaker, strlen(speaker), NULL);
			swap_measure_scale(previous);
			name_x = bw / 2.0f + (float)n[NUM_NAME_X] - name_w / 2.0f;
			if (plate != NULL && plate_right != NULL) {
				float py = by + (float)n[NUM_NAMEBOX_Y];
				C2D_DrawImageAt(plate->image, bx + name_x - 4.0f - (float)plate->width, py, Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
				C2D_DrawImageAt(plate_right->image, bx + name_x + name_w + 4.0f, py, Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
				plate = NULL;
			}
		}
		if (plate != NULL) {
			C2D_DrawImageAt(plate->image, bx + (float)n[NUM_NAMEBOX_X], by + (float)n[NUM_NAMEBOX_Y],
				Z_BOX + 0.02f, NULL, 1.0f, 1.0f);
		}
		draw_line(speaker, bx + name_x,
			by + (display_options.nvl ? (float)n[NUM_NVL_MARGIN_Y] - 2.0f : (float)n[NUM_NAME_Y]),
			(float)n[NUM_NAME_SIZE] / 100.0f,
			speaker_color_value != 0 || custom ? speaker_color(speaker_color_value) : COLOR_ACCENT, Z_TEXT, 0.0f);
	}
	float text_x = display_options.nvl ? (float)n[NUM_NVL_MARGIN_X] : (float)n[NUM_TEXT_X];
	float right_margin = text_x;
	text_x = fmaxf(text_x, face_inset);
	float text_y = display_options.nvl ? (float)n[NUM_NVL_MARGIN_Y] + (named ? 22.0f : 0.0f)
		: (float)(named ? n[NUM_TEXT_Y] : n[NUM_NARRATION_Y]);
	float width = bw - text_x - right_margin;
	const float full_width = width;
	/* the room for the lines: the box below them, or down to the name when a game puts its name
	   plate under the text (STEINS;GATE), so a long line never runs into the name */
	float text_room = bh - text_y - 4.0f;
	if (!display_options.nvl && named && (float)n[NUM_NAME_Y] > text_y && (float)n[NUM_NAME_Y] - text_y < text_room) {
		text_room = (float)n[NUM_NAME_Y] - text_y;
	}
	int phone_narrowed = 0;
	if (!display_options.nvl && (gs_variable_number(&state, "_phup") || waiting == PLAY_PHONE)) {
		/* the phone is up at the side ("phone up"): the lines wrap before it (unless they would
		   not fit then: see below) */
		float phone_left = phone_left_edge();
		if (phone_left > bx + text_x + 60.0f && bx + text_x + width > phone_left - 4.0f) {
			width = phone_left - 4.0f - bx - text_x;
			phone_narrowed = 1;
		}
	}
	float scale = (float)n[NUM_TEXT_SIZE] / 100.0f;
	u32 color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
	if (accumulating && nvl_page.length == 0 && waiting == PLAY_TEXT && event.type == GS_EV_SAY) {
		/* just switched to NVL in a game whose page is kept only for NVL: start it here */
		char prefix[GS_NAME_LEN + 3] = "";
		if (event.speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
		nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix), event.text, strlen(event.text));
	}
	if (accumulating) {
		draw_nvl_page(bx + text_x, by + text_y, width, bh - text_y - n[NUM_NVL_MARGIN_Y], scale, color);
		return;
	}
	char shown[2 * GS_TEXT_LEN + 64];
	size_t length = utf8_prefix(event.text, (size_t)chars_shown);
	const char *full = event.text;
	size_t visible = length;
	float skipped = 0.0f;
	if (config.num[NUM_NVL_ACCUMULATE] && !display_options.nvl) {
		while (*full == '\n' || *full == '\r') {
			++full;
			skipped += 1.0f;
			if (visible > 0) --visible;
		}
	}
	char whole[2 * GS_TEXT_LEN];
	if (before_length > 0 && !display_options.nvl) {   /* a long paragraph: only this page's pieces */
		size_t skip = paragraph_page_start(before, before_length, full, width, text_room, scale);
		before += skip;
		before_length -= skip;
	}
	if (before_length > 0) {   /* earlier pieces (shown) + this one (typing) */
		if (before_length > GS_TEXT_LEN) {   /* keep the end of a very long paragraph */
			before += before_length - GS_TEXT_LEN;
			before_length = GS_TEXT_LEN;
		}
		snprintf(whole, sizeof(whole), "%.*s%s", (int)before_length, before, full);
		for (size_t i = 0; i < before_length; ++i)   /* the reveal counts characters */
			if (((unsigned char)before[i] & 0xC0) != 0x80) skipped -= 1.0f;
		visible += before_length;
		full = whole;
	}
	if (!display_options.nvl) {
		/* a line too long to fit beside the phone runs on over its lower part, as in STEINS;GATE,
		   rather than getting smaller */
		if (phone_narrowed && fit_text_scale(full, width, text_room, scale) < scale) width = full_width;
		scale = fit_text_scale(full, width, text_room, scale);
	}
#ifdef VN_SDL
	/* lay out the whole line once; draw_text_reveal shows the typed part smoothly */
	reveal_with_breaks(full, strlen(full), width, scale, shown, sizeof(shown));
	float reveal = chars_shown - skipped;
	(void)visible;
#else
	reveal_with_breaks(full, visible, width, scale, shown, sizeof(shown));
#endif
	const char *visible_text = shown;
	Picture *advance = advance_available ? ui_image(IMG_ADVANCE) : NULL;
	/* The lines are already broken (reveal_with_breaks); give the renderer room so it never
	   wraps again: fonts render slightly wider at some sizes (Wii U), which pushed an extra
	   line out of the bottom of the box. */
	float draw_width = width * REWRAP_SLACK;
#ifdef VN_SDL
	if (advance != NULL && event.text[length] == '\0') {
		draw_dialogue_with_advance(visible_text, bx + text_x, by + text_y, draw_width, scale, color, advance, 1);
	} else {
		draw_text_reveal(visible_text, bx + text_x, by + text_y, scale, color, reveal);
	}
#else
	if (advance != NULL) {
		draw_dialogue_with_advance(visible_text, bx + text_x, by + text_y, draw_width, scale, color,
			advance, event.text[length] == '\0');
	} else {
		draw_wrapped(visible_text, bx + text_x, by + text_y, draw_width, scale, color, Z_TEXT);
	}
#endif
}

void draw_choices(void)
{
	const int *n = config.num;
	float width = (float)n[NUM_CHOICE_W];
	const float height = (float)n[NUM_CHOICE_H];
	if (top_clip1 > top_clip0 && width > top_clip1 - top_clip0 - 12.0f) width = top_clip1 - top_clip0 - 12.0f;
	const float row = height + (float)n[NUM_CHOICE_GAP];
	const float scale = (float)n[NUM_CHOICE_SIZE] / 100.0f;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)n[NUM_CHOICE_DIM]), Z_BOX);
	float y = (TOP_H - ((float)event.choice_count * row - (float)n[NUM_CHOICE_GAP])) / 2.0f;
	float x = (TOP_W - width) / 2.0f;
	for (int index = 0; index < event.choice_count; ++index, y += row) {
		int selected = index == menu_cursor;
		int skinned = ui_image(selected ? IMG_CHOICE_SEL : IMG_CHOICE) != NULL;
		draw_panel(selected ? IMG_CHOICE_SEL : IMG_CHOICE, x, y, width, height,
			selected ? game_accent() : game_panel(235), Z_OVERLAY);
		hot_add(x, y, width, height, &menu_cursor, index);
		draw_line(event.choices[index], x + (float)n[NUM_CHOICE_TEXT_X], y + (height - 30.0f * scale) / 2.0f,
			scale, selected && !skinned ? theme_dark_text() : game_text(), Z_OVERLAY_TEXT,
			width - 2.0f * (float)n[NUM_CHOICE_TEXT_X]);
	}
}

void draw_glossary(void)
{
	if (!ui_two_screens()) {   /* the Clay page (ui_glossary.c): a phone upright draws it below */
		if (!ui_tall()) draw_glossary_clay(1);
		return;
	}
	draw_backdrop(IMG_MENU_BG, 225);
	draw_line(config.labels[LABEL_GLOSSARY], 14, 8, 0.5f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 28);
	if (gloss_visible_count == 0) {
		draw_line("No terms unlocked yet.", 40, 50, 0.5f, theme_text(), Z_OVERLAY_TEXT, TOP_W - 80);
		draw_line(HINT("B back"), 40, 224, 0.4f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
		return;
	}
	if (!gloss_detail) {
		int first = list_first(panel_cursor, gloss_visible_count);
		for (int index = first; index < gloss_visible_count && index < first + LIST_ROWS; ++index) {
			draw_list_row(30.0f + (float)(index - first) * 23.0f,
				glossary.terms[gloss_indices[index]].name, index == panel_cursor);
		}
		char footer[64];
		snprintf(footer, sizeof(footer), HINT("A open   B back   %d/%d"), panel_cursor + 1, gloss_visible_count);
		draw_line(footer, 40, 224, 0.4f, C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
		return;
	}
	if (gloss_layout_for != panel_cursor) {
		measure_scale = 0.5f;
		gloss_line_count = wrap_text_lines(glossary.terms[gloss_indices[panel_cursor]].text, 372.0f,
			measure_text, NULL, gloss_starts, gloss_ends, CFG_TEXT_LEN);
		measure_scale = LOG_SCALE;
		gloss_layout_for = panel_cursor;
	}
	const GlossaryTerm *term = &glossary.terms[gloss_indices[panel_cursor]];
	draw_line(term->name, 14, 22, 0.7f, theme_accent(), Z_OVERLAY_TEXT, TOP_W - 28);
	rect(14, 46, TOP_W - 28, 1, theme_accent(), Z_OVERLAY);
	for (int line = gloss_scroll; line < gloss_line_count && line < gloss_scroll + GLOSSARY_VISIBLE_LINES; ++line) {
		char text[CFG_TEXT_LEN + 1];
		size_t length = (size_t)(gloss_ends[line] - gloss_starts[line]);
		memcpy(text, term->text + gloss_starts[line], length);
		text[length] = '\0';
		draw_line(text, 14, 52.0f + (float)(line - gloss_scroll) * 15.0f, 0.5f, theme_text(), Z_OVERLAY_TEXT, 0.0f);
	}
	draw_line(HINT("Up/Down scroll   B back"), 14, 224, 0.4f,
		C2D_Color32(150, 170, 165, 255), Z_OVERLAY_TEXT, 0.0f);
}

/* The glossary as a screen (screens[PANEL_GLOSSARY]): its list, then a term's text. */
void glossary_open(void)
{
	panel_cursor = 0;
	gloss_visible_count = glossary_visible_indices(&glossary, &state, gloss_indices);
	gloss_layout_for = -1;
	gloss_detail = 0;
	gloss_scroll = 0;
	glossary_reset_scroll();
}

void glossary_input(u32 down, u32 repeat)
{
	if (glossary_clay_input(down, repeat)) return;   /* a phone upright, one picture */
	if (down & (KEY_B | KEY_X)) {
		if (gloss_detail) {
			gloss_detail = 0;
		} else {
			close_panel();
		}
		return;
	}
	if (gloss_detail) {
		if ((repeat & KEY_DUP) && gloss_scroll > 0) {
			--gloss_scroll;
		}
		if ((repeat & KEY_DDOWN) && gloss_scroll + GLOSSARY_VISIBLE_LINES < gloss_line_count) {
			++gloss_scroll;
		}
		return;
	}
	if (gloss_visible_count == 0) {
		return;
	}
	if (repeat & KEY_DDOWN) {
		panel_cursor = (panel_cursor + 1) % gloss_visible_count;
	}
	if (repeat & KEY_DUP) {
		panel_cursor = (panel_cursor + gloss_visible_count - 1) % gloss_visible_count;
	}
	if (down & KEY_A) {
		gloss_detail = 1;
		gloss_scroll = 0;
	}
}

void draw_gallery(void)
{
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, 255), Z_BG);
	if (gallery_detail) {
		Picture *picture = get_picture("bg", gallery_items[gallery_cursor]);
		if (picture != NULL) {
			float scale = TOP_W / (float)picture->width;
			if (TOP_H / (float)picture->height < scale) {
				scale = TOP_H / (float)picture->height;
			}
			float width = picture->width * scale;
			float height = picture->height * scale;
			C2D_DrawImageAt(picture->image, (TOP_W - width) / 2.0f, (TOP_H - height) / 2.0f,
				Z_BG + 0.01f, NULL, scale, scale);
		} else {
			draw_line("CG image is missing from bg/", 18, 110, 0.5f,
				C2D_Color32(255, 150, 140, 255), Z_OVERLAY_TEXT, TOP_W - 36);
		}
		rect(0, TOP_H - 19, TOP_W, 19, C2D_Color32(0, 0, 0, 190), Z_OVERLAY);
		draw_line(gallery_items[gallery_cursor], 8, TOP_H - 17, 0.38f,
			C2D_Color32(235, 235, 235, 255), Z_OVERLAY_TEXT, TOP_W - 16);
		return;
	}

	draw_line("CG Gallery", 10, 5, 0.55f, theme_accent(), Z_OVERLAY_TEXT, 250);
	char page[32];
	snprintf(page, sizeof(page), "%d / %d",
		gallery_cursor / GALLERY_PAGE_SIZE + 1,
		(gallery_count + GALLERY_PAGE_SIZE - 1) / GALLERY_PAGE_SIZE);
	draw_line(page, 330, 7, 0.4f, C2D_Color32(200, 210, 205, 255), Z_OVERLAY_TEXT, 60);
	for (int cell = 0; cell < GALLERY_PAGE_SIZE; ++cell) {
		int index = gallery_cursor / GALLERY_PAGE_SIZE * GALLERY_PAGE_SIZE + cell;
		if (index >= gallery_count) break;
		int column = cell % 3, row = cell / 3;
		float x = 8.0f + (float)column * 128.0f;
		float y = 30.0f + (float)row * 93.0f;
		u32 border = index == gallery_cursor ? theme_accent() : C2D_Color32(50, 65, 68, 255);
		rect(x, y, 120, 87, border, Z_OVERLAY);
		rect(x + 2, y + 2, 116, 83, C2D_Color32(16, 24, 27, 255), Z_OVERLAY + 0.01f);

		Picture *thumb = get_picture("gallery/thumbs", gallery_items[index]);
		if (thumb != NULL) {
			float scale = 112.0f / (float)thumb->width;
			if (66.0f / (float)thumb->height < scale) {
				scale = 66.0f / (float)thumb->height;
			}
			float width = (float)thumb->width * scale;
			float height = (float)thumb->height * scale;
			C2D_DrawImageAt(thumb->image, x + (120.0f - width) / 2.0f,
				y + 4.0f + (66.0f - height) / 2.0f, Z_OVERLAY + 0.02f, NULL, scale, scale);
		} else {
			draw_line("Missing thumb", x + 5.0f, y + 28.0f, 0.35f,
				C2D_Color32(255, 150, 140, 255), Z_OVERLAY_TEXT, 110);
		}
		draw_line(gallery_items[index], x + 5.0f, y + 71.0f, 0.33f,
			C2D_Color32(230, 235, 232, 255), Z_OVERLAY_TEXT, 110);
	}
	draw_line(HINT("A preview   B exit"), 118, 220, 0.38f,
		C2D_Color32(165, 185, 180, 255), Z_OVERLAY_TEXT, 170);
}

/* Touch buttons of the play screen, in two columns (142 px wide each on the 3DS):
       Menu       Backlog
       Save       Load
       Hide text  Auto
       Guide      Quit        (Guide only when the game has one; Quit stays bottom right)
   Each button's action uses the strip_buttons numbering below (0-4), plus these: */
enum { ACT_GUIDE = 5, ACT_SAVE = 6, ACT_LOAD = 7 };
#define PLAY_COL_W ((BOTTOM_W - 36) / 2)
#define PLAY_COL_R (22 + PLAY_COL_W)
#define PLAY_ROW(n) (34 + (n) * 36)
static const Button play_buttons[] = {
	{14, PLAY_ROW(0), PLAY_COL_W, 32, "Menu  (X)"},
	{PLAY_COL_R, PLAY_ROW(0), PLAY_COL_W, 32, "Backlog  (L)"},
	{14, PLAY_ROW(1), PLAY_COL_W, 32, "Save"},
	{PLAY_COL_R, PLAY_ROW(1), PLAY_COL_W, 32, "Load"},
	{14, PLAY_ROW(2), PLAY_COL_W, 32, "Hide text  (B)"},
	{PLAY_COL_R, PLAY_ROW(2), PLAY_COL_W, 32, "Auto  (Y)"},
#ifdef OFF_TV
	{PLAY_COL_R, PLAY_ROW(3), PLAY_COL_W, 32, "Quit"},
#else
	{PLAY_COL_R, PLAY_ROW(3), PLAY_COL_W, 32, "Quit  (SELECT)"},
#endif
	{14, PLAY_ROW(3), PLAY_COL_W, 32, "Guide"},
};
static const int play_actions[] = {0, 1, ACT_SAVE, ACT_LOAD, 2, 4, 3, ACT_GUIDE};
#define COUNT_OF(array) (int)(sizeof(array) / sizeof((array)[0]))

const Button *play_button_set(int *count)
{
	*count = COUNT_OF(play_buttons) - (guide_file[0] == '\0');   /* Guide is the last one */
	return play_buttons;
}
/* Slim strip along the bottom edge when the dialogue is shown on the bottom screen (Reader:
   the bottom of its taller page). */
float strip_y(void)
{
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__)
	if (phone_bar_active()) return (float)vn_bottom_height() - 40.0f;
#endif
	return 208.0f;
}
#define STRIP_Y strip_y()
/* Bottom-screen choice buttons in the bottom-text layout: stacked in the area above
   the strip, as tall as fits (at most 40 px each) and centred vertically. */
static int choice_buttons(Button *out)
{
	int count = event.choice_count;
	if (count <= 0) return 0;
	const float top = 8.0f, bottom = STRIP_Y - 8.0f, gap = 4.0f;
	float h = fminf(40.0f, (bottom - top - gap * (float)(count - 1)) / (float)count);
	float y = top + ((bottom - top) - (h * (float)count + gap * (float)(count - 1))) / 2.0f;
	for (int index = 0; index < count; ++index, y += h + gap) {
		out[index] = (Button){8.0f, y, BOTTOM_W - 16.0f, h, event.choices[index]};
	}
	return count;
}

static const Button strip_buttons[] = {
	/* five equal buttons across the bottom screen (64 px apart on the 3DS) */
	{4, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Menu"},
	{4 + (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Log"},
	{4 + 2 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Hide"},
	{4 + 3 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Quit"},
	{4 + 4 * (BOTTOM_W - 4) / 5, 208, (BOTTOM_W - 4) / 5 - 4, 28, "Auto"},
};

/* The strip's buttons and what each does (0 Menu, 1 Log, 2 Hide, 3 Quit, 4 Auto, 5 Skip). */
int reader_skip;   /* Reader: fast-forward on until a choice or this is tapped again */
int strip_set(Button *out, int *actions)
{
	if (!phone_bar_active()) {
		for (int i = 0; i < COUNT_OF(strip_buttons); ++i) {
			out[i] = strip_buttons[i];
			actions[i] = i;
		}
		return COUNT_OF(strip_buttons);
	}
	static const char *labels[] = {">> Skip", "Auto", "Log", "Guide", "Phone", "Menu"};
	static const int does[] = {SKIP_ACTION, AUTO_BUTTON, 1, 5, PHONE_ACTION, 0};
	int count = 0;
	for (int i = 0; i < 6; ++i) {
		if (does[i] == 5 && guide_file[0] == '\0') continue;   /* a game without a guide */
		if (does[i] == PHONE_ACTION && !phone_available()) continue;   /* no phone (yet) */
		out[count] = (Button){0, 0, 0, 0, labels[i]};
		actions[count++] = does[i];
	}
	const float y = strip_y() + 4.0f, w = (BOTTOM_W - 4.0f) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = 4.0f + (float)i * w;
		out[i].y = y;
		out[i].w = w - 4.0f;
		out[i].h = 32.0f;
	}
	return count;
}

#ifdef __ANDROID__
/* Sideways on a phone: a side panel with the Reader strip's buttons and Save / Load, opened by
   a swipe in from the right edge (sdl_compat), closed by a tap outside it or Back. */
int drawer_open;
static float drawer_shown;   /* 0 hidden .. 1 out: it slides */
#define DRAWER_W 100.0f

static int drawer_buttons(Button *out, int *actions)
{
	static const char *labels[] = {">> Skip", "Auto", "Log", "Guide", "Save", "Load", "Menu"};
	static const int does[] = {SKIP_ACTION, AUTO_BUTTON, 1, 5, 6, 7, 0};
	int count = 0;
	for (int i = 0; i < 7; ++i) {
		if (does[i] == 5 && guide_file[0] == '\0') continue;
		out[count] = (Button){0, 0, 0, 0, labels[i]};
		actions[count++] = does[i];
	}
	const float x = TOP_W - DRAWER_W * drawer_shown + 8.0f, gap = 5.0f;
	const float h = (TOP_H - 16.0f - gap * (float)(count - 1)) / (float)count;
	for (int i = 0; i < count; ++i) {
		out[i].x = x;
		out[i].y = 8.0f + (float)i * (h + gap);
		out[i].w = DRAWER_W - 16.0f;
		out[i].h = h;
	}
	return count;
}

void draw_drawer(void)
{
	float target = drawer_open ? 1.0f : 0.0f;
	drawer_shown += (target - drawer_shown) * 0.35f;
	if (fabsf(target - drawer_shown) < 0.01f) drawer_shown = target;
	if (drawer_shown <= 0.0f) return;
	rect(0, 0, TOP_W, TOP_H, C2D_Color32(0, 0, 0, (u8)(90.0f * drawer_shown)), Z_HEADER - 0.02f);
	rect(TOP_W - DRAWER_W * drawer_shown, 0, DRAWER_W, TOP_H, theme_panel(240), Z_HEADER - 0.01f);
	rect(TOP_W - DRAWER_W * drawer_shown, 0, 2.0f, TOP_H, theme_accent(), Z_HEADER);
	Button buttons[8];
	int actions[8];
	int count = drawer_buttons(buttons, actions);
	for (int i = 0; i < count; ++i) {
		int on = (actions[i] == AUTO_BUTTON && auto_mode) || (actions[i] == SKIP_ACTION && reader_skip);
		draw_panel(on ? IMG_ITEM_SEL : IMG_ITEM, buttons[i].x, buttons[i].y, buttons[i].w, buttons[i].h,
			on ? theme_accent() : theme_item(), Z_HEADER);
		draw_line(buttons[i].label, buttons[i].x + 10.0f, buttons[i].y + buttons[i].h / 2.0f - 8.0f, 0.46f,
			on ? theme_dark_text() : theme_text(), Z_HEADER_TEXT, buttons[i].w - 14.0f);
	}
}

/* Drawer open: a tap on a button does it, elsewhere (or Back) closes the panel. */
void drawer_input(u32 down)
{
	if (down & (KEY_B | KEY_X)) {
		drawer_open = 0;
		return;
	}
	float mx, my;
	int moved, clicked;
	int over = vn_mouse_top(&mx, &my, &moved, &clicked);
	if (!clicked) return;
	Button buttons[8];
	int actions[8];
	int count = drawer_buttons(buttons, actions);
	drawer_open = 0;
	for (int i = 0; over && i < count; ++i) {
		const Button *b = &buttons[i];
		if (mx < b->x || my < b->y || mx >= b->x + b->w || my >= b->y + b->h) continue;
		static const Panel opens[] = {PANEL_MENU, PANEL_BACKLOG, PANEL_NONE, PANEL_QUIT, PANEL_NONE,
			PANEL_GUIDE, PANEL_SAVE, PANEL_LOAD};
		if (actions[i] == SKIP_ACTION) {
			reader_skip = !reader_skip;
		} else if (actions[i] == AUTO_BUTTON) {
			auto_mode = !auto_mode;
			auto_wait = 0.0f;
		} else {
			open_panel(opens[actions[i]]);
		}
		break;
	}
}
#endif

void draw_button_box(const Button *button, int selected)
{
	int skinned = ui_image(selected ? IMG_ITEM_SEL : IMG_ITEM) != NULL;
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, button->x, button->y, button->w, button->h,
		selected ? theme_accent() : theme_item(), Z_BOX);
	draw_centered(button->label, button->x, button->y, button->w, button->h, 0.55f,
		selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT);
}

void draw_strip_button(const Button *button, int selected)
{
	draw_panel(selected ? IMG_ITEM_SEL : IMG_ITEM, button->x, button->y, button->w, button->h,
		selected ? theme_accent() : theme_item(), Z_BOX);
	float previous_scale = measure_scale;
	measure_scale = 0.45f;
	float width = measure_text(button->label, strlen(button->label), NULL);
	measure_scale = previous_scale;
	draw_line(button->label, button->x + (button->w - width) / 2.0f, button->y + 6.0f, 0.45f,
		selected && !ui_image(IMG_ITEM_SEL) ? theme_dark_text() : theme_text(), Z_TEXT, 0.0f);
}

/* Choices as touch buttons on the bottom screen (both touch layouts). */
void draw_choice_buttons(void)
{
	Button buttons[GS_MAX_CHOICES];
	int count = choice_buttons(buttons);
	for (int index = 0; index < count; ++index) {
		const Button *b = &buttons[index];
		int selected = index == menu_cursor;
		int skinned = ui_image(selected ? IMG_CHOICE_SEL : IMG_CHOICE) != NULL;
		draw_panel(selected ? IMG_CHOICE_SEL : IMG_CHOICE, b->x, b->y, b->w, b->h,
			selected ? theme_accent() : skinned ? theme_item() : lighten(theme_item(), 18), Z_BOX + 0.01f);
		float scale = fminf(0.5f, b->h / 44.0f);
		draw_centered(b->label, b->x, b->y, b->w, b->h, scale,
			selected && !skinned ? theme_dark_text() : theme_text(), Z_TEXT);
	}
}

/* Bottom screen in the "Top, choices below" layout: a control panel above the strip. */
void draw_bottom_controls(void)
{
	const float bh = STRIP_Y - 4.0f;
	rect(0, 0, BOTTOM_W, bh, theme_panel(235), Z_BOX);
	rect(0, bh - 2.0f, BOTTOM_W, 2.0f, theme_accent(), Z_BOX);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (waiting == PLAY_MENU && !ui_hidden) {
		draw_choice_buttons();
		return;
	}
	draw_line(config.title[0] != '\0' ? config.title : game_name, 12, 10, 0.55f, theme_accent(), Z_TEXT, BOTTOM_W - 24);
	{
		char status[48];
		status_text(status, sizeof(status));
		draw_line(status, 12, 106, 0.42f, theme_text(), Z_TEXT, 0.0f);
	}
	draw_line(ui_hidden ? HINT("Text hidden - tap or press A") : HINT("Tap here or press A: next line"),
		12, 44, 0.45f, theme_text(), Z_TEXT, BOTTOM_W - 24);
	draw_line(HINT("Hold R: fast-forward      Y: auto"), 12, 66, 0.42f, dim, Z_TEXT, BOTTOM_W - 24);
	draw_line("Choices appear here as buttons", 12, 86, 0.42f, dim, Z_TEXT, BOTTOM_W - 24);
	if (notice[0] != '\0') {
		draw_line(notice, 12, bh - 24.0f, 0.42f, C2D_Color32(255, 200, 120, 255), Z_TEXT, BOTTOM_W - 24);
	}
}

/* A phone upright with the text in the scene (ADV): the page below holds the choices as
   buttons, otherwise the game's name, the playtime and where to tap; the reading bar is at its
   foot (draw_bottom). */
void draw_phone_controls(void)
{
	const float bh = STRIP_Y;
	rect(0, 0, BOTTOM_W, bh, UI_BG, Z_BOX);
	if (waiting == PLAY_MENU && !ui_hidden) {
		draw_choice_buttons();
		return;
	}
	draw_line(config.title[0] != '\0' ? config.title : game_name, 16, 14, 0.55f, LIB_TEXT, Z_TEXT, BOTTOM_W - 32);
	char status[48];
	status_text(status, sizeof(status));
	draw_line(status, 16, 40, 0.42f, LIB_DIM, Z_TEXT, BOTTOM_W - 32);
	draw_centered(ui_hidden ? HINT("Text hidden - tap to show it") : HINT("Tap here: next line"),
		0, 60.0f, BOTTOM_W, bh - 60.0f, 0.45f, LIB_DIM, Z_TEXT);
	if (notice[0] != '\0') {
		draw_line(notice, 16, bh - 24.0f, 0.42f, C2D_Color32(255, 200, 120, 255), Z_TEXT, BOTTOM_W - 32);
	}
}

/* Reader just came on (the phone turned upright): the page still holds what it gathered the
   last time. Start it again from the recent lines in the backlog, as many as fit, ending with
   the current one. */
int page_rebuild_pending;

static void reader_page_line(const char *speaker, const char *text)
{
	char prefix[GS_NAME_LEN + 3] = "";
	if (speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", speaker);
	if (nvl_page.length > 0 && text[0] != '\n') nvl_page_append_dialogue(&nvl_page, NULL, 0, "\n", 1);
	nvl_page_append_dialogue(&nvl_page, prefix, strlen(prefix), text, strlen(text));
}

static void rebuild_reader_page(float width, float height, float scale)
{
	page_rebuild_pending = 0;
	nvl_page_clear(&nvl_page);
	nvl_break_pending = 0;
	if (waiting != PLAY_TEXT || backlog.count <= 0) return;
	nvl_box_width = width;   /* the page's box, for nvl_next_fits */
	nvl_box_height = height;
	nvl_box_scale = scale;
	char prefix[GS_NAME_LEN + 3] = "";
	if (event.speaker[0] && config.num[NUM_NVL_NAMES]) snprintf(prefix, sizeof(prefix), "%s: ", event.speaker);
	int older = backlog.count - 1;   /* the backlog's newest entry is the current line */
	if (older > 24) older = 24;
	for (int k = older; k >= 0; --k) {
		nvl_page_clear(&nvl_page);
		for (int age = k; age >= 1; --age) {
			const BacklogEntry *entry = &backlog.entries[backlog_slot(age)];
			reader_page_line(entry->speaker, entry->text);
		}
		if (k == 0 || nvl_next_fits(prefix, event.text)) break;
	}
	reader_page_line(event.speaker, event.text);
}

/* Dialogue panel filling the bottom screen above the button strip (bottom-text layout). */
void draw_bottom_dialogue(void)
{
	GameConfig defaults;
	config_defaults(&defaults);
	int custom = display_options_use_custom(&display_options, current_textbox_available());
	const int *n = custom ? config.num : defaults.num;
	const float bw = BOTTOM_W, bh = STRIP_Y - 4.0f;
	u32 fill = custom && config.has_panel ? rgb_color(config.panel, 235) : C2D_Color32(8, 14, 20, 235);
	rect(0, 0, bw, bh, fill, Z_BOX);
	rect(0, bh - 2.0f, bw, 2.0f, custom ? theme_accent() : COLOR_ACCENT, Z_BOX);
	const u32 dim = C2D_Color32(150, 170, 165, 255);
	if (ui_hidden) {
		draw_line(HINT("Text hidden - press B or A"), 12, 12, 0.45f, dim, Z_TEXT, 0.0f);
		return;
	}
	if (waiting == PLAY_MENU) {
		draw_choice_buttons();
		(void)dim;
		return;
	}
	if (reader_active()) {   /* the page: lines gather downwards, as in NVL, in large type */
		float page_scale = (float)n[NUM_TEXT_SIZE] / 100.0f * 1.22f;   /* about as large as a reading app */
		if (page_rebuild_pending) rebuild_reader_page(bw - 28.0f, bh - 20.0f, page_scale);
		if (waiting == PLAY_TEXT || (nvl_page.length && (waiting == PLAY_TIMER || waiting == PLAY_WAITBG))) {
			u32 page_color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
			draw_nvl_page(14.0f, 12.0f, bw - 28.0f, bh - 20.0f, page_scale, page_color);
		}
		return;
	}
	if (waiting != PLAY_TEXT) {
		return;
	}
	float face_inset = 0.0f;
	for (int index = 0; index < MAX_SPRITES; ++index) {
		const Sprite *sprite = &scene.sprites[index];
		if (!sprite->active || strcmp(sprite->pos, "face") != 0 || sprite->alpha <= 0.0f) continue;
		Picture *picture = get_picture("sprites", sprite->asset);
		if (picture == NULL) continue;
		float scale = fminf(1.0f, fminf(76.0f / (float)picture->width, 96.0f / (float)picture->height));
		C2D_ImageTint tint;
		C2D_AlphaImageTint(&tint, sprite->alpha);
		C2D_DrawImageAt(picture->image, 8.0f, 8.0f, Z_BOX + 0.03f, &tint, scale, scale);
		face_inset = fmaxf(face_inset, (float)picture->width * scale + 16.0f);
	}
	int named = event.speaker[0] != '\0';
	float text_x = fmaxf(12.0f, face_inset);
	if (named) {
		draw_line(event.speaker, text_x, 8.0f, (float)n[NUM_NAME_SIZE] / 100.0f * 1.1f,
			event.color != 0 || custom ? speaker_color(event.color) : COLOR_ACCENT, Z_TEXT, 0.0f);
	}
	float text_y = named ? 34.0f : 12.0f;
	float width = bw - text_x - 12.0f;
	float scale = (float)n[NUM_TEXT_SIZE] / 100.0f * 1.15f;
	u32 color = custom && config.has_text ? theme_text() : C2D_Color32(235, 235, 235, 255);
	char shown[GS_TEXT_LEN + 64];
	size_t length = utf8_prefix(event.text, (size_t)chars_shown);
	const char *full = event.text;
	size_t visible = length;
	while (*full == '\n' || *full == '\r') {
		++full;
		if (visible > 0) --visible;
	}
	scale = fit_text_scale(event.text, width, bh - text_y - 6.0f, scale);
#ifdef VN_SDL
	/* lay out the whole line once; draw_text_reveal shows the typed part smoothly */
	reveal_with_breaks(full, strlen(full), width, scale, shown, sizeof(shown));
	float reveal = chars_shown - (float)(full - event.text);
	(void)visible;
#else
	reveal_with_breaks(full, visible, width, scale, shown, sizeof(shown));
#endif
	const char *visible_text = shown;
	Picture *advance = advance_available ? ui_image(IMG_ADVANCE) : NULL;
	float draw_width = width * REWRAP_SLACK;   /* see draw_textbox */
#ifdef VN_SDL
	if (advance != NULL && event.text[length] == '\0') {
		draw_dialogue_with_advance(visible_text, text_x, text_y, draw_width, scale, color, advance, 1);
	} else {
		draw_text_reveal(visible_text, text_x, text_y, scale, color, reveal);
	}
#else
	if (advance != NULL) {
		draw_dialogue_with_advance(visible_text, text_x, text_y, draw_width, scale, color,
			advance, event.text[length] == '\0');
	} else {
		draw_wrapped(visible_text, text_x, text_y, draw_width, scale, color, Z_TEXT);
	}
#endif
}

void handle_play_input(u32 down, u32 held, float dt)
{
	if (phone_play_input(&down, dt)) return;
#if defined(VN_SDL) && !defined(__WIIU__) && !defined(__PSP__) && !defined(__ANDROID__)
	{   /* PC function keys (the MAGES. games' own): F1 help (the guide), F4 TIPS (the glossary),
		   F5 load, F6 save, F9 options, F10 back to the title (asked first), F12 a screenshot */
		int fkey = vn_take_fkey();
		if (fkey == 12) {
			vn_screenshot();
		} else if (fkey == 100 && panel == PANEL_NONE) {
			reader_skip = !reader_skip;   /* E: skip mode on / off */
		} else if (fkey != 0 && panel == PANEL_NONE && !extras_mode) {
			Panel open = fkey == 1 && guide_file[0] ? PANEL_GUIDE : fkey == 4 && glossary.count > 0 ? PANEL_GLOSSARY
				: fkey == 5 ? PANEL_LOAD : fkey == 6 ? PANEL_SAVE : fkey == 9 ? PANEL_OPTIONS
				: fkey == 10 ? PANEL_QUIT : PANEL_NONE;
			if (open != PANEL_NONE) {
				open_panel(open);
				return;
			}
		}
	}
#endif
	/* the phone opens once a mail came, or any time in a game with its own phone (phone_img) */
	if ((down & KEY_DRIGHT) && panel == PANEL_NONE && phone_available()
		&& (waiting == PLAY_TEXT || waiting == PLAY_MENU)) {
		player_open_phone();
		return;
	}
	if (waiting == PLAY_GALLERY) {
		if (gallery_detail) {
			if (down & KEY_B) {
				gallery_detail = 0;
			} else if (down & KEY_A) {
				gallery_detail = 0;
			} else if (down & KEY_DLEFT) {
				gallery_cursor = (gallery_cursor + gallery_count - 1) % gallery_count;
			} else if (down & KEY_DRIGHT) {
				gallery_cursor = (gallery_cursor + 1) % gallery_count;
			}
		} else if (down & KEY_B) {
			waiting = PLAY_NONE;
			gallery_count = 0;
		} else if (down & KEY_A) {
			gallery_detail = 1;
		} else if (down & KEY_DLEFT) {
			if (gallery_cursor > 0) --gallery_cursor;
		} else if (down & KEY_DRIGHT) {
			if (gallery_cursor + 1 < gallery_count) ++gallery_cursor;
		} else if (down & KEY_DUP) {
			if (gallery_cursor >= 3) gallery_cursor -= 3;
		} else if (down & KEY_DDOWN) {
			if (gallery_cursor + 3 < gallery_count) gallery_cursor += 3;
		} else if ((down & KEY_L) && gallery_cursor >= GALLERY_PAGE_SIZE) {
			gallery_cursor -= GALLERY_PAGE_SIZE;
		} else if ((down & KEY_R) && gallery_cursor + GALLERY_PAGE_SIZE < gallery_count) {
			gallery_cursor += GALLERY_PAGE_SIZE;
		}
		fast_forward = 0;
		return;
	}
	if (extras_mode && (down & (KEY_B | KEY_X | KEY_SELECT))) {
		return_to_title();
		return;
	}
	if (waiting == PLAY_VIDEO) {
		fast_forward = 0;
		update_video(dt, down);
		return;
	}
	if (down & KEY_L) {
		open_panel(PANEL_BACKLOG);
		return;
	}
	if (down & KEY_X) {
		open_panel(PANEL_MENU);
		return;
	}
	if (down & KEY_B) {
		ui_hidden = !ui_hidden;
		return;
	}
#ifndef OFF_TV   /* on the Wii U, Minus switches off-TV play instead */
	if (down & KEY_SELECT) {
		open_panel(PANEL_QUIT);
		return;
	}
#endif
	if (down & KEY_Y) {
		auto_mode = !auto_mode;
		auto_wait = 0.0f;
		return;
	}
	if (down & KEY_TOUCH) {
		touchPosition touch;
		hidTouchRead(&touch);
		static const Panel targets[] = {PANEL_MENU, PANEL_BACKLOG, PANEL_NONE, PANEL_QUIT, PANEL_NONE,
			PANEL_GUIDE, PANEL_SAVE, PANEL_LOAD};
		int button_count;
		const Button *buttons = play_button_set(&button_count);
		int button;
		if (touch_layout_active()) {
			Button strip[8];
			int strip_actions[8];
			int strip_count = strip_set(strip, strip_actions);
			button = hit_button(strip, strip_count, &touch);
			if (button >= 0) button = strip_actions[button];
		} else if (waiting == PLAY_MENU && !ui_hidden && event.choice_count > 0) {
			button = -1;   /* choices own the screen */
		} else {
			button = hit_button(buttons, button_count, &touch);
			if (button >= 0) button = play_actions[button];
		}
		if (button == 2) {
			ui_hidden = !ui_hidden;
			return;
		}
		if (button == AUTO_BUTTON) {
			auto_mode = !auto_mode;
			auto_wait = 0.0f;
			return;
		}
		if (button == SKIP_ACTION) {
			reader_skip = !reader_skip;
			return;
		}
		if (button == PHONE_ACTION) {
			if (waiting == PLAY_TEXT || waiting == PLAY_MENU) player_open_phone();
			return;
		}
		if (button >= 0) {
			open_panel(targets[button]);
			return;
		}
	}
	/* Bottom-text layout: tapping the dialogue area works like A. */
	int tap_text = 0;
	if (touch_layout_active() && (down & KEY_TOUCH) && waiting != PLAY_MENU) {
		touchPosition touch;
		hidTouchRead(&touch);
		tap_text = touch.py < STRIP_Y;
	}
	if (ui_hidden) {
		fast_forward = 0;
		if ((down & KEY_A) || tap_text) {
			ui_hidden = 0;
		}
		return;
	}
	if (waiting == PLAY_MENU) reader_skip = 0;   /* Skip (Reader strip, side panel) stops at a choice */
	fast_forward = (held & KEY_R) != 0 || reader_skip;
	if (!fast_forward) {
		ff_wait = 0.0f;
	}
	ff_blocked = 0;
	if (read_dirty >= 64) {
		read_save();   /* keep progress if the console is switched off mid-chapter */
	}

	switch (waiting) {
	case PLAY_TEXT: {
		size_t total = 0;
		for (const char *c = event.text; *c != '\0'; ++c) {
			total += ((unsigned char)*c & 0xC0) != 0x80;
		}
		chars_shown += text_chars_per_sec() * dt;
		if (auto_mode && !line_voiced && voice_playing()) {
			line_voiced = 1;
		}
		int skipping = fast_forward;
		if (skipping && display_options.skip_read && !line_read(current_script, text_pc)) {
			skipping = 0;     /* unread: stop here until the player reads it */
			ff_blocked = 1;
		}
		if (skipping) {
			chars_shown = (float)total;
			ff_wait += dt;
			if (ff_wait >= FF_STEP) {
				ff_wait = 0.0f;
				audio_stop_sfx_oneshots();   /* looping ambience goes on */
				mark_read(current_script, text_pc);
				waiting = PLAY_NONE;
			}
		} else if ((down & KEY_A) || tap_text) {
			if (chars_shown < (float)total) {
				chars_shown = (float)total;
			} else {
				stop_line_sounds();   /* looping ambience goes on */
				mark_read(current_script, text_pc);
				waiting = PLAY_NONE;
			}
		} else if (auto_mode && chars_shown >= (float)total) {
			if (voice_playing()) {
				line_voiced = 1;
				auto_wait = 0.0f;
			} else {
				/* Voiced lines go on shortly after the voice ends; others get reading time. */
				float delay = line_voiced ? AUTO_DELAY_VOICED
					: AUTO_DELAY_BASE + AUTO_DELAY_PER_CHAR * (float)total;
				if (delay > AUTO_DELAY_MAX) {
					delay = AUTO_DELAY_MAX;
				}
				delay *= auto_delay_factor();
				auto_wait += dt;
				if (auto_wait >= delay) {
					mark_read(current_script, text_pc);
					waiting = PLAY_NONE;
				}
			}
		}
		break;
	}
	case PLAY_MENU:
		if (event.choice_count > 0) {
			if (down & KEY_DDOWN) {
				menu_cursor = (menu_cursor + 1) % event.choice_count;
			}
			if (down & KEY_DUP) {
				menu_cursor = (menu_cursor + event.choice_count - 1) % event.choice_count;
			}
		}
		int touched = 0;
		if (down & KEY_TOUCH) {
			touchPosition touch;
			hidTouchRead(&touch);
			Button buttons[GS_MAX_CHOICES];
			int hit = hit_button(buttons, choice_buttons(buttons), &touch);
			if (hit >= 0) {
				menu_cursor = hit;
				touched = 1;
			}
		}
		if (((down & KEY_A) || touched) && menu_cursor < event.choice_count) {
			char entry[GS_STR_LEN + 4];
			snprintf(entry, sizeof(entry), "> %s", event.choices[menu_cursor]);
			if (gs_choose(program, &state, menu_cursor)) {
				backlog_push("", 0, entry);
				waiting = PLAY_NONE;
			}
		}
		break;
	case PLAY_TIMER:
		timer_left -= dt;
		if (timer_left <= 0.0f || (down & KEY_A) || fast_forward) {
			waiting = PLAY_NONE;
		}
		break;
	case PLAY_WAITBG:
		if (scene.bg_prev[0] == '\0') {
			waiting = PLAY_NONE;
		} else if (event.seconds > 0.0f && ((down & KEY_A) || fast_forward)) {
			scene.bg_prev[0] = '\0';
			scene.bg_elapsed = scene.bg_duration;
			waiting = PLAY_NONE;
		}
		break;
	case PLAY_NONE:
	case PLAY_END:
	case PLAY_VIDEO:
	case PLAY_GALLERY:
	case PLAY_PHONE:
		break;
	}
}
