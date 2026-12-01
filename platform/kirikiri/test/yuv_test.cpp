// yuv_test: src/Yuv3dvn.h (YUV -> 32-bit pixels, NEON on ARM) against pl_mpeg's plm_frame_to_bgra:
// every (Y, Cb, Cr) combination, then random pictures of odd sizes and strides; every pixel must
// be the same (alpha 255). Then a timing per 1280x720 picture. Run by yuv_test.sh (arm64, armv7
// under qemu-user, and the PC).
//
//   yuv_test [bench [FRAMES]]

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>
#define PL_MPEG_IMPLEMENTATION
#define PLM_NO_STDIO
#include "pl_mpeg.h"
#include "Yuv3dvn.h"

static uint32_t rng = 12345;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

// one picture through both; returns the number of differing pixels
static long check(int w, int h, int ystride, int cstride, int dpad,
	std::vector<uint8_t> &y, std::vector<uint8_t> &cb, std::vector<uint8_t> &cr)
{
	plm_frame_t f;
	memset(&f, 0, sizeof f);
	f.width = w; f.height = h;
	f.y.width = ystride; f.y.height = h; f.y.data = &y[0];
	f.cb.width = cstride; f.cb.height = h / 2; f.cb.data = &cb[0];
	f.cr.width = cstride; f.cr.height = h / 2; f.cr.data = &cr[0];
	int dstride = w * 4 + dpad;
	std::vector<uint8_t> a((size_t)dstride * h, 0), b((size_t)dstride * h, 0x5a);
	for (int r = 0; r < h; r++) for (int x = 0; x < w; x++) a[(size_t)r * dstride + x * 4 + 3] = 255;
	plm_frame_to_bgra(&f, &a[0], dstride);
	TVP3dvnYuvToBgra(&y[0], ystride, &cb[0], &cr[0], cstride, w, h, &b[0], dstride);
	long bad = 0;
	for (int r = 0; r < (h & ~1); r++)
		for (int x = 0; x < (w & ~1); x++)
			if (memcmp(&a[(size_t)r * dstride + x * 4], &b[(size_t)r * dstride + x * 4], 4))
			{
				if (bad < 5) fprintf(stderr, "  %dx%d at %d,%d: plm %08x 3dvn %08x\n", w, h, x, r,
					*(uint32_t *)&a[(size_t)r * dstride + x * 4], *(uint32_t *)&b[(size_t)r * dstride + x * 4]);
				bad++;
			}
	return bad;
}

static double now() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }

int main(int argc, char **argv)
{
	long bad = 0;
	// all combinations: chroma 256 x 256 (cb = column, cr = row), the four luma pixels of each
	// chroma sample 4 * pass + 0..3
	{
		int w = 512, h = 512;
		std::vector<uint8_t> y(w * h), cb(256 * 256), cr(256 * 256);
		for (int i = 0; i < 256 * 256; i++) { cb[i] = i & 255; cr[i] = i >> 8; }
		for (int pass = 0; pass < 64; pass++)
		{
			for (int r = 0; r < h; r++)
				for (int x = 0; x < w; x++) y[r * w + x] = 4 * pass + (r & 1) * 2 + (x & 1);
			bad += check(w, h, w, 256, 0, y, cb, cr);
		}
		printf("all Y/Cb/Cr combinations: %s\n", bad ? "DIFFERENT" : "same");
	}
	long bad2 = 0;
	for (int t = 0; t < 300; t++)
	{
		int w = 2 + rnd() % 80, h = 2 + rnd() % 20;
		int ystride = (w + 15) & ~15, cstride = ystride / 2;
		if (t & 1) { ystride += 16; cstride += 8; }
		std::vector<uint8_t> y(ystride * h + 64), cb(cstride * (h / 2 + 1) + 64), cr(cb.size());
		for (auto &v : y) v = rnd();
		for (auto &v : cb) v = rnd();
		for (auto &v : cr) v = rnd();
		bad2 += check(w, h, ystride, cstride, (t % 3) * 4, y, cb, cr);
	}
	printf("random sizes and strides: %s\n", bad2 ? "DIFFERENT" : "same");
	if (argc > 1 && !strcmp(argv[1], "bench"))
	{
		int frames = argc > 2 ? atoi(argv[2]) : 20, w = 1280, h = 720;
		std::vector<uint8_t> y(w * h), cb(w * h / 4), cr(w * h / 4), d(w * h * 4);
		for (auto &v : y) v = rnd();
		for (auto &v : cb) v = rnd();
		for (auto &v : cr) v = rnd();
		plm_frame_t f;
		memset(&f, 0, sizeof f);
		f.width = w; f.height = h;
		f.y.width = w; f.y.data = &y[0]; f.cb.width = w / 2; f.cb.data = &cb[0]; f.cr.width = w / 2; f.cr.data = &cr[0];
		double t0 = now();
		for (int i = 0; i < frames; i++) plm_frame_to_bgra(&f, &d[0], w * 4);
		double t1 = now();
		for (int i = 0; i < frames; i++) TVP3dvnYuvToBgra(&y[0], w, &cb[0], &cr[0], w / 2, w, h, &d[0], w * 4);
		double t2 = now();
		printf("1280x720: plm_frame_to_bgra %.2f ms, TVP3dvnYuvToBgra %.2f ms, memcpy ", (t1 - t0) / frames, (t2 - t1) / frames);
		std::vector<uint8_t> e(d.size());
		double t3 = now();
		for (int i = 0; i < frames; i++) memcpy(&e[0], &d[i & 1 ? 0 : 0], d.size());
		printf("%.2f ms\n", (now() - t3) / frames);
	}
	return bad || bad2 ? 1 : 0;
}
