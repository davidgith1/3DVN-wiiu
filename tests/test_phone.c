/* The phone commands in the script VM (source/gs.c). Run with: make -C tests
   phonemail fills the inbox variables and yields a "mail" event without waiting; phonecall,
   dmail and phone yield events the frontend answers by setting the named variable. */
#include <stdio.h>
#include <string.h>

#include "greatest.h"
#include "gs.h"

static char err[256];

/* Compiles source into *program and starts *state there; fails the test if it does not compile. */
#define START(source, program, state) do { \
		(program) = gs_compile((source), err, sizeof(err)); \
		ASSERTm(err, (program) != NULL); \
		gs_state_init((program), (state)); \
	} while (0)

static const char *STORY =
	"character ren \"Ren\" #78b4e8\n"
	"set food = \"\"\n"
	"set n = 2\n"
	"phonemail ren \"Dinner {n}?\" \"Bring [[ramen]] or [[pizza]]?\" reply food\n"
	"\"line\"\n"
	"phonecall \"Prof\" answered ring 5\n"
	"dmail sent \"one\" \"two {n}\"\n"
	"phone\n"
	"if answered == 1 and sent == 2 and food == \"pizza\"\n"
	"  \"all good\"\n"
	"end\n";

TEST mail_call_dmail_and_phone(void)
{
	GsProgram *program;
	GsState state;
	GsEvent event;
	START(STORY, program, &state);

	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_PHONE && !strcmp(event.asset, "mail"));
	ASSERT_STR_EQ("Ren", event.name);                        /* the character's display name */
	ASSERT_STR_EQ("Dinner 2?", event.text);                  /* subject interpolated */
	ASSERT_EQ(1, gs_variable_number(&state, "_phn"));
	ASSERT_STR_EQ("Ren", gs_variable_text(&state, "_ph1f"));
	ASSERT_STR_EQ("Bring [[ramen]] or [[pizza]]?", gs_variable_text(&state, "_ph1b"));
	ASSERT_STR_EQ("food", gs_variable_text(&state, "_ph1v"));
	ASSERT_EQ(0, gs_variable_number(&state, "_ph1r"));

	gs_next(program, &state, &event);                         /* no wait: the next line */
	ASSERT(event.type == GS_EV_SAY);
	ASSERT_STR_EQ("line", event.text);

	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_PHONE && !strcmp(event.asset, "call"));
	ASSERT_STR_EQ("Prof", event.name);
	ASSERT_STR_EQ("answered", event.text);
	ASSERT(event.seconds == 5.0f);
	gs_variable_set_number(&state, "answered", 1);           /* the player answered */

	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_PHONE && !strcmp(event.asset, "dmail"));
	ASSERT_EQ(2, event.choice_count);
	ASSERT_STR_EQ("two 2", event.choices[1]);
	gs_variable_set_number(&state, "sent", 2);

	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_PHONE && !strcmp(event.asset, "open"));
	gs_variable_set_text(&state, "food", "pizza");            /* replied while the phone was open */

	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_SAY);
	ASSERT_STR_EQ("all good", event.text);
	gs_free(program);
	PASS();
}

/* "sent": the player's own mail, filed as read, the event says so */
TEST sent_mail_is_read(void)
{
	GsProgram *program;
	GsState state;
	GsEvent event;
	START("phonemail \"To: Ren\" \"Re\" \"ok\" sent\n\"x\"\n", program, &state);
	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_PHONE && !strcmp(event.asset, "mail") && event.seconds > 0.0f);
	ASSERT_EQ(1, gs_variable_number(&state, "_ph1r"));
	gs_free(program);
	PASS();
}

