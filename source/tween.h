/* Tweens: a value moving from one number to another over a set time with an easing curve,
   for 3DVN's own screens (fades, sheets sliding up, tabs sliding across). Pure: the caller
   passes the time in milliseconds, so it works the same on every platform and in tests. */
#ifndef TWEEN_H
#define TWEEN_H

#include <stdint.h>

/* Easing curves (Material Design's motion curves, as cubic Béziers):
   standard for things that move on screen, decelerate for things that arrive (a sheet coming
   up, a screen fading in), accelerate for things that leave, linear for fades of colour. */
typedef enum { EASE_LINEAR, EASE_STANDARD, EASE_DECELERATE, EASE_ACCELERATE } Ease;

/* Material's durations, in milliseconds. */
#ifndef TWEEN_SHORT   /* (a build may slow them down to look at them: -DTWEEN_SHORT=1500 ...) */
#define TWEEN_SHORT 150   /* fades, small changes */
#define TWEEN_MEDIUM 250  /* sheets, screens sliding */
#define TWEEN_LONG 350    /* large movements (a cover growing into a screen) */
#endif

typedef struct {
	float from, to;
	uint32_t start_ms, duration_ms;
	Ease ease;
	int running;   /* 0: at rest at `to` */
} Tween;

/* The curve's value (0..1) at progress t (0..1). */
float ease_apply(Ease ease, float t);

/* Starts a tween from `from` to `to` at time now_ms. */
void tween_start(Tween *tween, float from, float to, uint32_t duration_ms, Ease ease, uint32_t now_ms);

/* Starts towards `to` from wherever the tween is now (a reversed or changed movement does not
   jump). */
void tween_retarget(Tween *tween, float to, uint32_t duration_ms, Ease ease, uint32_t now_ms);

/* The value at now_ms; once the time is up the tween stops at `to`. */
float tween_value(Tween *tween, uint32_t now_ms);

/* Whether it is still moving (something to redraw). */
int tween_running(const Tween *tween, uint32_t now_ms);

#endif
