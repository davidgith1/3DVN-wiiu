/* The library's scene thumbnails (source/thumb.c): the 16:9 crop and box filter, and the JPEG
   written through a temporary file and read back with stb_image.  make -C tests test_thumb */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include "thumb.h"
#include "greatest.h"

static char dir[] = "/tmp/test_thumb.XXXXXX";

/* w x h RGB filled with (r, g, b), with a border of `side` columns of (255, 0, 0) at left and right */
static unsigned char *picture(int w, int h, int side, int r, int g, int b)
{
	unsigned char *p = malloc((size_t)w * h * 3);
	for (int y = 0; y < h; ++y)
		for (int x = 0; x < w; ++x) {
			unsigned char *o = p + ((size_t)y * w + x) * 3;
			int edge = x < side || x >= w - side;
			o[0] = (unsigned char)(edge ? 255 : r); o[1] = (unsigned char)(edge ? 0 : g); o[2] = (unsigned char)(edge ? 0 : b);
		}
	return p;
}

static long file_size(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

TEST scale_averages_each_area(void)
{
	/* 32 x 18: columns alternate black and white; at 16 x 9 each pixel averages one of each */
	unsigned char in[32 * 18 * 3], out[16 * 9 * 3];
	for (int i = 0; i < 32 * 18; ++i) memset(in + i * 3, (i % 32) % 2 ? 255 : 0, 3);
	ASSERT(thumb_scale(in, 32, 18, out, 16, 9));
	for (int i = 0; i < 16 * 9 * 3; ++i) ASSERT_EQ_FMT(127, (int)out[i], "%d");
	PASS();
}

TEST scale_crops_the_middle_16_9(void)
{
	/* 40 x 18 is wider than 16:9: the middle 32 columns are kept, the red sides cut off */
	unsigned char *in = picture(40, 18, 4, 0, 200, 0), out[16 * 9 * 3];
	ASSERT(thumb_scale(in, 40, 18, out, 16, 9));
	for (int i = 0; i < 16 * 9; ++i) ASSERT(out[i * 3] == 0 && out[i * 3 + 1] == 200 && out[i * 3 + 2] == 0);
	free(in);
	/* 4:3 (taller): the middle rows, the whole width */
	in = picture(64, 48, 0, 10, 20, 30);
	ASSERT(thumb_scale(in, 64, 48, out, 16, 9));
	ASSERT(out[0] == 10 && out[1] == 20 && out[2] == 30);
	free(in);
	PASS();
}

TEST too_small_is_refused(void)
{
	unsigned char in[8 * 4 * 3] = {0}, out[16 * 9 * 3];
	ASSERT_FALSE(thumb_scale(in, 8, 4, out, 16, 9));
	char path[300];
	snprintf(path, sizeof(path), "%s/small.jpg", dir);
	ASSERT_FALSE(thumb_write(path, in, 8, 4));
	ASSERT_EQ(-1L, file_size(path));
	PASS();
}

TEST writes_a_jpeg_that_reads_back(void)
{
	char path[300], temp[320];
	snprintf(path, sizeof(path), "%s/game_resume.jpg", dir);
	snprintf(temp, sizeof(temp), "%s.tmp", path);
	unsigned char *in = picture(1280, 720, 0, 40, 120, 200);
	ASSERT(thumb_write(path, in, 1280, 720));
	free(in);
	ASSERT_EQ(-1L, file_size(temp));   /* renamed into place */
	long size = file_size(path);
	ASSERT(size > 0 && size < 100 * 1024);
	int w, h, channels;
	unsigned char *back = stbi_load(path, &w, &h, &channels, 3);
	ASSERT(back != NULL);
	ASSERT_EQ(THUMB_W, w);
	ASSERT_EQ(THUMB_H, h);
	ASSERT_EQ(3, channels);
	const unsigned char *mid = back + ((size_t)(h / 2) * w + w / 2) * 3;   /* a flat colour: close after JPEG */
	ASSERT(abs(mid[0] - 40) <= 3 && abs(mid[1] - 120) <= 3 && abs(mid[2] - 200) <= 3);
	stbi_image_free(back);
	/* again over the first: replaced */
	in = picture(960, 544, 0, 250, 250, 250);
	ASSERT(thumb_write(path, in, 960, 544));
	free(in);
	back = stbi_load(path, &w, &h, &channels, 3);
	ASSERT(back != NULL && w == THUMB_W && h == THUMB_H && back[0] >= 245);
	stbi_image_free(back);
	remove(path);
	PASS();
}

TEST unwritable_folder_fails(void)
{
	unsigned char *in = picture(320, 180, 0, 0, 0, 0);
	char path[300];
	snprintf(path, sizeof(path), "%s/no-such-folder/x.jpg", dir);
	ASSERT_FALSE(thumb_write(path, in, 320, 180));
	free(in);
	PASS();
}

SUITE(thumb)
{
	RUN_TEST(scale_averages_each_area);
	RUN_TEST(scale_crops_the_middle_16_9);
	RUN_TEST(too_small_is_refused);
	RUN_TEST(writes_a_jpeg_that_reads_back);
	RUN_TEST(unwritable_folder_fails);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	if (mkdtemp(dir) == NULL) { perror("mkdtemp"); return 1; }
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(thumb);
	rmdir(dir);
	GREATEST_MAIN_END();
}
