// neon_test: KiriKiri's C pixel routines (blend_function.cpp, tvpgl.c) against 3DVN's NEON ones
// (src/Neon3dvn.cpp) on random data: every pixel must come out the same. Then a timing of both.
// Built and run for arm64 and armv7 under qemu-user by neon_test.sh.
//
//   neon_test [bench]

#include "tjsCommHead.h"
#include "tvpgl.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <vector>

tjs_uint32 TVPCPUType = 0;
void TVPGL_C_Init();
void TVP3dvnNeonInit();
extern "C" void TVPInitUnivTransBlendTable_c(tjs_uint32 *table, tjs_int phase, tjs_int vague);

static tjs_uint32 rng = 12345;
static tjs_uint32 rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

// pixels with the alphas that matter more often than chance: 0, 255, 1, 254, 128
static tjs_uint32 rnd_pixel()
{
	tjs_uint32 p = rnd();
	switch (rnd() % 8)
	{
	case 0: return p & 0x00ffffff;
	case 1: return p | 0xff000000;
	case 2: return (p & 0x00ffffff) | ((tjs_uint32)(1 + (rnd() & 1) * 253) << 24);
	case 3: return (p & 0x00ffffff) | 0x80000000;
	case 4: return (rnd() & 1) ? 0xffffffff : 0;
	default: return p;
	}
}
// pre-multiplied pixels (colour <= alpha), as additive-alpha layers hold, and some that aren't
static tjs_uint32 rnd_premul()
{
	tjs_uint32 p = rnd_pixel();
	if (rnd() % 4 == 0) return p;
	tjs_uint32 a = p >> 24, r = 0;
	for (int c = 0; c < 3; c++) r |= ((((p >> (c * 8)) & 0xff) * a / 255) << (c * 8));
	return r | (a << 24);
}

struct Fn
{
	const char *name;
	int kind;   // 0: (d,s,len) 1: (d,s,len,opa) 2: SD 3: univ 4: univ switch 5: fill
	            // 6: colour map (d,cov,len,color) 7: colour map with opa 8: bilinear stretch
	void *c, *neon;
	bool premul;   // (colour maps: coverage 0..64 mostly, 65 levels)
};

typedef void (*F0)(tjs_uint32 *, const tjs_uint32 *, tjs_int);
typedef void (*F1)(tjs_uint32 *, const tjs_uint32 *, tjs_int, tjs_int);
typedef void (*F2)(tjs_uint32 *, const tjs_uint32 *, const tjs_uint32 *, tjs_int, tjs_int);
typedef void (*F3)(tjs_uint32 *, const tjs_uint32 *, const tjs_uint32 *, const tjs_uint8 *, const tjs_uint32 *, tjs_int);
typedef void (*F4)(tjs_uint32 *, const tjs_uint32 *, const tjs_uint32 *, const tjs_uint8 *, const tjs_uint32 *, tjs_int, tjs_int, tjs_int);
typedef void (*F5)(tjs_uint32 *, tjs_int, tjs_uint32);
typedef void (*F6)(tjs_uint32 *, const tjs_uint8 *, tjs_int, tjs_uint32);
typedef void (*F7)(tjs_uint32 *, const tjs_uint8 *, tjs_int, tjs_uint32, tjs_int);
typedef void (*F8)(tjs_uint32 *, tjs_int, const tjs_uint32 *, const tjs_uint32 *, tjs_int, tjs_int, tjs_int);

#define ALL_FUNCS(X) \
	X(TVPAlphaBlend, 0, false) X(TVPAlphaBlend_HDA, 0, false) X(TVPAlphaBlend_o, 1, false) \
	X(TVPAlphaBlend_HDA_o, 1, false) X(TVPAdditiveAlphaBlend, 0, true) \
	X(TVPAdditiveAlphaBlend_HDA, 0, true) X(TVPAdditiveAlphaBlend_o, 1, true) \
	X(TVPAdditiveAlphaBlend_HDA_o, 1, true) X(TVPAdditiveAlphaBlend_a, 0, true) \
	X(TVPConstAlphaBlend, 1, false) X(TVPConstAlphaBlend_SD, 2, false) \
	X(TVPUnivTransBlend, 3, false) X(TVPUnivTransBlend_switch, 4, false) \
	X(TVPAlphaBlend_d, 0, false) X(TVPAlphaBlend_do, 1, false) \
	PS_FUNCS(X, TVPPsAlphaBlend) PS_FUNCS(X, TVPPsAddBlend) PS_FUNCS(X, TVPPsSubBlend) \
	PS_FUNCS(X, TVPPsMulBlend) PS_FUNCS(X, TVPPsScreenBlend) PS_FUNCS(X, TVPPsOverlayBlend) \
	PS_FUNCS(X, TVPPsHardLightBlend) PS_FUNCS(X, TVPPsLightenBlend) PS_FUNCS(X, TVPPsDarkenBlend) \
	PS_FUNCS(X, TVPPsDiffBlend) PS_FUNCS(X, TVPPsExclusionBlend) \
	CMAP_FUNCS(X, TVPApplyColorMap, false) CMAP_FUNCS(X, TVPApplyColorMap65, true) \
	X(TVPInterpStretchCopy, 8, false)
