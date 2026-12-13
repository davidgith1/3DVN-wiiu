/* Pictures: loading them (stb_image) into textures, the texture cache, looping backgrounds and
   video frames. */

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP   /* the library's scene thumbnails as older versions wrote them */
#define STBI_NO_STDIO
#include "stb_image.h"

#include "app.h"
#include "rule.h"

/* ---------- images ---------- */

static unsigned next_pow2(unsigned value)
{
	unsigned result = 8;
	while (result < value) {
		result <<= 1;
	}
	return result;
}

static unsigned morton(unsigned x, unsigned y)
{
	return (x & 1) | ((y & 1) << 1) | ((x & 2) << 1) | ((y & 2) << 2)
		| ((x & 4) << 2) | ((y & 4) << 3);
}

unsigned char *read_file(const char *path, size_t *size)
{
	int handled;
	unsigned char *whole = vn_read_whole(path, size, &handled);
	if (handled) return whole;
	FILE *file = vn_fopen(path, "rb");
	if (file == NULL) {
		return NULL;
	}
	fseek(file, 0, SEEK_END);
	long length = ftell(file);
	fseek(file, 0, SEEK_SET);
	unsigned char *data = length > 0 ? malloc((size_t)length + 1) : NULL;
	if (data != NULL && fread(data, 1, (size_t)length, file) != (size_t)length) {
		free(data);
		data = NULL;
	}
	fclose(file);
	if (data != NULL) {
		data[length] = '\0';
		*size = (size_t)length;
	}
	return data;
}

/* Allocates an empty texture of the given size; fill_picture uploads pixels into it. */
static Picture *create_picture(int width, int height)
{
	unsigned tex_w = next_pow2((unsigned)width);
	unsigned tex_h = next_pow2((unsigned)height);
	Picture *picture = calloc(1, sizeof(Picture));
	if (picture == NULL || !C3D_TexInit(&picture->tex, (u16)tex_w, (u16)tex_h, GPU_RGBA8)) {
		free(picture);
		return NULL;
	}
	memset(picture->tex.data, 0, (size_t)tex_w * tex_h * 4);
	C3D_TexSetFilter(&picture->tex, GPU_LINEAR, GPU_LINEAR);
	picture->width = width;
	picture->height = height;
	picture->sub.width = (u16)width;
	picture->sub.height = (u16)height;
	picture->sub.left = 0.0f;
	picture->sub.right = (float)width / tex_w;
	picture->sub.top = 1.0f;
	picture->sub.bottom = 1.0f - (float)height / tex_h;
	picture->image.tex = &picture->tex;
	picture->image.subtex = &picture->sub;
	return picture;
}

/* RGBA pixels of exactly picture->width x picture->height, swizzled into the GPU's tiled layout. */
static void fill_picture(Picture *picture, const unsigned char *pixels)
{
#ifdef VN_SDL
	/* SDL builds keep textures linear; the platform layer uploads them. */
	C3D_TexUploadRGBA(&picture->tex, pixels, picture->width, picture->height);
	return;
#endif
	static unsigned char lut[8][8];
	static int lut_ready;
	if (!lut_ready) {
		for (unsigned y = 0; y < 8; ++y) {
			for (unsigned x = 0; x < 8; ++x) {
				lut[y][x] = (unsigned char)morton(x, y);
			}
		}
		lut_ready = 1;
	}
	unsigned tex_w = picture->tex.width, tex_h = picture->tex.height;
	u32 *out = picture->tex.data;
	for (int y = 0; y < picture->height; ++y) {
		unsigned row = (unsigned)y;
		const unsigned char *src = &pixels[(size_t)y * picture->width * 4];
		u32 *tile_row = &out[(row / 8) * (tex_w / 8) * 64];
		const unsigned char *lut_row = lut[row & 7];
		for (int x = 0; x < picture->width; ++x, src += 4) {
			tile_row[((unsigned)x / 8) * 64 + lut_row[(unsigned)x & 7]] =
				((u32)src[0] << 24) | ((u32)src[1] << 16) | ((u32)src[2] << 8) | src[3];
		}
	}
	GSPGPU_FlushDataCache(picture->tex.data, (size_t)tex_w * tex_h * 4);
}

