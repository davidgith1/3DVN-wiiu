/* Endings, read marks and image unlocks shared between KiriKiri G-Senjou and its 3DVN
   conversion (kirikiri_share_progress in source/kirikiri_bridge.c):
     cc -O1 -Isource -o /tmp/test_kirikiri_share tests/test_kirikiri_share.c source/kirikiri_bridge.c \
        source/kirikiri_save.c source/xp3.c source/gs.c source/savefile.c -lm
     /tmp/test_kirikiri_share KIRIKIRI_GAME CONVERTED_GAME KIRIKIRI_ENDINGS [SU_FILE [3VREAD]]
   e.g. gsenjou-kirikiri/ games/g-senjou-no-maou/ games/g-senjou-kirikiri.endings.txt \
        gsstsu.ksd g-senjou-no-maou.3vread   (copies of real saves; only read)
   Checks: every chapter's labels against their lines in the conversion (the same first line
   as kirikiri_find_in_program, ranges in order); the endings both ways; a chapter read in
   3DVN gives KiriKiri its labels and images; KiriKiri -> 3DVN -> KiriKiri gives back the same
   labels; with real saves, both merged ways lose nothing and a second pass adds nothing. */
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb_image.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "kirikiri_bridge.h"

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static const char *kirikiri_dir, *converted_dir;

static char *load(const char *name, void *ctx)
{
	(void)ctx;
	char path[700];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s", converted_dir, name);
	return (char *)kirikiri_read_file(path, &size);
}

static char *scenario(const char *storage, void *ctx)
{
	(void)ctx;
	char path[700];
	size_t size;
	snprintf(path, sizeof(path), "%s/scenario/%s", kirikiri_dir, storage);
	unsigned char *data = kirikiri_read_file(path, &size);
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	free(data);
	return text;
}

static GsProgram *chapter(const char *name, void *ctx)
{
	(void)ctx;
	char path[700], error[256];
	size_t size;
	snprintf(path, sizeof(path), "%s/%s.3vs", converted_dir, name);
	char *source = (char *)kirikiri_read_file(path, &size);
	GsProgram *program = source != NULL ? gs_compile_ex(source, load, NULL, error, sizeof(error)) : NULL;
	free(source);
	return program;
}

static int bit(const unsigned char *reads, size_t size, const char *script, int index)
{
	for (size_t pos = 0; reads != NULL && pos + 5 <= size;) {
		unsigned length = reads[pos];
		const unsigned char *s = reads + pos + 1 + length;
		unsigned bytes = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
		if (length == strlen(script) && !memcmp(reads + pos + 1, script, length)) {
			return index >= 0 && (unsigned)index / 8 < bytes && (s[4 + index / 8] >> (index % 8) & 1);
		}
		pos += 5 + length + bytes;
	}
	return 0;
}

static int count_bits(const unsigned char *reads, size_t size)
{
	int n = 0;
	for (size_t pos = 0; reads != NULL && pos + 5 <= size;) {
		unsigned length = reads[pos];
		const unsigned char *s = reads + pos + 1 + length;
		unsigned bytes = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
		for (unsigned k = 0; k < bytes; ++k) n += __builtin_popcount(s[4 + k]);
		pos += 5 + length + bytes;
	}
	return n;
}

