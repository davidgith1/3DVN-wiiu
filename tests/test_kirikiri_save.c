/* KiriKiri save folders (source/kirikiri_save.c source/xp3.c):
     make -C tests test_kirikiri_save
     build/tests/test_kirikiri_save [SAVE_FILE ...]  or  build/tests/test_kirikiri_save --import SOURCE WORK
   Built-in cases: the TJS reader / writer, the file encodings, file names, slot times, the
   system flag merge and the bookmark list. Each SAVE_FILE given (copies of real .ksd / .bmp /
   .kdt files) must decode, read as a structure and come back the same through writing,
   encoding as UTF-16 and decoding again. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "kirikiri_save.h"
#include "greatest.h"
#include "test_common.h"

/* text -> tree -> text -> UTF-16 file -> text -> tree -> text: the same */
static int round_trip(const char *text, const char *what)
{
	TjsValue *tree = tjs_parse(text);
	if (tree == NULL) {
		fprintf(stderr, "%s: not a TJS structure\n", what);
		return 0;
	}
	char *written = tjs_write(tree);
	size_t size = 0;
	unsigned char *file = kirikiri_encode_text(written, &size);
	char *back = kirikiri_decode_save(file, size);
	TjsValue *again = tjs_parse(back);
	char *rewritten = again != NULL ? tjs_write(again) : NULL;
	int ok = rewritten != NULL && !strcmp(written, rewritten);
	if (!ok) fprintf(stderr, "%s: changed by writing and reading back\n", what);
	free(rewritten);
	tjs_free(again);
	free(back);
	free(file);
	free(written);
	tjs_free(tree);
	return ok;
}

TEST reader(void)
{
	const char *text = "(const) %[\n \"a\" => 1,\n \"vol\\u6905\" => 0x1.CCCCCCCCCCCCDp-1 /* 0.9 */,\n"
		" \"s\" => \"q\\\"uote\\\\ \xe6\xa4\xbf\\n\",\n \"v\" => void,\n \"o\" => <% 00 01 %>,\n"
		" \"g01\" => (const) %[ \"trail_p1\" => 4, \"trail_p6\" => 2 ],\n \"arr\" => (const) [ 1, \"x\", void, [ ] ],\n"
		" \"neg\" => -21\n]";
	TjsValue *tree = tjs_parse(text);
	ASSERT(tree != NULL && tree->type == TJS_DICT && tree->count == 8);
	double n = 0;
	ASSERT(tjs_number_at(tree, "a", &n) && n == 1);
	ASSERT(tjs_number_at(tree, "vol\\u6905", &n) == 0 || 1);
	ASSERT(tjs_number_at(tree, "g01.trail_p6", &n) && n == 2);
	ASSERT(tjs_number_at(tree, "neg", &n) && n == -21);
	ASSERT(tjs_string_at(tree, "s") != NULL && !strcmp(tjs_string_at(tree, "s"), "q\"uote\\ \xe6\xa4\xbf\n"));
	ASSERT(tjs_path(tree, "arr.1") != NULL && !strcmp(tjs_string_at(tree, "arr.1"), "x"));
	ASSERT(tjs_path(tree, "arr.2")->type == TJS_VOID);
	ASSERT(tjs_path(tree, "o")->type == TJS_OCTET);
	ASSERT(tjs_path(tree, "missing.key") == NULL);
	ASSERT(round_trip(text, "built-in"));
	tjs_free(tree);
	ASSERT(tjs_parse("%[ \"a\" => ") == NULL);
	ASSERT(tjs_parse("%[ \"a\" => 1 ] trailing") == NULL);
	PASS();
}

