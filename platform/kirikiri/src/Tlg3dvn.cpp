//---------------------------------------------------------------------------
// 3DVN: faster TLG5 decoding where the engine has only its plain C routines (ARM: Android).
//
// Every image of G-Senjou (5,357 of its 5,358 .tlg) is TLG5: LZSS-compressed colour planes
// (TVPTLG5DecompressSlide) put together line by line (TVPTLG5ComposeColors3To4 / 4To4). On x86
// Kirikiri Z has SSE2 versions; elsewhere the C ones, byte by byte, were ~20 % of the main
// thread's work while the game loads its menus behind the notice screen. These give the same
// bytes as the C routines (platform/kirikiri/test/tlg_test.sh compares them on the game's
// images):
//
//   DecompressSlide: 8 literals in a row (a flag byte of 0) are copied at once, and a match
//   that neither wraps around the 4 KB window nor overlaps its own output ahead of it is
//   copied with memcpy / memmove (the C loop copies byte by byte, which for those is the same).
//   ComposeColors (ARM NEON only): 8 pixels at a time, the running sums along the line by
//   shifted adds; the last few pixels of a line as four bytes in one 32-bit word (bytewise
//   adds without carries between the bytes).
//
// Hooked in by TVP3dvnTlgInit() after the engine's own TVPGL_SSE2_Init / TVP3dvnNeonInit: only
// routines still pointing at the C ones are replaced.
//---------------------------------------------------------------------------
#include <cstring>
#include <cstdint>
#ifndef TVP3DVN_TLG_TEST
#include "tjsCommHead.h"
#include "tvpgl.h"
#else
typedef int32_t tjs_int;
typedef uint32_t tjs_uint;
typedef uint8_t tjs_uint8;
typedef uint32_t tjs_uint32;
#endif
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define TVP3DVN_TLG_NEON
#endif

namespace {

inline tjs_uint32 load32(const tjs_uint8 *p) { tjs_uint32 v; memcpy(&v, p, 4); return v; }
inline void store32(tjs_uint8 *p, tjs_uint32 v) { memcpy(p, &v, 4); }

// a 32-bit word of four bytes as they lie in memory (b0 first), in the host's byte order
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
inline tjs_uint32 pack(tjs_uint32 b0, tjs_uint32 b1, tjs_uint32 b2, tjs_uint32 b3) { return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3; }
#else
inline tjs_uint32 pack(tjs_uint32 b0, tjs_uint32 b1, tjs_uint32 b2, tjs_uint32 b3) { return b0 | (b1 << 8) | (b2 << 16) | (b3 << 24); }
#endif

// the four bytes of a and b added each on its own (mod 256)
inline tjs_uint32 addb(tjs_uint32 a, tjs_uint32 b)
{
	return ((a & 0x7f7f7f7fu) + (b & 0x7f7f7f7fu)) ^ ((a ^ b) & 0x80808080u);
}

} // namespace

