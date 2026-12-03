// TLG5 routines of src/Tlg3dvn.cpp against KiriKiri's C ones (visual/tvpgl.c, copied below):
// random data (any bytes are valid LZSS input: all wraps and overlaps, every width 1..70) and
// the game's own .tlg files (TLG0/TLG5) given as arguments, every colour plane and line.
// Prints differences (none expected), then the time of each version.
//   tlg_test [FILES.tlg...]          (built and run by tlg_test.sh)
#define TVP3DVN_TLG_TEST
#include "../src/Tlg3dvn.cpp"
#include <cstdio>
#include <cstdlib>
#include <vector>
#include <chrono>

// ---- KiriKiri's C (visual/tvpgl.c), unchanged ----
static tjs_int C_DecompressSlide(tjs_uint8 *out, const tjs_uint8 *in, tjs_int insize, tjs_uint8 *text, tjs_int initialr)
{
	tjs_int r = initialr;
	tjs_uint flags = 0;
	const tjs_uint8 *inlim = in + insize;
	while(in < inlim)
	{
		if(((flags >>= 1) & 256) == 0)
		{
			flags = 0[in++] | 0xff00;
		}
		if(flags & 1)
		{
			tjs_int mpos = in[0] | ((in[1] & 0xf) << 8);
			tjs_int mlen = (in[1] & 0xf0) >> 4;
			in += 2;
			mlen += 3;
			if(mlen == 18) mlen += 0[in++];

			while(mlen--)
			{
				0[out++] = text[r++] = text[mpos++];
				mpos &= (4096 - 1);
				r &= (4096 - 1);
			}
		}
		else
		{
			unsigned char c = 0[in++];
			0[out++] = c;
			text[r++] = c;
			r &= (4096 - 1);
		}
	}
	return r;
}
static void C_Compose3To4(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const * buf, tjs_int width)
{
	tjs_int x;
	tjs_uint8 pc[3];
	tjs_uint8 c[3];
	pc[0] = pc[1] = pc[2] = 0;
	for(x = 0; x < width; x++)
	{
		c[0] = buf[0][x];
		c[1] = buf[1][x];
		c[2] = buf[2][x];
		c[0] += c[1]; c[2] += c[1];
		outp[0] = (((pc[0] += c[0]) + upper[0]) & 0xff);
		outp[1] = (((pc[1] += c[1]) + upper[1]) & 0xff);
		outp[2] = (((pc[2] += c[2]) + upper[2]) & 0xff);
		outp[3] = 0xff;
		outp += 4;
		upper += 4;
	}
}
static void C_Compose4To4(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const* buf, tjs_int width)
{
	tjs_int x;
	tjs_uint8 pc[4];
	tjs_uint8 c[4];
	pc[0] = pc[1] = pc[2] = pc[3] = 0;
	for(x = 0; x < width; x++)
	{
		c[0] = buf[0][x];
		c[1] = buf[1][x];
		c[2] = buf[2][x];
		c[3] = buf[3][x];
		c[0] += c[1]; c[2] += c[1];
		outp[0] = (((pc[0] += c[0]) + upper[0]) & 0xff);
		outp[1] = (((pc[1] += c[1]) + upper[1]) & 0xff);
		outp[2] = (((pc[2] += c[2]) + upper[2]) & 0xff);
		outp[3] = (((pc[3] += c[3]) + upper[3]) & 0xff);
		outp += 4;
		upper += 4;
	}
}

typedef tjs_int (*Slide)(tjs_uint8 *, const tjs_uint8 *, tjs_int, tjs_uint8 *, tjs_int);
typedef void (*Compose)(tjs_uint8 *, const tjs_uint8 *, tjs_uint8 * const *, tjs_int);
static int bad = 0;
static double slide_ms, compose_ms;
static void fail(const char *what, const char *where, long at)
{
	if (bad++ < 20) printf("DIFFERENT: %s %s at %ld\n", what, where, at);
}

// the file's numbers are little-endian (load32 is the host's order: the routines' own words)
static tjs_uint32 le32(const tjs_uint8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((tjs_uint32)p[3] << 24); }
// decodes a TLG5 body (after "TLG5.0\0raw\x1a") into 32-bit pixels; false if malformed
static bool decode(const tjs_uint8 *p, const tjs_uint8 *end, Slide slide, Compose c3, Compose c4, std::vector<tjs_uint8> &pixels)
{
	if (end - p < 13) return false;
	int colors = p[0];
	tjs_int width = (tjs_int)le32(p + 1), height = (tjs_int)le32(p + 5), bh = (tjs_int)le32(p + 9);
	if ((colors != 3 && colors != 4) || width <= 0 || height <= 0 || bh <= 0) return false;
	p += 13;
	int blocks = (height - 1) / bh + 1;
	p += blocks * 4;
	std::vector<tjs_uint8> text(4096 + 16, 0), outbuf[4];
	for (int c = 0; c < colors; c++) outbuf[c].assign((size_t)bh * width + 10 + 16, 0);
	pixels.assign((size_t)width * height * 4, 0);
	tjs_int r = 0;
	for (tjs_int y0 = 0; y0 < height; y0 += bh)
	{
		for (int c = 0; c < colors; c++)
		{
			if (end - p < 5) return false;
			int mark = p[0];
			tjs_int size = (tjs_int)le32(p + 1);
			p += 5;
			if (size < 0 || end - p < size || size > bh * width * 2 + 64) return false;
			if (mark == 0)
			{
				// (malformed data could write past bh*width: the buffer is made big enough)
				if (outbuf[c].size() < (size_t)size * 300 + 64) outbuf[c].resize((size_t)size * 300 + 64);
				auto t0 = std::chrono::steady_clock::now();
				r = slide(outbuf[c].data(), p, size, text.data(), r);
				slide_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			}
			else memcpy(outbuf[c].data(), p, size < bh * width ? size : bh * width);
			p += size;
		}
		tjs_uint8 *bp[4];
		for (int c = 0; c < colors; c++) bp[c] = outbuf[c].data();
		for (tjs_int y = y0; y < y0 + bh && y < height; y++)
		{
			std::vector<tjs_uint8> zero((size_t)width * 4, 0);
			const tjs_uint8 *upper = y ? &pixels[(size_t)(y - 1) * width * 4] : zero.data();
			auto t0 = std::chrono::steady_clock::now();
			(colors == 3 ? c3 : c4)(&pixels[(size_t)y * width * 4], upper, bp, width);
			compose_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
			for (int c = 0; c < colors; c++) bp[c] += width;
		}
	}
	return true;
}

