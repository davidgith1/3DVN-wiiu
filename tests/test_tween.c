/* Tweens and easing curves (source/tween.c). Run with: make -C tests */
#include "greatest.h"
#include "tween.h"

static int near(float a, float b, float tolerance)
{
	return a - b < tolerance && b - a < tolerance;
}

TEST curves_end_points(void)
{
	for (int e = EASE_LINEAR; e <= EASE_ACCELERATE; ++e) {
		ASSERT(near(ease_apply((Ease)e, 0.0f), 0.0f, 1e-4f));
		ASSERT(near(ease_apply((Ease)e, 1.0f), 1.0f, 1e-4f));
		ASSERT(near(ease_apply((Ease)e, -0.5f), 0.0f, 1e-6f));   /* clamped */
		ASSERT(near(ease_apply((Ease)e, 1.5f), 1.0f, 1e-6f));
	}
	PASS();
}

TEST curves_rise_and_shape(void)
{
	for (int e = EASE_LINEAR; e <= EASE_ACCELERATE; ++e) {   /* never going back */
		float last = 0.0f;
		for (int i = 1; i <= 100; ++i) {
			float y = ease_apply((Ease)e, (float)i / 100.0f);
			ASSERT(y >= last - 1e-4f);
			last = y;
		}
	}
	/* decelerate is quick at first, accelerate slow at first; standard is past half at half */
	ASSERT(ease_apply(EASE_DECELERATE, 0.25f) > 0.5f);
	ASSERT(ease_apply(EASE_ACCELERATE, 0.25f) < 0.15f);
	ASSERT(ease_apply(EASE_STANDARD, 0.5f) > 0.6f);
	ASSERT(near(ease_apply(EASE_LINEAR, 0.3f), 0.3f, 1e-6f));
	PASS();
}

TEST tween_runs_and_stops(void)
{
	Tween t;
	tween_start(&t, 0.0f, 100.0f, 200, EASE_LINEAR, 1000);
	ASSERT(tween_running(&t, 1000));
	ASSERT(near(tween_value(&t, 1000), 0.0f, 1e-3f));
	ASSERT(near(tween_value(&t, 1100), 50.0f, 1e-3f));
	ASSERT(near(tween_value(&t, 1199), 99.5f, 1e-2f));
	ASSERT(near(tween_value(&t, 1200), 100.0f, 1e-6f));
	ASSERT(!tween_running(&t, 1300));
	ASSERT(near(tween_value(&t, 5000), 100.0f, 1e-6f));
	tween_start(&t, 5.0f, 5.0f, 200, EASE_LINEAR, 0);   /* nothing to move */
	ASSERT(!t.running);
	tween_start(&t, 0.0f, 1.0f, 0, EASE_LINEAR, 0);     /* no time: there at once */
	ASSERT(near(tween_value(&t, 0), 1.0f, 1e-6f));
	PASS();
}

TEST tween_retarget_does_not_jump(void)
{
	Tween t;
	tween_start(&t, 0.0f, 1.0f, 100, EASE_LINEAR, 0);
	float at = tween_value(&t, 40);
	tween_retarget(&t, 0.0f, 100, EASE_LINEAR, 40);   /* reversed half way */
	ASSERT(near(tween_value(&t, 40), at, 1e-5f));
	ASSERT(near(tween_value(&t, 140), 0.0f, 1e-6f));
	PASS();
}

TEST tween_clock_wrap(void)
{
	Tween t;
	tween_start(&t, 0.0f, 10.0f, 100, EASE_LINEAR, 0xFFFFFFF0u);   /* the ms clock wraps */
	ASSERT(near(tween_value(&t, 0x00000022u), 5.0f, 1e-3f));          /* 50 ms later */
	PASS();
}

SUITE(tween)
{
	RUN_TEST(curves_end_points);
	RUN_TEST(curves_rise_and_shape);
	RUN_TEST(tween_runs_and_stops);
	RUN_TEST(tween_retarget_does_not_jump);
	RUN_TEST(tween_clock_wrap);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(tween);
	GREATEST_MAIN_END();
}