tjs_int TVP3dvnTLG5DecompressSlide(tjs_uint8 *out, const tjs_uint8 *in, tjs_int insize, tjs_uint8 *text, tjs_int initialr)
{
	tjs_int r = initialr;
	tjs_uint flags = 0;
	const tjs_uint8 *inlim = in + insize;
	while (in < inlim)
	{
		if (((flags >>= 1) & 256) == 0)
		{
			flags = in[0] | 0xff00;
			in++;
			if (flags == 0xff00 && inlim - in >= 8 && r <= 4096 - 8)
			{
				// eight literals
				memcpy(out, in, 8);
				memcpy(text + r, in, 8);
				out += 8;
				in += 8;
				r = (r + 8) & (4096 - 1);
				flags = 0;   // the next round reads the next flag byte, as after eight items
				continue;
			}
		}
		if (flags & 1)
		{
			tjs_int mpos = in[0] | ((in[1] & 0xf) << 8);
			tjs_int mlen = (in[1] & 0xf0) >> 4;
			in += 2;
			mlen += 3;
			if (mlen == 18) mlen += in[0], in++;

			if (mpos + mlen <= 4096 && r + mlen <= 4096 && (r <= mpos || r >= mpos + mlen))
			{
				// no wrap, and the bytes read are never ones this match writes before
				// reading them (they are behind it or apart from it): 8 bytes at a time, each
				// read before it is written, read the same bytes as the byte loop
				const tjs_uint8 *s = text + mpos;
				tjs_uint8 *d = text + r;
				r = (r + mlen) & (4096 - 1);
				for (; mlen >= 8; mlen -= 8, s += 8, d += 8, out += 8)
				{
					uint64_t v;
					memcpy(&v, s, 8);
					memcpy(d, &v, 8);
					memcpy(out, &v, 8);
				}
				for (; mlen; mlen--) out[0] = d[0] = s[0], out++, d++, s++;
			}
			else
			{
				while (mlen--)
				{
					out[0] = text[r++] = text[mpos++];
					out++;
					mpos &= (4096 - 1);
					r &= (4096 - 1);
				}
			}
		}
		else
		{
			tjs_uint8 c = in[0];
			in++;
			out[0] = c;
			out++;
			text[r++] = c;
			r &= (4096 - 1);
		}
	}
	return r;
}

#ifdef TVP3DVN_TLG_NEON
// 8 pixels: the running sums (pc, carried in the top pixel's lanes of the vectors) and the line
// above, planar (b, g, r, a bytes as four 8-lane vectors)
namespace {
inline uint8x8_t prefix8(uint8x8_t v, uint8x8_t carry)
{
	// running sum over the 8 lanes, plus the sum so far (carry: all lanes the same)
	v = vadd_u8(v, vreinterpret_u8_u64(vshl_n_u64(vreinterpret_u64_u8(v), 8)));
	v = vadd_u8(v, vreinterpret_u8_u64(vshl_n_u64(vreinterpret_u64_u8(v), 16)));
	v = vadd_u8(v, vreinterpret_u8_u64(vshl_n_u64(vreinterpret_u64_u8(v), 32)));
	return vadd_u8(v, carry);
}
} // namespace
#endif

void TVP3dvnTLG5ComposeColors3To4(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const * buf, tjs_int width)
{
	tjs_int x = 0;
	tjs_uint32 pc = 0;
	const tjs_uint8 *b0 = buf[0], *b1 = buf[1], *b2 = buf[2];
#ifdef TVP3DVN_TLG_NEON
	uint8x8_t cb = vdup_n_u8(0), cg = vdup_n_u8(0), cr = vdup_n_u8(0);
	for (; x + 8 <= width; x += 8)
	{
		uint8x8_t g = vld1_u8(b1 + x);
		uint8x8_t b = vadd_u8(vld1_u8(b0 + x), g);
		uint8x8_t r = vadd_u8(vld1_u8(b2 + x), g);
		b = prefix8(b, cb); g = prefix8(g, cg); r = prefix8(r, cr);
		cb = vdup_lane_u8(b, 7); cg = vdup_lane_u8(g, 7); cr = vdup_lane_u8(r, 7);
		uint8x8x4_t up = vld4_u8(upper + x * 4);
		uint8x8x4_t o;
		o.val[0] = vadd_u8(b, up.val[0]);
		o.val[1] = vadd_u8(g, up.val[1]);
		o.val[2] = vadd_u8(r, up.val[2]);
		o.val[3] = vdup_n_u8(0xff);
		vst4_u8(outp + x * 4, o);
	}
	pc = vget_lane_u8(cb, 0) | (vget_lane_u8(cg, 0) << 8) | (vget_lane_u8(cr, 0) << 16);
#endif
	for (; x < width; x++)
	{
		tjs_uint32 g = b1[x];
		tjs_uint32 c = addb(pack(b0[x], g, b2[x], 0), pack(g, 0, g, 0));
		pc = addb(pc, c);
		store32(outp + x * 4, addb(pc, load32(upper + x * 4)) | pack(0, 0, 0, 0xff));
	}
}

