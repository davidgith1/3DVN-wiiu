// 3DVN: NEON versions of the KiriKiri pixel routines G-Senjou spends its drawing time in, for
// ARM (arm64, and 32-bit ARM with NEON). On x86 Kirikiri SDL2 has its SSE2 versions; on Android
// ARM it runs the plain C ones (blend_function.cpp, tvpgl.c), which these replace.
//
// Every routine here gives the same pixels as the C version it replaces, bit for bit (checked by
// platform/kirikiri/test/neon_test.cpp on random data, all alignments, odd widths, alpha 0/255).
// KiriKiri's C works on two channels packed in a 32-bit word ((x & 0xff00ff) * a >> 8 ...);
// worked out per channel that is exactly
//     d + ((s - d) * a >> 8)   ==  (d * (256 - a) + s * a) >> 8      (a = 0..255)
// which fits in 16 bits as  (d << 8) + s * a - d * a  (wrapping is harmless: the result fits).
// Pixels are loaded 16 at a time split into B, G, R, A planes (vld4q_u8); a tail shorter than
// 16 pixels and unusual opacities (outside 0..255) go through scalar copies of the C formulas.
//
// Alpha as the C versions after patches/krkrz-psalpha.patch (KiriKiri 2's MMX / Kirikiri Z's SSE2
// results): alpha blend, crossfade and rule transitions blend the alpha like a colour, add-alpha
// gives da + sa - da * sa, an opaque source pixel of TVPAlphaBlend is copied.
//
// Also (same rules): alpha blend onto alpha (_d, _do: KiriKiri's 64K tables looked up one by one),
// the Photoshop-style blends without tables (TVPPs*Blend: G-Senjou's speaker tint is
// omPsMultiplicative), glyph colour maps (TVPApplyColorMap*, plain / 65 levels, _HDA, _a, _o) and
// the bilinear stretch TVPInterpStretchCopy.
//
// Hooked in by TVP3dvnNeonInit() (called after the engine's own TVPGL_SSE2_Init), ARM only.

#include "tjsCommHead.h"
#include "tvpgl.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>

extern "C" {
void TVPInitUnivTransBlendTable_c(tjs_uint32 *table, tjs_int phase, tjs_int vague);
extern unsigned char TVPOpacityOnOpacityTable[256 * 256];
extern unsigned char TVPNegativeMulTable[256 * 256];
}