int main(int argc, char **argv)
{
	srand(1234);
	// random LZSS input
	for (int t = 0; t < 20000; t++)
	{
		int n = 1 + rand() % 600;
		std::vector<tjs_uint8> in(n), t1(4096 + 16), t2, o1(n * 300 + 64, 0), o2;
		for (auto &b : in) b = (t & 1) ? rand() : (rand() % 4 ? 0 : rand());   // many literal runs too
		for (auto &b : t1) b = rand();
		t2 = t1; o2 = o1;
		tjs_int r0 = rand() % 4096;
		tjs_int ra = C_DecompressSlide(o1.data(), in.data(), n, t1.data(), r0);
		tjs_int rb = TVP3dvnTLG5DecompressSlide(o2.data(), in.data(), n, t2.data(), r0);
		if (ra != rb) fail("slide", "r", t);
		if (memcmp(t1.data(), t2.data(), 4096)) fail("slide", "window", t);
		if (o1 != o2) fail("slide", "output", t);
	}
	// random compose, every width
	for (int t = 0; t < 20000; t++)
	{
		int w = 1 + t % 70;
		std::vector<tjs_uint8> b[4], up(w * 4), o1(w * 4 + 8, 0x55), o2;
		for (auto &v : b) { v.resize(w); for (auto &x : v) x = rand(); }
		for (auto &x : up) x = rand();
		o2 = o1;
		tjs_uint8 *bp[4] = { b[0].data(), b[1].data(), b[2].data(), b[3].data() };
		C_Compose3To4(o1.data(), up.data(), bp, w); TVP3dvnTLG5ComposeColors3To4(o2.data(), up.data(), bp, w);
		if (o1 != o2) fail("compose3", "pixels", t);
		C_Compose4To4(o1.data(), up.data(), bp, w); TVP3dvnTLG5ComposeColors4To4(o2.data(), up.data(), bp, w);
		if (o1 != o2) fail("compose4", "pixels", t);
	}
	printf("random: %d differences\n", bad);

	// the game's images
	std::vector<std::vector<tjs_uint8> > files;
	for (int i = 1; i < argc; i++)
	{
		FILE *f = fopen(argv[i], "rb");
		if (!f) continue;
		std::vector<tjs_uint8> d;
		tjs_uint8 buf[65536];
		size_t n;
		while ((n = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + n);
		fclose(f);
		size_t off = 0;
		if (d.size() > 15 && !memcmp(d.data(), "TLG0.0\0sds\x1a", 11)) off = 15;
		if (d.size() < off + 11 || memcmp(d.data() + off, "TLG5.0\0raw\x1a", 11)) continue;
		d.erase(d.begin(), d.begin() + off + 11);
		files.push_back(d);
	}
	double ms[2] = { 0, 0 }, sl[2] = { 0, 0 }, co[2] = { 0, 0 };
	long pixels = 0;
	int badfiles = 0;
	for (size_t i = 0; i < files.size(); i++)
	{
		std::vector<tjs_uint8> p1, p2;
		slide_ms = compose_ms = 0;
		auto t0 = std::chrono::steady_clock::now();
		bool ok1 = decode(files[i].data(), files[i].data() + files[i].size(), C_DecompressSlide, C_Compose3To4, C_Compose4To4, p1);
		auto t1 = std::chrono::steady_clock::now();
		sl[0] += slide_ms; co[0] += compose_ms; slide_ms = compose_ms = 0;
		bool ok2 = decode(files[i].data(), files[i].data() + files[i].size(), TVP3dvnTLG5DecompressSlide, TVP3dvnTLG5ComposeColors3To4, TVP3dvnTLG5ComposeColors4To4, p2);
		auto t2 = std::chrono::steady_clock::now();
		sl[1] += slide_ms; co[1] += compose_ms;
		ms[0] += std::chrono::duration<double, std::milli>(t1 - t0).count();
		ms[1] += std::chrono::duration<double, std::milli>(t2 - t1).count();
		if (ok1 != ok2 || p1 != p2) { badfiles++; fail("image", argv[0], (long)i); }
		pixels += (long)p1.size() / 4;
	}
	printf("images: %zu (%ld Mpixels), %d different\n", files.size(), pixels / 1000000, badfiles);
	printf("  C:    decompress %.1f ms, compose %.1f ms (all, with buffers: %.1f ms)\n", sl[0], co[0], ms[0]);
	printf("  3DVN: decompress %.1f ms, compose %.1f ms (all, with buffers: %.1f ms)\n", sl[1], co[1], ms[1]);
	return bad ? 1 : 0;
}