#define PS_FUNCS(X, n) X(n, 0, false) X(n##_HDA, 0, false) X(n##_o, 1, false) X(n##_HDA_o, 1, false)
#define CMAP_FUNCS(X, n, l65) X(n, 6, l65) X(n##_HDA, 6, l65) X(n##_a, 6, l65) \
	X(n##_o, 7, l65) X(n##_HDA_o, 7, l65) X(n##_ao, 7, l65)

static std::vector<Fn> fns;

static const int opas[] = { 0, 1, 2, 64, 127, 128, 129, 200, 254, 255, 256, -1, 300 };

struct Case { int len, doff, s1off, s2off, opa, lv1, lv2, phase, vague; tjs_uint32 color; int by, sstart, sstep; };

// one call of f (C or NEON) on copies of the same input; returns the destination with guards
static void run(const Fn &f, bool neon, const Case &k, const std::vector<tjs_uint32> &dst0,
	const std::vector<tjs_uint32> &s1, const std::vector<tjs_uint32> &s2, const std::vector<tjs_uint8> &rule,
	const tjs_uint32 *table, std::vector<tjs_uint32> &out)
{
	out = dst0;
	void *p = neon ? f.neon : f.c;
	tjs_uint32 *d = &out[8 + k.doff];
	const tjs_uint32 *a = &s1[8 + k.s1off], *b = &s2[8 + k.s2off];
	const tjs_uint8 *r = &rule[8 + k.s2off];
	switch (f.kind)
	{
	case 0: ((F0)p)(d, a, k.len); break;
	case 1: ((F1)p)(d, a, k.len, k.opa); break;
	case 2: ((F2)p)(d, a, b, k.len, k.opa); break;
	case 3: ((F3)p)(d, a, b, r, table, k.len); break;
	case 4: ((F4)p)(d, a, b, r, table, k.len, k.lv1, k.lv2); break;
	case 5: ((F5)p)(d, k.len, a[0]); break;
	case 6: ((F6)p)(d, r, k.len, k.color); break;
	case 7: ((F7)p)(d, r, k.len, k.color, k.opa); break;
	case 8: ((F8)p)(d, k.len, a, b, k.by, k.sstart, k.sstep); break;
	}
}

static double now()
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec * 1e-9;
}