/* "read VAR": the mail keeps VAR's name (_ph<k>w) for the phone to set when it is opened */
TEST read_var(void)
{
	GsProgram *program;
	GsState state;
	GsEvent event;
	START("phonemail ren \"s\" \"[[a]] b\" reply r read seen\n"
		"phonemail ren \"s2\" \"b2\" read seen2 sent\n"
		"phonemail ren \"s3\" \"b3\"\n\"x\"\n", program, &state);
	gs_next(program, &state, &event);
	ASSERT_STR_EQ("seen", gs_variable_text(&state, "_ph1w"));
	ASSERT_STR_EQ("r", gs_variable_text(&state, "_ph1v"));
	gs_next(program, &state, &event);
	ASSERT_STR_EQ("seen2", gs_variable_text(&state, "_ph2w"));
	ASSERT(event.seconds > 0.0f);                             /* "sent" still after "read" */
	gs_next(program, &state, &event);
	ASSERT_STR_EQ("", gs_variable_text(&state, "_ph3w"));     /* none */
	gs_free(program);
	PASS();
}

/* a full inbox keeps the newest GS_PHONE_MAX_MAILS: the oldest goes, the rest move down */
TEST inbox_keeps_the_newest(void)
{
	char source[256];
	snprintf(source, sizeof(source),
		"set i = 0\nwhile i < %d\n  set i += 1\n  phonemail ren \"s{i}\" \"b{i}\" read r\nend\n\"x\"\n",
		GS_PHONE_MAX_MAILS + 2);
	GsProgram *program;
	GsState state;
	GsEvent event;
	START(source, program, &state);
	do gs_next(program, &state, &event); while (event.type == GS_EV_PHONE);
	ASSERTm(event.type == GS_EV_ERROR ? event.text : "", event.type == GS_EV_SAY);
	ASSERT_EQ(GS_PHONE_MAX_MAILS, gs_variable_number(&state, "_phn"));
	ASSERT_STR_EQ("s3", gs_variable_text(&state, "_ph1s"));   /* mails 1 and 2 went */
	ASSERT_STR_EQ("b3", gs_variable_text(&state, "_ph1b"));   /* every field moved with it */
	ASSERT_STR_EQ("r", gs_variable_text(&state, "_ph1w"));
	char last[GS_NAME_LEN], want[16];
	snprintf(last, sizeof(last), "_ph%ds", GS_PHONE_MAX_MAILS);
	snprintf(want, sizeof(want), "s%d", GS_PHONE_MAX_MAILS + 2);
	ASSERT_STR_EQ(want, gs_variable_text(&state, last));
	gs_free(program);
	PASS();
}

/* usage errors are caught when compiling */
TEST usage_errors(void)
{
	static const char *bad[] = {
		"phonemail ren \"s\"\n", "phonecall ren\n", "phonecall ren 1x\n", "dmail v\n",
		"phonemail ren \"s\" \"b\" reply 9bad\n", "phone now\n", "phonemail ren \"s\" \"b\" read\n",
		"phonemail ren \"s\" \"b\" read 9bad\n", "phone plate maybe\n",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
		GsProgram *program = gs_compile(bad[i], err, sizeof(err));
		ASSERTm(bad[i], program == NULL);
	}
	PASS();
}

/* "phone plate on|off": the status plate on every screen, kept in _phplate (saved) */
TEST plate_on_off(void)
{
	GsProgram *program;
	GsState state;
	GsEvent event;
	START("phone plate on\n\"a\"\nphone plate off\n\"b\"\n", program, &state);
	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_SAY);
	ASSERT_EQ(1, gs_variable_number(&state, "_phplate"));
	gs_next(program, &state, &event);
	ASSERT(event.type == GS_EV_SAY);
	ASSERT_EQ(0, gs_variable_number(&state, "_phplate"));
	gs_free(program);
	PASS();
}

SUITE(phone)
{
	RUN_TEST(mail_call_dmail_and_phone);
	RUN_TEST(sent_mail_is_read);
	RUN_TEST(read_var);
	RUN_TEST(inbox_keeps_the_newest);
	RUN_TEST(usage_errors);
	RUN_TEST(plate_on_off);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(phone);
	GREATEST_MAIN_END();
}
