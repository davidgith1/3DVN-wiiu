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
// Hooked in by TVP3dvnNeonInit() (called after the engine's own TVPGL_SSE2_Init), ARM only.

#include "tjsCommHead.h"
#include "tvpgl.h"

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>

extern "C" {
void TVPInitUnivTransBlendTable_c(tjs_uint32 *table, tjs_int phase, tjs_int vague);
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
}

#else

void TVP3dvnNeonInit() {}   // not ARM: the engine's own (SSE2 or C) routines stay

#endif