int main(int argc, char **argv)
{
	TVPInitTVPGL();
	TVPGL_C_Init();
#define GET_C(n, k, pm) fns.push_back(Fn{ #n, k, (void *)n, nullptr, pm });
	ALL_FUNCS(GET_C)
	TVP3dvnNeonInit();
	{
		int i = 0;
#define GET_N(n, k, pm) fns[i++].neon = (void *)n;
		ALL_FUNCS(GET_N)
	}
	// the univ trans table init must be the C one after the hook
	if (TVPInitUnivTransBlendTable != (void (*)(tjs_uint32 *, tjs_int, tjs_int))TVPInitUnivTransBlendTable_c)
	{
		printf("FAIL: TVPInitUnivTransBlendTable is not the C one\n");
		return 1;
	}

	// the C routines must be the ones of patches/krkrz-psalpha.patch: alpha as on x86 (a half
	// transparent pixel over an opaque one stays opaque-ish, an opaque one is copied)
	{
		tjs_uint32 d[2] = { 0xff102030, 0x00405060 }, s[2] = { 0x80ffffff, 0xff112233 };
		((F0)fns[0].c)(d, s, 2);
		if ((d[0] >> 24) != 0xbf || d[1] != 0xff112233)
		{
			printf("FAIL: C TVPAlphaBlend gives %08x %08x: krkrz-psalpha.patch not applied?\n", d[0], d[1]);
			return 1;
		}
	}

	// neon_test calls NAME c|neon N: only N calls on one 1280-pixel row (for counting executed
	// instructions under qemu: the difference between two N is the cost of the calls)
	if (argc > 4 && !strcmp(argv[1], "calls"))
	{
		const int W = 1280;
		static tjs_uint32 d[W], a[W], b[W], table[256];
		static tjs_uint8 r[W];
		for (int i = 0; i < W; i++) { d[i] = rnd_premul(); a[i] = rnd_premul(); b[i] = rnd_pixel(); r[i] = rnd(); }
		TVPInitUnivTransBlendTable_c(table, 128, 64);
		for (const Fn &f : fns)
		{
			if (strcmp(f.name, argv[2])) continue;
			if (f.kind >= 6 && f.premul) for (int i = 0; i < W; i++) r[i] %= 65;
			void *p = strcmp(argv[3], "neon") ? f.c : f.neon;
			for (int n = atoi(argv[4]); n > 0; n--)
				switch (f.kind)
				{
				case 0: ((F0)p)(d, a, W); break;
				case 1: ((F1)p)(d, a, W, 200); break;
				case 2: ((F2)p)(d, a, b, W, 200); break;
				case 3: ((F3)p)(d, a, b, r, table, W); break;
				case 4: ((F4)p)(d, a, b, r, table, W, 160, 96); break;
				case 5: ((F5)p)(d, W, 0x80402010); break;
				case 6: ((F6)p)(d, r, W, 0x80c04020); break;
				case 7: ((F7)p)(d, r, W, 0x80c04020, 200); break;
				case 8: ((F8)p)(d, W, a, b, 100, 0x1234, 0xc000); break;
				}
		}
		return 0;
	}

	int failures = 0;
	long cases = 0;
	const int N = 1400;
	std::vector<tjs_uint32> dst0(N + 32), s1(N + 32), s2(N + 32), out_c, out_n;
	std::vector<tjs_uint8> rule(N + 32);
	tjs_uint32 table[256];
	for (const Fn &f : fns)
	{
		if (f.c == f.neon) { printf("FAIL %s: not replaced\n", f.name); failures++; continue; }
		int ffail = 0;
		long fcases = 0;
		for (int len = 0; len <= 1300; len = len < 80 ? len + 1 : len < 300 ? len + 37 : len + 333)
		{
			for (int rep = 0; rep < 12; rep++)
			{
				Case k;
				k.len = len;
				k.doff = rnd() % 4; k.s1off = rnd() % 4; k.s2off = rnd() % 4;
				k.opa = opas[rnd() % (sizeof(opas) / sizeof(opas[0]))];
				static const int lvs[] = { -5, 0, 1, 2, 100, 128, 254, 255, 256, 300 };
				k.lv1 = (rnd() & 1) ? lvs[rnd() % 10] : (int)(rnd() % 257);
				k.lv2 = (rnd() & 1) ? lvs[rnd() % 10] : (int)(rnd() % 257);
				k.vague = 1 + rnd() % 255; k.phase = rnd() % (256 + k.vague);
				k.color = rnd_pixel();
				static const int bys[] = { 0, 1, 127, 128, 129, 254, 255, -1, 300 };
				k.by = (rnd() & 1) ? bys[rnd() % 9] : (int)(rnd() % 256);
				// source positions in 16.16 within the source line (N pixels), also mirrored
				{
					long span = (long)(N - 16) << 16;
					long maxstep = span / (len + 1);
					if (maxstep > (3 << 16)) maxstep = 3 << 16;
					k.sstep = (int)(rnd() % (maxstep + 1));
					if (rnd() % 4 == 0) k.sstep = (int)(rnd() % 3) << 16;   // exact steps
					k.sstart = (int)(rnd() % (span - (long)k.sstep * len + 1));
					if (rnd() % 5 == 0) { k.sstart = (int)(span - 1 - (rnd() & 0xffff)); k.sstep = -k.sstep; }
				}
				bool cmap = f.kind == 6 || f.kind == 7;
				for (int i = 0; i < N + 32; i++)
				{
					dst0[i] = f.premul && !cmap ? rnd_premul() : rnd_pixel();
					s1[i] = f.premul && !cmap ? rnd_premul() : rnd_pixel();
					s2[i] = rnd_pixel();
					rule[i] = (tjs_uint8)rnd();
					// glyph coverage: 0 and full more often; 65-level maps mostly 0..64
					if (cmap && rnd() % 4 == 0) rule[i] = (rnd() & 1) ? 0 : f.premul ? 64 : 255;
					else if (cmap && f.premul && rep % 4 != 3) rule[i] %= 65;
				}
				TVPInitUnivTransBlendTable_c(table, k.phase, k.vague);
				run(f, false, k, dst0, s1, s2, rule, table, out_c);
				run(f, true, k, dst0, s1, s2, rule, table, out_n);
				fcases++;
				if (out_c != out_n)
				{
					ffail++;
					if (ffail <= 3)
					{
						size_t i = 0;
						while (out_c[i] == out_n[i]) i++;
						printf("FAIL %s len=%d doff=%d opa=%d lv=%d/%d: pixel %d: C %08x NEON %08x\n", f.name,
							len, k.doff, k.opa, k.lv1, k.lv2, (int)i - 8 - k.doff, out_c[i], out_n[i]);
					}
				}
			}
		}
		// every source / destination byte pair for the 8-bit formulas (alpha blend, add-alpha)
		if (f.kind == 0 || f.kind == 1)
		{
			const int L = 65536;
			std::vector<tjs_uint32> d(L + 16), s(L + 16), oc, on;
			for (int i = 0; i < L; i++)
			{
				tjs_uint32 x = i & 0xff, y = i >> 8;   // dest byte, source byte
				d[i] = x * 0x01010101u;
				s[i] = (y * 0x01000101u) | ((x ^ y) << 8);
			}
			static const int xopas[] = { 255, 1, 128, 200, 254, 256 };
			for (int o = 0; o < (f.kind == 1 ? 6 : 1); o++)
			{
				Case k = { L, 0, 0, 0, xopas[o], 0, 0, 0, 1, 0, 0, 0, 0 };
				run(f, false, k, d, s, s, rule, table, oc);
				run(f, true, k, d, s, s, rule, table, on);
				fcases++;
				if (oc != on) { ffail++; printf("FAIL %s: exhaustive pairs, opa %d\n", f.name, k.opa); }
			}
		}
		// every destination byte / coverage pair for the colour maps
		if (f.kind == 6 || f.kind == 7)
		{
			const int L = 65536;
			std::vector<tjs_uint32> d(L + 16), oc, on;
			std::vector<tjs_uint8> cov(L + 16);
			for (int i = 0; i < L; i++) { d[i] = (i & 0xff) * 0x01010101u; cov[i] = i >> 8; }
			static const tjs_uint32 cols[] = { 0xffffffff, 0, 0x00123456, 0xfffedcba };
			static const int xopas[] = { 255, 1, 128, 200, 256 };
			for (int c = 0; c < 4; c++)
				for (int o = 0; o < (f.kind == 7 ? 5 : 1); o++)
				{
					Case k = { L, 0, 0, 0, xopas[o], 0, 0, 0, 1, cols[c], 0, 0, 0 };
					std::vector<tjs_uint8> saved = rule;
					rule = cov;
					run(f, false, k, d, s1, s2, rule, table, oc);
					run(f, true, k, d, s1, s2, rule, table, on);
					rule = saved;
					fcases++;
					if (oc != on) { ffail++; printf("FAIL %s: exhaustive pairs, colour %08x opa %d\n", f.name, k.color, k.opa); }
				}
		}
		printf("%-28s %6ld cases  %s\n", f.name, fcases, ffail ? "FAIL" : "same");
		failures += ffail;
		cases += fcases;
	}
	printf("%s: %ld cases, %d different\n", failures ? "FAILED" : "ALL SAME", cases, failures);

	if (argc > 1 && !strcmp(argv[1], "bench"))
	{
		// a 1280x720 frame, row by row, as the engine calls them
		const int W = 1280, H = 720, frames = argc > 2 ? atoi(argv[2]) : 3;
		std::vector<tjs_uint32> d(W * H), a(W * H), b(W * H);
		std::vector<tjs_uint8> r(W * H);
		for (int i = 0; i < W * H; i++) { d[i] = rnd_premul(); a[i] = rnd_premul(); b[i] = rnd_pixel(); r[i] = rnd(); }
		TVPInitUnivTransBlendTable_c(table, 128, 64);
		printf("\n%-28s %10s %10s %7s   (ms per 1280x720 frame)\n", "", "C", "NEON", "C/NEON");
		for (const Fn &f : fns)
		{
			double t[2];
			for (int n = 0; n < 2; n++)
			{
				void *p = n ? f.neon : f.c;
				double t0 = now();
				for (int fr = 0; fr < frames; fr++)
					for (int y = 0; y < H; y++)
					{
						tjs_uint32 *dd = &d[y * W];
						const tjs_uint32 *aa = &a[y * W], *bb = &b[y * W];
						switch (f.kind)
						{
						case 0: ((F0)p)(dd, aa, W); break;
						case 1: ((F1)p)(dd, aa, W, 200); break;
						case 2: ((F2)p)(dd, aa, bb, W, 200); break;
						case 3: ((F3)p)(dd, aa, bb, &r[y * W], table, W); break;
						case 4: ((F4)p)(dd, aa, bb, &r[y * W], table, W, 160, 96); break;
						case 5: ((F5)p)(dd, W, 0x80402010); break;
						case 6: ((F6)p)(dd, &r[y * W], W, 0x80c04020); break;
						case 7: ((F7)p)(dd, &r[y * W], W, 0x80c04020, 200); break;
						case 8: ((F8)p)(dd, W, aa, bb, y & 0xff, 0x1234, 0xc000); break;
						}
					}
				t[n] = (now() - t0) * 1000 / frames;
			}
			printf("%-28s %10.2f %10.2f %7.1f\n", f.name, t[0], t[1], t[0] / t[1]);
		}
	}
	return failures ? 1 : 0;
}