static Picture *load_picture_timed(const char *path);

Picture *load_picture(const char *path)
{
#if defined(VN_SDL) && defined(VN_DEBUG)   /* slow loads in boot.log */
	u32 started = now_ms();
	Picture *picture = load_picture_timed(path);
	u32 took = now_ms() - started;
	if (took > 30) {
		size_t root = strlen(game_dir);
		vn_debug("load %u ms: %s", (unsigned)took, strncmp(path, game_dir, root) ? path : path + root);
	}
	return picture;
#else
	return load_picture_timed(path);
#endif
}

static Picture *load_picture_timed(const char *path)
{
	size_t size;
	unsigned char *file_data = read_file(path, &size);
	if (file_data == NULL) {
		return NULL;
	}
	int width, height, channels;
#ifdef VN_SDL
	/* HD images (PC, Wii U): <game>/hd/<folder>/<file> is drawn in place of <folder>/<file>,
	   at the normal image's size, so layouts are unchanged and only detail improves. */
	size_t root_length = strlen(game_dir);
	if (game_dir[0] != '\0' && !strncmp(path, game_dir, root_length) && path[root_length] == '/'
		&& stbi_info_from_memory(file_data, (int)size, &width, &height, &channels)) {
		char hd_path[600];
		snprintf(hd_path, sizeof(hd_path), "%s/hd%s", game_dir, path + root_length);
		/* the HD file may use the other format (e.g. lossless .png for a small .jpg) */
		char *dot = strrchr(hd_path, '.');
		if (!vn_exists(hd_path) && dot != NULL && strlen(dot) == 4) {
			const char *other = !strcasecmp(dot, ".jpg") ? ".png" : !strcasecmp(dot, ".png") ? ".jpg" : NULL;
			if (other != NULL) memcpy(dot, other, 4);
		}
		size_t hd_size;
		unsigned char *hd_data = vn_exists(hd_path) ? read_file(hd_path, &hd_size) : NULL;
		int hd_w, hd_h, hd_channels;
		unsigned char *hd_pixels = hd_data != NULL
			? stbi_load_from_memory(hd_data, (int)hd_size, &hd_w, &hd_h, &hd_channels, 4) : NULL;
		free(hd_data);
		Picture *picture = hd_pixels != NULL && width <= 1024 && height <= 1024 ? create_picture(width, height) : NULL;
		if (picture != NULL) {
			C3D_TexUploadHD(&picture->tex, hd_pixels, hd_w, hd_h, width, height);
			stbi_image_free(hd_pixels);
			free(file_data);
			return picture;
		}
		stbi_image_free(hd_pixels);
	}
#endif
	unsigned char *pixels = stbi_load_from_memory(file_data, (int)size, &width, &height, &channels, 4);
	free(file_data);
	if (pixels == NULL) {
		return NULL;
	}
	Picture *picture = width <= 1024 && height <= 1024 ? create_picture(width, height) : NULL;
	if (picture != NULL) {
		fill_picture(picture, pixels);
	}
	stbi_image_free(pixels);
	return picture;
}

void free_picture(Picture *picture)
{
	if (picture != NULL) {
		C3D_TexDelete(&picture->tex);
		free(picture);
	}
}

void clear_cache(void)
{
	for (int index = 0; index < MAX_TEXTURES; ++index) {
		free_picture(cache[index].picture);
		memset(&cache[index], 0, sizeof(cache[index]));
	}
}

