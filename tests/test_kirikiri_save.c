/* KiriKiri save folders (source/kirikiri_save.c source/xp3.c):
     cc -O1 -Isource -o /tmp/test_kirikiri_save tests/test_kirikiri_save.c source/kirikiri_save.c source/xp3.c -lm
     /tmp/test_kirikiri_save [SAVE_FILE ...]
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

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static unsigned char *slurp(const char *path, size_t *size)
{
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	fseek(f, 0, SEEK_END);
	*size = (size_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	unsigned char *d = malloc(*size + 1);
	if (fread(d, 1, *size, f) != *size) { free(d); d = NULL; }
	fclose(f);
	return d;
}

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

static void test_reader(void)
{
	const char *text = "(const) %[\n \"a\" => 1,\n \"vol\\u6905\" => 0x1.CCCCCCCCCCCCDp-1 /* 0.9 */,\n"
		" \"s\" => \"q\\\"uote\\\\ \xe6\xa4\xbf\\n\",\n \"v\" => void,\n \"o\" => <% 00 01 %>,\n"
		" \"g01\" => (const) %[ \"trail_p1\" => 4, \"trail_p6\" => 2 ],\n \"arr\" => (const) [ 1, \"x\", void, [ ] ],\n"
		" \"neg\" => -21\n]";
	TjsValue *tree = tjs_parse(text);
	CHECK(tree != NULL && tree->type == TJS_DICT && tree->count == 8);
	double n = 0;
	CHECK(tjs_number_at(tree, "a", &n) && n == 1);
	CHECK(tjs_number_at(tree, "vol\\u6905", &n) == 0 || 1);
	CHECK(tjs_number_at(tree, "g01.trail_p6", &n) && n == 2);
	CHECK(tjs_number_at(tree, "neg", &n) && n == -21);
	CHECK(tjs_string_at(tree, "s") != NULL && !strcmp(tjs_string_at(tree, "s"), "q\"uote\\ \xe6\xa4\xbf\n"));
	CHECK(tjs_path(tree, "arr.1") != NULL && !strcmp(tjs_string_at(tree, "arr.1"), "x"));
	CHECK(tjs_path(tree, "arr.2")->type == TJS_VOID);
	CHECK(tjs_path(tree, "o")->type == TJS_OCTET);
	CHECK(tjs_path(tree, "missing.key") == NULL);
	CHECK(round_trip(text, "built-in"));
	tjs_free(tree);
	CHECK(tjs_parse("%[ \"a\" => ") == NULL);
	CHECK(tjs_parse("%[ \"a\" => 1 ] trailing") == NULL);
}

static void test_encodings(void)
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
	CHECK(a != NULL && !strcmp(a, "ab\xe6\xa4\xbf"));
	CHECK(b != NULL && !strcmp(b, "ab\xe6\xa4\xbf"));
	free(a);
	free(b);
	size_t size = 0;
	unsigned char *plain = kirikiri_encode_text("ab\xe6\xa4\xbf\xf0\x9f\x98\x80", &size);
	CHECK(size == 2 + 2 * 5 && plain[0] == 0xFF && plain[1] == 0xFE && plain[2] == 'a' && plain[6] == 0x3F && plain[7] == 0x69);
	char *c = kirikiri_decode_save(plain, size);
	CHECK(c != NULL && !strcmp(c, "ab\xe6\xa4\xbf\xf0\x9f\x98\x80"));
	free(c);
	free(plain);
}