/* every label of every chapter: its lines against kirikiri_find_in_program */
static void check_labels(void)
{
	char path[700];
	snprintf(path, sizeof(path), "%s/scenario", kirikiri_dir);
	DIR *dir = opendir(path);
	struct dirent *entry;
	int chapters = 0, labels = 0, with_lines = 0, same_start = 0, saveable = 0, lines = 0, out_of_order = 0;
	int big = 0;
	while (dir != NULL && (entry = readdir(dir)) != NULL) {
		size_t length = strlen(entry->d_name);
		if (length < 4 || strcmp(entry->d_name + length - 3, ".ks")) continue;
		char name[80];
		snprintf(name, sizeof(name), "ch/%.*s", (int)(length - 3), entry->d_name);
		char *ks = scenario(entry->d_name, NULL);
		GsProgram *program = ks != NULL ? chapter(name, NULL) : NULL;
		if (program == NULL) {
			free(ks);
			continue;
		}
		++chapters;
		KirikiriLabel *list = NULL;
		int count = kirikiri_label_lines(program, ks, &list);
		CHECK(count > 0);
		int last_end = 0;
		for (int i = 0; i < count; ++i) {
			++labels;
			if (list[i].first < 0) continue;
			++with_lines;
			lines += list[i].lines;
			if (list[i].lines > 40) ++big;
			if (list[i].first < last_end) ++out_of_order;
			last_end = list[i].end;
			if (strchr(list[i].name, ':') == NULL) {
				char label[70];
				snprintf(label, sizeof(label), "*%s", list[i].name);
				++saveable;
				same_start += kirikiri_find_in_program(program, ks, label, list[i].line) == list[i].first;
			}
		}
		free(list);
		gs_free(program);
		free(ks);
	}
	if (dir != NULL) closedir(dir);
	printf("labels: %d chapters, %d labels, %d with lines (%d lines; %d over 40 lines), %d of %d the same first line as "
		"kirikiri_find_in_program, %d out of order\n", chapters, labels, with_lines, lines, big, same_start, saveable, out_of_order);
	CHECK(chapters > 0);
	CHECK(same_start == saveable);
	CHECK(with_lines > labels * 8 / 10);
}

static TjsValue *merge_into(TjsValue *system, const TjsValue *add)
{
	if (add == NULL) return system;
	TjsValue *merged = kirikiri_merge_system(system, add);
	tjs_free(system);
	return merged;
}

/* endings: KiriKiri's clear flag -> g_end_*, g_end_* -> the clear flag and the label */
static void check_endings(const char *kk_endings, const char *cv_endings)
{
	KirikiriShared shared;
	TjsValue *system = tjs_parse("%[ \"kanon_clear\" => 1, \"gm04\" => %[ \"trail_p631\" => 2 ] ]");
	CHECK(kirikiri_share_progress(system, "g_end_gted 1\ng_end_g55 0\n", NULL, 0, kk_endings, cv_endings,
		scenario, chapter, NULL, &shared));
	printf("endings: %d to 3DVN, %d to KiriKiri\n", shared.endings_to_3dvn, shared.endings_to_kirikiri);
	CHECK(shared.endings_to_3dvn == 2 && shared.endings_to_kirikiri == 1);
	CHECK(shared.globals != NULL && strstr(shared.globals, "g_end_gked 1\n") && strstr(shared.globals, "g_end_gm04 1\n"));
	CHECK(shared.globals != NULL && strstr(shared.globals, "g_end_gted 1\n") && strstr(shared.globals, "g_end_g55 0\n"));
	double value = 0;
	CHECK(tjs_number_at(shared.system, "tubaki_clear", &value) && value == 1);
	CHECK(tjs_number_at(shared.system, "gted.trail_p198", &value) && value == 1);
	CHECK(!tjs_number_at(shared.system, "game_clear", &value));
	/* again on the merged state: nothing more */
	system = merge_into(system, shared.system);
	char *globals = shared.globals;
	shared.globals = NULL;
	kirikiri_shared_free(&shared);
	CHECK(kirikiri_share_progress(system, globals, NULL, 0, kk_endings, cv_endings, scenario, chapter, NULL, &shared));
	CHECK(shared.globals == NULL && shared.system == NULL);
	kirikiri_shared_free(&shared);
	free(globals);
	tjs_free(system);
}

