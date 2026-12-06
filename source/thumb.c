/* The library's scene thumbnails: scaled down and written as JPEG with stb_image_write.
   (The PSP writes none: its library shows no scene pictures.) */
#include "thumb.h"

#ifndef __PSP__
#include <stdio.h>
#include <stdlib.h>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC   /* its functions private to this file */
#define STBI_WRITE_NO_STDIO      /* written through write_out below */
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"   /* the PNG, BMP, TGA and HDR writers */
#endif
#include "stb_image_write.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

int thumb_scale(const unsigned char *rgb, int w, int h, unsigned char *out, int out_w, int out_h)
{
	if (rgb == NULL || out == NULL || w < 16 || h < 9 || out_w < 1 || out_h < 1) return 0;
	/* the largest 16:9 part, from the middle */
	int cw = w, ch = w * 9 / 16;
	if (ch > h) { ch = h; cw = h * 16 / 9; }
	int x0 = (w - cw) / 2, y0 = (h - ch) / 2;
	for (int y = 0; y < out_h; ++y) {   /* box filter: the average of each output pixel's area */
		int sy0 = y0 + y * ch / out_h, sy1 = y0 + (y + 1) * ch / out_h;
		if (sy1 <= sy0) sy1 = sy0 + 1;
		for (int x = 0; x < out_w; ++x) {
			int sx0 = x0 + x * cw / out_w, sx1 = x0 + (x + 1) * cw / out_w;
			if (sx1 <= sx0) sx1 = sx0 + 1;
			unsigned sum[3] = {0, 0, 0}, n = 0;
			for (int sy = sy0; sy < sy1; sy += 1 + (sy1 - sy0) / 4)
				for (int sx = sx0; sx < sx1; sx += 1 + (sx1 - sx0) / 4) {
					const unsigned char *p = rgb + ((size_t)sy * w + sx) * 3;
					sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2]; ++n;
				}
			unsigned char *o = out + ((size_t)y * out_w + x) * 3;
			o[0] = (unsigned char)(sum[0] / n); o[1] = (unsigned char)(sum[1] / n); o[2] = (unsigned char)(sum[2] / n);
		}
	}
	return 1;
}

typedef struct {
	FILE *file;
	int ok;
} Output;

static void write_out(void *context, void *data, int size)
{
	Output *output = context;
	if (output->ok && fwrite(data, 1, (size_t)size, output->file) != (size_t)size) output->ok = 0;
}

int thumb_write(const char *path, const unsigned char *rgb, int w, int h)
{
	unsigned char *out = malloc((size_t)THUMB_W * THUMB_H * 3);
	if (out == NULL) return 0;
	if (!thumb_scale(rgb, w, h, out, THUMB_W, THUMB_H)) { free(out); return 0; }
	char temp[512];
	snprintf(temp, sizeof(temp), "%s.tmp", path);
	Output output = {fopen(temp, "wb"), 1};
	if (output.file == NULL) { free(out); return 0; }
	output.ok = stbi_write_jpg_to_func(write_out, &output, THUMB_W, THUMB_H, 3, out, THUMB_QUALITY) && output.ok;
	free(out);
	output.ok = fclose(output.file) == 0 && output.ok;
	if (output.ok) { remove(path); output.ok = rename(temp, path) == 0; }
	if (!output.ok) remove(temp);
	return output.ok;
}
#endif
