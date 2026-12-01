// 3DVN: a decoded MPEG-1 picture (Y, Cb, Cr planes, 4:2:0) to 32-bit pixels 0xAARRGGBB (B, G, R,
// A bytes; alpha 255), straight into a layer's pixel buffer (src/Movie3dvn.cpp).
//
// The same pixels as pl_mpeg's plm_frame_to_bgra (BT.601, its integer formulas) bit for bit, with
// the alpha written too; on ARM with NEON (arm64, 32-bit ARM) 16 pixels of two rows at a time.
// pl_mpeg's 17-bit factors are split so that every product fits 16 x 16 -> 32 bits:
//     (v * 76309)  >> 16  ==  v      + ((v * 10773)  >> 16)    (76309  = 65536 + 10773)
//     (v * 104597) >> 16  ==  2v     + ((v * -26475) >> 16)    (104597 = 131072 - 26475)
//     (v * 132201) >> 16  ==  2v     + ((v * 1129)   >> 16)    (132201 = 131072 + 1129)
//     (cb * 25674 + cr * 53278) >> 16  ==  cr + ((cb * 25674 - cr * 12258) >> 16)
// (exact: the part split off is a multiple of 65536, the shifts are arithmetic, i.e. floor); the
// clamp to 0..255 is a saturating narrow. Checked by platform/kirikiri/test/yuv_test.sh.
#ifndef YUV3DVN_H
#define YUV3DVN_H

#include <stdint.h>

#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#endif

static inline uint8_t TVP3dvnClamp255(int n)
{
	return (uint8_t)(n > 255 ? 255 : n < 0 ? 0 : n);
}

// width x height pixels (even sizes; an odd last row / column is left as it is, as pl_mpeg)
// ystride / cstride: bytes per row of the Y / Cb and Cr planes; dstride: of dest
static void TVP3dvnYuvToBgra(const uint8_t *py, int ystride, const uint8_t *pcb, const uint8_t *pcr,
	int cstride, int width, int height, uint8_t *dest, int dstride)
{
	int cols = width >> 1, rows = height >> 1;
	for (int row = 0; row < rows; row++)
	{
		const uint8_t *y0 = py + (intptr_t)row * 2 * ystride, *y1 = y0 + ystride;
		const uint8_t *cb = pcb + (intptr_t)row * cstride, *cr = pcr + (intptr_t)row * cstride;
		uint32_t *d0 = (uint32_t *)(dest + (intptr_t)row * 2 * dstride);
		uint32_t *d1 = (uint32_t *)((uint8_t *)d0 + dstride);
		int col = 0;
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
		const int16x4_t kR = vdup_n_s16(-26475), kGb = vdup_n_s16(25674), kGr = vdup_n_s16(-12258);
		const int16x4_t kB = vdup_n_s16(1129), kY = vdup_n_s16(10773);
		const int16x8_t c128 = vdupq_n_s16(128), c16 = vdupq_n_s16(16);
		const uint8x16_t alpha = vdupq_n_u8(255);
		for (; col + 8 <= cols; col += 8)
		{
			int16x8_t vcr = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(cr + col))), c128);
			int16x8_t vcb = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vld1_u8(cb + col))), c128);
			int16x8_t r = vaddq_s16(vshlq_n_s16(vcr, 1), vcombine_s16(
				vshrn_n_s32(vmull_s16(vget_low_s16(vcr), kR), 16),
				vshrn_n_s32(vmull_s16(vget_high_s16(vcr), kR), 16)));
			int16x8_t g = vaddq_s16(vcr, vcombine_s16(
				vshrn_n_s32(vmlal_s16(vmull_s16(vget_low_s16(vcb), kGb), vget_low_s16(vcr), kGr), 16),
				vshrn_n_s32(vmlal_s16(vmull_s16(vget_high_s16(vcb), kGb), vget_high_s16(vcr), kGr), 16)));
			int16x8_t b = vaddq_s16(vshlq_n_s16(vcb, 1), vcombine_s16(
				vshrn_n_s32(vmull_s16(vget_low_s16(vcb), kB), 16),
				vshrn_n_s32(vmull_s16(vget_high_s16(vcb), kB), 16)));
			// each chroma sample for two pixels side by side
			int16x8x2_t r2 = vzipq_s16(r, r), g2 = vzipq_s16(g, g), b2 = vzipq_s16(b, b);
			for (int line = 0; line < 2; line++)
			{
				uint8x16_t vy = vld1q_u8((line ? y1 : y0) + col * 2);
				int16x8_t ylo = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_low_u8(vy))), c16);
				int16x8_t yhi = vsubq_s16(vreinterpretq_s16_u16(vmovl_u8(vget_high_u8(vy))), c16);
				ylo = vaddq_s16(ylo, vcombine_s16(vshrn_n_s32(vmull_s16(vget_low_s16(ylo), kY), 16),
					vshrn_n_s32(vmull_s16(vget_high_s16(ylo), kY), 16)));
				yhi = vaddq_s16(yhi, vcombine_s16(vshrn_n_s32(vmull_s16(vget_low_s16(yhi), kY), 16),
					vshrn_n_s32(vmull_s16(vget_high_s16(yhi), kY), 16)));
				uint8x16x4_t px;
				px.val[0] = vcombine_u8(vqmovun_s16(vaddq_s16(ylo, b2.val[0])), vqmovun_s16(vaddq_s16(yhi, b2.val[1])));
				px.val[1] = vcombine_u8(vqmovun_s16(vsubq_s16(ylo, g2.val[0])), vqmovun_s16(vsubq_s16(yhi, g2.val[1])));
				px.val[2] = vcombine_u8(vqmovun_s16(vaddq_s16(ylo, r2.val[0])), vqmovun_s16(vaddq_s16(yhi, r2.val[1])));
				px.val[3] = alpha;
				vst4q_u8((uint8_t *)((line ? d1 : d0) + col * 2), px);
			}
		}
#endif
		for (; col < cols; col++)
		{
			int vcr = cr[col] - 128, vcb = cb[col] - 128;
			int r = (vcr * 104597) >> 16;
			int g = (vcb * 25674 + vcr * 53278) >> 16;
			int b = (vcb * 132201) >> 16;
#define TVP3DVN_YUV_PIXEL(D, Y) { int y = (((Y) - 16) * 76309) >> 16; \
	(D) = (uint32_t)TVP3dvnClamp255(y + b) | ((uint32_t)TVP3dvnClamp255(y - g) << 8) | \
		((uint32_t)TVP3dvnClamp255(y + r) << 16) | 0xff000000u; }
			TVP3DVN_YUV_PIXEL(d0[col * 2], y0[col * 2])
			TVP3DVN_YUV_PIXEL(d0[col * 2 + 1], y0[col * 2 + 1])
			TVP3DVN_YUV_PIXEL(d1[col * 2], y1[col * 2])
			TVP3DVN_YUV_PIXEL(d1[col * 2 + 1], y1[col * 2 + 1])
#undef TVP3DVN_YUV_PIXEL
		}
	}
}

#endif
