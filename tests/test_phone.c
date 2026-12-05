/* The phone commands in the script VM (source/gs.c):
     cc -O1 -Isource -o /tmp/test_phone tests/test_phone.c source/gs.c && /tmp/test_phone
   phonemail fills the inbox variables and yields a "mail" event without waiting; phonecall,
   dmail and phone yield events the frontend answers by setting the named variable. */
#include <stdio.h>
#include <string.h>

#include "gs.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL line %d: %s\n", __LINE__, #cond); ++failures; } } while (0)

static const char *SCRIPT =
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

int main(void)
{
	char err[256];
	GsProgram *program = gs_compile(SCRIPT, err, sizeof(err));
	CHECK(program != NULL);
	if (program == NULL) {
		printf("compile: %s\n", err);
		return 1;
	}
	GsState state;
	GsEvent event;
	gs_state_init(program, &state);

	gs_next(program, &state, &event);
	CHECK(event.type == GS_EV_PHONE && !strcmp(event.asset, "mail"));
	CHECK(!strcmp(event.name, "Ren"));                       /* the character's display name */
	CHECK(!strcmp(event.text, "Dinner 2?"));                 /* subject interpolated */
	CHECK(gs_variable_number(&state, "_phn") == 1);
	CHECK(!strcmp(gs_variable_text(&state, "_ph1f"), "Ren"));
	CHECK(!strcmp(gs_variable_text(&state, "_ph1b"), "Bring [[ramen]] or [[pizza]]?"));
	CHECK(!strcmp(gs_variable_text(&state, "_ph1v"), "food"));
	CHECK(gs_variable_number(&state, "_ph1r") == 0);

	gs_next(program, &state, &event);                         /* no wait: the next line */
	CHECK(event.type == GS_EV_SAY && !strcmp(event.text, "line"));

	gs_next(program, &state, &event);
	CHECK(event.type == GS_EV_PHONE && !strcmp(event.asset, "call"));
	CHECK(!strcmp(event.name, "Prof") && !strcmp(event.text, "answered") && event.seconds == 5.0f);
	gs_variable_set_number(&state, "answered", 1);           /* the player answered */

	gs_next(program, &state, &event);
	CHECK(event.type == GS_EV_PHONE && !strcmp(event.asset, "dmail"));
	CHECK(event.choice_count == 2 && !strcmp(event.choices[1], "two 2"));
	gs_variable_set_number(&state, "sent", 2);

	gs_next(program, &state, &event);
	CHECK(event.type == GS_EV_PHONE && !strcmp(event.asset, "open"));
	gs_variable_set_text(&state, "food", "pizza");            /* replied while the phone was open */

	gs_next(program, &state, &event);
	CHECK(event.type == GS_EV_SAY && !strcmp(event.text, "all good"));
	gs_free(program);

	/* "sent": the player's own mail, filed as read, the event says so */
	{
		GsProgram *p = gs_compile("phonemail \"To: Ren\" \"Re\" \"ok\" sent\n\"x\"\n", err, sizeof(err));
		CHECK(p != NULL);
		if (p != NULL) {
			GsState s;
			GsEvent e;
			gs_state_init(p, &s);
			gs_next(p, &s, &e);
			CHECK(e.type == GS_EV_PHONE && !strcmp(e.asset, "mail") && e.seconds > 0.0f);
			CHECK(gs_variable_number(&s, "_ph1r") == 1);
			gs_free(p);
		}
	}

	/* usage errors are caught when compiling */
	static const char *bad[] = {
		"phonemail ren \"s\"\n", "phonecall ren\n", "phonecall ren 1x\n", "dmail v\n",
		"phonemail ren \"s\" \"b\" reply 9bad\n", "phone now\n",
	};
	for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
		GsProgram *p = gs_compile(bad[i], err, sizeof(err));
		CHECK(p == NULL);
		gs_free(p);
	}

	/* "phone plate on|off": the status plate on every screen, kept in _phplate (saved) */
	GsProgram *plate = gs_compile("phone plate on\n\"a\"\nphone plate off\n\"b\"\n", err, sizeof(err));
	CHECK(plate != NULL);
	if (plate != NULL) {
		gs_state_init(plate, &state);
		gs_next(plate, &state, &event);
		CHECK(event.type == GS_EV_SAY && gs_variable_number(&state, "_phplate") == 1);
		gs_next(plate, &state, &event);
		CHECK(event.type == GS_EV_SAY && gs_variable_number(&state, "_phplate") == 0);
		gs_free(plate);
	}
	GsProgram *bad_plate = gs_compile("phone plate maybe\n", err, sizeof(err));
	CHECK(bad_plate == NULL);
	gs_free(bad_plate);
	if (failures == 0) printf("phone: all tests passed\n");
	return failures != 0;
}