namespace {

// ---- scalar copies of the C formulas (blend_functor_c.h, blend_util_func.h, tvpgl.c) ----

inline tjs_uint32 s_blend(tjs_uint32 d, tjs_uint32 s, tjs_uint32 a)   // alpha_blend_func
{
	tjs_uint32 d1 = d & 0xff00ff;
	d1 = (d1 + (((s & 0xff00ff) - d1) * a >> 8)) & 0xff00ff;
	d &= 0xff00;
	s &= 0xff00;
	return d1 + ((d + ((s - d) * a >> 8)) & 0xff00);
}
inline tjs_uint32 s_blend_argb(tjs_uint32 d, tjs_uint32 s, tjs_uint32 a)   // alpha_blend_argb_func
{
	tjs_uint32 d1 = d & 0xff00ff;
	d1 = (d1 + (((s & 0xff00ff) - d1) * a >> 8)) & 0xff00ff;
	tjs_uint32 d2 = (d >> 8) & 0xff00ff;
	d2 = (d2 + ((((s >> 8) & 0xff00ff) - d2) * a >> 8)) & 0xff00ff;
	return d1 + (d2 << 8);
}
inline tjs_uint32 s_sat_add(tjs_uint32 a, tjs_uint32 b)   // saturated_u8_add_func
{
	tjs_uint32 tmp = ((a & b) + (((a ^ b) >> 1) & 0x7f7f7f7f)) & 0x80808080;
	tmp = (tmp << 1) - (tmp >> 7);
	return (a + b - tmp) | tmp;
}
inline tjs_uint32 s_premul_n_a(tjs_uint32 d, tjs_uint32 s)   // premulalpha_blend_n_a_func
{
	tjs_uint32 sopa = (~s) >> 24;
	return s_sat_add((((d & 0xff00ff) * sopa >> 8) & 0xff00ff) + (((d & 0xff00) * sopa >> 8) & 0xff00), s);
}
inline tjs_uint32 s_premul_argb(tjs_uint32 d, tjs_uint32 s)   // premulalpha_blend_argb_func
{
	tjs_uint32 da = d >> 24, sa = s >> 24;
	tjs_uint32 a = da - (da * sa >> 8) + sa;
	return (s_premul_n_a(d, s) & 0xffffff) | ((a > 255 ? 255 : a) << 24);
}
inline tjs_uint32 s_premul_opa(tjs_uint32 s, tjs_int opa)   // premulalpha_blend_o_functor, first step
{
	return (((s & 0xff00ff) * opa >> 8) & 0xff00ff) + (((s >> 8) & 0xff00ff) * opa & 0xff00ff00);
}
inline tjs_uint32 s_premul_a_a(tjs_uint32 d, tjs_uint32 s)   // premulalpha_blend_a_a_func
{
	tjs_uint32 da = d >> 24;
	tjs_uint32 sa = s >> 24;
	da = da + sa - (da * sa >> 8);
	da -= (da >> 8);
	sa ^= 0xff;
	s &= 0xffffff;
	return (da << 24) + s_sat_add((((d & 0xff00ff) * sa >> 8) & 0xff00ff) + (((d & 0xff00) * sa >> 8) & 0xff00), s);
}

// ---- NEON helpers ----

// (d * (256 - a) + s * a) >> 8 per byte, a = 0..255
inline uint8x8_t v_blend8(uint8x8_t d, uint8x8_t s, uint8x8_t a)
{
	uint16x8_t t = vshll_n_u8(d, 8);
	t = vmlal_u8(t, s, a);
	t = vmlsl_u8(t, d, a);
	return vshrn_n_u16(t, 8);
}
inline uint8x16_t v_blend(uint8x16_t d, uint8x16_t s, uint8x16_t a)
{
	return vcombine_u8(v_blend8(vget_low_u8(d), vget_low_u8(s), vget_low_u8(a)),
		v_blend8(vget_high_u8(d), vget_high_u8(s), vget_high_u8(a)));
}
// (x * m) >> 8 per byte
inline uint8x16_t v_mulhi(uint8x16_t x, uint8x16_t m)
{
	return vcombine_u8(vshrn_n_u16(vmull_u8(vget_low_u8(x), vget_low_u8(m)), 8),
		vshrn_n_u16(vmull_u8(vget_high_u8(x), vget_high_u8(m)), 8));
}
inline uint8x16_t v_mulhi_n(uint8x16_t x, uint8x8_t m)
{
	return vcombine_u8(vshrn_n_u16(vmull_u8(vget_low_u8(x), m), 8),
		vshrn_n_u16(vmull_u8(vget_high_u8(x), m), 8));
}
inline uint8x16x4_t v_load(const tjs_uint32 *p) { return vld4q_u8((const uint8_t *)p); }
inline void v_store(tjs_uint32 *p, const uint8x16x4_t &v) { vst4q_u8((uint8_t *)p, v); }

// ---- alpha blend (TVPAlphaBlend*) ----

// not HDA: the alpha blended too; not HDA, not OPA: an opaque source pixel copied
template<bool HDA, bool OPA>
void alpha_blend_t(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa)
{
	tjs_int i = 0;
	if (!OPA || (opa >= 0 && opa <= 255))
	{
		const uint8x8_t vo = vdup_n_u8((uint8_t)opa);
		const uint8x16_t ff = vdupq_n_u8(0xff);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16x4_t d = v_load(dest + i), s = v_load(src + i);
			uint8x16_t a = OPA ? v_mulhi_n(s.val[3], vo) : s.val[3];
			int nc = HDA ? 3 : 4;
			if (!HDA && !OPA)
			{
				uint8x16_t opaque = vceqq_u8(s.val[3], ff);
				for (int c = 0; c < 4; c++) d.val[c] = vbslq_u8(opaque, s.val[c], v_blend(d.val[c], s.val[c], a));
			}
			else
				for (int c = 0; c < nc; c++) d.val[c] = v_blend(d.val[c], s.val[c], a);
			v_store(dest + i, d);
		}
	}
	for (; i < len; i++)
	{
		tjs_uint32 d = dest[i], s = src[i];
		tjs_uint32 a = OPA ? ((s >> 24) * opa) >> 8 : (s >> 24);
		if (HDA) dest[i] = (s_blend(d, s, a) & 0x00ffffff) | (d & 0xff000000);
		else if (!OPA && s >= 0xff000000) dest[i] = s;
		else dest[i] = s_blend_argb(d, s, a);
	}
}
void AlphaBlend(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { alpha_blend_t<false, false>(d, s, len, 255); }
void AlphaBlend_HDA(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { alpha_blend_t<true, false>(d, s, len, 255); }
void AlphaBlend_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { alpha_blend_t<false, true>(d, s, len, opa); }
void AlphaBlend_HDA_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { alpha_blend_t<true, true>(d, s, len, opa); }

// ---- additive alpha = pre-multiplied alpha (TVPAdditiveAlphaBlend*) ----
// result = sat(d * (255 - sa) >> 8 + s) per colour; alpha (A): 0 the destination's (HDA),
// 1 sa (KiriKiri's HDA_o functor computes the destination alpha but never uses it),
// 2 sat(da - (da * sa >> 8) + sa) (plain and _o).

template<int A, bool OPA>
void premul_blend_t(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa)
{
	tjs_int i = 0;
	if (!OPA || (opa >= 0 && opa <= 255))
	{
		const uint8x8_t vo = vdup_n_u8((uint8_t)opa);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16x4_t d = v_load(dest + i), s = v_load(src + i);
			if (OPA)
			{
				s.val[0] = v_mulhi_n(s.val[0], vo);
				s.val[1] = v_mulhi_n(s.val[1], vo);
				s.val[2] = v_mulhi_n(s.val[2], vo);
				s.val[3] = v_mulhi_n(s.val[3], vo);
			}
			uint8x16_t ia = vmvnq_u8(s.val[3]);
			d.val[0] = vqaddq_u8(v_mulhi(d.val[0], ia), s.val[0]);
			d.val[1] = vqaddq_u8(v_mulhi(d.val[1], ia), s.val[1]);
			d.val[2] = vqaddq_u8(v_mulhi(d.val[2], ia), s.val[2]);
			if (A == 1) d.val[3] = s.val[3];
			if (A == 2) d.val[3] = vqaddq_u8(vsubq_u8(d.val[3], v_mulhi(d.val[3], s.val[3])), s.val[3]);
			v_store(dest + i, d);
		}
	}
	for (; i < len; i++)
	{
		tjs_uint32 d = dest[i], s = src[i];
		if (OPA) s = s_premul_opa(s, opa);
		tjs_uint32 r = A == 2 ? s_premul_argb(d, s) : s_premul_n_a(d, s);
		dest[i] = A == 0 ? ((r & 0x00ffffff) | (d & 0xff000000)) : r;
	}
}
void AdditiveAlphaBlend(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { premul_blend_t<2, false>(d, s, len, 255); }
void AdditiveAlphaBlend_HDA(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { premul_blend_t<0, false>(d, s, len, 255); }
void AdditiveAlphaBlend_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { premul_blend_t<2, true>(d, s, len, opa); }
void AdditiveAlphaBlend_HDA_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { premul_blend_t<1, true>(d, s, len, opa); }

// both pre-multiplied: alpha = da + sa - (da * sa >> 8), minus its own >> 8
void AdditiveAlphaBlend_a(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len)
{
	tjs_int i = 0;
	for (; i + 16 <= len; i += 16)
	{
		uint8x16x4_t d = v_load(dest + i), s = v_load(src + i);
		uint8x16_t ia = vmvnq_u8(s.val[3]);
		uint8x8_t da[2] = { vget_low_u8(d.val[3]), vget_high_u8(d.val[3]) };
		uint8x8_t sa[2] = { vget_low_u8(s.val[3]), vget_high_u8(s.val[3]) };
		uint8x8_t ra[2];
		for (int h = 0; h < 2; h++)
		{
			uint16x8_t t = vaddl_u8(da[h], sa[h]);
			t = vsubq_u16(t, vshrq_n_u16(vmull_u8(da[h], sa[h]), 8));
			t = vsubq_u16(t, vshrq_n_u16(t, 8));
			ra[h] = vmovn_u16(t);
		}
		d.val[0] = vqaddq_u8(v_mulhi(d.val[0], ia), s.val[0]);
		d.val[1] = vqaddq_u8(v_mulhi(d.val[1], ia), s.val[1]);
		d.val[2] = vqaddq_u8(v_mulhi(d.val[2], ia), s.val[2]);
		d.val[3] = vcombine_u8(ra[0], ra[1]);
		v_store(dest + i, d);
	}
	for (; i < len; i++) dest[i] = s_premul_a_a(dest[i], src[i]);
}

// ---- constant opacity (crossfade): TVPConstAlphaBlend, TVPConstAlphaBlend_SD ----

void ConstAlphaBlend_SD(tjs_uint32 *dest, const tjs_uint32 *src1, const tjs_uint32 *src2, tjs_int len, tjs_int opa)
{
	tjs_int i = 0;
	if (opa >= 0 && opa <= 255)
	{
		const uint8x16_t a = vdupq_n_u8((uint8_t)opa);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16x4_t p = v_load(src1 + i), q = v_load(src2 + i);
			for (int c = 0; c < 4; c++) p.val[c] = v_blend(p.val[c], q.val[c], a);
			v_store(dest + i, p);
		}
	}
	for (; i < len; i++) dest[i] = s_blend_argb(src1[i], src2[i], opa);
}
void ConstAlphaBlend(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa)
{
	ConstAlphaBlend_SD(dest, dest, src, len, opa);
}

// ---- universal transition (rule image): TVPUnivTransBlend, TVPUnivTransBlend_switch ----
// opacity per pixel = table[rule]; the table (TVPInitUnivTransBlendTable_c, set below) holds
// 0..255 per entry.

// the table as bytes; arm64 looks 16 rules up at once in it (4 x TBX over 64 bytes each),
// 32-bit ARM one by one
struct RuleTable
{
	uint8_t b[256];
#if defined(__aarch64__)
	uint8x16x4_t q[4];
#endif
	explicit RuleTable(const tjs_uint32 *table)
	{
		for (int k = 0; k < 256; k += 8)
		{
			uint16x8_t h = vcombine_u16(vmovn_u32(vld1q_u32(table + k)), vmovn_u32(vld1q_u32(table + k + 4)));
			vst1_u8(b + k, vmovn_u16(h));
		}
#if defined(__aarch64__)
		for (int k = 0; k < 4; k++) q[k] = vld1q_u8_x4(b + k * 64);
#endif
	}
	inline uint8x16_t lookup(const tjs_uint8 *rule) const
	{
#if defined(__aarch64__)
		uint8x16_t r = vld1q_u8(rule), step = vdupq_n_u8(64);
		uint8x16_t o = vqtbl4q_u8(q[0], r);
		r = vsubq_u8(r, step); o = vqtbx4q_u8(o, q[1], r);
		r = vsubq_u8(r, step); o = vqtbx4q_u8(o, q[2], r);
		r = vsubq_u8(r, step); o = vqtbx4q_u8(o, q[3], r);
		return o;
#else
		uint8_t o[16];
		for (int k = 0; k < 16; k++) o[k] = b[rule[k]];
		return vld1q_u8(o);
#endif
	}
};

void UnivTransBlend(tjs_uint32 *dest, const tjs_uint32 *src1, const tjs_uint32 *src2, const tjs_uint8 *rule, const tjs_uint32 *table, tjs_int len)
{
	tjs_int i = 0;
	if (len >= 64)
	{
		const RuleTable rt(table);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16_t a = rt.lookup(rule + i);
			uint8x16x4_t p = v_load(src1 + i), q = v_load(src2 + i);
			for (int c = 0; c < 4; c++) p.val[c] = v_blend(p.val[c], q.val[c], a);
			v_store(dest + i, p);
		}
	}
	for (; i < len; i++) dest[i] = s_blend_argb(src1[i], src2[i], table[rule[i]]);
}

// rule >= src1lv: src1 as it is; else rule < src2lv: src2 as it is; else blended
void UnivTransBlend_switch(tjs_uint32 *dest, const tjs_uint32 *src1, const tjs_uint32 *src2, const tjs_uint8 *rule, const tjs_uint32 *table, tjs_int len, tjs_int src1lv, tjs_int src2lv)
{
	tjs_int i = 0;
	if (len >= 64)
	{
		const RuleTable rt(table);
		// thresholds as byte compares (lv outside 0..255: all or none); m1 is picked before m2
		const bool all1 = src1lv <= 0, none1 = src1lv > 255;
		const bool all2 = src2lv > 255, none2 = src2lv <= 0;
		const uint8x16_t lv1 = vdupq_n_u8((uint8_t)(all1 || none1 ? 0 : src1lv));
		const uint8x16_t lv2 = vdupq_n_u8((uint8_t)(all2 || none2 ? 0 : src2lv));
		const uint8x16_t ones = vdupq_n_u8(0xff), zero = vdupq_n_u8(0);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16_t r = vld1q_u8(rule + i);
			uint8x16_t m1 = all1 ? ones : none1 ? zero : vcgeq_u8(r, lv1);
			uint8x16_t m2 = all2 ? ones : none2 ? zero : vcltq_u8(r, lv2);
			uint8x16_t a = rt.lookup(rule + i);
			uint8x16x4_t p = v_load(src1 + i), q = v_load(src2 + i);
			uint8x16x4_t o;
			for (int c = 0; c < 4; c++)
			{
				uint8x16_t b = v_blend(p.val[c], q.val[c], a);
				o.val[c] = vbslq_u8(m1, p.val[c], vbslq_u8(m2, q.val[c], b));
			}
			v_store(dest + i, o);
		}
	}
	for (; i < len; i++)
	{
		tjs_int opa = rule[i];
		if (opa >= src1lv) dest[i] = src1[i];
		else if (opa < src2lv) dest[i] = src2[i];
		else dest[i] = s_blend_argb(src1[i], src2[i], table[opa]);
	}
}