/* the whole of g01 read in 3DVN -> KiriKiri's labels and images; and back */
static void check_chapter_round_trip(void)
{
	GsProgram *program = chapter("ch/g01", NULL);
	char *ks = scenario("g01.ks", NULL);
	if (program == NULL || ks == NULL) {
		fprintf(stderr, "no g01\n");
		++failures;
		return;
	}
	int code = gs_code_count(program);
	size_t bytes = (size_t)code / 8 + 8, size = 5 + 6 + bytes;
	unsigned char *reads = calloc(1, size);
	reads[0] = 6;
	memcpy(reads + 1, "ch/g01", 6);
	reads[7] = (unsigned char)bytes;
	reads[8] = (unsigned char)(bytes >> 8);
	for (int pc = 0; pc < code; ++pc) {
		if (gs_say_text(program, pc, NULL, 0) != NULL) reads[11 + (pc + 1) / 8] |= (unsigned char)(1u << ((pc + 1) % 8));
	}
	TjsValue *system = tjs_parse("%[ \"bg_01a0111\" => 1 ]");
	KirikiriShared shared;
	CHECK(kirikiri_share_progress(system, NULL, reads, size, NULL, NULL, scenario, chapter, NULL, &shared));
	KirikiriLabel *list = NULL;
	int count = kirikiri_label_lines(program, ks, &list), marked = 0, missing = 0;
	for (int i = 0; i < count; ++i) {
		char path[100];
		double value = 0;
		snprintf(path, sizeof(path), "g01.trail_%s", list[i].name);
		if (tjs_number_at(shared.system, path, &value) && value == 1) ++marked;
		else if (list[i].first >= 0) ++missing, printf("  g01 *%s (line %d) not marked\n", list[i].name, list[i].line);
	}
	double value = 0;
	printf("3DVN g01 all read -> KiriKiri: %d of %d labels marked, %d images unlocked\n", marked, count, shared.images_to_kirikiri);
	CHECK(missing == 0 && shared.labels_to_kirikiri == marked);
	CHECK(shared.images_to_kirikiri > 0);
	CHECK(tjs_number_at(shared.system, "ev_haru_01", &value) && value == 1);   /* g01's event pictures */
	CHECK(!tjs_number_at(shared.system, "bg_01a0111", &value));                  /* already set there */
	CHECK(shared.reads == NULL && shared.globals == NULL);
	/* those labels back into an empty 3DVN: the same lines read */
	TjsValue *back = shared.system;
	shared.system = NULL;
	kirikiri_shared_free(&shared);
	CHECK(kirikiri_share_progress(back, NULL, NULL, 0, NULL, NULL, scenario, chapter, NULL, &shared));
	int lines = 0, same = 0;
	for (int pc = 0; pc < code; ++pc) {
		if (gs_say_text(program, pc, NULL, 0) == NULL) continue;
		++lines;
		if (bit(shared.reads, shared.reads_size, "ch/g01", pc + 1)) ++same;
		else printf("  not in a label: pc %d \"%.60s\"\n", pc, gs_say_text(program, pc, NULL, 0));
	}
	printf("  ... and back to 3DVN: %d of %d lines read\n", same, lines);
	CHECK(same == lines);
	kirikiri_shared_free(&shared);
	tjs_free(back);
	tjs_free(system);
	free(list);
	free(reads);
	free(ks);
	gs_free(program);
}