void clear_bgloop(void)
{
	if (bgloop.active) {
		/* A cache miss may have been caused by memory held by the loop. */
		for (int i = 0; i < MAX_TEXTURES; ++i) {
			if (cache[i].key[0] && !cache[i].picture) memset(&cache[i], 0, sizeof(cache[i]));
		}
	}
	for (int i = 0; i < 3; ++i) {
		free_picture(loop_pictures[i]);
		loop_pictures[i] = NULL;
	}
	memset(&bgloop, 0, sizeof(bgloop));
}

/* Loop textures are owned separately, so cache churn never evicts a displayed layer. */
static Picture *load_loop_picture(const char *name)
{
	static const char *extensions[] = {".png", ".jpg", ""};
	for (int i = 0; i < 3; ++i) {
		char path[512];
		snprintf(path, sizeof(path), "%s/bg/%s%s", game_dir, name, extensions[i]);
		Picture *picture = load_picture(path);
		if (picture) return picture;
	}
	return NULL;
}

int prepare_bgloop(const char *base, const GsBgLoop *next)
{
	const char *names[] = {base, next->overlays[0], next->overlays[1]};
	clear_bgloop();
	clear_cache();
	for (int i = 0; i < 3; ++i) {
		if (names[i][0]) loop_pictures[i] = load_loop_picture(names[i]);
		if (!loop_pictures[i] && !(i == 0 && (!strcmp(names[i], "black") || !strcmp(names[i], "white")))) {
			char error[GS_TEXT_LEN];
			snprintf(error, sizeof(error), "bgloop: cannot load bg/%.255s (missing, invalid or out of memory)", names[i]);
			clear_bgloop();
			fail_with(error);
			return 0;
		}
	}
	bgloop = *next;
	return 1;
}

#ifdef VN_SDL
unsigned frame_mark;   /* cache_clock when this frame began */

/* vn_texture_memory_hook: when a texture cannot be made, frees the cached images not used in
   this frame. Images on screen ask for themselves every frame while it is drawn, so none of
   this frame's are freed. */
int free_unused_pictures(void)
{
	int freed = 0;
	for (int i = 0; i < MAX_TEXTURES; ++i) {
		if (cache[i].picture != NULL && cache[i].last_used <= frame_mark) {
			free_picture(cache[i].picture);
			memset(&cache[i], 0, sizeof(cache[i]));
			++freed;
		}
	}
	vn_debug("low on texture memory: freed %d images", freed);
	return freed;
}
#endif

/* Looks for GAME/folder/name.png, .jpg, then the exact file name; NULL if missing. */
Picture *get_picture(const char *folder, const char *name)
{
	char key[GS_STR_LEN];
	snprintf(key, sizeof(key), "%s/%s", folder, name);
	int victim = 0;
	for (int index = 0; index < MAX_TEXTURES; ++index) {
		if (cache[index].key[0] != '\0' && strcmp(cache[index].key, key) == 0) {
			cache[index].last_used = ++cache_clock;
			return cache[index].picture;
		}
		if (cache[index].last_used < cache[victim].last_used) {
			victim = index;
		}
	}

	free_picture(cache[victim].picture);
	memset(&cache[victim], 0, sizeof(cache[victim]));
	static const char *extensions[] = {".png", ".jpg", ""};
	Picture *picture = NULL;
	for (int index = 0; index < 3 && picture == NULL; ++index) {
		char path[320];
		snprintf(path, sizeof(path), "%s/%s/%s%s", game_dir, folder, name, extensions[index]);
		picture = load_picture(path);
	}
	snprintf(cache[victim].key, sizeof(cache[victim].key), "%s", key);
	cache[victim].picture = picture;
	cache[victim].last_used = ++cache_clock;
	return picture;
}

/* ---------- rule (mask) wipes ---------- */

/* The incoming background during "bg NAME fade S rule MASK": its small (SD) pixels, the mask
   scaled to them, and a picture whose alpha is set from the two each frame (rule_step). */
static struct {
	Picture *picture;
	unsigned char *src, *out, *mask;   /* RGBA, RGBA, grey; w x h */
	int w, h, soft, reverse, last;
} rule;