// ---- alpha blend onto a destination with alpha (TVPAlphaBlend_d, _do) ----
// opacity and new alpha from KiriKiri's 64K tables (index: source alpha << 8 | destination
// alpha), looked up one by one; colours blended 16 at a time (alpha_blend_func: new alpha = the
// table's)

template<bool OPA>
void alpha_blend_d_t(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa)
{
	tjs_int i = 0;
	if (!OPA || (opa >= 0 && opa <= 255))
	for (; i + 16 <= len; i += 16)
	{
		uint8x16x4_t d = v_load(dest + i), s = v_load(src + i);
		// table indexes made 16 at a time, then the lookups
		uint16_t ix[16];
		const uint8x8_t vo = vdup_n_u8((uint8_t)opa);
		for (int h = 0; h < 2; h++)
		{
			uint8x8_t sa = h ? vget_high_u8(s.val[3]) : vget_low_u8(s.val[3]);
			uint8x8_t da = h ? vget_high_u8(d.val[3]) : vget_low_u8(d.val[3]);
			uint16x8_t hi = OPA ? vandq_u16(vmull_u8(sa, vo), vdupq_n_u16(0xff00)) : vshll_n_u8(sa, 8);
			vst1q_u16(ix + h * 8, vorrq_u16(hi, vmovl_u8(da)));
		}
		uint8_t so[16], na[16];
		for (int k = 0; k < 16; k++)
		{
			so[k] = TVPOpacityOnOpacityTable[ix[k]];
			na[k] = TVPNegativeMulTable[ix[k]];
		}
		uint8x16_t a = vld1q_u8(so);
		for (int c = 0; c < 3; c++) d.val[c] = v_blend(d.val[c], s.val[c], a);
		d.val[3] = vld1q_u8(na);
		v_store(dest + i, d);
	}
	for (; i < len; i++)
	{
		tjs_uint32 d = dest[i], s = src[i];
		tjs_uint32 addr = (OPA ? (((s >> 24) * (tjs_uint32)opa) & 0xff00) : ((s >> 16) & 0xff00)) + (d >> 24);
		dest[i] = s_blend(d, s, TVPOpacityOnOpacityTable[addr]) + ((tjs_uint32)TVPNegativeMulTable[addr] << 24);
	}
}
void AlphaBlend_d(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { alpha_blend_d_t<false>(d, s, len, 255); }
void AlphaBlend_do(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { alpha_blend_d_t<true>(d, s, len, opa); }

// ---- Photoshop-style blends (TVPPs*Blend, _HDA, _o, _HDA_o) ----
// As the C after patches/krkrz-psalpha.patch (= SSE2): per channel, alpha included (HDA: kept),
//     d + ((int16)(op(d, s) - d) * a) >> 7, clamped to 0..255,   a = sa >> 1 (_o: * opa >> 8)
// Each op gives op(d, s) - d for 8 channels in 16 bits (values 0..255), and the same in C for
// the tail. (Soft light, colour dodge / burn (tables), dodge5, diff5 stay C.)

inline int16x8_t v_s16(uint16x8_t x) { return vreinterpretq_s16_u16(x); }
inline int16x8_t v_mul_shr(int16x8_t s, int16x8_t d, int n)   // (s * d) >> n, s, d = 0..255
{
	uint16x8_t p = vmulq_u16(vreinterpretq_u16_s16(s), vreinterpretq_u16_s16(d));
	return n == 8 ? v_s16(vshrq_n_u16(p, 8)) : v_s16(vshrq_n_u16(p, 7));
}
struct PsAlphaOp {
	static int sd(int d, int s) { return s - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(s, d); }
};
struct PsAddOp {
	static int sd(int d, int s) { return (d + s > 255 ? 255 : d + s) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(vminq_s16(vaddq_s16(d, s), vdupq_n_s16(255)), d); }
};
struct PsSubOp {
	static int sd(int d, int s) { return (d + s < 255 ? 0 : d + s - 255) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(vmaxq_s16(vsubq_s16(vaddq_s16(d, s), vdupq_n_s16(255)), vdupq_n_s16(0)), d); }
};
struct PsMulOp {
	static int sd(int d, int s) { return ((s * d) >> 8) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(v_mul_shr(s, d, 8), d); }
};
struct PsScreenOp {
	static int sd(int d, int s) { return s - ((s * d) >> 8); }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(s, v_mul_shr(s, d, 8)); }
};
struct PsOverlayOp {
	static int sd(int d, int s) { int m = (s * d) >> 7; return (d < 128 ? m : ((s + d) << 1) - m - 255) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s)
	{
		int16x8_t m = v_mul_shr(s, d, 7);
		int16x8_t h = vsubq_s16(vsubq_s16(vshlq_n_s16(vaddq_s16(s, d), 1), m), vdupq_n_s16(255));
		return vsubq_s16(vbslq_s16(vcltq_s16(d, vdupq_n_s16(128)), m, h), d);
	}
};
struct PsHardLightOp {
	static int sd(int d, int s) { int m = (s * d) >> 7; return (s < 128 ? m : ((s + d) << 1) - m - 255) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s)
	{
		int16x8_t m = v_mul_shr(s, d, 7);
		int16x8_t h = vsubq_s16(vsubq_s16(vshlq_n_s16(vaddq_s16(s, d), 1), m), vdupq_n_s16(255));
		return vsubq_s16(vbslq_s16(vcltq_s16(s, vdupq_n_s16(128)), m, h), d);
	}
};
struct PsLightenOp {
	static int sd(int d, int s) { return (s > d ? s : d) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(vmaxq_s16(s, d), d); }
};
struct PsDarkenOp {
	static int sd(int d, int s) { return (s < d ? s : d) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(vminq_s16(s, d), d); }
};
struct PsDiffOp {
	static int sd(int d, int s) { return (s > d ? s - d : d - s) - d; }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(vabdq_s16(s, d), d); }
};
struct PsExclusionOp {
	static int sd(int d, int s) { return s - ((s * d) >> 7); }
	static int16x8_t vd(int16x8_t d, int16x8_t s) { return vsubq_s16(s, v_mul_shr(s, d, 7)); }
};

