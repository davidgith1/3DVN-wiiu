/* Tweens and easing curves (tween.h). */
#include "tween.h"

/* A CSS-style cubic Bézier from (0,0) to (1,1) with control points (x1,y1) and (x2,y2): the
   y for a given x, found by Newton's method on x(s) with bisection as a fallback. */
static float bezier(float x1, float y1, float x2, float y2, float x)
{
	if (x <= 0.0f) return 0.0f;
	if (x >= 1.0f) return 1.0f;
	float s = x;
	for (int i = 0; i < 8; ++i) {   /* Newton: x(s) = 3(1-s)^2 s x1 + 3(1-s) s^2 x2 + s^3 */
		float inv = 1.0f - s;
		float xs = 3.0f * inv * inv * s * x1 + 3.0f * inv * s * s * x2 + s * s * s - x;
		float dx = 3.0f * inv * inv * x1 + 6.0f * inv * s * (x2 - x1) + 3.0f * s * s * (1.0f - x2);
		if (xs > -1e-5f && xs < 1e-5f) break;
		if (dx > -1e-6f && dx < 1e-6f) {   /* flat: bisect instead */
			float lo = 0.0f, hi = 1.0f;
			for (int j = 0; j < 20; ++j) {
				s = (lo + hi) / 2.0f;
				inv = 1.0f - s;
				xs = 3.0f * inv * inv * s * x1 + 3.0f * inv * s * s * x2 + s * s * s;
				if (xs < x) lo = s; else hi = s;
			}
			break;
		}
		s -= xs / dx;
		if (s < 0.0f) s = 0.0f;
		if (s > 1.0f) s = 1.0f;
	}
	float inv = 1.0f - s;
	return 3.0f * inv * inv * s * y1 + 3.0f * inv * s * s * y2 + s * s * s;
}

float ease_apply(Ease ease, float t)
{
	if (t <= 0.0f) return 0.0f;
	if (t >= 1.0f) return 1.0f;
	switch (ease) {
	case EASE_STANDARD: return bezier(0.2f, 0.0f, 0.0f, 1.0f, t);    /* Material 3 standard */
	case EASE_DECELERATE: return bezier(0.0f, 0.0f, 0.0f, 1.0f, t);  /* standard decelerate */
	case EASE_ACCELERATE: return bezier(0.3f, 0.0f, 1.0f, 1.0f, t);  /* standard accelerate */
	case EASE_LINEAR:
	default: return t;
	}
}

void tween_start(Tween *tween, float from, float to, uint32_t duration_ms, Ease ease, uint32_t now_ms)
{
	tween->from = from;
	tween->to = to;
	tween->start_ms = now_ms;
	tween->duration_ms = duration_ms;
	tween->ease = ease;
	tween->running = duration_ms > 0 && from != to;
}

float tween_value(Tween *tween, uint32_t now_ms)
{
	if (!tween->running) return tween->to;
	uint32_t elapsed = now_ms - tween->start_ms;   /* unsigned: right across a wrap of the clock */
	if (elapsed >= tween->duration_ms) {
		tween->running = 0;
		return tween->to;
	}
	float t = (float)elapsed / (float)tween->duration_ms;
	return tween->from + (tween->to - tween->from) * ease_apply(tween->ease, t);
}

void tween_retarget(Tween *tween, float to, uint32_t duration_ms, Ease ease, uint32_t now_ms)
{
	float at = tween_value(tween, now_ms);
	tween_start(tween, at, to, duration_ms, ease, now_ms);
}

int tween_running(const Tween *tween, uint32_t now_ms)
{
	return tween->running && now_ms - tween->start_ms < tween->duration_ms;
}