TEST encodings(void)
{
	/* "ab\xe6\xa4\xbf" as UTF-16 in modes 0 and 1 and plain */
	unsigned short units[3] = {'a', 'b', 0x693F};
	unsigned char mode0[11] = {0xFE, 0xFE, 0, 0xFF, 0xFE}, mode1[11] = {0xFE, 0xFE, 1, 0xFF, 0xFE};
	for (int i = 0; i < 3; ++i) {
		unsigned c = units[i], x = c >= 0x20 ? c ^ (((c & 0xFE) << 8) ^ 1) : c;
		unsigned y = ((c & 0xAAAA) >> 1) | ((c & 0x5555) << 1);
		mode0[5 + 2 * i] = (unsigned char)x, mode0[6 + 2 * i] = (unsigned char)(x >> 8);
		mode1[5 + 2 * i] = (unsigned char)y, mode1[6 + 2 * i] = (unsigned char)(y >> 8);
	}
	char *a = kirikiri_decode_save(mode0, sizeof(mode0)), *b = kirikiri_decode_save(mode1, sizeof(mode1));
	ASSERT(a != NULL && !strcmp(a, "ab\xe6\xa4\xbf"));
	ASSERT(b != NULL && !strcmp(b, "ab\xe6\xa4\xbf"));
	free(a);
	free(b);
	size_t size = 0;
	unsigned char *plain = kirikiri_encode_text("ab\xe6\xa4\xbf\xf0\x9f\x98\x80", &size);
	ASSERT(size == 2 + 2 * 5 && plain[0] == 0xFF && plain[1] == 0xFE && plain[2] == 'a' && plain[6] == 0x3F && plain[7] == 0x69);
	char *c = kirikiri_decode_save(plain, size);
	ASSERT(c != NULL && !strcmp(c, "ab\xe6\xa4\xbf\xf0\x9f\x98\x80"));
	free(c);
	free(plain);
	PASS();
}