template<class Op>
inline uint8x8_t v_ps8(uint8x8_t d8, uint8x8_t s8, uint8x8_t a8)
{
	int16x8_t d = v_s16(vmovl_u8(d8)), s = v_s16(vmovl_u8(s8)), a = v_s16(vmovl_u8(a8));
	int16x8_t t = vmulq_s16(Op::vd(d, s), a);
	return vqmovun_s16(vaddq_s16(d, vshrq_n_s16(t, 7)));
}
template<class Op>
inline uint8x16_t v_ps(uint8x16_t d, uint8x16_t s, uint8x16_t a)
{
	return vcombine_u8(v_ps8<Op>(vget_low_u8(d), vget_low_u8(s), vget_low_u8(a)),
		v_ps8<Op>(vget_high_u8(d), vget_high_u8(s), vget_high_u8(a)));
}
template<class Op>
inline tjs_uint32 s_ps(tjs_uint32 d, tjs_uint32 s, tjs_int a, bool hda)   // ps_sse2_blend_func
{
	tjs_uint32 r = 0;
	for (int i = 0; i < 32; i += 8)
	{
		tjs_int dc = (d >> i) & 0xff, sc = (s >> i) & 0xff;
		tjs_int v = dc + ((tjs_int)(tjs_int16)(Op::sd(dc, sc) * ((hda && i == 24) ? 0 : a)) >> 7);
		r |= (tjs_uint32)(v < 0 ? 0 : v > 255 ? 255 : v) << i;
	}
	return r;
}

