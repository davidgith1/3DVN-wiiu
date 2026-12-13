/* Rule (mask) wipes: the opacity arithmetic (source/rule.c) and the "bg ... rule MASK" script
   options (source/gs.c). Run with: make -C tests */
#include <stdio.h>
#include <string.h>

#include "greatest.h"
#include "gs.h"
#include "rule.h"

TEST ends_and_order(void)
{
	for (int m = 0; m < 256; m += 15) {
		ASSERT_EQ(0, rule_alpha(m, 0.0f, 32));     /* nothing at the start */
		ASSERT_EQ(255, rule_alpha(m, 1.0f, 32));   /* everything at the end */
	}
	/* the dark parts first: at any moment a darker mask value is at least as far along */
	for (float p = 0.05f; p < 1.0f; p += 0.05f) {
		for (int m = 1; m < 256; ++m) ASSERT(rule_alpha(m - 1, p, 32) >= rule_alpha(m, p, 32));
		ASSERT(rule_alpha(0, p, 16) >= rule_alpha(255, p, 16));
	}
	PASS();
}

TEST soft_edge_width(void)
{
	/* halfway: the edge is near the middle grey; a wider soft band blends more values */
	int partial_narrow = 0, partial_wide = 0;
	for (int m = 0; m < 256; ++m) {
		int a = rule_alpha(m, 0.5f, 4), b = rule_alpha(m, 0.5f, 64);
		partial_narrow += a > 0 && a < 255;
		partial_wide += b > 0 && b < 255;
	}
	ASSERT(partial_narrow <= 4);
	ASSERT(partial_wide >= 50 && partial_wide <= 64);
	ASSERT(rule_alpha(0, 0.5f, 32) == 255 && rule_alpha(255, 0.5f, 32) == 0);
	ASSERT(rule_alpha(100, 0.3f, 0) == rule_alpha(100, 0.3f, 1));   /* 0 means a hard edge */
	PASS();
}

TEST bg_rule_options(void)
{
	char err[256];
	GsProgram *program = gs_compile("bg room fade 0.5 rule mask18 soft 32 reverse\n"
		"bg hall fade 1\n\"x\"\n", err, sizeof(err));
	ASSERTm(err, program != NULL);
	GsState state;
	GsEvent event;
	gs_state_init(program, &state);
	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_BG && !strcmp(event.asset, "room"));
	ASSERT_STR_EQ("mask18", event.pos);
	ASSERT_STR_EQ("32 1", event.text);
	ASSERT(event.seconds > 0.49f && event.seconds < 0.51f);
	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_BG && !strcmp(event.asset, "hall"));
	ASSERT_STR_EQ("", event.pos);   /* a plain fade */
	gs_free(program);
	ASSERT(gs_compile("bg room fade 1 rule\n", err, sizeof(err)) == NULL);   /* rule needs a mask */
	PASS();
}

SUITE(rule)
{
	RUN_TEST(ends_and_order);
	RUN_TEST(soft_edge_width);
	RUN_TEST(bg_rule_options);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(rule);
	GREATEST_MAIN_END();
}