/* real saves: merged both ways, nothing lost, a second pass changes nothing */
static void check_real(const char *su_path, const char *read_path, const char *kk_endings, const char *cv_endings)
{
	size_t size = 0, read_size = 0;
	unsigned char *data = kirikiri_read_file(su_path, &size);
	char *text = data != NULL ? kirikiri_decode_save(data, size) : NULL;
	TjsValue *system = tjs_parse(text), *original = tjs_copy(system);
	unsigned char *reads = read_path != NULL ? kirikiri_read_file(read_path, &read_size) : NULL;
	CHECK(system != NULL);
	KirikiriShared shared;
	CHECK(kirikiri_share_progress(system, NULL, reads, read_size, kk_endings, cv_endings, scenario, chapter, NULL, &shared));
	printf("real saves: %d endings / %d labels / %d images to KiriKiri, %d endings / %d lines to 3DVN "
		"(3DVN had %d lines read, now %d)\n", shared.endings_to_kirikiri, shared.labels_to_kirikiri, shared.images_to_kirikiri,
		shared.endings_to_3dvn, shared.lines_to_3dvn, count_bits(reads, read_size),
		count_bits(shared.reads ? shared.reads : reads, shared.reads ? shared.reads_size : read_size));
	/* nothing 3DVN had is lost */
	for (size_t pos = 0; reads != NULL && pos + 5 <= read_size;) {
		unsigned length = reads[pos];
		const unsigned char *s = reads + pos + 1 + length;
		unsigned bytes = s[0] | s[1] << 8 | s[2] << 16 | (unsigned)s[3] << 24;
		char name[256];
		snprintf(name, sizeof(name), "%.*s", (int)length, (const char *)reads + pos + 1);
		for (unsigned k = 0; shared.reads != NULL && k < bytes * 8; ++k) {
			if (s[4 + k / 8] >> (k % 8) & 1) CHECK(bit(shared.reads, shared.reads_size, name, (int)k));
		}
		pos += 5 + length + bytes;
	}
	/* every label read in KiriKiri has its lines read in 3DVN */
	const unsigned char *now = shared.reads ? shared.reads : reads;
	size_t now_size = shared.reads ? shared.reads_size : read_size;
	int checked = 0;
	for (int c = 0; c < system->count; ++c) {
		if (system->items[c]->type != TJS_DICT) continue;
		char storage[80], script[80];
		snprintf(storage, sizeof(storage), "%s.ks", system->keys[c]);
		snprintf(script, sizeof(script), "ch/%s", system->keys[c]);
		char *ks = scenario(storage, NULL);
		GsProgram *program = ks != NULL ? chapter(script, NULL) : NULL;
		KirikiriLabel *list = NULL;
		int count = program != NULL ? kirikiri_label_lines(program, ks, &list) : 0;
		for (int i = 0; i < count; ++i) {
			char key[80];
			double value = 0;
			snprintf(key, sizeof(key), "trail_%s", list[i].name);
			if (list[i].first < 0 || !tjs_number_at(system->items[c], key, &value) || value <= 0) continue;
			for (int pc = list[i].first; pc < list[i].end; ++pc) {
				if (gs_say_text(program, pc, NULL, 0) == NULL) continue;
				CHECK(bit(now, now_size, script, pc + 1));
				++checked;
			}
		}
		free(list);
		gs_free(program);
		free(ks);
	}
	printf("  %d lines of labels read in KiriKiri checked read in 3DVN\n", checked);
	/* merged: the original flags all there, at least as high */
	TjsValue *merged = kirikiri_merge_system(system, shared.system);
	for (int i = 0; i < original->count; ++i) {
		const TjsValue *was = original->items[i], *is = tjs_get(merged, original->keys[i]);
		CHECK(is != NULL);
		if (was->type == TJS_NUMBER && is != NULL) CHECK(is->type == TJS_NUMBER && is->number >= was->number);
		for (int k = 0; was->type == TJS_DICT && is != NULL && k < was->count; ++k) {
			const TjsValue *count = tjs_get(is, was->keys[k]);
			if (was->items[k]->type == TJS_NUMBER) CHECK(count != NULL && count->number >= was->items[k]->number);
		}
	}
	/* the KiriKiri file still reads after writing it */
	char *written = tjs_write(merged);
	size_t encoded_size = 0;
	unsigned char *encoded = kirikiri_encode_text(written, &encoded_size);
	char *decoded = kirikiri_decode_save(encoded, encoded_size);
	TjsValue *again = tjs_parse(decoded);
	CHECK(again != NULL && again->count == merged->count);
	/* a second pass on the result: nothing more to share */
	KirikiriShared second;
	CHECK(kirikiri_share_progress(merged, shared.globals, now, now_size, kk_endings, cv_endings, scenario, chapter, NULL, &second));
	printf("  second pass: %d + %d labels/lines, %d + %d endings\n", second.labels_to_kirikiri, second.lines_to_3dvn,
		second.endings_to_kirikiri, second.endings_to_3dvn);
	CHECK(second.system == NULL && second.reads == NULL && second.globals == NULL);
	kirikiri_shared_free(&second);
	tjs_free(again);
	free(decoded);
	free(encoded);
	free(written);
	tjs_free(merged);
	kirikiri_shared_free(&shared);
	tjs_free(original);
	tjs_free(system);
	free(reads);
	free(text);
	free(data);
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: test_kirikiri_share KIRIKIRI_GAME CONVERTED_GAME KIRIKIRI_ENDINGS [SU_FILE [3VREAD]]\n");
		return 2;
	}
	kirikiri_dir = argv[1];
	converted_dir = argv[2];
	size_t size = 0;
	char path[700];
	char *kk_endings = (char *)kirikiri_read_file(argv[3], &size);
	snprintf(path, sizeof(path), "%s/endings.txt", converted_dir);
	char *cv_endings = (char *)kirikiri_read_file(path, &size);
	CHECK(kk_endings != NULL && cv_endings != NULL);
	check_labels();
	check_endings(kk_endings, cv_endings);
	check_chapter_round_trip();
	if (argc > 4) check_real(argv[4], argc > 5 ? argv[5] : NULL, kk_endings, cv_endings);
	free(kk_endings);
	free(cv_endings);
	printf(failures ? "FAILED (%d)\n" : "ok\n", failures);
	return failures != 0;
}