template<class Op, bool HDA, bool OPA>
void ps_blend_t(tjs_uint32 *dest, const tjs_uint32 *src, tjs_int len, tjs_int opa)
{
	tjs_int i = 0;
	if (!OPA || (opa >= 0 && opa <= 255))
	{
		const uint8x8_t vo = vdup_n_u8((uint8_t)opa);
		for (; i + 16 <= len; i += 16)
		{
			uint8x16x4_t d = v_load(dest + i), s = v_load(src + i);
			uint8x16_t a = vshrq_n_u8(s.val[3], 1);
			if (OPA) a = v_mulhi_n(a, vo);
			for (int c = 0; c < (HDA ? 3 : 4); c++) d.val[c] = v_ps<Op>(d.val[c], s.val[c], a);
			v_store(dest + i, d);
		}
	}
	for (; i < len; i++)
	{
		tjs_uint32 s = src[i];
		tjs_int a = OPA ? (tjs_int)(((s >> 25) * (tjs_uint32)opa) >> 8) : (tjs_int)(s >> 25);
		dest[i] = s_ps<Op>(dest[i], s, a, HDA);
	}
}
#define NEON3DVN_PS(NAME, OP) \
	void NAME(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { ps_blend_t<OP, false, false>(d, s, len, 255); } \
	void NAME##_HDA(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len) { ps_blend_t<OP, true, false>(d, s, len, 255); } \
	void NAME##_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { ps_blend_t<OP, false, true>(d, s, len, opa); } \
	void NAME##_HDA_o(tjs_uint32 *d, const tjs_uint32 *s, tjs_int len, tjs_int opa) { ps_blend_t<OP, true, true>(d, s, len, opa); }
NEON3DVN_PS(PsAlphaBlend, PsAlphaOp)
NEON3DVN_PS(PsAddBlend, PsAddOp)
NEON3DVN_PS(PsSubBlend, PsSubOp)
NEON3DVN_PS(PsMulBlend, PsMulOp)
NEON3DVN_PS(PsScreenBlend, PsScreenOp)
NEON3DVN_PS(PsOverlayBlend, PsOverlayOp)
NEON3DVN_PS(PsHardLightBlend, PsHardLightOp)
NEON3DVN_PS(PsLightenBlend, PsLightenOp)
NEON3DVN_PS(PsDarkenBlend, PsDarkenOp)
NEON3DVN_PS(PsDiffBlend, PsDiffOp)
NEON3DVN_PS(PsExclusionBlend, PsExclusionOp)
#undef NEON3DVN_PS

// ---- glyphs: TVPApplyColorMap(65)(_HDA)(_o), _a, _ao ----
// src: coverage per pixel, 0..255 (65: 0..64); colour c per channel:
//   plain / HDA: d + ((c - d) * s >> SH) = (d * (2^SH - s) + c * s) >> SH, alpha 0 (HDA: kept)
//   _a (pre-multiplied destination): colour sat(d * (255 - sa) >> 8 + (c * s >> SH)),
//      sa = s (65: s * 4, 256 -> 255), alpha da + sa - (da * sa >> 8), minus its own >> 8
//   _o: s * opa >> 8 first
// A 65 block with coverage over 64 (not from the glyph rasterizer) goes through the C formulas.

inline bool v_any_gt(uint8x16_t s, uint8_t lim)
{
	uint8x16_t m = vcgtq_u8(s, vdupq_n_u8(lim));
#if defined(__aarch64__)
	return vmaxvq_u8(m) != 0;
#else
	uint8x8_t t = vorr_u8(vget_low_u8(m), vget_high_u8(m));
	return vget_lane_u64(vreinterpret_u64_u8(t), 0) != 0;
#endif
}
template<int SH>
inline uint8x8_t v_cmap8(uint8x8_t d, uint8x8_t c, uint8x8_t s)
{
	uint16x8_t t = vshll_n_u8(d, SH);
	t = vmlal_u8(t, c, s);
	t = vmlsl_u8(t, d, s);
	return vshrn_n_u16(t, SH);
}
template<int SH>
inline uint8x16_t v_cmap(uint8x16_t d, uint8x8_t c, uint8x16_t s)
{
	return vcombine_u8(v_cmap8<SH>(vget_low_u8(d), c, vget_low_u8(s)), v_cmap8<SH>(vget_high_u8(d), c, vget_high_u8(s)));
}
template<int SH>
inline uint8x16_t v_mulc(uint8x16_t s, uint8x8_t c)   // s * c >> SH
{
	return vcombine_u8(vshrn_n_u16(vmull_u8(vget_low_u8(s), c), SH), vshrn_n_u16(vmull_u8(vget_high_u8(s), c), SH));
}
// one pixel as the C functors (blend_functor_c.h apply_color_map_xx_*)
template<int SH, int MODE>
inline tjs_uint32 s_cmap(tjs_uint32 d, tjs_uint32 s, tjs_uint32 color)
{
	const tjs_uint32 c1 = color & 0xff00ff, c2 = color & 0x00ff00;
	if (MODE == 2)
	{
		tjs_int st = s;
		tjs_uint32 tmp = ((st * c1 >> SH) & 0xff00ff) + ((st * c2 >> SH) & 0x00ff00);
		st <<= (8 - SH);
		st -= (st >> 8);
		tjs_uint32 sopa = st, inv = st ^ 0xff;
		tjs_uint32 dopa = d >> 24;
		dopa = dopa + sopa - (dopa * sopa >> 8);
		dopa -= (dopa >> 8);
		return (dopa << 24) + s_sat_add((((d & 0xff00ff) * inv >> 8) & 0xff00ff) + (((d & 0xff00) * inv >> 8) & 0xff00), tmp);
	}
	tjs_uint32 d1 = d & 0xff00ff;
	d1 = ((d1 + ((c1 - d1) * s >> SH)) & 0xff00ff);
	if (MODE == 1) d1 += d & 0xff000000;
	tjs_uint32 g = d & 0xff00;
	return d1 | ((g + ((c2 - g) * s >> SH)) & 0x00ff00);
}

// MODE: 0 plain, 1 HDA, 2 _a
template<int SH, int MODE, bool OPA>
void cmap_t(tjs_uint32 *dest, const tjs_uint8 *src, tjs_int len, tjs_uint32 color, tjs_int opa)
{
	tjs_int i = 0;
	if (!OPA || (opa >= 0 && opa <= 255))
	{
		const uint8x8_t vo = vdup_n_u8((uint8_t)opa);
		const uint8x8_t cc[3] = { vdup_n_u8(color & 0xff), vdup_n_u8((color >> 8) & 0xff), vdup_n_u8((color >> 16) & 0xff) };
		for (; i + 16 <= len; i += 16)
		{
			uint8x16_t s = vld1q_u8(src + i);
			if (OPA) s = v_mulhi_n(s, vo);
			if (SH == 6 && v_any_gt(s, 64))
			{
				uint8_t sb[16];
				vst1q_u8(sb, s);
				for (int k = 0; k < 16; k++) dest[i + k] = s_cmap<SH, MODE>(dest[i + k], sb[k], color);
				continue;
			}
			uint8x16x4_t d = v_load(dest + i);
			if (MODE == 2)
			{
				uint8x16_t sa = SH == 8 ? s : vqshlq_n_u8(s, 2);
				uint8x16_t ia = vmvnq_u8(sa);
				for (int c = 0; c < 3; c++) d.val[c] = vqaddq_u8(v_mulhi(d.val[c], ia), v_mulc<SH>(s, cc[c]));
				uint8x8_t da[2] = { vget_low_u8(d.val[3]), vget_high_u8(d.val[3]) };
				uint8x8_t sh[2] = { vget_low_u8(sa), vget_high_u8(sa) };
				uint8x8_t ra[2];
				for (int h = 0; h < 2; h++)
				{
					uint16x8_t t = vaddl_u8(da[h], sh[h]);
					t = vsubq_u16(t, vshrq_n_u16(vmull_u8(da[h], sh[h]), 8));
					t = vsubq_u16(t, vshrq_n_u16(t, 8));
					ra[h] = vmovn_u16(t);
				}
				d.val[3] = vcombine_u8(ra[0], ra[1]);
			}
			else
			{
				for (int c = 0; c < 3; c++) d.val[c] = v_cmap<SH>(d.val[c], cc[c], s);
				if (MODE == 0) d.val[3] = vdupq_n_u8(0);
			}
			v_store(dest + i, d);
		}
	}
	for (; i < len; i++)
		dest[i] = s_cmap<SH, MODE>(dest[i], OPA ? (tjs_uint8)((src[i] * opa) >> 8) : src[i], color);
}
#define NEON3DVN_CMAP(NAME, SH) \
	void NAME(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c) { cmap_t<SH, 0, false>(d, s, len, c, 255); } \
	void NAME##_HDA(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c) { cmap_t<SH, 1, false>(d, s, len, c, 255); } \
	void NAME##_a(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c) { cmap_t<SH, 2, false>(d, s, len, c, 255); } \
	void NAME##_o(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c, tjs_int opa) { cmap_t<SH, 0, true>(d, s, len, c, opa); } \
	void NAME##_HDA_o(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c, tjs_int opa) { cmap_t<SH, 1, true>(d, s, len, c, opa); } \
	void NAME##_ao(tjs_uint32 *d, const tjs_uint8 *s, tjs_int len, tjs_uint32 c, tjs_int opa) { cmap_t<SH, 2, true>(d, s, len, c, opa); }
NEON3DVN_CMAP(ApplyColorMap, 8)
NEON3DVN_CMAP(ApplyColorMap65, 6)
#undef NEON3DVN_CMAP

// ---- bilinear stretch (TVPInterpStretchCopy) ----
// per pixel TVPBlendARGB(TVPBlendARGB(l1, r1, bx), TVPBlendARGB(l2, r2, bx), by): per byte
// b + ((a - b) * r >> 8); bx = 0..255, by = 0..256 (256: the second row). Four pixels at a time:
// their source pairs loaded (gather), split into left / right pixels.

void InterpStretchCopy(tjs_uint32 *dest, tjs_int len, const tjs_uint32 *src1, const tjs_uint32 *src2, tjs_int blend_y, tjs_int srcstart, tjs_int srcstep)
{
	blend_y += blend_y >> 7;
	tjs_int i = 0;
	if (blend_y >= 0 && blend_y <= 256 && len >= 4)
	{
		const bool second = blend_y == 256;
		const uint8x16_t by = vdupq_n_u8((uint8_t)blend_y);
		const tjs_uint32 st = (tjs_uint32)srcstep, s0 = (tjs_uint32)srcstart;
		const tjs_uint32 init[4] = { s0, s0 + st, s0 + 2 * st, s0 + 3 * st };
		uint32x4_t pos = vld1q_u32(init);
		const uint32x4_t step4 = vdupq_n_u32(st * 4), ff = vdupq_n_u32(0xff);
		for (; i + 4 <= len; i += 4)
		{
			int32x4_t sp = vshrq_n_s32(vreinterpretq_s32_u32(pos), 16);
			uint8x16_t bx = vreinterpretq_u8_u32(vmulq_n_u32(vandq_u32(vshrq_n_u32(pos, 8), ff), 0x01010101));
			tjs_int p0 = vgetq_lane_s32(sp, 0), p1 = vgetq_lane_s32(sp, 1), p2 = vgetq_lane_s32(sp, 2), p3 = vgetq_lane_s32(sp, 3);
			uint32x4x2_t a = vuzpq_u32(vcombine_u32(vld1_u32(src1 + p0), vld1_u32(src1 + p1)),
				vcombine_u32(vld1_u32(src1 + p2), vld1_u32(src1 + p3)));
			uint32x4x2_t b = vuzpq_u32(vcombine_u32(vld1_u32(src2 + p0), vld1_u32(src2 + p1)),
				vcombine_u32(vld1_u32(src2 + p2), vld1_u32(src2 + p3)));
			uint8x16_t h1 = v_blend(vreinterpretq_u8_u32(a.val[0]), vreinterpretq_u8_u32(a.val[1]), bx);
			uint8x16_t h2 = v_blend(vreinterpretq_u8_u32(b.val[0]), vreinterpretq_u8_u32(b.val[1]), bx);
			vst1q_u32(dest + i, vreinterpretq_u32_u8(second ? h2 : v_blend(h1, h2, by)));
			pos = vaddq_u32(pos, step4);
		}
		srcstart = (tjs_int)vgetq_lane_u32(pos, 0);
	}
	for (; i < len; i++)
	{
		tjs_int bx = (srcstart & 0xffff) >> 8, sp = srcstart >> 16;
		dest[i] = TVPBlendARGB(TVPBlendARGB(src1[sp], src1[sp + 1], bx), TVPBlendARGB(src2[sp], src2[sp + 1], bx), blend_y);
		srcstart += srcstep;
	}
}

} // namespace