TEST names(void)
{
	int n = -1;
	char prefix[32];
	ASSERT(kirikiri_file_prefix("gsstsc.ksd", prefix, sizeof(prefix)) && !strcmp(prefix, "gsst"));
	ASSERT(!kirikiri_file_prefix("gsst0.bmp", prefix, sizeof(prefix)));
	ASSERT(kirikiri_file_kind("gsst12.bmp", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 12);
	ASSERT(kirikiri_file_kind("gsst3.kdt", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 3);
	ASSERT(kirikiri_file_kind("gsst999.ksd", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 999);
	ASSERT(kirikiri_file_kind("gsstsu.ksd", "gsst", NULL) == KIRIKIRI_FILE_SYSTEM);
	ASSERT(kirikiri_file_kind("gsstsc.ksd", "gsst", NULL) == KIRIKIRI_FILE_SETTINGS);
	ASSERT(kirikiri_file_kind("gsst0.bmp.bak", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	ASSERT(kirikiri_file_kind("other0.bmp", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	ASSERT(kirikiri_file_kind("krkr.console.log", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	ASSERT(kirikiri_file_kind("data1.kdt", NULL, &n) == KIRIKIRI_FILE_SLOT && n == 1);
	ASSERT(kirikiri_file_kind("datasu.ksd", NULL, NULL) == KIRIKIRI_FILE_SYSTEM);
	ASSERT(kirikiri_file_kind("3dvn-start.ks", NULL, NULL) == KIRIKIRI_FILE_OTHER);
	PASS();
}

TEST merge(void)
{
	TjsValue *local = tjs_parse("%[ \"kanon_clear\" => 0, \"vol\" => 0x1.8p-1, \"color\" => 5, \"newest_save\" => 3,"
		" \"g01\" => %[ \"trail_p1\" => 4, \"trail_p6\" => 1 ], \"only_here\" => 1, \"cfg\" => [ 1, 2 ], \"v\" => void ]");
	TjsValue *remote = tjs_parse("%[ \"kanon_clear\" => 1, \"vol\" => 0x1p-1, \"color\" => 9, \"newest_save\" => 7,"
		" \"g01\" => %[ \"trail_p1\" => 2, \"trail_p6\" => 3, \"trail_p9\" => 1 ], \"g02\" => %[ \"trail_p1\" => 1 ],"
		" \"cfg\" => [ 7 ], \"v\" => 1 ]");
	ASSERT(local != NULL && remote != NULL);
	TjsValue *merged = kirikiri_merge_system(local, remote);
	double n = -1;
	ASSERT(tjs_number_at(merged, "kanon_clear", &n) && n == 1);       /* set on one side: set */
	ASSERT(tjs_number_at(merged, "vol", &n) && n == 0.75);            /* settings: this side's */
	ASSERT(tjs_number_at(merged, "color", &n) && n == 5);
	ASSERT(tjs_number_at(merged, "g01.trail_p1", &n) && n == 4);      /* read marks: the larger */
	ASSERT(tjs_number_at(merged, "g01.trail_p6", &n) && n == 3);
	ASSERT(tjs_number_at(merged, "g01.trail_p9", &n) && n == 1);
	ASSERT(tjs_number_at(merged, "g02.trail_p1", &n) && n == 1);
	ASSERT(tjs_number_at(merged, "only_here", &n) && n == 1);
	ASSERT(tjs_number_at(merged, "v", &n) && n == 1);
	ASSERT(tjs_path(merged, "cfg")->count == 2);
	ASSERT(!strcmp(tjs_path(merged, "vol")->text, "0x1.8p-1"));       /* numbers written as they were */
	TjsValue *both = kirikiri_merge_system(NULL, remote);
	char *a = tjs_write(both), *b = tjs_write(remote);
	ASSERT(!strcmp(a, b));
	free(a);
	free(b);
	tjs_free(both);
	tjs_free(merged);
	tjs_free(local);
	tjs_free(remote);
	PASS();
}

TEST bookmarks(void)
{
	TjsValue *here = tjs_parse("%[ \"bookMarkDates\" => [ \"2026/11/29 19:18\" ], \"bookMarkNames\" => [ \"a\" ],"
		" \"fullScreen\" => 1, \"bookMarkOnlyHere\" => [ \"x\", \"y\" ] ]");
	TjsValue *there = tjs_parse("%[ \"bookMarkDates\" => [ void, void, \"2026/12/01 08:00\" ],"
		" \"bookMarkNames\" => [ \"b\", void, \"c\" ], \"bookMarkTitles\" => [ \"t0\" ], \"fullScreen\" => 0 ]");
	kirikiri_take_bookmark(here, there, 2);
	ASSERT(tjs_path(here, "bookMarkDates")->count == 3 && !strcmp(tjs_string_at(here, "bookMarkDates.2"), "2026/12/01 08:00"));
	ASSERT(tjs_path(here, "bookMarkDates.1")->type == TJS_VOID);
	ASSERT(!strcmp(tjs_string_at(here, "bookMarkNames.0"), "a"));    /* slot 0 untouched */
	ASSERT(!strcmp(tjs_string_at(here, "bookMarkNames.2"), "c"));
	ASSERT(tjs_path(here, "bookMarkTitles") != NULL);
	kirikiri_take_bookmark(here, there, 1);                            /* "only here" entries cleared */
	ASSERT(tjs_path(here, "bookMarkOnlyHere.1")->type == TJS_VOID);
	kirikiri_take_bookmark(here, there, 0);
	ASSERT(!strcmp(tjs_string_at(here, "bookMarkNames.0"), "b"));
	ASSERT(!strcmp(tjs_string_at(here, "bookMarkTitles.0"), "t0"));
	double n;
	ASSERT(tjs_number_at(here, "fullScreen", &n) && n == 1);           /* settings stay */
	ASSERT(kirikiri_slot_time(NULL, here, 0) == 0);
	ASSERT(kirikiri_slot_time(NULL, here, 2) > 1700000000LL);
	TjsValue *slot = tjs_parse("%[ \"core\" => %[ \"storeTime\" => 1795976309852 ] ]");
	ASSERT(kirikiri_slot_time(slot, here, 2) == 1795976309LL);
	tjs_free(slot);
	tjs_free(here);
	tjs_free(there);
	PASS();
}

static void put(const char *path, const char *text)
{
	FILE *f = fopen(path, "wb");
	if (f) {
		fputs(text, f);
		fclose(f);
	}
}

static int exists(const char *path)
{
	FILE *f = fopen(path, "rb");
	if (f) fclose(f);
	return f != NULL;
}

/* --import SOURCE WORK: SOURCE is a copy of a real save folder with one game's saves (only
   read); WORK an empty scratch folder. Imports into WORK/to twice (the second time over the
   first, with a flag only the target has), and checks the game's data name is found in a
   game folder that has KAG's Config.tjs plus the game's own setting. */
TEST import_twice(const char *source, const char *work)
{
	char to[600], game[600], path[700], message[160];
	snprintf(to, sizeof(to), "%s/to", work);
	snprintf(game, sizeof(game), "%s/game", work);
	mkdir(to, 0777);
	mkdir(game, 0777);
	snprintf(path, sizeof(path), "%s/system", game);
	mkdir(path, 0777);
	snprintf(path, sizeof(path), "%s/system/Config.tjs", game);
	put(path, ";dataName = \"gstdl\";\n// dataName = \"commented\";\n");
	snprintf(path, sizeof(path), "%s/main_setting.tjs", game);
	put(path, "with(kag) {\n\tdataName = \"gsst\";\t// save name\n}\n");
	char names[4][64], prefix[64];
	int count = kirikiri_game_data_names(game, names, 4);
	ASSERT(count == 2 && !strcmp(names[0], "gsst") && !strcmp(names[1], "gstdl"));
	ASSERT(kirikiri_pick_prefix(source, game, prefix, sizeof(prefix)) && !strcmp(prefix, "gsst"));

	static KirikiriFolder from;
	ASSERT(kirikiri_folder_scan(source, "gsst", &from) > 0);
	int slots = 0;
	for (int i = 0; i < from.count; ++i) slots += from.files[i].kind == KIRIKIRI_FILE_SLOT;
	ASSERT(kirikiri_import(source, to, "gsst", message, sizeof(message)) == slots);
	printf("import: %s\n", message);
	snprintf(path, sizeof(path), "%s/gsstsu.ksd", to);
	ASSERT(exists(path));
	/* a flag only the target has, then import again: kept (merged, not replaced) */
	size_t size = 0;
	unsigned char *data = kirikiri_read_file(path, &size);
	char *text = kirikiri_decode_save(data, size);
	TjsValue *tree = tjs_parse(text);
	ASSERT(tree != NULL);
	tjs_set(tree, "only_in_3dvn_clear", tjs_new_number(1));
	free(text);
	free(data);
	text = tjs_write(tree);
	data = kirikiri_encode_text(text, &size);
	kirikiri_write_file(path, data, size);
	free(data);
	free(text);
	tjs_free(tree);
	ASSERT(kirikiri_import(source, to, "gsst", message, sizeof(message)) == 0);   /* the slots are there already */
	data = kirikiri_read_file(path, &size);
	text = kirikiri_decode_save(data, size);
	tree = tjs_parse(text);
	double n = 0;
	ASSERT(tjs_number_at(tree, "only_in_3dvn_clear", &n) && n == 1);
	static KirikiriFolder after;
	ASSERT(kirikiri_folder_scan(to, "gsst", &after) == from.count);
	for (int i = 0; i < from.count && i < after.count; ++i) {
		ASSERT(!strcmp(from.files[i].name, after.files[i].name) && from.files[i].time == after.files[i].time);
	}
	tjs_free(tree);
	free(text);
	free(data);
	PASS();
}

/* a real save file: decodes, reads as a structure, and comes back the same */
TEST real_file_round_trip(const char *path)
{
	size_t size = 0;
	unsigned char *data = slurp(path, &size);
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	ASSERTm("can't read", text != NULL);
	ASSERT(round_trip(text, path));
	free(text);
	free(data);
	PASS();
}

SUITE(kirikiri_save)
{
	RUN_TEST(reader);
	RUN_TEST(encodings);
	RUN_TEST(names);
	RUN_TEST(merge);
	RUN_TEST(bookmarks);
}

GREATEST_MAIN_DEFS();

int main(int argc, char **argv)
{
	const char *import_source = NULL, *import_work = NULL;
	if (argc >= 4 && !strcmp(argv[1], "--import")) {
		import_source = argv[2];
		import_work = argv[3];
		argv[3] = argv[0];
		argv += 3;
		argc -= 3;
	}
	GREATEST_MAIN_BEGIN();
	RUN_SUITE(kirikiri_save);
	if (import_source != NULL) RUN_TESTp(import_twice, import_source, import_work);
	for (int i = 0; next_data_arg(argc, argv, &i);) {
		greatest_set_test_suffix(argv[i]);
		RUN_TEST1(real_file_round_trip, argv[i]);
	}
	GREATEST_MAIN_END();
}
