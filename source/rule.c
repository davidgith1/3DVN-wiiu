/* Rule (mask) wipes: the arithmetic (see rule.h). The pictures are in images.c. */
#include "rule.h"

int rule_alpha(int mask, float progress, int soft)
{
	if (soft < 1) soft = 1;
	if (progress <= 0.0f) return 0;
	if (progress >= 1.0f) return 255;
	/* the edge sweeps from below the darkest value (-soft) to the brightest (255) */
	int t = (int)(progress * (float)(256 + soft)) - soft;
	int a = (t - mask) * 255 / soft;
	return a < 0 ? 0 : a > 255 ? 255 : a;
}