// (TVPFillARGB stays C: clang already makes it 32-byte stores.)
void TVP3dvnNeonInit()
{
	TVPAlphaBlend = AlphaBlend;
	TVPAlphaBlend_HDA = AlphaBlend_HDA;
	TVPAlphaBlend_o = AlphaBlend_o;
	TVPAlphaBlend_HDA_o = AlphaBlend_HDA_o;
	TVPAdditiveAlphaBlend = AdditiveAlphaBlend;
	TVPAdditiveAlphaBlend_HDA = AdditiveAlphaBlend_HDA;
	TVPAdditiveAlphaBlend_o = AdditiveAlphaBlend_o;
	TVPAdditiveAlphaBlend_HDA_o = AdditiveAlphaBlend_HDA_o;
	TVPAdditiveAlphaBlend_a = AdditiveAlphaBlend_a;
	TVPConstAlphaBlend = ConstAlphaBlend;
	TVPConstAlphaBlend_SD = ConstAlphaBlend_SD;
	// the table these read must be the C one (0..255 per entry), whatever set it before
	TVPInitUnivTransBlendTable = TVPInitUnivTransBlendTable_c;
	TVPUnivTransBlend = UnivTransBlend;
	TVPUnivTransBlend_switch = UnivTransBlend_switch;
	TVPAlphaBlend_d = AlphaBlend_d;
	TVPAlphaBlend_do = AlphaBlend_do;
#define NEON3DVN_PS(NAME) TVP##NAME = NAME; TVP##NAME##_HDA = NAME##_HDA; TVP##NAME##_o = NAME##_o; TVP##NAME##_HDA_o = NAME##_HDA_o;
	NEON3DVN_PS(PsAlphaBlend) NEON3DVN_PS(PsAddBlend) NEON3DVN_PS(PsSubBlend) NEON3DVN_PS(PsMulBlend)
	NEON3DVN_PS(PsScreenBlend) NEON3DVN_PS(PsOverlayBlend) NEON3DVN_PS(PsHardLightBlend)
	NEON3DVN_PS(PsLightenBlend) NEON3DVN_PS(PsDarkenBlend) NEON3DVN_PS(PsDiffBlend) NEON3DVN_PS(PsExclusionBlend)
#undef NEON3DVN_PS
#define NEON3DVN_CMAP(NAME) TVP##NAME = NAME; TVP##NAME##_HDA = NAME##_HDA; TVP##NAME##_a = NAME##_a; \
	TVP##NAME##_o = NAME##_o; TVP##NAME##_HDA_o = NAME##_HDA_o; TVP##NAME##_ao = NAME##_ao;
	NEON3DVN_CMAP(ApplyColorMap) NEON3DVN_CMAP(ApplyColorMap65)
#undef NEON3DVN_CMAP
	TVPInterpStretchCopy = InterpStretchCopy;
}

#else

void TVP3dvnNeonInit() {}   // not ARM: the engine's own (SSE2 or C) routines stay

#endif
