/* Android-only additions to the KiriKiri engine (libkrkr.so, branch kirikiri-engine).
 *
 * roundevenf / roundeven: SIMDe's SSE emulation (Kirikiri Z's image resampler) calls them
 * through __builtin_roundevenf, which on 32-bit ARM becomes a call into libm, and Android's
 * libm does not have them. Round half to even, as the builtin does. */
#include <math.h>

float roundevenf(float v)
{
	float r = roundf(v);
	if (fabsf(v - truncf(v)) == 0.5f)
		r = 2.0f * roundf(v * 0.5f);
	return r;
}

double roundeven(double v)
{
	double r = round(v);
	if (fabs(v - trunc(v)) == 0.5)
		r = 2.0 * round(v * 0.5);
	return r;
}