void rule_end(void)
{
	free_picture(rule.picture);
	free(rule.src);
	free(rule.out);
	free(rule.mask);
	memset(&rule, 0, sizeof(rule));
}

/* Decoded pixels of game_dir/FOLDER/NAME(.png, .jpg), `channels` per pixel. */
static unsigned char *load_pixels(const char *folder, const char *name, int channels, int *w, int *h)
{
	static const char *extensions[] = {".png", ".jpg", ""};
	for (int i = 0; i < 3; ++i) {
		char path[320];
		size_t size;
		snprintf(path, sizeof(path), "%s/%s/%s%s", game_dir, folder, name, extensions[i]);
		unsigned char *data = read_file(path, &size);
		if (data == NULL) continue;
		int n;
		unsigned char *pixels = stbi_load_from_memory(data, (int)size, w, h, &n, channels);
		free(data);
		if (pixels != NULL) return pixels;
	}
	return NULL;
}

int rule_begin(const char *bg_name, const char *mask_name, int soft, int reverse)
{
	rule_end();
	int w, h, mw, mh;
	unsigned char *src = load_pixels("bg", bg_name, 4, &w, &h);
	unsigned char *mask = src != NULL ? load_pixels("rule", mask_name, 1, &mw, &mh) : NULL;
	if (src == NULL || mask == NULL || w > 1024 || h > 1024) {
		stbi_image_free(src);
		stbi_image_free(mask);
		return 0;
	}
	rule.src = malloc((size_t)w * h * 4);
	rule.out = malloc((size_t)w * h * 4);
	rule.mask = malloc((size_t)w * h);
	rule.picture = rule.src && rule.out && rule.mask ? create_picture(w, h) : NULL;
	if (rule.picture == NULL) {
		stbi_image_free(src);
		stbi_image_free(mask);
		rule_end();
		return 0;
	}
	memcpy(rule.src, src, (size_t)w * h * 4);
	for (int y = 0; y < h; ++y) {   /* the mask stretched over the picture (nearest) */
		const unsigned char *row = mask + (size_t)(y * mh / h) * mw;
		for (int x = 0; x < w; ++x) rule.mask[(size_t)y * w + x] = row[x * mw / w];
	}
	stbi_image_free(src);
	stbi_image_free(mask);
	rule.w = w;
	rule.h = h;
	rule.soft = soft < 1 ? 1 : soft > 255 ? 255 : soft;
	rule.reverse = reverse;
	rule.last = -1;
	rule_step(0.0f);
	return 1;
}

void rule_step(float progress)
{
	if (rule.picture == NULL) return;
	int t = (int)(progress * (float)(256 + rule.soft));
	if (t == rule.last) return;
	rule.last = t;
	size_t n = (size_t)rule.w * rule.h;
	for (size_t i = 0; i < n; ++i) {
		int m = rule.reverse ? 255 - rule.mask[i] : rule.mask[i];
		int a = rule_alpha(m, progress, rule.soft);
		rule.out[i * 4 + 0] = rule.src[i * 4 + 0];
		rule.out[i * 4 + 1] = rule.src[i * 4 + 1];
		rule.out[i * 4 + 2] = rule.src[i * 4 + 2];
		rule.out[i * 4 + 3] = (unsigned char)(rule.src[i * 4 + 3] * a / 255);
	}
	fill_picture(rule.picture, rule.out);
}

Picture *rule_picture(void)
{
	return rule.picture;
}

/* ---------- video ---------- */

static int video_decode(unsigned frame)
{
	unsigned length = video.offsets[frame + 1] - video.offsets[frame];
	if (fseek(video.file, (long)video.offsets[frame], SEEK_SET) != 0
		|| fread(video.buffer, 1, length, video.file) != length) {
		return 0;
	}
	int width, height, channels;
	unsigned char *pixels = stbi_load_from_memory(video.buffer, (int)length, &width, &height, &channels, 4);
	if (pixels == NULL) {
		return 0;
	}
	int ok = (unsigned)width == video.header.width && (unsigned)height == video.header.height;
	if (ok) {
		fill_picture(video.picture, pixels);
	}
	stbi_image_free(pixels);
	return ok;
}