void TVP3dvnTLG5ComposeColors4To4(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const * buf, tjs_int width)
{
	tjs_int x = 0;
	tjs_uint32 pc = 0;
	const tjs_uint8 *b0 = buf[0], *b1 = buf[1], *b2 = buf[2], *b3 = buf[3];
#ifdef TVP3DVN_TLG_NEON
	uint8x8_t cb = vdup_n_u8(0), cg = vdup_n_u8(0), cr = vdup_n_u8(0), ca = vdup_n_u8(0);
	for (; x + 8 <= width; x += 8)
	{
		uint8x8_t g = vld1_u8(b1 + x);
		uint8x8_t b = vadd_u8(vld1_u8(b0 + x), g);
		uint8x8_t r = vadd_u8(vld1_u8(b2 + x), g);
		uint8x8_t a = vld1_u8(b3 + x);
		b = prefix8(b, cb); g = prefix8(g, cg); r = prefix8(r, cr); a = prefix8(a, ca);
		cb = vdup_lane_u8(b, 7); cg = vdup_lane_u8(g, 7); cr = vdup_lane_u8(r, 7); ca = vdup_lane_u8(a, 7);
		uint8x8x4_t up = vld4_u8(upper + x * 4);
		uint8x8x4_t o;
		o.val[0] = vadd_u8(b, up.val[0]);
		o.val[1] = vadd_u8(g, up.val[1]);
		o.val[2] = vadd_u8(r, up.val[2]);
		o.val[3] = vadd_u8(a, up.val[3]);
		vst4_u8(outp + x * 4, o);
	}
	pc = vget_lane_u8(cb, 0) | (vget_lane_u8(cg, 0) << 8) | (vget_lane_u8(cr, 0) << 16) |
		((tjs_uint32)vget_lane_u8(ca, 0) << 24);
#endif
	for (; x < width; x++)
	{
		tjs_uint32 g = b1[x];
		tjs_uint32 c = addb(pack(b0[x], g, b2[x], b3[x]), pack(g, 0, g, 0));
		pc = addb(pc, c);
		store32(outp + x * 4, addb(pc, load32(upper + x * 4)));
	}
}

#ifndef TVP3DVN_TLG_TEST
extern "C" {
tjs_int TVPTLG5DecompressSlide_c(tjs_uint8 *out, const tjs_uint8 *in, tjs_int insize, tjs_uint8 *text, tjs_int initialr);
void TVPTLG5ComposeColors3To4_c(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const * buf, tjs_int width);
void TVPTLG5ComposeColors4To4_c(tjs_uint8 *outp, const tjs_uint8 *upper, tjs_uint8 * const * buf, tjs_int width);
}

void TVP3dvnTlgInit()
{
#if TJS_HOST_IS_BIG_ENDIAN
	// big-endian (Wii U): the C routines. Counted under qemu-ppc (tlg_test, G-Senjou's images):
	// this DecompressSlide's memcpy calls cost what they save (1716 vs 1657 million instructions),
	// the word ComposeColors (correct there too, through pack()) take more (1189 vs 1003 million)
#else
	if (TVPTLG5DecompressSlide == TVPTLG5DecompressSlide_c) TVPTLG5DecompressSlide = TVP3dvnTLG5DecompressSlide;
#ifdef TVP3DVN_TLG_NEON
	// (without NEON the compilers' code for the C is as fast as the 32-bit word version)
	if (TVPTLG5ComposeColors3To4 == TVPTLG5ComposeColors3To4_c) TVPTLG5ComposeColors3To4 = TVP3dvnTLG5ComposeColors3To4;
	if (TVPTLG5ComposeColors4To4 == TVPTLG5ComposeColors4To4_c) TVPTLG5ComposeColors4To4 = TVP3dvnTLG5ComposeColors4To4;
#endif
#endif
}
#endif
