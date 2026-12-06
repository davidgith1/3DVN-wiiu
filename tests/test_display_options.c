/* display_options load / save (source/display_options.c), including the optional lines.
   make -C tests (or build/tests/test_display_options [-v] [-t TEST]); files go to a temporary folder. */
#include "display_options.h"
#include "greatest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char path[512];

static const char *result_name(int r)
{
	static const char *names[] = {"OK", "MISSING", "RECOVERED", "SAVED_BACKUP_REMAINS", "IO_ERROR", "MALFORMED", "INVALID_ARGUMENT"};
	return r >= 0 && r < (int)(sizeof(names) / sizeof(names[0])) ? names[r] : "?";
}

/* writes text as the options file and loads it */
static DisplayOptionsResult load_text(const char *text, DisplayOptions *o)
{
	FILE *f = fopen(path, "wb");
	if (f == NULL) return DISPLAY_OPTIONS_IO_ERROR;
	fputs(text, f);
	fclose(f);
	return display_options_load(path, o);
}

#define ASSERT_RESULT(expected, got) ASSERT_ENUM_EQ(expected, got, result_name)

TEST old_two_line_file_takes_defaults(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("custom_textbox=1\nnvl=0\n", &o));
	ASSERT(o.custom_textbox && !o.nvl && !o.bottom_text);
	ASSERT(o.text_speed == 1 && o.auto_speed == 1 && !o.skip_read && !o.touch_choices);
	ASSERT(o.master_volume == 10 && o.music_volume == 10 && o.voice_volume == 10);
	PASS();
}

TEST touch_choices(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("custom_textbox=1\nnvl=0\ntouch_choices=1\n", &o));
	ASSERT(o.touch_choices && !o.bottom_text);
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\ntouch_choices=yes\n", &o));
	PASS();
}

TEST speeds_and_their_ranges(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("custom_textbox=1\nnvl=0\ntext_speed=3\nskip_read=1\nauto_speed=0\n", &o));
	ASSERT(o.text_speed == 3 && o.auto_speed == 0 && o.skip_read);
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\ntext_speed=4\n", &o));
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\nauto_speed=3\n", &o));
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\ntext_speed=12\n", &o));
	PASS();
}

TEST any_order_crlf_and_bad_files(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("nvl=1\r\nbottom_text=1\r\ncustom_textbox=0\r\n", &o));
	ASSERT(!o.custom_textbox && o.nvl && o.bottom_text);
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\nbottom_text=1\nbottom_text=0\n", &o));   /* duplicate */
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\nbottom_text=2\n", &o));   /* bad value */
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("bottom_text=1\nnvl=0\n", &o));   /* required line missing */
	PASS();
}

TEST save_and_load_back(void)
{
	DisplayOptions o;
	unlink(path);
	DisplayOptions w = {true, false, false, 2, 0, true, true, 7, 0, 10};
	DisplayOptionsResult r = display_options_save(path, &w);
	ASSERT(r == DISPLAY_OPTIONS_OK || r == DISPLAY_OPTIONS_SAVED_BACKUP_REMAINS);
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, display_options_load(path, &o));
	ASSERT(o.custom_textbox && !o.nvl && !o.bottom_text);
	ASSERT(o.touch_choices && o.text_speed == 2 && o.auto_speed == 0 && o.skip_read);
	ASSERT(o.master_volume == 7 && o.music_volume == 0 && o.voice_volume == 10 && !o.tv_wide);
	w.tv_wide = true;
	display_options_save(path, &w);
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, display_options_load(path, &o));
	ASSERT(o.tv_wide && o.picture_scale == 0);
	w.picture_scale = 2;   /* picture scaling: written only when not smooth */
	display_options_save(path, &w);
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, display_options_load(path, &o));
	ASSERT_EQ(2, o.picture_scale);
	unlink(path);
	PASS();
}

TEST picture_scale(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("custom_textbox=1\nnvl=0\npicture_scale=1\n", &o));
	ASSERT_EQ(1, o.picture_scale);
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\npicture_scale=3\n", &o));
	PASS();
}

TEST volumes(void)
{
	DisplayOptions o;
	ASSERT_RESULT(DISPLAY_OPTIONS_OK, load_text("custom_textbox=1\nnvl=0\nvoice_volume=3\nmaster_volume=10\n", &o));
	ASSERT(o.voice_volume == 3 && o.music_volume == 10);
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\nmusic_volume=11\n", &o));   /* out of range */
	ASSERT_RESULT(DISPLAY_OPTIONS_MALFORMED, load_text("custom_textbox=1\nnvl=0\nmusic_volume=4\nmusic_volume=5\n", &o));   /* duplicate */
	PASS();
}

SUITE(display_options)
{
	RUN_TEST(old_two_line_file_takes_defaults);
	RUN_TEST(touch_choices);
	RUN_TEST(speeds_and_their_ranges);
	RUN_TEST(any_order_crlf_and_bad_files);
	RUN_TEST(save_and_load_back);
	RUN_TEST(picture_scale);
	RUN_TEST(volumes);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	char dir[] = "/tmp/test_display_options.XXXXXX";
	if (mkdtemp(dir) == NULL) { perror("mkdtemp"); return 1; }
	snprintf(path, sizeof(path), "%s/opts.txt", dir);
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(display_options);
	unlink(path);
	char leftover[600];   /* the save's .tmp / .bak, if any */
	snprintf(leftover, sizeof(leftover), "%s.bak", path); unlink(leftover);
	snprintf(leftover, sizeof(leftover), "%s.tmp", path); unlink(leftover);
	rmdir(dir);
	GREATEST_MAIN_END();
}