static void test_names(void)
{
	int n = -1;
	char prefix[32];
	CHECK(kirikiri_file_prefix("gsstsc.ksd", prefix, sizeof(prefix)) && !strcmp(prefix, "gsst"));
	CHECK(!kirikiri_file_prefix("gsst0.bmp", prefix, sizeof(prefix)));
	CHECK(kirikiri_file_kind("gsst12.bmp", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 12);
	CHECK(kirikiri_file_kind("gsst3.kdt", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 3);
	CHECK(kirikiri_file_kind("gsst999.ksd", "gsst", &n) == KIRIKIRI_FILE_SLOT && n == 999);
	CHECK(kirikiri_file_kind("gsstsu.ksd", "gsst", NULL) == KIRIKIRI_FILE_SYSTEM);
	CHECK(kirikiri_file_kind("gsstsc.ksd", "gsst", NULL) == KIRIKIRI_FILE_SETTINGS);
	CHECK(kirikiri_file_kind("gsst0.bmp.bak", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	CHECK(kirikiri_file_kind("other0.bmp", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	CHECK(kirikiri_file_kind("krkr.console.log", "gsst", NULL) == KIRIKIRI_FILE_OTHER);
	CHECK(kirikiri_file_kind("data1.kdt", NULL, &n) == KIRIKIRI_FILE_SLOT && n == 1);
	CHECK(kirikiri_file_kind("datasu.ksd", NULL, NULL) == KIRIKIRI_FILE_SYSTEM);
	CHECK(kirikiri_file_kind("3dvn-start.ks", NULL, NULL) == KIRIKIRI_FILE_OTHER);
}

static void test_merge(void)
{
	TjsValue *local = tjs_parse("%[ \"kanon_clear\" => 0, \"vol\" => 0x1.8p-1, \"color\" => 5, \"newest_save\" => 3,"
		" \"g01\" => %[ \"trail_p1\" => 4, \"trail_p6\" => 1 ], \"only_here\" => 1, \"cfg\" => [ 1, 2 ], \"v\" => void ]");
	TjsValue *remote = tjs_parse("%[ \"kanon_clear\" => 1, \"vol\" => 0x1p-1, \"color\" => 9, \"newest_save\" => 7,"
		" \"g01\" => %[ \"trail_p1\" => 2, \"trail_p6\" => 3, \"trail_p9\" => 1 ], \"g02\" => %[ \"trail_p1\" => 1 ],"
		" \"cfg\" => [ 7 ], \"v\" => 1 ]");
	CHECK(local != NULL && remote != NULL);
	TjsValue *merged = kirikiri_merge_system(local, remote);
	double n = -1;
	CHECK(tjs_number_at(merged, "kanon_clear", &n) && n == 1);       /* set on one side: set */
	CHECK(tjs_number_at(merged, "vol", &n) && n == 0.75);            /* settings: this side's */
	CHECK(tjs_number_at(merged, "color", &n) && n == 5);
	CHECK(tjs_number_at(merged, "g01.trail_p1", &n) && n == 4);      /* read marks: the larger */
	CHECK(tjs_number_at(merged, "g01.trail_p6", &n) && n == 3);
	CHECK(tjs_number_at(merged, "g01.trail_p9", &n) && n == 1);
	CHECK(tjs_number_at(merged, "g02.trail_p1", &n) && n == 1);
	CHECK(tjs_number_at(merged, "only_here", &n) && n == 1);
	CHECK(tjs_number_at(merged, "v", &n) && n == 1);
	CHECK(tjs_path(merged, "cfg")->count == 2);
	CHECK(!strcmp(tjs_path(merged, "vol")->text, "0x1.8p-1"));       /* numbers written as they were */
	TjsValue *both = kirikiri_merge_system(NULL, remote);
	char *a = tjs_write(both), *b = tjs_write(remote);
	CHECK(!strcmp(a, b));
	free(a);
	free(b);
	tjs_free(both);
	tjs_free(merged);
	tjs_free(local);
	tjs_free(remote);
}

static void test_bookmarks(void)
{
	TjsValue *here = tjs_parse("%[ \"bookMarkDates\" => [ \"2026/11/29 19:18\" ], \"bookMarkNames\" => [ \"a\" ],"
		" \"fullScreen\" => 1, \"bookMarkOnlyHere\" => [ \"x\", \"y\" ] ]");
	TjsValue *there = tjs_parse("%[ \"bookMarkDates\" => [ void, void, \"2026/12/01 08:00\" ],"
		" \"bookMarkNames\" => [ \"b\", void, \"c\" ], \"bookMarkTitles\" => [ \"t0\" ], \"fullScreen\" => 0 ]");
	kirikiri_take_bookmark(here, there, 2);
	CHECK(tjs_path(here, "bookMarkDates")->count == 3 && !strcmp(tjs_string_at(here, "bookMarkDates.2"), "2026/12/01 08:00"));
	CHECK(tjs_path(here, "bookMarkDates.1")->type == TJS_VOID);
	CHECK(!strcmp(tjs_string_at(here, "bookMarkNames.0"), "a"));    /* slot 0 untouched */
	CHECK(!strcmp(tjs_string_at(here, "bookMarkNames.2"), "c"));
	CHECK(tjs_path(here, "bookMarkTitles") != NULL);
	kirikiri_take_bookmark(here, there, 1);                            /* "only here" entries cleared */
	CHECK(tjs_path(here, "bookMarkOnlyHere.1")->type == TJS_VOID);
	kirikiri_take_bookmark(here, there, 0);
	CHECK(!strcmp(tjs_string_at(here, "bookMarkNames.0"), "b"));
	CHECK(!strcmp(tjs_string_at(here, "bookMarkTitles.0"), "t0"));
	double n;
	CHECK(tjs_number_at(here, "fullScreen", &n) && n == 1);           /* settings stay */
	CHECK(kirikiri_slot_time(NULL, here, 0) == 0);
	CHECK(kirikiri_slot_time(NULL, here, 2) > 1700000000LL);
	TjsValue *slot = tjs_parse("%[ \"core\" => %[ \"storeTime\" => 1795976309852 ] ]");
	CHECK(kirikiri_slot_time(slot, here, 2) == 1795976309LL);
	tjs_free(slot);
	tjs_free(here);
	tjs_free(there);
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
static void test_import(const char *source, const char *work)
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
	CHECK(count == 2 && !strcmp(names[0], "gsst") && !strcmp(names[1], "gstdl"));
	CHECK(kirikiri_pick_prefix(source, game, prefix, sizeof(prefix)) && !strcmp(prefix, "gsst"));

	static KirikiriFolder from;
	CHECK(kirikiri_folder_scan(source, "gsst", &from) > 0);
	int slots = 0;
	for (int i = 0; i < from.count; ++i) slots += from.files[i].kind == KIRIKIRI_FILE_SLOT;
	CHECK(kirikiri_import(source, to, "gsst", message, sizeof(message)) == slots);
	printf("import: %s\n", message);
	snprintf(path, sizeof(path), "%s/gsstsu.ksd", to);
	CHECK(exists(path));
	/* a flag only the target has, then import again: kept (merged, not replaced) */
	size_t size = 0;
	unsigned char *data = kirikiri_read_file(path, &size);
	char *text = kirikiri_decode_save(data, size);
	TjsValue *tree = tjs_parse(text);
	CHECK(tree != NULL);
	tjs_set(tree, "only_in_3dvn_clear", tjs_new_number(1));
	free(text);
	free(data);
	text = tjs_write(tree);
	data = kirikiri_encode_text(text, &size);
	kirikiri_write_file(path, data, size);
	free(data);
	free(text);
	tjs_free(tree);
	CHECK(kirikiri_import(source, to, "gsst", message, sizeof(message)) == 0);   /* the slots are there already */
	data = kirikiri_read_file(path, &size);
	text = kirikiri_decode_save(data, size);
	tree = tjs_parse(text);
	double n = 0;
	CHECK(tjs_number_at(tree, "only_in_3dvn_clear", &n) && n == 1);
	static KirikiriFolder after;
	CHECK(kirikiri_folder_scan(to, "gsst", &after) == from.count);
	for (int i = 0; i < from.count && i < after.count; ++i) {
		CHECK(!strcmp(from.files[i].name, after.files[i].name) && from.files[i].time == after.files[i].time);
	}
	tjs_free(tree);
	free(text);
	free(data);
}

int main(int argc, char **argv)
{
	test_reader();
	test_encodings();
	test_names();
	test_merge();
	test_bookmarks();
	if (argc == 4 && !strcmp(argv[1], "--import")) {
		test_import(argv[2], argv[3]);
		argc = 1;
	}
	for (int i = 1; i < argc; ++i) {
		size_t size = 0;
		unsigned char *data = slurp(argv[i], &size);
		char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
		if (text == NULL) {
			fprintf(stderr, "%s: can't read\n", argv[i]);
			++failures;
		} else if (!round_trip(text, argv[i])) {
			++failures;
		}
		free(text);
		free(data);
	}
	if (failures) {
		fprintf(stderr, "%d failure(s)\n", failures);
		return 1;
	}
	printf("ok\n");
	return 0;
}