void stop_video(void)
{
	if (video.file != NULL) {
		fclose(video.file);
	}
	free(video.offsets);
	free(video.buffer);
	free_picture(video.picture);
	if (video.has_audio) {
		audio_stop_music(0.0f);
		if (scene.music[0] != '\0') {
			GsEvent resume = {0};
			snprintf(resume.asset, sizeof(resume.asset), "%s", scene.music);
			play_audio_event(&resume, 1);
		}
	}
	memset(&video, 0, sizeof(video));
	if (waiting == PLAY_VIDEO) {
		waiting = PLAY_NONE;
	}
}

/* Plays video/NAME.3vv (frames) with video/NAME.wav (sound, optional). On any problem it
   shows a notice and the script carries on. */
void start_video(const GsEvent *e)
{
	char path[400], problem[64] = "";
	unsigned char head[VID_HEADER_SIZE];
	unsigned char *raw = NULL;
	memset(&video, 0, sizeof(video));
	snprintf(path, sizeof(path), "%s/video/%s.3vv", game_dir, e->asset);
	video.skippable = e->seconds == 0.0f;
	video.file = vn_fopen(path, "rb");

	if (video.file == NULL) {
		snprintf(problem, sizeof(problem), "file not found");
	} else if (fread(head, 1, sizeof(head), video.file) != sizeof(head)
		|| !vid_parse_header(head, sizeof(head), &video.header)) {
		snprintf(problem, sizeof(problem), "not a valid .3vv file");
	} else {
		size_t index_bytes = ((size_t)video.header.frames + 1) * 4;
		fseek(video.file, 0, SEEK_END);
		long file_size = ftell(video.file);
		fseek(video.file, VID_HEADER_SIZE, SEEK_SET);
		raw = malloc(index_bytes);
		video.offsets = malloc(index_bytes);
		video.buffer = malloc(VID_MAX_FRAME_BYTES);
		if (raw == NULL || video.offsets == NULL || video.buffer == NULL) {
			snprintf(problem, sizeof(problem), "out of memory");
		} else if (fread(raw, 1, index_bytes, video.file) != index_bytes
			|| file_size < 0
			|| !vid_read_index(raw, index_bytes, &video.header, (size_t)file_size, video.offsets)) {
			snprintf(problem, sizeof(problem), "damaged .3vv file");
		} else {
			video.picture = create_picture((int)video.header.width, (int)video.header.height);
			if (video.picture == NULL || !video_decode(0)) {
				snprintf(problem, sizeof(problem), "cannot decode frames");
			}
		}
	}
	free(raw);
	if (problem[0] != '\0') {
		stop_video();
		snprintf(notice, sizeof(notice), "video %.30s: %s", e->asset, problem);
		return;
	}

	char audio_path[400], err[64];
	snprintf(audio_path, sizeof(audio_path), "%s/video/%s.wav", game_dir, e->asset);
	video.has_audio = audio_play_music(audio_path, 0.0f, err, sizeof(err));
	video.elapsed = 0.0f;
	video.shown = 0;
	ui_hidden = 0;
	waiting = PLAY_VIDEO;
}

/* Shows whichever frame is due now; slow decoding just skips frames, so sound stays in step. */
void update_video(float dt, u32 down)
{
	video.elapsed += dt;
	if (vid_finished(&video.header, video.elapsed)
		|| (video.skippable && (down & (KEY_A | KEY_TOUCH)))) {
		stop_video();
		return;
	}
	unsigned frame = vid_frame_at(&video.header, video.elapsed);
	if (frame != video.shown) {
		video_decode(frame);
		video.shown = frame;
	}
}
